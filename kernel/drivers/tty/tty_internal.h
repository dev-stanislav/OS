/* Shared by the line discipline (tty.c) and pseudo-terminals (pty.c). */
#pragma once

#include <kernel/dev.h>
#include <kernel/process.h>

#define TTY_RING 4096u          /* input bytes; also the longest line */
#define TTY_RAW 256u            /* bytes arriving in interrupt context */

enum tty_mark { MARK_NONE, MARK_EOL, MARK_EOF };

struct tty {
    u32 refcount;               /* creator + open files */
    u32 opens;                  /* open files */
    char name[32];
    const struct tty_ops *ops;
    void *priv;
    struct termios tio;
    struct winsize ws;
    int sid, pgrp;              /* 0 = no session */
    bool hung_up;
    bool stopped;               /* ^S */
    bool lnext;                 /* ^V: the next byte is literal */

    /* Input.  Counters run freely.  [tail, canon) can be read, [canon, head)
     * is the line being edited (always empty outside canonical mode). */
    u32 head, canon, tail;
    u8 ring[TTY_RING];
    u8 marks[TTY_RING];         /* enum tty_mark */
    struct waitq read_wait;     /* input arrived */
    struct waitq room_wait;     /* input was consumed */
    struct waitq write_wait;    /* output may continue */
    unsigned column;            /* of the output cursor */
    unsigned line_column;       /* where the edited line starts */

    struct spinlock raw_lock;
    u8 raw[TTY_RAW];
    u32 raw_head, raw_tail;
    struct work work;

    /* Pseudo-terminals only. */
    size_t (*room)(struct tty *tty);    /* bytes ->write can take now */
    void (*closed)(struct tty *tty);    /* the last file was closed */
    void (*destroy)(struct tty *tty);
};

extern const struct file_ops tty_file_ops;
struct tty *tty_alloc(const char *name, const struct tty_ops *ops, void *priv);
void tty_get(struct tty *tty);
void tty_put(struct tty *tty);
size_t tty_input_room(const struct tty *tty);
void tty_hangup(struct tty *tty);
long tty_do_ioctl(struct tty *tty, u32 cmd, uintptr_t arg, bool master);
