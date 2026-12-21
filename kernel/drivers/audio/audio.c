/* Audio core: /dev/audio0.  Every open file is a stream with its own format;
 * the streams are converted and mixed in the period interrupt. */
#define LOG_CHANNEL "audio"
#include "audio_core.h"

#include <kernel/dev.h>
#include <kernel/file.h>
#include <kernel/init.h>
#include <kernel/log.h>
#include <kernel/mm.h>
#include <kernel/string.h>
#include <kernel/time.h>
#include <kernel/vfs.h>
#include <kernel/vm.h>
#include <minios/audio.h>

#include "mixer.h"

#define STREAM_BUFFER 32768u            /* bytes, a power of two */
#define IDLE_PERIODS (2 * AUDIO_RATE / AUDIO_PERIOD_FRAMES)
#define RATE_MIN 4000u
#define RATE_MAX 192000u

struct stream {
    struct list_node node;
    struct mix_source source;
    struct waitq wait;                  /* space, or everything played */
    bool playing;                       /* else: still collecting data */
    bool orphan;                        /* closed: play the rest, then free */
    u64 first_write_ns;
    u64 end_frame;                      /* device time when its last frame ends */
    u32 underruns;
};

static struct audio_device *device;
static struct spinlock lock = SPINLOCK_INIT;    /* streams, ring positions */
static struct mutex power_lock = MUTEX_INIT(power_lock);        /* start/stop */
static list_t streams = LIST_INIT(streams);
static bool running;
static u32 play_period, filled_periods;         /* position; periods ahead of it */
static u64 mixed_frames, played_frames;         /* since the device exists */
static u32 idle_periods;
static u32 volume = 80, muted;

/* --- Mixing ------------------------------------------------------------------ */
static u32 stream_frame_bytes(const struct stream *s) { return s->source.channels * 2; }
/* Enough to survive until the writer runs again. */
static u32 start_threshold(const struct stream *s)
{
    u32 frames = AUDIO_LEAD * AUDIO_PERIOD_FRAMES * (s->source.rate / 100) / (AUDIO_RATE / 100);
    return MIN(frames * stream_frame_bytes(s), STREAM_BUFFER / 2);
}
static void mix_period(s16 *out)                /* lock held */
{
    static s32 acc[AUDIO_PERIOD_FRAMES * 2];
    struct stream *s;
    bool any = false;
    u64 now = ktime_ns();
    memset(acc, 0, sizeof(acc));
    list_for_each(s, &streams, node) {
        u32 queued = mix_queued(&s->source);
        if (!s->playing) {
            if (queued >= stream_frame_bytes(s) &&
                (s->orphan || queued >= start_threshold(s) || now - s->first_write_ns > 40 * NSEC_PER_MSEC))
                s->playing = true;
            else if (!s->source.last[0] && !s->source.last[1]) continue;
        }
        u32 n = mix_add(&s->source, acc, AUDIO_PERIOD_FRAMES, AUDIO_RATE);
        if (n) s->end_frame = mixed_frames + n;
        if (n < AUDIO_PERIOD_FRAMES && s->playing) {
            s->playing = false;                 /* underrun, or simply the end */
            s->underruns++;
        }
        any = true;
        waitq_wake_all(&s->wait);
    }
    if (any) {
        mix_finish(acc, out, AUDIO_PERIOD_FRAMES, muted ? 0 : mix_volume_gain(volume));
        idle_periods = 0;
    } else {
        memset(out, 0, AUDIO_PERIOD_BYTES);
        idle_periods++;
    }
    mixed_frames += AUDIO_PERIOD_FRAMES;
}
static void fill_ahead(void)                    /* lock held */
{
    while (filled_periods < AUDIO_LEAD) {
        u32 period = (play_period + filled_periods) % AUDIO_PERIODS;
        mix_period(device->ring + period * AUDIO_PERIOD_FRAMES * 2);
        filled_periods++;
    }
}

static void housekeeping(struct work *work);
static struct work housekeeping_work = {LIST_INIT(housekeeping_work.node), housekeeping};

