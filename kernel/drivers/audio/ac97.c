/* Intel ICH AC'97 controllers (82801AA and relatives). */
#define LOG_CHANNEL "ac97"
#include <arch/io.h>
#include <kernel/irq.h>
#include <kernel/log.h>
#include <kernel/mm.h>
#include <kernel/pci.h>
#include <kernel/time.h>

#include "audio_core.h"

/* Mixer (codec) registers, BAR 0 */
#define MIX_RESET 0x00
#define MIX_MASTER 0x02
#define MIX_HEADPHONE 0x04
#define MIX_PCM 0x18
#define MIX_POWER 0x26
#define MIX_EXTENDED_ID 0x28
#define MIX_EXTENDED_CONTROL 0x2a
#define MIX_PCM_RATE 0x2c
/* Bus master registers, BAR 1: PCM out channel and global */
#define PO_BDL 0x10
#define PO_CIV 0x14                     /* descriptor being played */
#define PO_LVI 0x15                     /* last valid descriptor */
#define PO_SR 0x16
#define PO_CR 0x1b
#define GLOBAL_CONTROL 0x2c
#define GLOBAL_STATUS 0x30
#define SR_EVENTS 0x1c                  /* last valid, completion, FIFO error */
#define CR_RUN 0x01
#define CR_RESET 0x02
#define CR_ERROR_IRQ 0x08
#define CR_COMPLETION_IRQ 0x10
#define DESCRIPTORS 32u

struct descriptor {
    u32 address;
    u16 samples;
    u16 flags;                          /* bit 15: interrupt on completion */
};
struct ac97 {
    struct audio_device audio;
    u16 mixer, bus;
    struct descriptor *descriptors;
    paddr_t descriptors_pa, ring_pa;
};

static u32 ac97_position(struct audio_device *dev)
{
    struct ac97 *a = dev->priv;
    return inb(a->bus + PO_CIV) % AUDIO_PERIODS;
}
static bool ac97_irq(int irq, void *ctx)
{
    struct ac97 *a = ctx;
    u16 status = inw(a->bus + PO_SR);
    if (status == 0xffff || !(status & SR_EVENTS)) return false;
    outw(a->bus + PO_SR, status & SR_EVENTS);
    /* The list is a ring: its end stays one lap away. */
    outb(a->bus + PO_LVI, (u8)((inb(a->bus + PO_CIV) + DESCRIPTORS - 1) % DESCRIPTORS));
    audio_period_elapsed(&a->audio);
    return true;
}
static void ac97_stop(struct audio_device *dev)
{
    struct ac97 *a = dev->priv;
    outb(a->bus + PO_CR, 0);
    outb(a->bus + PO_CR, CR_RESET);
    for (int i = 0; i < 100 && (inb(a->bus + PO_CR) & CR_RESET); i++) udelay(100);
    outw(a->bus + PO_SR, SR_EVENTS);
}
static int ac97_start(struct audio_device *dev)
{
    struct ac97 *a = dev->priv;
    ac97_stop(dev);
    outl(a->bus + PO_BDL, (u32)a->descriptors_pa);
    outb(a->bus + PO_LVI, DESCRIPTORS - 1);
    outb(a->bus + PO_CR, CR_RUN | CR_ERROR_IRQ | CR_COMPLETION_IRQ);
    return 0;
}

static int codec_init(struct ac97 *a)
{
    outl(a->bus + GLOBAL_CONTROL, 0);           /* cold reset */
    udelay(100);
    outl(a->bus + GLOBAL_CONTROL, 2);
    for (int i = 0; !(inl(a->bus + GLOBAL_STATUS) & 0x100); i++) {
        if (i == 1000) return -ETIMEDOUT;
        msleep(1);
    }
    outw(a->mixer + MIX_RESET, 0);
    outw(a->mixer + MIX_POWER, 0);
    outw(a->mixer + MIX_MASTER, 0);             /* 0 dB; volume is applied in software */
    outw(a->mixer + MIX_HEADPHONE, 0);
    outw(a->mixer + MIX_PCM, 0x0808);
    if (inw(a->mixer + MIX_EXTENDED_ID) & 1) {
        outw(a->mixer + MIX_EXTENDED_CONTROL, inw(a->mixer + MIX_EXTENDED_CONTROL) | 1);
        outw(a->mixer + MIX_PCM_RATE, AUDIO_RATE);
    }
    return 0;
}
static int ac97_probe(struct pci_device *pdev, const struct pci_id *id)
{
    if (!pdev->bar[0].io || !pdev->bar[1].io || !pdev->bar[0].base || !pdev->bar[1].base) return -ENODEV;
    struct ac97 *a = kzalloc(sizeof(*a));
    if (!a) return -ENOMEM;
    bool irq = false;
    int error = -ENOMEM;
    a->mixer = (u16)pdev->bar[0].base, a->bus = (u16)pdev->bar[1].base;
    pci_enable(pdev, PCI_CMD_IO | PCI_CMD_MASTER);
    a->audio.ring = dma_alloc(AUDIO_RING_BYTES, &a->ring_pa);
    a->descriptors = dma_alloc(DESCRIPTORS * sizeof(*a->descriptors), &a->descriptors_pa);
    if (!a->audio.ring || !a->descriptors) goto fail;
    for (u32 i = 0; i < DESCRIPTORS; i++)
        a->descriptors[i] = (struct descriptor){
            (u32)a->ring_pa + i % AUDIO_PERIODS * AUDIO_PERIOD_BYTES, AUDIO_PERIOD_FRAMES * 2, 0x8000};
    if ((error = codec_init(a))) goto fail;
    a->audio.driver = "ac97";
    a->audio.start = ac97_start;
    a->audio.stop = ac97_stop;
    a->audio.position = ac97_position;
    a->audio.priv = a;
    ac97_stop(&a->audio);
    if ((error = irq_request(pdev->irq, ac97_irq, a, "ac97"))) goto fail;
    irq = true;
    if ((error = audio_register(&a->audio))) goto fail;
    pdev->priv = a;
    return 0;
fail:
    if (irq) irq_free(pdev->irq, a);
    if (a->audio.ring) dma_free(a->audio.ring, AUDIO_RING_BYTES);
    if (a->descriptors) dma_free(a->descriptors, DESCRIPTORS * sizeof(*a->descriptors));
    kfree(a);
    return error;
}
static const struct pci_id ac97_ids[] = {
    PCI_ID(0x8086, 0x2415), PCI_ID(0x8086, 0x2425), PCI_ID(0x8086, 0x2445),
    PCI_ID(0x8086, 0x2485), PCI_ID(0x8086, 0x24c5), PCI_ID(0x8086, 0x24d5), PCI_ID_END,
};
static struct pci_driver ac97_driver = {.name = "ac97", .ids = ac97_ids, .probe = ac97_probe};
PCI_DRIVER(ac97_driver);
