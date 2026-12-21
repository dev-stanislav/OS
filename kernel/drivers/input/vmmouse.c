/* Absolute pointer of VMware and QEMU PC machines ("vmmouse").
 *
 * The hypervisor watches port 0x5658.  Once absolute mode is requested, the
 * position is queued there and every update also causes a dummy PS/2 mouse
 * packet, which serves as our interrupt. */
#define LOG_CHANNEL "vmmouse"
#include <kernel/dev.h>
#include <kernel/log.h>

#include "ps2.h"

#define MAGIC 0x564d5868u
#define PORT 0x5658
#define CMD_GET_VERSION 10
#define CMD_ABS_DATA 39
#define CMD_ABS_STATUS 40
#define CMD_ABS_COMMAND 41
#define ABS_ENABLE 0x45414552u
#define ABS_DISABLE 0x000000f5u
#define ABS_REQUEST_ABSOLUTE 0x53424152u
#define ABS_VERSION_ID 0x3442554au
#define PACKET_RELATIVE 0x00010000u

struct regs {
    u32 a, b, c, d;
};
static struct regs backdoor(u32 command, u32 argument)
{
    struct regs r;
    u32 si, di;
    __asm__ volatile("inl %%dx, %%eax"
                     : "=a"(r.a), "=b"(r.b), "=c"(r.c), "=d"(r.d), "=S"(si), "=D"(di)
                     : "a"(MAGIC), "b"(argument), "c"(command), "d"(PORT), "S"(0), "D"(0)
                     : "memory");
    return r;
}

static bool active;
static u32 last_x = ~0u, last_y = ~0u;
static u8 last_buttons;

static bool request_absolute(void)
{
    backdoor(CMD_ABS_COMMAND, ABS_ENABLE);
    if ((backdoor(CMD_ABS_STATUS, 0).a & 0xffff) == 0) return false;
    if (backdoor(CMD_ABS_DATA, 1).a != ABS_VERSION_ID) return false;
    backdoor(CMD_ABS_COMMAND, ABS_REQUEST_ABSOLUTE);
    return true;
}

bool vmmouse_enable(void)
{
    struct regs r = backdoor(CMD_GET_VERSION, ~MAGIC);
    if (r.b != MAGIC || r.a == 0xffffffffu) return false;
    active = request_absolute();
    if (active) {
        input_add_caps(INPUT_CAP_ABS_POINTER);
        kinfo("absolute pointer enabled");
    }
    return active;
}

unsigned vmmouse_poll(void)
{
    if (!active) return 0;
    unsigned packets = 0;
    for (; packets < 64; packets++) {
        u32 status = backdoor(CMD_ABS_STATUS, 0).a;
        if ((status & 0xffff0000u) == 0xffff0000u) {    /* queue overflow */
            backdoor(CMD_ABS_COMMAND, ABS_DISABLE);
            active = request_absolute();
            break;
        }
        if ((status & 0xffff) < 4) break;
        struct regs p = backdoor(CMD_ABS_DATA, 4);
        u8 buttons = (p.a & 0x20 ? PS2_LEFT : 0) | (p.a & 0x10 ? PS2_RIGHT : 0) |
                     (p.a & 0x08 ? PS2_MIDDLE : 0);
        if (p.a & PACKET_RELATIVE) {
            input_report(EV_REL, REL_X, (s32)p.b);
            input_report(EV_REL, REL_Y, -(s32)p.c);
        } else if (p.b != last_x || p.c != last_y) {
            /* A click alone repeats the old position: reporting it would undo
             * the movement of a relative mouse used at the same time. */
            last_x = p.b, last_y = p.c;
            input_report(EV_ABS, ABS_X, (s32)MIN(p.b, 65535u));
            input_report(EV_ABS, ABS_Y, (s32)MIN(p.c, 65535u));
        }
        ps2_report_buttons(last_buttons, buttons);
        last_buttons = buttons;
        input_report(EV_REL, REL_WHEEL, -(s32)(s8)p.d);
        input_sync();
    }
    return packets;
}