void audio_period_elapsed(struct audio_device *dev)
{
    irqflags_t flags = spin_lock(&lock);
    if (dev == device && running) {
        u32 position = dev->position(dev) % AUDIO_PERIODS;
        while (play_period != position) {
            /* If we ever come too late, silence repeats and not old sound. */
            memset(dev->ring + play_period * AUDIO_PERIOD_FRAMES * 2, 0, AUDIO_PERIOD_BYTES);
            play_period = (play_period + 1) % AUDIO_PERIODS;
            if (filled_periods) filled_periods--;
            else mixed_frames += AUDIO_PERIOD_FRAMES;
            played_frames += AUDIO_PERIOD_FRAMES;
        }
        fill_ahead();
        struct stream *s;
        bool cleanup = idle_periods >= IDLE_PERIODS;
        list_for_each(s, &streams, node) {
            if (played_frames >= s->end_frame) waitq_wake_all(&s->wait);
            cleanup |= s->orphan && !s->playing && mix_queued(&s->source) < stream_frame_bytes(s);
        }
        if (cleanup) work_queue(&housekeeping_work);
    }
    spin_unlock(&lock, flags);
}

static int device_start(void)
{
    mutex_lock(&power_lock);
    int error = 0;
    if (!running) {
        irqflags_t flags = spin_lock(&lock);
        play_period = filled_periods = idle_periods = 0;
        played_frames = mixed_frames;
        memset(device->ring, 0, AUDIO_RING_BYTES);
        fill_ahead();
        running = true;
        spin_unlock(&lock, flags);
        error = device->start(device);
        if (error) running = false;
    }
    mutex_unlock(&power_lock);
    return error;
}
static void stream_free(struct stream *s)
{
    kfree(s->source.ring);
    kfree(s);
}
/* Frees streams whose file was closed and stops an idle device. */
static void housekeeping(struct work *work)
{
    list_t finished = LIST_INIT(finished);
    struct stream *s, *tmp;
    irqflags_t flags = spin_lock(&lock);
    list_for_each_safe(s, tmp, &streams, node)
        if (s->orphan && !s->playing && mix_queued(&s->source) < stream_frame_bytes(s)) {
            list_remove(&s->node);
            list_push_back(&finished, &s->node);
        }
    spin_unlock(&lock, flags);
    list_for_each_safe(s, tmp, &finished, node) stream_free(s);

    mutex_lock(&power_lock);
    if (running && idle_periods >= IDLE_PERIODS) {
        device->stop(device);
        flags = spin_lock(&lock);
        running = false;
        played_frames = mixed_frames;
        spin_unlock(&lock, flags);
    }
    mutex_unlock(&power_lock);
}

/* --- /dev/audio0 ---------------------------------------------------------------- */
static int audio_open(struct vnode *vn, struct file *f)
{
    struct stream *s = kzalloc(sizeof(*s));
    if (!s) return -ENOMEM;
    s->source.ring = kmalloc(STREAM_BUFFER);
    if (!s->source.ring) {
        kfree(s);
        return -ENOMEM;
    }
    s->source.size = STREAM_BUFFER;
    mix_set_format(&s->source, AUDIO_RATE, 2);
    waitq_init(&s->wait);
    irqflags_t flags = spin_lock(&lock);
    list_push_back(&streams, &s->node);
    spin_unlock(&lock, flags);
    f->priv = s;
    return 0;
}
static void audio_release(struct file *f)
{
    struct stream *s = f->priv;
    irqflags_t flags = spin_lock(&lock);
    bool finish = running && mix_queued(&s->source) >= stream_frame_bytes(s);
    if (finish) s->orphan = true;
    else list_remove(&s->node);
    spin_unlock(&lock, flags);
    if (!finish) stream_free(s);
}

static u32 room(const struct stream *s) { return STREAM_BUFFER - mix_queued(&s->source); }
static ssize_t audio_write(struct file *f, const void *buf, size_t n, u64 *pos)
{
    struct stream *s = f->priv;
    const u8 *in = buf;
    size_t done = 0;
    n -= n % stream_frame_bytes(s);
    if (!n) return -EINVAL;
    while (done < n) {
        /* The interrupt only ever creates room, so this cannot shrink. */
        u32 part = (u32)MIN(n - done, (size_t)room(s));
        part -= part % stream_frame_bytes(s);
        if (!part) {
            if (f->flags & O_NONBLOCK) return done ? (ssize_t)done : -EAGAIN;
            int error = wait_event_interruptible(&s->wait, room(s) >= STREAM_BUFFER / 4);
            if (error) return done ? (ssize_t)done : error;
            continue;
        }
        u32 at = s->source.head % STREAM_BUFFER, first = MIN(part, STREAM_BUFFER - at);
        memcpy(s->source.ring + at, in + done, first);
        memcpy(s->source.ring, in + done + first, part - first);
        irqflags_t flags = spin_lock(&lock);
        if (!s->playing && !mix_queued(&s->source)) s->first_write_ns = ktime_ns();
        s->source.head += part;
        spin_unlock(&lock, flags);
        done += part;
        if (!running) {
            int error = device_start();
            if (error) return error;
        }
    }
    return (ssize_t)done;
}
static u32 audio_poll(struct file *f, struct poll_table *pt)
{
    struct stream *s = f->priv;
    poll_wait(f, &s->wait, pt);
    return room(s) >= STREAM_BUFFER / 4 ? POLLOUT : 0;
}

