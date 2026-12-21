#include <kernel/file.h>
#include <kernel/ktest.h>
#include <kernel/mm.h>
#include <kernel/string.h>
#include <minios/audio.h>

#include "audio_core.h"
#include "mixer.h"

static u8 ring[4096];
static void queue(struct mix_source *s, const s16 *samples, u32 count)
{
    for (u32 i = 0; i < count; i++) {
        s->ring[s->head++ % s->size] = (u8)samples[i];
        s->ring[s->head++ % s->size] = (u8)(samples[i] >> 8);
    }
}

KTEST(mixer_passes_native_format_unchanged)
{
    static const s16 in[] = {1, -1, 1000, -1000, 32767, -32768, 5, 6};
    struct mix_source s = {.ring = ring, .size = sizeof(ring)};
    s32 acc[16] = {0};
    s16 out[16];
    mix_set_format(&s, 48000, 2);
    queue(&s, in, 8);
    KEXPECT_EQ(mix_add(&s, acc, 3, 48000), 3);
    KEXPECT_EQ(mix_add(&s, acc + 6, 5, 48000), 1);      /* then a fade out */
    mix_finish(acc, out, 8, 65536);
    KEXPECT(!memcmp(in, out, sizeof(in)));
    KEXPECT(out[8] >= 0 && out[8] < 5);
    KEXPECT_EQ(mix_queued(&s), 0);
}
KTEST(mixer_converts_rate_and_channels)
{
    struct mix_source s = {.ring = ring, .size = sizeof(ring)};
    static s32 acc[512];
    static s16 in[200];
    for (int i = 0; i < 200; i++) in[i] = (s16)(i * 100);
    mix_set_format(&s, 24000, 1);
    queue(&s, in, 100);
    memset(acc, 0, sizeof(acc));
    u32 n = mix_add(&s, acc, 256, 48000);
    KEXPECT(n >= 199 && n <= 200);              /* twice as many frames */
    for (u32 i = 0; i < 190; i++) {
        KEXPECT_EQ(acc[2 * i], (s32)i * 50);    /* interpolated ramp */
        KEXPECT_EQ(acc[2 * i + 1], acc[2 * i]);
    }
    mix_set_format(&s, 96000, 1);
    queue(&s, in, 200);
    memset(acc, 0, sizeof(acc));
    n = mix_add(&s, acc, 256, 48000);
    KEXPECT_EQ(n, 100);
    KEXPECT_EQ(acc[2 * 50], 100 * 100);
    /* 44.1 kHz in many small pieces: no frame is lost or repeated. */
    mix_set_format(&s, 44100, 2);
    u32 total = 0;
    for (int round = 0; round < 100; round++) {
        queue(&s, in, 2 * 44);
        memset(acc, 0, sizeof(acc));
        total += mix_add(&s, acc, 40, 48000);
    }
    while (mix_queued(&s)) total += mix_add(&s, acc, 40, 48000);
    KEXPECT(total >= 4785 && total <= 4795);    /* 4400 * 48000 / 44100 = 4789 */
}
KTEST(mixer_saturates_and_scales)
{
    s32 acc[4] = {60000, -60000, 1000, -1000};
    s16 out[4];
    mix_finish(acc, out, 2, 65536);
    KEXPECT(out[0] == 32767 && out[1] == -32768 && out[2] == 1000);
    mix_finish(acc, out, 2, mix_volume_gain(50));
    KEXPECT(out[0] == 15000 && out[3] == -250);
    KEXPECT(mix_volume_gain(0) == 0 && mix_volume_gain(100) == 65536 && mix_volume_gain(500) == 65536);
}

#ifndef __MINIOS_KERNEL__       /* needs a sound card made of paper */
#include "tests/host/kshim.h"

extern const struct file_ops audio_fops;
static s16 card_ring[AUDIO_RING_BYTES / 2];
static s16 recorded[AUDIO_RATE * 2 * 4];
static u32 recorded_frames, card_period, card_starts;
static bool card_running;

static u32 card_position(struct audio_device *dev) { return card_period; }
static void card_timer_fn(struct ktimer *t);
static struct ktimer card_timer = {.node = LIST_INIT(card_timer.node), .fn = card_timer_fn};
static int card_start(struct audio_device *dev)
{
    card_running = true;
    card_period = 0;
    card_starts++;
    ktimer_start(&card_timer, ktime_ns() + AUDIO_PERIOD_FRAMES * NSEC_PER_SEC / AUDIO_RATE);
    return 0;
}
static void card_stop(struct audio_device *dev)
{
    card_running = false;
    ktimer_cancel(&card_timer);
}
static struct audio_device card = {
    .driver = "paper", .ring = card_ring, .start = card_start, .stop = card_stop, .position = card_position,
};
static void card_timer_fn(struct ktimer *t)
{
    for (u32 i = 0; i < AUDIO_PERIOD_FRAMES * 2 && recorded_frames < ARRAY_SIZE(recorded) / 2; i++)
        recorded[recorded_frames * 2 + i] = card_ring[card_period * AUDIO_PERIOD_FRAMES * 2 + i];
    recorded_frames = MIN(recorded_frames + AUDIO_PERIOD_FRAMES, (u32)ARRAY_SIZE(recorded) / 2);
    card_period = (card_period + 1) % AUDIO_PERIODS;
    ktimer_start(&card_timer, t->deadline + AUDIO_PERIOD_FRAMES * NSEC_PER_SEC / AUDIO_RATE);
    audio_period_elapsed(&card);
}

