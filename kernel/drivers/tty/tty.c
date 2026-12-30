/* Terminals: line discipline, job control, sessions, /dev/tty.
 *
 * Everything here runs in thread context, where kernel code is not preempted;
 * bytes that arrive in interrupt context are parked in a small ring and
 * handled by the worker thread. */
#define LOG_CHANNEL "tty"
#include "tty_internal.h"

#ifdef __x86_64__
#include <arch/x86.h>
#endif
#include <kernel/init.h>
#include <kernel/log.h>
#include <kernel/string.h>

#define CTRL(c) ((c) & 0x1f)
static const struct termios default_termios = {
    .c_iflag = ICRNL | IXON | IUTF8,
    .c_oflag = OPOST | ONLCR,
    .c_cflag = CS8 | CREAD,
    .c_lflag = ISIG | ICANON | IEXTEN | ECHO | ECHOE | ECHOK | ECHOCTL | ECHOKE,
    .c_cc = {[VINTR] = CTRL('C'), [VQUIT] = CTRL('\\'), [VERASE] = 0x7f, [VKILL] = CTRL('U'),
             [VEOF] = CTRL('D'), [VMIN] = 1, [VSTART] = CTRL('Q'), [VSTOP] = CTRL('S'),
             [VSUSP] = CTRL('Z'), [VWERASE] = CTRL('W'), [VLNEXT] = CTRL('V')},
    .c_ispeed = 38400, .c_ospeed = 38400,
};

/* --- Output ------------------------------------------------------------------- */
struct out {
    struct tty *tty;
    size_t n;
    char buf[256];
};
static void flush(struct out *o)
{
    if (o->n) o->tty->ops->write(o->tty, o->buf, o->n);
    o->n = 0;
}
static void put(struct out *o, char c)
{
    if (o->n == sizeof(o->buf)) flush(o);
    o->buf[o->n++] = c;
}
/* Output processing; the column is tracked to erase tabs correctly. */
static void put_processed(struct out *o, u8 c)
{
    struct tty *tty = o->tty;
    bool utf8_tail = (tty->tio.c_iflag & IUTF8) && (c & 0xc0) == 0x80;
    if (c == '\n') {
        if ((tty->tio.c_oflag & (OPOST | ONLCR)) == (OPOST | ONLCR)) {
            put(o, '\r');
            tty->column = 0;
        }
    } else if (c == '\r') {
        tty->column = 0;
    } else if (c == '\b') {
        if (tty->column) tty->column--;
    } else if (c == '\t') {
        tty->column = (tty->column | 7) + 1;
    } else if (c >= 0x20 && c != 0x7f && !utf8_tail) {
        tty->column++;
    }
    put(o, (char)c);
}
static bool output_ready(struct tty *tty)
{
    return !tty->stopped && (!tty->room || tty->room(tty) >= 2);
}

/* --- Echo and editing ------------------------------------------------------------ */
static bool lflag(const struct tty *tty, u32 flag) { return tty->tio.c_lflag & flag; }
static bool is_blank(u8 c) { return c == ' ' || c == '\t'; }
static bool is_control(u8 c) { return c < 0x20 || c == 0x7f; }
static void echo(struct out *o, u8 c)
{
    struct tty *tty = o->tty;
    if (!lflag(tty, ECHO)) return;
    if (is_control(c) && c != '\n' && c != '\t' && lflag(tty, ECHOCTL)) {
        put_processed(o, '^');
        put_processed(o, c ^ 0x40);
    } else {
        put_processed(o, c);
    }
}
static u8 at(const struct tty *tty, u32 pos) { return tty->ring[pos % TTY_RING]; }