static u32 delay_bytes(struct stream *s)
{
    irqflags_t flags = spin_lock(&lock);
    u64 frames = s->end_frame > played_frames ? s->end_frame - played_frames : 0;
    u32 queued = mix_queued(&s->source);
    spin_unlock(&lock, flags);
    return queued + (u32)(frames * s->source.rate / AUDIO_RATE) * stream_frame_bytes(s);
}
static bool drained(const struct stream *s)
{
    if (!running) return true;
    return mix_queued(&s->source) < stream_frame_bytes(s) && !s->playing && played_frames >= s->end_frame;
}
static void drop_queue(struct stream *s)
{
    irqflags_t flags = spin_lock(&lock);
    s->source.tail = s->source.head;
    s->source.loaded = 0;
    s->playing = false;
    s->end_frame = 0;
    spin_unlock(&lock, flags);
    waitq_wake_all(&s->wait);
}
static void get_info(const struct stream *s, struct audio_info *info)
{
    memset(info, 0, sizeof(*info));
    info->rate = s->source.rate;
    info->channels = s->source.channels;
    info->bits = 16;
    info->period_bytes = AUDIO_PERIOD_FRAMES * (s->source.rate / 100) / (AUDIO_RATE / 100) * stream_frame_bytes(s);
    info->buffer_bytes = STREAM_BUFFER;
    info->volume = volume;
    info->muted = muted;
    strlcpy(info->driver, device->driver, sizeof(info->driver));
}
static long audio_ioctl(struct file *f, u32 cmd, uintptr_t arg)
{
    struct stream *s = f->priv;
    void __user *user = (void __user *)arg;
    struct audio_info info;
    irqflags_t flags;
    switch (cmd) {
    case AUDIO_GETINFO:
        get_info(s, &info);
        return copy_to_user(user, &info, sizeof(info));
    case AUDIO_SETFORMAT:
        if (copy_from_user(&info, user, sizeof(info))) return -EFAULT;
        if (!info.rate || !info.channels) return -EINVAL;
        flags = spin_lock(&lock);
        mix_set_format(&s->source, CLAMP(info.rate, RATE_MIN, RATE_MAX), MIN(info.channels, 2u));
        s->playing = false;
        spin_unlock(&lock, flags);
        waitq_wake_all(&s->wait);
        get_info(s, &info);
        return copy_to_user(user, &info, sizeof(info));
    case AUDIO_SETVOLUME:
        if (arg > 100) return -EINVAL;
        volume = (u32)arg;
        return 0;
    case AUDIO_SETMUTE:
        muted = arg != 0;
        return 0;
    case AUDIO_GETDELAY: return put_user(delay_bytes(s), (u32 __user *)user);
    case AUDIO_DRAIN:
        flags = spin_lock(&lock);
        if (mix_queued(&s->source) >= stream_frame_bytes(s)) s->playing = true;
        spin_unlock(&lock, flags);
        return wait_event_interruptible(&s->wait, drained(s));
    case AUDIO_STOP:
        drop_queue(s);
        return 0;
    }
    return -ENOTTY;
}

const struct file_ops audio_fops = {
    .open = audio_open,
    .release = audio_release,
    .write = audio_write,
    .poll = audio_poll,
    .ioctl = audio_ioctl,
    .nonseekable = true,
};

int audio_register(struct audio_device *dev)
{
    if (device) return -EBUSY;
    if (cmdline_has("safe")) return -ENODEV;
    device = dev;
    int error = devfs_register("audio0", 0666, &audio_fops, NULL);
    if (error) device = NULL;
    else kinfo("audio0: %s, %u Hz stereo", dev->driver, AUDIO_RATE);
    return error;
}
