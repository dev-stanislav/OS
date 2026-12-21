/* Intel High Definition Audio: playback through every connected output pin
 * (speaker, line out, headphones) of the first codec that has one. */
#define LOG_CHANNEL "hda"
#include <arch/io.h>
#include <kernel/irq.h>
#include <kernel/log.h>
#include <kernel/mm.h>
#include <kernel/pci.h>
#include <kernel/time.h>

#include "audio_core.h"

/* Controller registers */
#define GCAP 0x00
#define GCTL 0x08
#define STATESTS 0x0e
#define INTCTL 0x20
#define INTSTS 0x24
#define CORBLBASE 0x40
#define CORBUBASE 0x44
#define CORBWP 0x48
#define CORBRP 0x4a
#define CORBCTL 0x4c
#define CORBSIZE 0x4e
#define RIRBLBASE 0x50
#define RIRBUBASE 0x54
#define RIRBWP 0x58
#define RINTCNT 0x5a
#define RIRBCTL 0x5c
#define RIRBSTS 0x5d
#define RIRBSIZE 0x5e
/* Stream descriptor, relative to its base */
#define SD_CTL 0x00
#define SD_CTL_TAG 0x02
#define SD_STS 0x03
#define SD_LPIB 0x04
#define SD_CBL 0x08
#define SD_LVI 0x0c
#define SD_FORMAT 0x12
#define SD_BDPL 0x18
#define SD_BDPU 0x1c
#define SD_CTL_RESET 0x01
#define SD_CTL_RUN 0x02
#define SD_CTL_IRQS 0x1c                /* completion, FIFO and descriptor errors */

#define STREAM_TAG 1
#define FORMAT_48K_S16_STEREO 0x0011

/* Codec verbs (12 bits + 8 bits payload) and parameters */
#define GET_PARAMETER 0xf00
#define GET_CONNECTIONS 0xf02
#define GET_PIN_CONFIG 0xf1c
#define SET_CONNECTION 0x701
#define SET_POWER 0x705
#define SET_STREAM 0x706
#define SET_PIN_CONTROL 0x707
#define SET_EAPD 0x70c
#define SET_FORMAT 0x2                  /* 4 bits + 16 bits payload */
#define SET_AMPLIFIER 0x3
#define PARAM_NODES 0x04
#define PARAM_FUNCTION 0x05
#define PARAM_WIDGET 0x09
#define PARAM_PIN 0x0c
#define PARAM_AMP_IN 0x0d
#define PARAM_CONNECTIONS 0x0e
#define PARAM_AMP_OUT 0x12
enum { WIDGET_DAC = 0, WIDGET_MIXER = 2, WIDGET_SELECTOR = 3, WIDGET_PIN = 4 };
#define WIDGET_AMP_IN BIT(1)
#define WIDGET_AMP_OUT BIT(2)
#define WIDGET_AMP_OVERRIDE BIT(3)
#define WIDGET_CONNECTIONS BIT(8)

struct bdl_entry {
    u64 address;
    u32 length, flags;
};
struct hda_memory {
    u32 corb[256];                      /* 128-byte aligned, like everything here */
    u64 rirb[256];
    struct bdl_entry bdl[AUDIO_PERIODS];
};
struct hda {
    struct audio_device audio;
    u8 *regs, *stream;
    unsigned stream_index;
    struct hda_memory *mem;
    paddr_t mem_pa, ring_pa;
    u8 codec, afg;
    u16 rirb_read;
    bool failed;
};

/* --- Codec communication ---------------------------------------------------------- */
static u32 codec_command(struct hda *h, u32 command)
{
    u8 *r = h->regs;
    u16 wp = (u16)((mmio_read16(r + CORBWP) + 1) & 0xff);
    if (h->failed) return 0;
    h->mem->corb[wp] = (u32)h->codec << 28 | command;
    wmb();
    mmio_write16(r + CORBWP, wp);
    for (int i = 0; i < 20000; i++) {
        if ((mmio_read16(r + RIRBWP) & 0xff) != h->rirb_read) {
            h->rirb_read = (h->rirb_read + 1) & 0xff;
            mmio_write8(r + RIRBSTS, 5);        /* allows further responses */
            u64 response = h->mem->rirb[h->rirb_read];
            if (response & (1ull << 36)) continue;      /* unsolicited */
            return (u32)response;
        }
        udelay(10);
    }
    kwarn("codec %u does not answer", h->codec);
    h->failed = true;
    return 0;
}
static u32 verb(struct hda *h, u8 node, u32 id, u8 payload)
{
    return codec_command(h, (u32)node << 20 | id << 8 | payload);
}
static void verb16(struct hda *h, u8 node, u32 id, u16 payload)
{
    codec_command(h, (u32)node << 20 | id << 16 | payload);
}
static u32 parameter(struct hda *h, u8 node, u8 id) { return verb(h, node, GET_PARAMETER, id); }

