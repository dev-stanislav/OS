/* PCM audio output: /dev/audio0 (only present when a real driver bound). */
#ifndef _MINIOS_AUDIO_H
#define _MINIOS_AUDIO_H

#include <stdint.h>

struct audio_info {
    uint32_t rate;              /* Hz */
    uint32_t channels;          /* 1 or 2 */
    uint32_t bits;              /* 16 (signed little-endian) */
    uint32_t period_bytes;
    uint32_t buffer_bytes;
    uint32_t volume;            /* 0..100 master */
    uint32_t muted;
    char driver[20];
};
#define AUDIO_GETINFO 0x4101    /* struct audio_info * */
#define AUDIO_SETFORMAT 0x4102  /* struct audio_info *: rate/channels/bits,
                                 * updated to what the hardware accepted */
#define AUDIO_SETVOLUME 0x4103  /* uint32_t 0..100 by value */
#define AUDIO_SETMUTE 0x4104    /* uint32_t by value */
#define AUDIO_GETDELAY 0x4105   /* uint32_t * -> bytes still queued */
#define AUDIO_DRAIN 0x4106      /* wait until everything was played */
#define AUDIO_STOP 0x4107       /* drop queued data */

#endif
