/* Virtio keyboards, mice and tablets.  Event types and codes are those of
 * <minios/input.h>, so events pass through almost unchanged. */
#define LOG_CHANNEL "virtio-input"
#include <kernel/dev.h>
#include <kernel/log.h>
#include <kernel/mm.h>
#include <kernel/string.h>
#include <kernel/sync.h>
#include <kernel/virtio.h>

#include "input_core.h"

#define SELECT_NAME 0x01
#define SELECT_EVENT_BITS 0x11
#define SELECT_ABS_INFO 0x12
#define CONFIG_SELECT 0
#define CONFIG_SIZE 2
#define CONFIG_DATA 8
#define EV_LED 0x11

struct wire_event {
    u16 type, code;
    u32 value;
};
#define EVENTS 64
#define LED_EVENTS 8

struct vinput {
    struct vinput *next;
    struct virtio_device *vdev;
    struct virtqueue *events, *status;
    struct spinlock lock;
    struct wire_event *memory;          /* EVENTS incoming, LED_EVENTS outgoing */
    paddr_t memory_pa;
    u32 led_next;
    struct {
        s32 min, max;
    } axis[2];
};
static struct vinput *keyboards;        /* those with LEDs */

static size_t query(struct vinput *v, u8 select, u8 subselect, void *buf, size_t size)
{
    u8 head[2] = {select, subselect}, have = 0;
    virtio_config_write(v->vdev, CONFIG_SELECT, head, 2);
    virtio_config_read(v->vdev, CONFIG_SIZE, &have, 1);
    size_t n = MIN((size_t)have, size);
    memset(buf, 0, size);
    if (n) virtio_config_read(v->vdev, CONFIG_DATA, buf, (u32)n);
    return n;
}

static void handle(struct vinput *v, const struct wire_event *e)
{
    s32 value = (s32)e->value;
    switch (e->type) {
    case EV_ABS:
        if (e->code <= ABS_Y) {
            s64 range = (s64)v->axis[e->code].max - v->axis[e->code].min;
            s64 offset = (s64)value - v->axis[e->code].min;
            input_report(EV_ABS, e->code, (s32)CLAMP(offset * 65535 / range, (s64)0, (s64)65535));
        }
        break;
    case EV_REL:
        if (e->code == REL_X || e->code == REL_Y || e->code == REL_WHEEL || e->code == REL_HWHEEL)
            input_report(EV_REL, e->code, value);
        break;
    case EV_KEY: input_report(EV_KEY, e->code, value != 0); break;
    case EV_SYN: input_sync(); break;
    }
}
static int offer(struct vinput *v, u32 index)
{
    struct virtio_buf buf = {v->memory_pa + index * sizeof(struct wire_event), sizeof(struct wire_event)};
    return virtqueue_add(v->events, &buf, 0, 1, &v->memory[index]);
}
static void on_events(struct virtqueue *vq)
{
    struct vinput *v = vq->priv;
    struct wire_event *e;
    u32 length;
    bool any = false;
    while ((e = virtqueue_get(vq, &length))) {
        if (length >= sizeof(*e)) handle(v, e);
        any = offer(v, (u32)(e - v->memory)) == 0;
    }
    if (any) virtqueue_kick(vq);
}

static void set_leds(u32 leds)
{
    static const struct { u16 code; u32 bit; } map[] = {
        {0, INPUT_LED_NUM}, {1, INPUT_LED_CAPS}, {2, INPUT_LED_SCROLL},
    };
    for (struct vinput *v = keyboards; v; v = v->next) {
        irqflags_t flags = spin_lock(&v->lock);
        while (virtqueue_get(v->status, NULL)) {}
        for (size_t i = 0; i < ARRAY_SIZE(map) && v->status->num_free > 1; i++) {
            u32 index = EVENTS + v->led_next++ % LED_EVENTS;
            v->memory[index] = (struct wire_event){EV_LED, map[i].code, (leds & map[i].bit) != 0};
            struct virtio_buf buf = {v->memory_pa + index * sizeof(struct wire_event),
                                     sizeof(struct wire_event)};
            if (virtqueue_add(v->status, &buf, 1, 0, &v->memory[index])) break;
        }
        virtqueue_kick(v->status);
        spin_unlock(&v->lock, flags);
    }
}

