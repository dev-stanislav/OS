/* A simulated USB: a host controller, hubs and devices made of C structures.
 *
 * It behaves like hardware where that matters to the code under test: devices
 * are found by their address, both ends keep data toggles, transfers end in
 * (simulated) interrupts, and an unplugged device just stops answering. */
#pragma once

#include "tests/host/kshim.h"

#include "kernel/drivers/usb/usb_core.h"

#include <kernel/time.h>
#include <kernel/vfs.h>

struct sim_device;
struct sim_port {
    struct sim_device *dev;
    u16 status, change;                 /* as wPortStatus, wPortChange */
    u64 reset_end;
};
struct sim_device {
    enum usb_speed speed;
    const u8 *desc, *config;
    u32 desc_size, config_size;
    const char *strings[5];             /* 1... */
    /* Requests that are not handled by the simulator; NULL stalls them.
     * Returns the number of bytes, or a status like transfer(). */
    int (*control)(struct sim_device *d, const struct usb_setup *s, u8 *data);
    /* One transfer on another endpoint: the number of bytes, -EAGAIN (nothing
     * to say yet), -EPIPE (the endpoint halts) or -EIO. */
    int (*transfer)(struct sim_device *d, u8 ep, u8 *data, u32 length);
    void *priv;
    unsigned ports;                     /* a hub */
    struct sim_port port[8];
    /* --- state --- */
    u8 address, configuration, alternate;
    u16 halted[2], toggle[2];           /* bit per endpoint number; [1]: IN */
    bool mute;                          /* sends NAK for ever */
    bool dead;                          /* does not answer at all */
    unsigned resets;
};
struct sim_hc {
    struct usb_hcd hc;
    struct sim_port port[4];
    struct ktimer timer;
    list_t endpoints;                   /* struct sim_ep */
    unsigned devices;                   /* that the core has added */
    u32 transfers;                      /* attempted so far */
    u32 fail_at;                        /* end attempt number n ... */
    int fail_status;                    /* ... with this */
    u32 cancel_us;                      /* time that stopping a transfer takes */
    /* What must never happen; checked by sim_ok(). */
    unsigned toggle_errors, address_conflicts, route_errors, misuse;
};
/* `assigns`: like xHCI, the controller chooses the addresses. */
struct sim_hc *sim_create(bool assigns, unsigned poll_ms);
void sim_plug(struct sim_hc *sim, struct sim_port *port, struct sim_device *dev);
void sim_unplug(struct sim_hc *sim, struct sim_port *port);
bool sim_ok(const struct sim_hc *sim);  /* no violations, nothing left over */
void sim_hub(struct sim_device *d, enum usb_speed speed, unsigned ports);

/* The registered sysinfo provider, for anything the core exports. */
ssize_t sim_sysinfo(int what, void *buf, size_t size);

/* What drivers have put into /dev. */
struct sim_node {
    char name[32];
    const struct file_ops *fops;
    void *priv;
};
struct sim_node *sim_devfs(const char *name);
struct sim_file { struct vnode vn; struct file f; };
int sim_open(const char *name, u32 flags, struct sim_file *o);
void sim_close(struct sim_file *o);

/* A vendor-specific device with a loop-back pipe: bulk endpoints 1 IN and 2
 * OUT, interrupt endpoint 3 IN. */
struct sim_widget {
    struct sim_device d;
    u8 data[8192];
    u32 length;                         /* waiting to be read back */
    unsigned events;                    /* interrupt reports waiting */
};
void sim_widget(struct sim_widget *w, enum usb_speed speed);

u32 sim_random(u32 *seed);