/* --- Output paths ------------------------------------------------------------------- */
static unsigned connections(struct hda *h, u8 node, u8 *out, unsigned max)
{
    u32 length = parameter(h, node, PARAM_CONNECTIONS);
    bool wide = length & 0x80;
    unsigned entries = length & 0x7f, n = 0;
    u16 previous = 0;
    for (unsigned i = 0; i < entries && n < max; i++) {
        unsigned per_word = wide ? 2 : 4;
        u32 word = verb(h, node, GET_CONNECTIONS, (u8)(i / per_word * per_word)) >> (i % per_word * (wide ? 16 : 8));
        u16 value = wide ? word & 0x7fff : word & 0x7f;
        if ((word & (wide ? 0x8000 : 0x80)) && i) {     /* a range from the previous one */
            for (u16 v = previous + 1; v < value && n < max; v++) out[n++] = (u8)v;
        }
        if (n < max) out[n++] = (u8)value;
        previous = value;
    }
    return n;
}
/* Unmute at 0 dB: the amplifier's "offset" step. */
static void open_amplifier(struct hda *h, u8 node, u32 widget, bool input, unsigned index)
{
    if (!(widget & (input ? WIDGET_AMP_IN : WIDGET_AMP_OUT))) return;
    u32 caps = parameter(h, widget & WIDGET_AMP_OVERRIDE ? node : h->afg, input ? PARAM_AMP_IN : PARAM_AMP_OUT);
    verb16(h, node, SET_AMPLIFIER,
           (u16)((input ? 0x4000 : 0x8000) | 0x3000 | (index & 15) << 8 | (caps & 0x7f)));
}
static bool connect_to_dac(struct hda *h, u8 node, unsigned depth)
{
    u32 widget = parameter(h, node, PARAM_WIDGET);
    unsigned type = widget >> 20 & 15;
    if (type == WIDGET_DAC) {
        if (widget & BIT(9)) return false;      /* digital converter */
        verb(h, node, SET_POWER, 0);
        verb16(h, node, SET_FORMAT, FORMAT_48K_S16_STEREO);
        verb(h, node, SET_STREAM, STREAM_TAG << 4);
        open_amplifier(h, node, widget, false, 0);
        return true;
    }
    if (depth > 5 || !(widget & WIDGET_CONNECTIONS) ||
        (depth > 0 && type != WIDGET_MIXER && type != WIDGET_SELECTOR))
        return false;
    u8 list[32];
    unsigned n = connections(h, node, list, ARRAY_SIZE(list));
    for (unsigned i = 0; i < n && !h->failed; i++) {
        if (!list[i] || !connect_to_dac(h, list[i], depth + 1)) continue;
        verb(h, node, SET_POWER, 0);
        if (n > 1 && type != WIDGET_MIXER) verb(h, node, SET_CONNECTION, (u8)i);
        open_amplifier(h, node, widget, true, type == WIDGET_MIXER ? i : 0);
        open_amplifier(h, node, widget, false, 0);
        return true;
    }
    return false;
}
static unsigned setup_pins(struct hda *h, u8 first, unsigned count)
{
    unsigned outputs = 0;
    for (unsigned i = 0; i < count && !h->failed; i++) {
        u8 node = (u8)(first + i);
        if ((parameter(h, node, PARAM_WIDGET) >> 20 & 15) != WIDGET_PIN) continue;
        u32 caps = parameter(h, node, PARAM_PIN), config = verb(h, node, GET_PIN_CONFIG, 0);
        unsigned kind = config >> 20 & 15;      /* line out, speaker, headphones */
        if (!(caps & BIT(4)) || kind > 2 || config >> 30 == 1) continue;
        if (!connect_to_dac(h, node, 0)) continue;
        verb(h, node, SET_PIN_CONTROL, kind == 2 && (caps & BIT(3)) ? 0xc0 : 0x40);
        if (caps & BIT(16)) verb(h, node, SET_EAPD, 2);
        outputs++;
    }
    return outputs;
}
static unsigned setup_codec(struct hda *h)
{
    u32 groups = parameter(h, 0, PARAM_NODES);
    unsigned outputs = 0;
    for (unsigned g = 0; g < (groups & 0xff) && !h->failed; g++) {
        h->afg = (u8)((groups >> 16) + g);
        if ((parameter(h, h->afg, PARAM_FUNCTION) & 0xff) != 1) continue;       /* audio */
        verb(h, h->afg, SET_POWER, 0);
        msleep(10);
        u32 nodes = parameter(h, h->afg, PARAM_NODES);
        outputs += setup_pins(h, (u8)(nodes >> 16), nodes & 0xff);
    }
    return outputs;
}

