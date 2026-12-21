/* Between the audio core and the sound card drivers.
 *
 * The hardware plays a ring of AUDIO_PERIODS periods over and over (48 kHz,
 * 16-bit stereo) and interrupts after each; the core keeps AUDIO_LEAD of them
 * filled ahead of the play position. */
#pragma once

#include <kernel/types.h>

#define AUDIO_RATE 48000u
#define AUDIO_FRAME_BYTES 4u
#define AUDIO_PERIOD_FRAMES 512u        /* 10.7 ms */
#define AUDIO_PERIOD_BYTES (AUDIO_PERIOD_FRAMES * AUDIO_FRAME_BYTES)
#define AUDIO_PERIODS 8u
#define AUDIO_LEAD 4u
#define AUDIO_RING_BYTES (AUDIO_PERIOD_BYTES * AUDIO_PERIODS)

struct audio_device {
    const char *driver;
    s16 *ring;                          /* AUDIO_RING_BYTES of DMA memory */
    /* Thread context.  start() begins playing at period 0. */
    int (*start)(struct audio_device *dev);
    void (*stop)(struct audio_device *dev);
    /* Interrupt context: the period being played now. */
    u32 (*position)(struct audio_device *dev);
    void *priv;
};
/* Creates /dev/audio0; only the first device is used (-EBUSY afterwards). */
int audio_register(struct audio_device *dev);
/* From the interrupt handler after one or more periods were played. */
void audio_period_elapsed(struct audio_device *dev);
