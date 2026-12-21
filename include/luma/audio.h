/* Protocol between programs and the sound service (services/audiod), version 1.
 * C++ programs use <audio/audio.h>, which wraps all of this.
 *
 * Transport: AF_UNIX SOCK_SEQPACKET at LUMA_AUDIO_SOCKET.  A request is always
 * one struct luma_audio_request; the service sends struct luma_audio_reply,
 * for LUMA_AUDIO_INFO followed by more data.  Native byte order.  A connection
 * carries at most one sound stream; its end is the end of the stream.  Every
 * local user may connect; user and process come from SO_PEERCRED.
 *
 * A stream's samples travel through a ring in shared memory, which the service
 * creates and passes with the answer to LUMA_AUDIO_OPEN: one page with struct
 * luma_audio_ring, then `capacity` frames.  `write` and `read` are free-running
 * frame counters (index = counter % capacity, capacity is a power of two):
 *
 *   program:  copies frames, then stores `write` (release)
 *   service:  loads `write` (acquire), mixes, then stores `read` (release)
 *
 * To sleep until there is room, the program stores the free frames it needs in
 * `want`, then 1 in `armed`, checks the room once more and waits for
 * LUMA_AUDIO_ROOM on the socket.  An impossible `write` counter ends the
 * stream; nothing else in the ring is trusted or even read by the service.
 *
 * When the ring runs empty the service plays silence and goes on as soon as
 * there are new frames.  After five seconds without any it sets `state` to
 * LUMA_AUDIO_STOPPED, so that the device can be switched off: a program that
 * finds that state after storing `write` sends LUMA_AUDIO_START again.
 *
 * Volumes are 0..100; the amplitude is (volume / 100)^2.  All changes are
 * smooth ramps.  The master volume comes from the preferences domain "sound"
 * of the user whose session it is (see <base/prefs.h>). */
#ifndef LUMA_AUDIO_H
#define LUMA_AUDIO_H

#include <stdint.h>

#define LUMA_AUDIO_VERSION 1
#define LUMA_AUDIO_SOCKET "/Temporary/run/audio.sock"
#define LUMA_AUDIO_NAME 64              /* names, UTF-8 with final NUL */

enum luma_audio_op {
    /* The stream of this connection.  Only OPEN is answered. */
    LUMA_AUDIO_OPEN = 1,    /* value: rate, channels (1, 2), format, ring frames
                             * (rounded up), volume; app, title.
                             * Answer: value[0] = capacity, + descriptor */
    LUMA_AUDIO_START,       /* play what is, and will be, in the ring */
    LUMA_AUDIO_PAUSE,       /* fade out quickly; START continues */
    LUMA_AUDIO_FLUSH,       /* value[0] = `write`: drop everything before it;
                             * also takes back DRAIN */
    LUMA_AUDIO_DRAIN,       /* the end: play the rest, then LUMA_AUDIO_DRAINED.
                             * value[0] = 1: also after the connection was
                             * closed, for at most 10 seconds */
    LUMA_AUDIO_VOLUME,      /* value[0] = volume of the stream */
    LUMA_AUDIO_TITLE,       /* title */

    /* Control panels.  All are answered. */
    LUMA_AUDIO_INFO = 32,   /* -> struct luma_audio_info, luma_audio_app[] */
    LUMA_AUDIO_WATCH,       /* value[0] = 1: send LUMA_AUDIO_CHANGED */
    LUMA_AUDIO_APP_VOLUME,  /* app, value: volume, muted, uid.  -EPERM for
                             * another user (except root) */
    LUMA_AUDIO_MASTER,      /* value: volume, muted.  Takes effect at once but is
                             * not stored: for sliders while they are dragged.
                             * Only the session's user and root */

    /* Events, status 0 */
    LUMA_AUDIO_ROOM = 64,   /* there are `want` free frames */
    LUMA_AUDIO_DRAINED,     /* the last frame has been heard */
    LUMA_AUDIO_CHANGED,     /* device, applications or volumes: ask INFO */
    LUMA_AUDIO_ERROR        /* status = -errno; the connection is closed */
};

enum luma_audio_format {
    LUMA_AUDIO_S16 = 1,
    LUMA_AUDIO_F32 = 2      /* -1.0 .. 1.0 */
};

struct luma_audio_request {
    uint32_t version;           /* LUMA_AUDIO_VERSION */
    uint32_t op;
    uint32_t value[6];          /* unused ones are 0 */
    char app[LUMA_AUDIO_NAME];  /* application id; "" = the program's name */
    char title[LUMA_AUDIO_NAME];
};
struct luma_audio_reply {
    uint32_t op;                /* of the request, or an event */
    int32_t status;             /* 0 or -errno */
    uint32_t value[2];
};

/* Limits of the service */
#define LUMA_AUDIO_MIN_RATE 2000
#define LUMA_AUDIO_MAX_RATE 384000
#define LUMA_AUDIO_MAX_RING (1u << 18)  /* frames */

struct luma_audio_ring {
    /* constant, for information */
    uint32_t version, rate, channels, format;
    uint32_t capacity;          /* frames */
    uint32_t frame_bytes;
    uint32_t data_offset;       /* bytes from the start of the structure */
    uint32_t reserved[9];
    /* written by the program */
    uint32_t write;
    uint32_t want, armed;
    uint32_t reserved2[13];
    /* written by the service */
    uint32_t read;
    uint32_t state;             /* enum luma_audio_state */
    uint32_t underruns;         /* times the ring ran empty while playing */
    /* Position of the loudspeaker, consistent while `sequence` is even and
     * unchanged: at time_ns (CLOCK_MONOTONIC) `delay` of the `consumed` frames
     * had not been heard yet.  `consumed` is `read` without the wrap. */
    uint32_t sequence;
    uint32_t consumed_lo, consumed_hi;
    uint32_t time_lo, time_hi;
    uint32_t delay;             /* frames of the stream */
    uint32_t reserved3[7];
};

enum luma_audio_state {
    LUMA_AUDIO_STOPPED,         /* not started yet, or paused */
    LUMA_AUDIO_PLAYING,
    LUMA_AUDIO_DRAINING,
    LUMA_AUDIO_FINISHED         /* drained; START begins again */
};

enum luma_audio_device {
    LUMA_AUDIO_NO_DEVICE,       /* streams run in real time without sound */
    LUMA_AUDIO_READY,
    LUMA_AUDIO_BUSY             /* another program has opened the device */
};
struct luma_audio_info {
    uint32_t version;
    uint32_t device;            /* enum luma_audio_device */
    char name[LUMA_AUDIO_NAME]; /* "ac97", "" without a device */
    uint32_t open;              /* the output is running now */
    uint32_t rate, channels;    /* of the mix */
    uint32_t delay_us;          /* queued in the device now */
    uint32_t volume, muted;     /* master, as in effect */
    uint32_t settings_uid;      /* whose "sound" preferences are used */
    uint32_t peak[2];           /* left, right after the master volume; 1<<16 =
                                 * full scale; falls back slowly */
    uint32_t app_size;          /* sizeof(struct luma_audio_app) */
    uint32_t apps;              /* records that follow */
};
/* One per application with a stream; only the caller's own ones (root: all). */
struct luma_audio_app {
    char app[LUMA_AUDIO_NAME];
    char title[LUMA_AUDIO_NAME];    /* of the newest stream */
    uint32_t uid, pid;
    uint32_t streams, playing;
    uint32_t volume, muted;
    uint32_t peak[2];               /* before the master volume */
};
#define LUMA_AUDIO_MAX_APPS 64

#endif