/* Columns taken by a character: East Asian wide 2, combining 0. */
static unsigned glyph_width(u32 cp)
{
    if ((cp >= 0x300 && cp <= 0x36f) || (cp >= 0x200b && cp <= 0x200f) ||
        (cp >= 0x20d0 && cp <= 0x20ff) || (cp >= 0xfe00 && cp <= 0xfe0f))
        return 0;
    if ((cp >= 0x1100 && cp <= 0x115f) || (cp >= 0x2e80 && cp <= 0xa4cf && cp != 0x303f) ||
        (cp >= 0xac00 && cp <= 0xd7a3) || (cp >= 0xf900 && cp <= 0xfaff) ||
        (cp >= 0xfe30 && cp <= 0xfe6f) || (cp >= 0xff00 && cp <= 0xff60) ||
        (cp >= 0xffe0 && cp <= 0xffe6) || (cp >= 0x1f300 && cp <= 0x1f64f) ||
        (cp >= 0x1f900 && cp <= 0x1f9ff) || (cp >= 0x20000 && cp <= 0x3fffd))
        return 2;
    return 1;
}
/* Width of the character starting at *pos when shown at `column`; advances. */
static unsigned echo_width(const struct tty *tty, u32 *pos, u32 end, unsigned column)
{
    u8 c = at(tty, (*pos)++);
    if (c == '\t') return (column | 7) + 1 - column;
    if (is_control(c)) return lflag(tty, ECHOCTL) ? 2 : 0;
    if (!(tty->tio.c_iflag & IUTF8) || c < 0xc0) return 1;
    u32 cp = c < 0xe0 ? c & 0x1f : c < 0xf0 ? c & 0x0f : c & 0x07;
    while (*pos != end && (at(tty, *pos) & 0xc0) == 0x80) cp = cp << 6 | (at(tty, (*pos)++) & 0x3f);
    return glyph_width(cp);
}
/* Removes the last character of the edited line, on the screen as well. */
static bool erase_char(struct out *o)
{
    struct tty *tty = o->tty;
    if (tty->head == tty->canon) return false;
    u32 start = tty->head - 1;
    if (tty->tio.c_iflag & IUTF8)
        while (start != tty->canon && (at(tty, start) & 0xc0) == 0x80) start--;
    if (lflag(tty, ECHO) && lflag(tty, ECHOE)) {
        unsigned column = tty->line_column, width = 0;
        for (u32 pos = tty->canon; pos != tty->head;) {
            width = echo_width(tty, &pos, tty->head, column);
            column += width;
        }
        while (width--) {
            put_processed(o, '\b');
            put(o, ' ');
            put(o, '\b');
        }
    }
    tty->head = start;
    return true;
}
static void edit(struct out *o, u8 c)
{
    struct tty *tty = o->tty;
    const cc_t *cc = tty->tio.c_cc;
    bool visual = lflag(tty, ECHOE);
    if (c == cc[VERASE]) {
        if (erase_char(o) && !visual) echo(o, c);
    } else if (c == cc[VWERASE]) {
        while (tty->head != tty->canon && is_blank(at(tty, tty->head - 1))) erase_char(o);
        while (tty->head != tty->canon && !is_blank(at(tty, tty->head - 1))) erase_char(o);
        if (!visual) echo(o, c);
    } else if (visual && lflag(tty, ECHOKE)) {
        while (erase_char(o)) {}
    } else {
        tty->head = tty->canon;
        echo(o, c);
        if (lflag(tty, ECHOK) && lflag(tty, ECHO)) put_processed(o, '\n');
    }
}

