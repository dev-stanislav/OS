/* 8042 controller with a PS/2 keyboard and mouse. */
#define LOG_CHANNEL "ps2"
#include <arch/io.h>
#include <kernel/dev.h>
#include <kernel/init.h>
#include <kernel/irq.h>
#include <kernel/log.h>
#include <kernel/sched.h>
#include <kernel/time.h>

#include "input_core.h"
#include "ps2.h"

#define DATA 0x60
#define STATUS 0x64
#define COMMAND 0x64
#define STATUS_OUTPUT 0x01              /* a byte is waiting for us */
#define STATUS_INPUT 0x02               /* the controller is still busy */
#define STATUS_AUX 0x20                 /* the byte came from the mouse */

#define CONFIG_IRQ1 0x01
#define CONFIG_IRQ12 0x02
#define CONFIG_KBD_OFF 0x10
#define CONFIG_AUX_OFF 0x20
#define CONFIG_TRANSLATE 0x40

#define KEYBOARD_IRQ 1
#define MOUSE_IRQ 12
#define ACK 0xfa
#define RESEND 0xfe

static struct ps2_keyboard keyboard;
static struct ps2_mouse mouse;
static bool have_mouse, have_vmmouse;
static u8 mouse_buttons;
static u32 fake_motion;         /* dummy packets the hypervisor still owes us */

/* Command/reply traffic with a device while interrupts are in use. */
static struct port {
    bool aux, waiting;
    u8 reply[4], count, want;
    struct waitq wait;
} kbd_port = {.wait = WAITQ_INIT(kbd_port.wait)},
  aux_port = {.aux = true, .wait = WAITQ_INIT(aux_port.wait)};
static struct mutex command_lock = MUTEX_INIT(command_lock);

/* --- Controller --------------------------------------------------------------- */
static bool wait_writable(void)
{
    for (int i = 0; i < 20000; i++) {
        if (!(inb(STATUS) & STATUS_INPUT)) return true;
        udelay(5);
    }
    return false;
}
static bool controller_command(u8 command)
{
    if (!wait_writable()) return false;
    outb(COMMAND, command);
    return true;
}
static bool controller_write(u8 command, u8 value)
{
    if (!controller_command(command) || !wait_writable()) return false;
    outb(DATA, value);
    return true;
}
static int controller_read(u32 timeout_ms)
{
    for (u32 i = 0; i < timeout_ms * 100; i++) {
        if (inb(STATUS) & STATUS_OUTPUT) return inb(DATA);
        udelay(10);
    }
    return -ETIMEDOUT;
}
static void flush_output(void)
{
    for (int i = 0; i < 64 && (inb(STATUS) & STATUS_OUTPUT); i++) {
        inb(DATA);
        udelay(20);
    }
}

/* --- Interrupts ------------------------------------------------------------------ */
static void reconnect_mouse(struct work *work);
static struct work mouse_work = {LIST_INIT(mouse_work.node), reconnect_mouse};

static bool take_reply(struct port *p, u8 byte)
{
    if (!p->waiting) return false;
    /* Events sent before the device saw the command are not replies. */
    if (p->count == 0 && byte != ACK && byte != RESEND) return false;
    p->reply[p->count++] = byte;
    if (byte == RESEND || p->count == p->want) {
        p->waiting = false;
        waitq_wake_all(&p->wait);
    }
    return true;
}
static void mouse_byte(u8 byte)
{
    struct ps2_mouse_packet p;
    if (take_reply(&aux_port, byte) || !have_mouse) return;
    switch (ps2_mouse_byte(&mouse, byte, ktime_ns(), &p)) {
    case PS2_MOUSE_MORE: return;
    case PS2_MOUSE_REPLUGGED:
        have_mouse = false;
        work_queue(&mouse_work);
        return;
    case PS2_MOUSE_PACKET: break;
    }
    if (have_vmmouse) {
        /* Each absolute event added one count of X motion to raise the
         * interrupt; several may have been merged into one packet. */
        static u64 last_poll;
        u64 now = ktime_ns();
        if (now - last_poll > 100 * NSEC_PER_MSEC) fake_motion = 0;
        last_poll = now;
        fake_motion += vmmouse_poll();
        s32 fake = MIN((s32)MIN(fake_motion, 255u), MAX(p.dx, 0));
        fake_motion -= (u32)fake;
        p.dx -= fake;
    }
    if (p.dx || p.dy || p.wheel || p.buttons != mouse_buttons) {
        input_report(EV_REL, REL_X, p.dx);
        input_report(EV_REL, REL_Y, p.dy);
        input_report(EV_REL, REL_WHEEL, p.wheel);
        ps2_report_buttons(mouse_buttons, p.buttons);
        mouse_buttons = p.buttons;
        input_sync();
    }
}
/* One handler for both lines: the status register says whose byte it is. */
static bool i8042_irq(int irq, void *ctx)
{
    bool any = false;
    for (int i = 0; i < 32; i++) {
        u8 status = inb(STATUS);
        if (!(status & STATUS_OUTPUT)) break;
        u8 byte = inb(DATA);
        any = true;
        if (status & STATUS_AUX) mouse_byte(byte);
        else if (!take_reply(&kbd_port, byte)) ps2_keyboard_byte(&keyboard, byte);
    }
    return any;
}

