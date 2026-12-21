/* Sample-rate conversion and software mixing (no floating point). */
#pragma once

#include <kernel/types.h>

/* One source: a ring of signed 16-bit little-endian frames, mono or stereo.
 * The producer only moves `head`, the mixer only `tail`. */
struct mix_source {
    u8 *ring;
    u32 size;                           /* bytes, a power of two */
    u32 head, tail;                     /* free running */
    u32 channels, rate;
    /* private */
    u32 phase;                          /* 16.16 position between the frames */
    s16 current[2], next[2];
    u8 loaded;                          /* how many of them are valid */
    s32 last[2];                        /* fades out after an underrun */
};
static inline u32 mix_queued(const struct mix_source *s) { return s->head - s->tail; }
void mix_set_format(struct mix_source *s, u32 rate, u32 channels);      /* drops data */
/* Adds `frames` stereo frames at `out_rate` to acc[2 * frames].  Returns how
 * many came from the source; the rest is a fade to silence. */
u32 mix_add(struct mix_source *s, s32 *acc, u32 frames, u32 out_rate);
/* Applies the gain (65536 = 1.0) and saturates. */
void mix_finish(const s32 *acc, s16 *out, u32 frames, u32 gain);
/* 0..100 percent -> gain, following perceived loudness. */
u32 mix_volume_gain(u32 percent);