/* --- Input ------------------------------------------------------------------------- */
static void store(struct tty *tty, u8 c, enum tty_mark mark)
{
    tty->ring[tty->head % TTY_RING] = c;
    tty->marks[tty->head % TTY_RING] = (u8)mark;
    tty->head++;
    if (mark || !lflag(tty, ICANON)) {
        tty->canon = tty->head;
        waitq_wake_all(&tty->read_wait);
    }
}
static void flush_input(struct tty *tty)
{
    tty->tail = tty->canon = tty->head;
    waitq_wake_all(&tty->room_wait);
}
static void signal_foreground(struct out *o, int sig, u8 c)
{
    struct tty *tty = o->tty;
    if (!lflag(tty, NOFLSH)) flush_input(tty);
    if (tty->stopped) {
        tty->stopped = false;
        waitq_wake_all(&tty->write_wait);
    }
    echo(o, c);
    if (tty->pgrp > 0) signal_send_pgrp(tty->pgrp, sig);
}
static void receive(struct out *o, u8 c)
{
    struct tty *tty = o->tty;
    const struct termios *t = &tty->tio;
    const cc_t *cc = t->c_cc;
    bool canonical = lflag(tty, ICANON), extended = lflag(tty, IEXTEN), literal = tty->lnext;
    u32 used = tty->head - tty->tail;

    if (t->c_iflag & ISTRIP) c &= 0x7f;
    tty->lnext = false;
    if (!literal) {
        if (c == '\r') {
            if (t->c_iflag & IGNCR) return;
            if (t->c_iflag & ICRNL) c = '\n';
        } else if (c == '\n' && (t->c_iflag & INLCR)) {
            c = '\r';
        }
    }
    if (!literal && c) {        /* a c_cc entry of 0 is disabled */
        if ((t->c_iflag & IXON) && (c == cc[VSTOP] || c == cc[VSTART])) {
            tty->stopped = c == cc[VSTOP];
            if (!tty->stopped) waitq_wake_all(&tty->write_wait);
            return;
        }
        if (lflag(tty, ISIG) && (c == cc[VINTR] || c == cc[VQUIT] || c == cc[VSUSP])) {
            signal_foreground(o, c == cc[VINTR] ? SIGINT : c == cc[VQUIT] ? SIGQUIT : SIGTSTP, c);
            return;
        }
        if (extended && canonical && c == cc[VLNEXT]) {
            tty->lnext = true;
            if (lflag(tty, ECHO) && lflag(tty, ECHOCTL)) put(o, '^'), put(o, '\b');
            return;
        }
        if (canonical && (c == cc[VERASE] || c == cc[VKILL] || (extended && c == cc[VWERASE]))) {
            edit(o, c);
            return;
        }
        if (canonical && c == cc[VEOF]) {
            if (used < TTY_RING) store(tty, 0, MARK_EOF);
            return;
        }
        if (canonical && (c == '\n' || c == cc[VEOL])) {
            if (used >= TTY_RING) return;
            if (c == '\n' && lflag(tty, ECHONL) && !lflag(tty, ECHO)) put_processed(o, c);
            echo(o, c);
            store(tty, c, MARK_EOL);
            return;
        }
    }
    /* Keep one place free, or a full line could never be finished. */
    if (used >= TTY_RING - 1) return;
    if (tty->head == tty->canon) tty->line_column = tty->column;
    echo(o, c);
    store(tty, c, MARK_NONE);
}
static void process_input(struct tty *tty, const char *buf, size_t n)
{
    struct out o = {.tty = tty, .n = 0};
    for (size_t i = 0; i < n && !tty->hung_up; i++) receive(&o, (u8)buf[i]);
    flush(&o);
}
static void drain_raw(struct tty *tty)
{
    char buf[64];
    size_t n;
    do {
        irqflags_t flags = spin_lock(&tty->raw_lock);
        for (n = 0; n < sizeof(buf) && tty->raw_tail != tty->raw_head; n++)
            buf[n] = (char)tty->raw[tty->raw_tail++ % TTY_RAW];
        spin_unlock(&tty->raw_lock, flags);
        process_input(tty, buf, n);
    } while (n);
}
static void raw_work(struct work *work) { drain_raw(container_of(work, struct tty, work)); }
void tty_input(struct tty *tty, const char *buf, size_t n)
{
    if (irqs_enabled()) {
        if (tty->raw_head != tty->raw_tail) drain_raw(tty);     /* keep the order */
        process_input(tty, buf, n);
        return;
    }
    irqflags_t flags = spin_lock(&tty->raw_lock);
    for (size_t i = 0; i < n && tty->raw_head - tty->raw_tail < TTY_RAW; i++)
        tty->raw[tty->raw_head++ % TTY_RAW] = (u8)buf[i];
    spin_unlock(&tty->raw_lock, flags);
    work_queue(&tty->work);
}
/* How much a pty master may write.  A line longer than the buffer is cut, so
 * it must not block the writer forever. */