static u32 detect_caps(struct vinput *v)
{
    u8 bits[128];
    u32 caps = 0;
    size_t n = query(v, SELECT_EVENT_BITS, EV_KEY, bits, sizeof(bits));
    if (n > KEY_SPACE / 8 && (bits[KEY_SPACE / 8] >> (KEY_SPACE % 8) & 1)) caps |= INPUT_CAP_KEYBOARD;
    if (query(v, SELECT_EVENT_BITS, EV_REL, bits, sizeof(bits)) && (bits[0] & 3) == 3)
        caps |= INPUT_CAP_REL_POINTER;
    if (query(v, SELECT_EVENT_BITS, EV_ABS, bits, sizeof(bits)) && (bits[0] & 3) == 3) {
        bool usable = true;
        for (u8 axis = 0; axis < 2; axis++) {
            s32 info[5];
            usable &= query(v, SELECT_ABS_INFO, axis, info, sizeof(info)) >= 8 && info[1] > info[0];
            v->axis[axis].min = info[0], v->axis[axis].max = info[1];
        }
        if (usable) caps |= INPUT_CAP_ABS_POINTER;
    }
    for (int i = 0; i < 2; i++)
        if (v->axis[i].max <= v->axis[i].min) v->axis[i].min = 0, v->axis[i].max = 65535;
    return caps;
}

static int vinput_probe(struct pci_device *pdev, const struct pci_id *id)
{
    struct vinput *v = kzalloc(sizeof(*v));
    if (!v) return -ENOMEM;
    size_t bytes = (EVENTS + LED_EVENTS) * sizeof(struct wire_event);
    char name[64];
    int error;
    v->vdev = virtio_open(pdev);
    if (IS_ERR(v->vdev)) {
        error = (int)PTR_ERR(v->vdev);
        kfree(v);
        return error;
    }
    error = -ENOMEM;
    v->memory = dma_alloc(bytes, &v->memory_pa);
    if (!v->memory) goto fail;
    if ((error = virtio_negotiate(v->vdev, 0))) goto fail;
    v->events = virtio_queue(v->vdev, 0, EVENTS, on_events);
    if (IS_ERR(v->events)) {
        error = (int)PTR_ERR(v->events);
        goto fail;
    }
    v->events->priv = v;
    v->status = virtio_queue(v->vdev, 1, LED_EVENTS, NULL);
    if (IS_ERR(v->status)) v->status = NULL;    /* only needed for LEDs */
    u32 caps = detect_caps(v);
    name[query(v, SELECT_NAME, 0, name, sizeof(name) - 1)] = 0;
    for (u32 i = 0; i < EVENTS && v->events->num_free; i++)
        if ((error = offer(v, i))) goto fail;
    if ((error = virtio_start(v->vdev))) goto fail;
    irqflags_t flags = irq_save();
    virtqueue_kick(v->events);
    irq_restore(flags);

    input_add_caps(caps);
    u8 led_bits[4];
    if (v->status && query(v, SELECT_EVENT_BITS, EV_LED, led_bits, sizeof(led_bits))) {
        v->next = keyboards;
        keyboards = v;
        input_set_led_hook(set_leds);
        set_leds(input_get_leds());
    }
    kinfo("%s", name[0] ? name : "input device");
    pdev->priv = v;
    return 0;
fail:
    virtio_close(v->vdev);
    if (v->memory) dma_free(v->memory, bytes);
    kfree(v);
    return error;
}
static const struct pci_id vinput_ids[] = {VIRTIO_ID(VIRTIO_INPUT), PCI_ID_END};
static struct pci_driver vinput_driver = {.name = "virtio-input", .ids = vinput_ids, .probe = vinput_probe};
PCI_DRIVER(vinput_driver);