/* --- Device commands (thread context, interrupts enabled) ------------------------ */
/* Sends a byte and waits for the acknowledgement plus `extra` reply bytes. */
static int device_command(struct port *p, u8 byte, u8 *reply, u8 extra, u32 timeout_ms)
{
    int error = -EIO;
    for (int attempt = 0; attempt < 3 && error; attempt++) {
        irqflags_t flags = irq_save();
        p->count = 0;
        p->want = 1 + extra;
        p->waiting = true;
        bool sent = (!p->aux || controller_command(0xd4)) && wait_writable();
        if (sent) outb(DATA, byte);
        irq_restore(flags);
        if (!sent) break;
        error = wait_event_timeout_nointr(&p->wait, !p->waiting, timeout_ms * NSEC_PER_MSEC);
        if (!error && p->reply[0] != ACK) error = -EIO;
        else if (error) break;
    }
    p->waiting = false;
    for (u8 i = 0; !error && i < extra; i++) reply[i] = p->reply[1 + i];
    return error;
}
static int aux_set(u8 command, u8 value)
{
    int error = device_command(&aux_port, command, NULL, 0, 200);
    return error ? error : device_command(&aux_port, value, NULL, 0, 200);
}

static int setup_mouse(void)
{
    static const u8 knock[2][3] = {{200, 100, 80}, {200, 200, 80}};
    u8 reply[2], id = 0;
    int error = device_command(&aux_port, 0xff, reply, 2, 1500);
    if (error) return error;
    if (reply[0] != 0xaa) return -EIO;
    /* Magic sample-rate sequences switch on the wheel, then buttons 4/5. */
    for (int k = 0; k < 2; k++) {
        for (int i = 0; i < 3; i++)
            if ((error = aux_set(0xf3, knock[k][i]))) return error;
        if ((error = device_command(&aux_port, 0xf2, &id, 1, 200))) return error;
        if (id != 3) break;
    }
    mouse = (struct ps2_mouse){.type = id == 3 ? PS2_MOUSE_WHEEL
                                     : id == 4 ? PS2_MOUSE_5BUTTON : PS2_MOUSE_PLAIN};
    if ((error = aux_set(0xf3, 100)) || (error = aux_set(0xe8, 3))) return error;
    have_mouse = true;
    error = device_command(&aux_port, 0xf4, NULL, 0, 200);
    if (error) {
        have_mouse = false;
        return error;
    }
    have_vmmouse = vmmouse_enable();
    input_add_caps(INPUT_CAP_REL_POINTER);
    kinfo("mouse: %s", id == 4 ? "5 buttons, wheel" : id == 3 ? "3 buttons, wheel" : "3 buttons");
    return 0;
}
static void reconnect_mouse(struct work *work)
{
    mutex_lock(&command_lock);
    ps2_report_buttons(mouse_buttons, 0);
    input_sync();
    mouse_buttons = 0;
    int error = setup_mouse();
    if (error) kwarn("mouse not responding: error %d", -error);
    mutex_unlock(&command_lock);
}

static u32 wanted_leds;
static void apply_leds(struct work *work)
{
    mutex_lock(&command_lock);
    /* INPUT_LED_* uses the bit order of the keyboard command. */
    if (device_command(&kbd_port, 0xed, NULL, 0, 200) == 0)
        device_command(&kbd_port, (u8)wanted_leds, NULL, 0, 200);
    mutex_unlock(&command_lock);
}
static struct work led_work = {LIST_INIT(led_work.node), apply_leds};
static void set_leds(u32 leds)
{
    wanted_leds = leds;
    work_queue(&led_work);
}

/* --- Initialisation ----------------------------------------------------------------- */
static int i8042_init(void)
{
    if (inb(STATUS) == 0xff) return -ENODEV;    /* nothing decodes the port */
    if (!controller_command(0xad) || !controller_command(0xa7)) return -ENODEV;
    flush_output();
    if (!controller_command(0x20)) return -EIO;
    int config = controller_read(100);
    if (config < 0) return -ENODEV;
    config &= ~(CONFIG_IRQ1 | CONFIG_IRQ12);
    config |= CONFIG_TRANSLATE;
    controller_write(0x60, (u8)config);
    if (!controller_command(0xaa) || controller_read(500) != 0x55) {
        kwarn("controller self test failed");
        return -EIO;
    }
    controller_write(0x60, (u8)config);         /* the test may reset it */
    controller_command(0xa8);
    controller_command(0x20);
    bool aux = (controller_read(100) & CONFIG_AUX_OFF) == 0;
    bool kbd_ok = controller_command(0xab) && controller_read(100) == 0;
    if (aux) aux = controller_command(0xa9) && controller_read(100) == 0;

    if (kbd_ok) {
        int error = irq_request(KEYBOARD_IRQ, i8042_irq, &kbd_port, "keyboard");
        if (error) return error;
        config = (config | CONFIG_IRQ1) & ~CONFIG_KBD_OFF;
    }
    if (aux && irq_request(MOUSE_IRQ, i8042_irq, &aux_port, "mouse") == 0)
        config = (config | CONFIG_IRQ12) & ~CONFIG_AUX_OFF;
    else
        aux = false;
    flush_output();
    controller_write(0x60, (u8)config);

    mutex_lock(&command_lock);
    if (kbd_ok) {
        u8 result = 0;
        controller_command(0xae);
        /* The keyboard may be plugged in later, so failures are not fatal. */
        if (device_command(&kbd_port, 0xff, &result, 1, 1500) || result != 0xaa)
            kwarn("keyboard not responding");
        else
            kinfo("keyboard ready");
        device_command(&kbd_port, 0xf4, NULL, 0, 200);
        input_add_caps(INPUT_CAP_KEYBOARD);
    }
    int mouse_error = aux ? setup_mouse() : -ENODEV;
    if (mouse_error) kinfo("no mouse");
    mutex_unlock(&command_lock);
    if (kbd_ok) input_set_led_hook(set_leds);
    return kbd_ok || aux ? 0 : -ENODEV;
}
INITCALL_DRIVER(i8042_init);