static struct file *stream_open(u32 rate, u32 channels)
{
    static bool registered;
    if (!registered) registered = audio_register(&card) == 0;
    struct file *f = kzalloc(sizeof(*f));
    if (audio_fops.open(NULL, f)) return NULL;
    struct audio_info info = {.rate = rate, .channels = channels, .bits = 8};
    if (audio_fops.ioctl(f, AUDIO_SETFORMAT, (uintptr_t)&info) || info.bits != 16) return NULL;
    recorded_frames = 0;
    memset(recorded, 0, sizeof(recorded));
    return f;
}
static void stream_close(struct file *f)
{
    audio_fops.release(f);
    kfree(f);
}
static u32 count_level(s16 level)
{
    u32 n = 0;
    for (u32 i = 0; i < recorded_frames; i++)
        if (recorded[i * 2] == level) n++;
    return n;
}
static ssize_t play_constant(struct file *f, s16 level, u32 samples)
{
    static s16 data[AUDIO_RATE * 2];
    u64 pos = 0;
    for (u32 i = 0; i < samples; i++) data[i] = level;
    return audio_fops.write(f, data, samples * 2, &pos);
}

KTEST(audio_plays_every_frame_and_idles)
{
    struct file *f = stream_open(48000, 2);
    KEXPECT(f != NULL);
    KEXPECT_EQ(audio_fops.ioctl(f, AUDIO_SETVOLUME, 100), 0);
    KEXPECT_EQ(audio_fops.ioctl(f, AUDIO_SETVOLUME, 101), -EINVAL);
    KEXPECT_EQ(play_constant(f, 1000, 96000), 96000 * 2);       /* blocks: 1 s */
    u32 delay = 0;
    KEXPECT_EQ(audio_fops.ioctl(f, AUDIO_GETDELAY, (uintptr_t)&delay), 0);
    KEXPECT(delay > 0 && delay < 48000);
    KEXPECT_EQ(audio_fops.ioctl(f, AUDIO_DRAIN, 0), 0);
    KEXPECT_EQ(count_level(1000), 48000);       /* nothing lost, no gaps inside */
    KEXPECT_EQ(audio_fops.ioctl(f, AUDIO_GETDELAY, (uintptr_t)&delay), 0);
    KEXPECT_EQ(delay, 0);
    KEXPECT(card_running);
    host_run_for(3 * NSEC_PER_SEC);
    KEXPECT(!card_running);                     /* powered down */
    recorded_frames = 0;
    KEXPECT_EQ(play_constant(f, 7, 2000), 4000);        /* short sounds play too */
    KEXPECT(card_running && card_starts == 2);
    stream_close(f);                            /* closing does not cut them off */
    host_run_for(NSEC_PER_SEC / 2);
    KEXPECT_EQ(count_level(7), 1000);
}
KTEST(audio_mixes_streams)
{
    struct file *a = stream_open(48000, 2), *b = stream_open(24000, 1);
    KEXPECT(a && b);
    KEXPECT_EQ(play_constant(a, 20000, 8000), 16000);
    KEXPECT_EQ(play_constant(b, 20000, 2000), 4000);
    host_run_for(NSEC_PER_SEC / 2);
    KEXPECT(count_level(32767) > 3000);         /* saturated, not wrapped */
    for (u32 i = 0; i < recorded_frames * 2; i++) KEXPECT(recorded[i] >= 0);
    KEXPECT_EQ(audio_fops.ioctl(a, AUDIO_SETMUTE, 1), 0);
    recorded_frames = 0;
    KEXPECT_EQ(play_constant(a, 500, 8000), 16000);
    KEXPECT_EQ(audio_fops.ioctl(a, AUDIO_DRAIN, 0), 0);
    KEXPECT_EQ(count_level(500), 0);
    KEXPECT_EQ(audio_fops.ioctl(a, AUDIO_SETMUTE, 0), 0);
    struct audio_info info;
    KEXPECT_EQ(audio_fops.ioctl(b, AUDIO_GETINFO, (uintptr_t)&info), 0);
    KEXPECT(info.rate == 24000 && info.channels == 1 && info.volume == 100 && !strcmp(info.driver, "paper"));
    stream_close(a);
    stream_close(b);
}
KTEST(audio_nonblocking_stop_and_errors)
{
    size_t before = host_live_allocations();
    struct file *f = stream_open(44100, 2);
    KEXPECT(f != NULL);
    f->flags = O_NONBLOCK;
    ssize_t n = play_constant(f, 100, 40000);
    KEXPECT(n > 0 && n <= 32768 && n % 4 == 0);
    KEXPECT_EQ(play_constant(f, 100, 40), -EAGAIN);
    KEXPECT_EQ(audio_fops.poll(f, NULL), 0);
    KEXPECT_EQ(play_constant(f, 100, 1), -EINVAL);      /* half a frame */
    KEXPECT_EQ(audio_fops.ioctl(f, AUDIO_STOP, 0), 0);
    KEXPECT_EQ(audio_fops.poll(f, NULL), POLLOUT);
    KEXPECT_EQ(audio_fops.ioctl(f, 1, 0), -ENOTTY);
    KEXPECT_EQ(audio_fops.ioctl(f, AUDIO_SETFORMAT, 0), -EFAULT);
    KEXPECT_EQ(audio_register(&card), -EBUSY);
    stream_close(f);
    host_run_for(3 * NSEC_PER_SEC);
    KEXPECT(!card_running);
    KEXPECT_EQ(host_live_allocations(), before);
    host_fail_alloc_after(2);
    struct file g = {0};
    KEXPECT_EQ(audio_fops.open(NULL, &g), -ENOMEM);
    KEXPECT_EQ(host_live_allocations(), before);
}
#endif