size_t tty_input_room(const struct tty *tty)
{
    u32 used = tty->head - tty->tail;
    if (lflag(tty, ICANON) && tty->canon == tty->tail) return TTY_RING;
    return used < TTY_RING - 1 ? TTY_RING - 1 - used : 0;
}

/* --- Job control ---------------------------------------------------------------------- */
/* Nobody outside the group, but in its session, could ever continue it. */
static bool is_orphaned(int pgid)
{
    for (struct process *p = process_first(); p; p = process_next(p))
        if (p->pgid == pgid && !p->zombie && p->parent && p->parent->pgid != pgid &&
            p->parent->sid == p->sid)
            return false;
    return true;
}
static bool is_ignored(int sig)
{
    return (current->sig_mask & (1ull << (sig - 1))) ||
           current_proc->sigactions[sig - 1].sa_handler == SIG_IGN;
}
/* Background processes stop when they touch the terminal. */
static int check_foreground(struct tty *tty, int sig)
{
    struct process *p = current_proc;
    if (p->ctty != tty || tty->pgrp <= 0 || p->pgid == tty->pgrp) return 0;
    bool ignored = is_ignored(sig);
    if (sig == SIGTTIN && ignored) return -EIO;
    if (ignored) return 0;
    if (is_orphaned(p->pgid)) return -EIO;
    signal_send_pgrp(p->pgid, sig);
    return -EINTR;
}
static void clear_session(struct tty *tty)
{
    for (struct process *p = process_first(); p; p = process_next(p))
        if (p->ctty == tty) p->ctty = NULL;
    tty->sid = tty->pgrp = 0;
}
static void hangup_group(struct tty *tty)
{
    if (tty->pgrp <= 0) return;
    signal_send_pgrp(tty->pgrp, SIGHUP);
    signal_send_pgrp(tty->pgrp, SIGCONT);
}
void tty_disassociate(struct tty *tty, int sid)
{
    if (!tty || !sid || tty->sid != sid) return;
    hangup_group(tty);
    clear_session(tty);
}
/* The connection is gone for good: readers see end of file, writers EIO. */
void tty_hangup(struct tty *tty)
{
    if (tty->hung_up) return;
    tty->hung_up = true;
    if (tty->ops->hangup) tty->ops->hangup(tty);
    if (tty->sid) {
        struct process *leader = process_find(tty->sid);
        if (leader && leader->pgid != tty->pgrp) {
            signal_send_process(leader, SIGHUP);
            signal_send_process(leader, SIGCONT);
        }
        hangup_group(tty);
        clear_session(tty);
    }
    waitq_wake_all(&tty->read_wait);
    waitq_wake_all(&tty->write_wait);
    waitq_wake_all(&tty->room_wait);
}
static int make_controlling(struct tty *tty, struct process *p, bool steal)
{
    if (p->ctty == tty && tty->sid == p->sid) return 0;
    if (p->sid != p->pid || p->ctty) return -EPERM;
    if (tty->sid) {
        if (!steal) return -EPERM;
        clear_session(tty);
    }
    p->ctty = tty;
    tty->sid = p->sid;
    tty->pgrp = p->pgid;
    return 0;
}
int tty_set_controlling(struct file *f, struct process *p)
{
    return f && f->ops == &tty_file_ops ? make_controlling(f->priv, p, false) : -ENOTTY;
}

/* --- File operations -------------------------------------------------------------------- */
static int tty_open(struct vnode *vn, struct file *f)
{
    struct tty *tty = f->priv;
    if (tty->hung_up) return -EIO;
    tty_get(tty);
    tty->opens++;
    struct process *p = current_proc;
    if (!(f->flags & O_NOCTTY) && p->pid > 0 && p->sid == p->pid && !p->ctty && !tty->sid)
        make_controlling(tty, p, false);
    return 0;
}
static void tty_release(struct file *f)
{
    struct tty *tty = f->priv;
    if (--tty->opens == 0 && tty->closed) tty->closed(tty);
    tty_put(tty);
}

