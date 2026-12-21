#include "mixer.h"

#define ONE 65536u

void mix_set_format(struct mix_source *s, u32 rate, u32 channels)
{
    s->rate = rate;
    s->channels = channels;
    s->tail = s->head = 0;
    s->phase = 0;
    s->loaded = 0;
}

static s16 sample(struct mix_source *s)
{
    u32 at = s->tail & (s->size - 1);
    /* Rings hold whole samples from offset 0, so a sample never wraps. */
    s16 v = (s16)(s->ring[at] | s->ring[at + 1] << 8);
    s->tail += 2;
    return v;
}
static bool pop_frame(struct mix_source *s, s16 out[2])
{
    if (mix_queued(s) < s->channels * 2) return false;
    out[0] = sample(s);
    out[1] = s->channels == 2 ? sample(s) : out[0];
    return true;
}
/* Moves one source frame ahead; false when nothing is left to play. */
static bool advance(struct mix_source *s)
{
    if (s->loaded == 0) {
        if (!pop_frame(s, s->current)) return false;
        s->loaded = 1;
    } else {
        if (s->loaded == 1) return s->loaded = 0;       /* that was the last one */
        s->current[0] = s->next[0], s->current[1] = s->next[1];
        s->loaded = 1;
    }
    if (pop_frame(s, s->next)) {
        s->loaded = 2;
    } else {
        s->next[0] = s->current[0], s->next[1] = s->current[1];
    }
    return true;
}

u32 mix_add(struct mix_source *s, s32 *acc, u32 frames, u32 out_rate)
{
    u32 step = (u32)(((u64)s->rate << 16) / out_rate), n = 0;
    while (n < frames) {
        /* More data may have arrived since the last frame was taken. */
        if (s->loaded == 1 && pop_frame(s, s->next)) s->loaded = 2;
        if (s->loaded == 0 && !advance(s)) break;
        bool more = true;
        while (more && s->phase >= ONE) {
            s->phase -= ONE;
            more = advance(s);
        }
        if (!more) {
            s->phase = 0;
            break;
        }
        for (int c = 0; c < 2; c++) {
            s32 difference = s->next[c] - s->current[c];
            s->last[c] = s->current[c] + (s32)((s64)difference * s->phase >> 16);
            acc[2 * n + c] += s->last[c];
        }
        s->phase += step;
        n++;
    }
    for (u32 i = n; i < frames && (s->last[0] || s->last[1]); i++)
        for (int c = 0; c < 2; c++) {
            s->last[c] = s->last[c] * 15 / 16;
            acc[2 * i + c] += s->last[c];
        }
    return n;
}

void mix_finish(const s32 *acc, s16 *out, u32 frames, u32 gain)
{
    for (u32 i = 0; i < frames * 2; i++) {
        s32 v = (s32)((s64)acc[i] * gain >> 16);
        out[i] = (s16)CLAMP(v, -32768, 32767);
    }
}
u32 mix_volume_gain(u32 percent)
{
    percent = MIN(percent, 100u);
    return percent * percent * ONE / 10000;
}