/* --- Controller ------------------------------------------------------------------------ */
static bool wait_bits(u8 *reg, u32 mask, u32 value, bool byte)
{
    for (int i = 0; i < 1000; i++) {
        u32 v = byte ? mmio_read8(reg) : mmio_read32(reg);
        if ((v & mask) == value) return true;
        udelay(100);
    }
    return false;
}
static int controller_reset(struct hda *h)
{
    u8 *r = h->regs;
    mmio_write32(r + GCTL, mmio_read32(r + GCTL) & ~1u);
    if (!wait_bits(r + GCTL, 1, 0, false)) return -EIO;
    udelay(200);
    mmio_write32(r + GCTL, mmio_read32(r + GCTL) | 1);
    if (!wait_bits(r + GCTL, 1, 1, false)) return -EIO;
    msleep(2);                                  /* codecs announce themselves */

    paddr_t corb = h->mem_pa + offsetof(struct hda_memory, corb);
    paddr_t rirb = h->mem_pa + offsetof(struct hda_memory, rirb);
    mmio_write8(r + CORBCTL, 0);
    mmio_write8(r + RIRBCTL, 0);
    if (!wait_bits(r + CORBCTL, 2, 0, true)) return -EIO;
    mmio_write8(r + CORBSIZE, 2);               /* 256 entries */
    mmio_write8(r + RIRBSIZE, 2);
    mmio_write32(r + CORBLBASE, (u32)corb);
    mmio_write32(r + CORBUBASE, 0);
    mmio_write32(r + RIRBLBASE, (u32)rirb);
    mmio_write32(r + RIRBUBASE, 0);
    mmio_write16(r + CORBRP, 0x8000);           /* reset the read pointer */
    for (int i = 0; i < 100 && !(mmio_read16(r + CORBRP) & 0x8000); i++) udelay(10);
    mmio_write16(r + CORBRP, 0);
    mmio_write16(r + CORBWP, 0);
    mmio_write16(r + RIRBWP, 0x8000);
    mmio_write16(r + RINTCNT, 1);
    h->rirb_read = 0;
    mmio_write8(r + CORBCTL, 2);
    /* RIRBSTS only reports responses with the interrupt enabled here, and the
     * controller waits for it to be cleared.  INTCTL keeps the line quiet. */
    mmio_write8(r + RIRBCTL, 3);
    return 0;
}