static bool can_read(const struct tty *tty) { return tty->canon != tty->tail; }
/* One line at most; an end-of-file mark ends the line and disappears. */
static size_t take_line(struct tty *tty, char *buf, size_t n)
{
    size_t got = 0;
    while (can_read(tty)) {
        u8 mark = tty->marks[tty->tail % TTY_RING];
        /* A full buffer followed by ^D: that read is complete, and the mark
         * must not look like an end of file to the next one. */
        if (got == n && mark != MARK_EOF) break;
        u8 c = at(tty, tty->tail++);
        if (mark == MARK_EOF) break;
        buf[got++] = (char)c;
        if (mark == MARK_EOL) break;
    }
    return got;
}
static size_t take_raw(struct tty *tty, char *buf, size_t n)
{
    size_t got = 0;
    while (got < n && can_read(tty)) {
        u8 mark = tty->marks[tty->tail % TTY_RING];
        u8 c = at(tty, tty->tail++);
        if (mark != MARK_EOF) buf[got++] = (char)c;
    }
    return got;
}
static ssize_t read_raw(struct tty *tty, char *buf, size_t n, bool nonblock)
{
    size_t got = 0, min = MIN((size_t)tty->tio.c_cc[VMIN], n);
    u64 between = tty->tio.c_cc[VTIME] * 100 * NSEC_PER_MSEC;
    for (;;) {
        got += take_raw(tty, buf + got, n - got);
        if (got == n || (got >= min && (got || !between)) || tty->hung_up) break;
        if (nonblock) return got ? (ssize_t)got : -EAGAIN;
        /* VTIME alone limits the whole read, with VMIN the gap after a byte. */
        u64 timeout = between && (!min || got) ? between : WAIT_FOREVER;
        int err = wait_event_timeout(&tty->read_wait, can_read(tty) || tty->hung_up, timeout);
        if (err == -ETIMEDOUT) break;
        if (err) return got ? (ssize_t)got : err;
    }
    return (ssize_t)got;
}
static ssize_t tty_read(struct file *f, void *buf, size_t n, u64 *pos)
{
    struct tty *tty = f->priv;
    bool nonblock = f->flags & O_NONBLOCK;
    if (!n) return 0;
    int err = check_foreground(tty, SIGTTIN);
    if (err) return err;
    ssize_t r;
    if (!lflag(tty, ICANON)) {
        r = read_raw(tty, buf, n, nonblock);
    } else {
        while (!can_read(tty)) {
            if (tty->hung_up) return 0;
            if (nonblock) return -EAGAIN;
            err = wait_event_interruptible(&tty->read_wait, can_read(tty) || tty->hung_up);
            if (err) return err;
        }
        r = (ssize_t)take_line(tty, buf, n);
    }
    waitq_wake_all(&tty->room_wait);
    return r;
}
static ssize_t tty_write(struct file *f, const void *buf, size_t n, u64 *pos)
{
    struct tty *tty = f->priv;
    const u8 *p = buf;
    size_t done = 0;
    int err = lflag(tty, TOSTOP) ? check_foreground(tty, SIGTTOU) : 0;
    struct out o = {.tty = tty, .n = 0};
    while (!err && done < n) {
        if (tty->hung_up) {
            err = -EIO;
        } else if (!output_ready(tty)) {
            if (f->flags & O_NONBLOCK) err = -EAGAIN;
            else err = wait_event_interruptible(&tty->write_wait, output_ready(tty) || tty->hung_up);
        } else {
            /* A newline may become two bytes. */
            size_t part = MIN(n - done, sizeof(o.buf) / 2);
            if (tty->room) part = MIN(part, tty->room(tty) / 2);
            while (part--) put_processed(&o, p[done++]);
            flush(&o);
            cond_resched();
        }
    }
    return done ? (ssize_t)done : err;
}
static u32 tty_poll(struct file *f, struct poll_table *pt)
{
    struct tty *tty = f->priv;
    const cc_t *cc = tty->tio.c_cc;
    poll_wait(f, &tty->read_wait, pt);
    poll_wait(f, &tty->write_wait, pt);
    if (tty->hung_up) return POLLIN | POLLHUP | POLLERR;
    u32 need = lflag(tty, ICANON) || cc[VTIME] || !cc[VMIN] ? 1 : cc[VMIN];
    return (tty->canon - tty->tail >= need ? POLLIN : 0) | (output_ready(tty) ? POLLOUT : 0);
}