static u32 hda_position(struct audio_device *dev)
{
    struct hda *h = dev->priv;
    return mmio_read32(h->stream + SD_LPIB) / AUDIO_PERIOD_BYTES % AUDIO_PERIODS;
}
static bool hda_irq(int irq, void *ctx)
{
    struct hda *h = ctx;
    u32 status = mmio_read32(h->regs + INTSTS);
    if (status == 0xffffffffu || !(status & BIT(h->stream_index))) return false;
    mmio_write8(h->stream + SD_STS, SD_CTL_IRQS);
    audio_period_elapsed(&h->audio);
    return true;
}
static void hda_stop(struct audio_device *dev)
{
    struct hda *h = dev->priv;
    mmio_write8(h->stream + SD_CTL, 0);
    wait_bits(h->stream + SD_CTL, SD_CTL_RUN, 0, true);
    mmio_write8(h->stream + SD_STS, SD_CTL_IRQS);
}
static int hda_start(struct audio_device *dev)
{
    struct hda *h = dev->priv;
    u8 *s = h->stream;
    hda_stop(dev);
    mmio_write8(s + SD_CTL, SD_CTL_RESET);
    if (!wait_bits(s + SD_CTL, SD_CTL_RESET, SD_CTL_RESET, true)) return -EIO;
    mmio_write8(s + SD_CTL, 0);
    if (!wait_bits(s + SD_CTL, SD_CTL_RESET, 0, true)) return -EIO;
    paddr_t bdl = h->mem_pa + offsetof(struct hda_memory, bdl);
    mmio_write8(s + SD_CTL_TAG, STREAM_TAG << 4);
    mmio_write32(s + SD_CBL, AUDIO_RING_BYTES);
    mmio_write16(s + SD_LVI, AUDIO_PERIODS - 1);
    mmio_write16(s + SD_FORMAT, FORMAT_48K_S16_STEREO);
    mmio_write32(s + SD_BDPL, (u32)bdl);
    mmio_write32(s + SD_BDPU, 0);
    mmio_write32(h->regs + INTCTL, BIT(31) | BIT(h->stream_index));
    mmio_write8(s + SD_CTL, SD_CTL_RUN | SD_CTL_IRQS);
    return 0;
}

static int hda_probe(struct pci_device *pdev, const struct pci_id *id)
{
    struct hda *h = kzalloc(sizeof(*h));
    if (!h) return -ENOMEM;
    bool irq = false;
    int error = -ENODEV;
    pci_enable(pdev, PCI_CMD_MEMORY | PCI_CMD_MASTER);
    if (pdev->vendor == 0x8086)                 /* traffic class 0, as the driver expects */
        pci_write8(pdev, 0x44, pci_read8(pdev, 0x44) & ~7u);
    h->regs = pci_iomap(pdev, 0, IOMAP_UC);
    if (!h->regs) goto fail;
    u16 caps = mmio_read16(h->regs + GCAP);
    h->stream_index = caps >> 8 & 15;           /* output streams follow the inputs */
    if (!(caps >> 12) || 0x80 + 0x20 * (h->stream_index + 1) > pdev->bar[0].size) goto fail;
    h->stream = h->regs + 0x80 + 0x20 * h->stream_index;
    error = -ENOMEM;
    h->mem = dma_alloc(sizeof(*h->mem), &h->mem_pa);
    h->audio.ring = dma_alloc(AUDIO_RING_BYTES, &h->ring_pa);
    if (!h->mem || !h->audio.ring) goto fail;
    for (u32 i = 0; i < AUDIO_PERIODS; i++)
        h->mem->bdl[i] = (struct bdl_entry){h->ring_pa + i * AUDIO_PERIOD_BYTES, AUDIO_PERIOD_BYTES, 1};
    if ((error = controller_reset(h))) goto fail;

    unsigned outputs = 0;
    u16 present = mmio_read16(h->regs + STATESTS) & 0x7fff;
    for (u8 codec = 0; codec < 15 && !outputs; codec++) {
        if (!(present & BIT(codec))) continue;
        h->codec = codec;
        h->failed = false;
        outputs = setup_codec(h);
    }
    error = -ENODEV;
    if (!outputs) {
        kinfo("no usable output");
        goto fail;
    }
    h->audio.driver = "hda";
    h->audio.start = hda_start;
    h->audio.stop = hda_stop;
    h->audio.position = hda_position;
    h->audio.priv = h;
    if ((error = irq_request(pdev->irq, hda_irq, h, "hda"))) goto fail;
    irq = true;
    if ((error = audio_register(&h->audio))) goto fail;
    pdev->priv = h;
    return 0;
fail:
    if (irq) irq_free(pdev->irq, h);
    if (h->regs) mmio_write32(h->regs + GCTL, 0);       /* reset stops all DMA */
    if (h->mem) dma_free(h->mem, sizeof(*h->mem));
    if (h->audio.ring) dma_free(h->audio.ring, AUDIO_RING_BYTES);
    if (h->regs) iounmap(h->regs);
    kfree(h);
    return error;
}
static const struct pci_id hda_ids[] = {PCI_CLASS(0x04, 0x03, PCI_ANY_CLASS), PCI_ID_END};
static struct pci_driver hda_driver = {.name = "hda", .ids = hda_ids, .probe = hda_probe};
PCI_DRIVER(hda_driver);