/* --- ioctl --------------------------------------------------------------------------------- */
#ifdef __x86_64__
/* TCGETS/TCSETS in the x86-64 Linux kernel ABI use one line discipline
 * byte and 19 control characters. User libc adds the speed fields. */
struct linux_termios {
    u32 input, output, control, local;
    u8 line, cc[19];
};
static bool linux_ioctl(void)
{
    return current->tf && current->tf->vector == VEC_LINUX64;
}
#endif

static int set_termios(struct tty *tty, uintptr_t arg, bool drop_input)
{
    struct termios t;
#ifdef __x86_64__
    if (linux_ioctl()) {
        struct linux_termios in;
        if (copy_from_user(&in, (void *)arg, sizeof(in))) return -EFAULT;
        if (in.line) return -EINVAL;
        t = tty->tio;
        t.c_iflag = in.input;
        t.c_oflag = in.output;
        t.c_cflag = in.control;
        t.c_lflag = in.local;
        memcpy(t.c_cc, in.cc, sizeof(in.cc));
    } else
#endif
    if (copy_from_user(&t, (void __user *)arg, sizeof(t))) return -EFAULT;
    bool was_canonical = lflag(tty, ICANON);
    if (drop_input) flush_input(tty);
    tty->tio = t;
    tty->lnext = false;
    if (was_canonical && !lflag(tty, ICANON)) tty->canon = tty->head;   /* release the line */
    if (!(t.c_iflag & IXON)) tty->stopped = false;
    waitq_wake_all(&tty->read_wait);
    waitq_wake_all(&tty->write_wait);
    return 0;
}
void tty_set_winsize(struct tty *tty, u16 rows, u16 cols)
{
    if (tty->ws.ws_row == rows && tty->ws.ws_col == cols) return;
    tty->ws.ws_row = rows;
    tty->ws.ws_col = cols;
    if (tty->pgrp > 0) signal_send_pgrp(tty->pgrp, SIGWINCH);
}
static bool pgrp_in_session(int pgid, int sid)
{
    for (struct process *p = process_first(); p; p = process_next(p))
        if (p->pgid == pgid && p->sid == sid) return true;
    return false;
}
static int set_pgrp(struct tty *tty, uintptr_t arg)
{
    struct process *p = current_proc;
    int pgid;
    if (p->ctty != tty || tty->sid != p->sid) return -ENOTTY;
    if (get_user(pgid, (int __user *)arg)) return -EFAULT;
    int err = check_foreground(tty, SIGTTOU);
    if (err) return err;
    if (pgid <= 0) return -EINVAL;
    if (!pgrp_in_session(pgid, p->sid)) return -EPERM;
    tty->pgrp = pgid;
    return 0;
}
long tty_do_ioctl(struct tty *tty, u32 cmd, uintptr_t arg, bool master)
{
    struct process *p = current_proc;
    int err;
    switch (cmd) {
    case TCGETS:
#ifdef __x86_64__
        if (linux_ioctl()) {
            struct linux_termios out = {tty->tio.c_iflag, tty->tio.c_oflag,
                                        tty->tio.c_cflag, tty->tio.c_lflag, 0, {0}};
            memcpy(out.cc, tty->tio.c_cc, sizeof(out.cc));
            return copy_to_user((void *)arg, &out, sizeof(out));
        }
#endif
        return copy_to_user((void __user *)arg, &tty->tio, sizeof(tty->tio));
    case TCSETS: case TCSETSW: case TCSETSF:    /* output is never queued here */
        err = master ? 0 : check_foreground(tty, SIGTTOU);
        return err ? err : set_termios(tty, arg, cmd == TCSETSF);
    case TIOCGWINSZ:
        return copy_to_user((void __user *)arg, &tty->ws, sizeof(tty->ws));
    case TIOCSWINSZ: {
        struct winsize ws;
        if (copy_from_user(&ws, (void __user *)arg, sizeof(ws))) return -EFAULT;
        tty->ws.ws_xpixel = ws.ws_xpixel;
        tty->ws.ws_ypixel = ws.ws_ypixel;
        tty_set_winsize(tty, ws.ws_row, ws.ws_col);
        return 0;
    }
    case FIONREAD:
        return put_user((int)(tty->canon - tty->tail), (int __user *)arg);
    case TIOCGPGRP:
        if (!master && p->ctty != tty) return -ENOTTY;
        return put_user(tty->pgrp, (int __user *)arg);
    case TIOCGSID:
        if (!master && p->ctty != tty) return -ENOTTY;
        return tty->sid ? put_user(tty->sid, (int __user *)arg) : -ENOTTY;
    case TIOCBOOTPROGRESS:
        if (!capable()) return -EPERM;
        if (arg > 100) return -EINVAL;
        boot_progress((unsigned)arg, NULL);
        return 0;
    }
    if (master) return -ENOTTY;
    switch (cmd) {
    case TIOCSPGRP:
        return set_pgrp(tty, arg);
    case TIOCSCTTY:
        return make_controlling(tty, p, arg == 1 && capable());
    case TIOCNOTTY:
        if (p->ctty != tty) return -ENOTTY;
        if (p->sid == p->pid) tty_disassociate(tty, p->sid);
        p->ctty = NULL;
        return 0;
    }
    return -ENOTTY;
}
static long tty_ioctl(struct file *f, u32 cmd, uintptr_t arg)
{
    struct tty *tty = f->priv;
    return tty->hung_up ? -EIO : tty_do_ioctl(tty, cmd, arg, false);
}
const struct file_ops tty_file_ops = {
    .open = tty_open,
    .release = tty_release,
    .read = tty_read,
    .write = tty_write,
    .ioctl = tty_ioctl,
    .poll = tty_poll,
    .nonseekable = true,
};

/* --- Creation --------------------------------------------------------------------------------- */
struct tty *tty_alloc(const char *name, const struct tty_ops *ops, void *priv)
{
    struct tty *tty = kzalloc(sizeof(*tty));
    if (!tty) return NULL;
    tty->refcount = 1;
    strlcpy(tty->name, name, sizeof(tty->name));
    tty->ops = ops;
    tty->priv = priv;
    tty->tio = default_termios;
    tty->ws = (struct winsize){.ws_row = 25, .ws_col = 80};
    waitq_init(&tty->read_wait);
    waitq_init(&tty->room_wait);
    waitq_init(&tty->write_wait);
    work_init(&tty->work, raw_work);
    return tty;
}
struct tty *tty_create(const char *devname, const struct tty_ops *ops, void *priv)
{
    struct tty *tty = tty_alloc(devname, ops, priv);
    if (!tty) return ERR_PTR(-ENOMEM);
    int err = devfs_register(devname, S_IFCHR | 0620, &tty_file_ops, tty);
    if (!err) return tty;
    kfree(tty);
    return ERR_PTR(err);
}
void tty_get(struct tty *tty) { tty->refcount++; }
void tty_put(struct tty *tty)
{
    if (--tty->refcount) return;
    clear_session(tty);
    if (tty->destroy) tty->destroy(tty);
    kfree(tty);
}
void *tty_priv(struct tty *tty) { return tty->priv; }

/* /dev/tty is whatever terminal controls the calling process. */
static int current_tty_open(struct vnode *vn, struct file *f)
{
    struct tty *tty = current_proc->ctty;
    if (!tty) return -ENXIO;
    f->ops = &tty_file_ops;
    f->priv = tty;
    return tty_open(vn, f);
}
static const struct file_ops current_tty_ops = {.open = current_tty_open, .nonseekable = true};
static int tty_init(void)
{
    return devfs_register("tty", S_IFCHR | 0666, &current_tty_ops, NULL);
}
INITCALL_FS(tty_init);
