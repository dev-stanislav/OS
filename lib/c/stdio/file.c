/* Streams: buffering, opening, closing, positioning. */
#include <fcntl.h>
#include <sched.h>
#include <stdlib.h>
#include <string.h>
#include <sys/ioctl.h>
#include <sys/stat.h>
#include <termios.h>
#include <unistd.h>
#include "stdio_impl.h"

/* --- Descriptors as backing store ---------------------------------------- */
static ssize_t fd_read(FILE *f, void *buf, size_t n) { return SC(SYS_read, f->fd, buf, n); }
static ssize_t fd_write(FILE *f, const void *buf, size_t n) { return SC(SYS_write, f->fd, buf, n); }
static int64_t fd_seek(FILE *f, int64_t off, int whence)
{
    int64_t result = -1;
    long r = SC(SYS_lseek, f->fd, LOHI(off), whence, &result);
    return is_error(r) ? r : result;
}
static int fd_close(FILE *f)
{
    long r = SC(SYS_close, f->fd);
    return r == -EINTR ? 0 : (int)r;
}

static unsigned char in_buf[UNGET + BUFSIZ], out_buf[UNGET + BUFSIZ], err_buf[UNGET + 1];
#define STANDARD(b, bytes, number, fl)                                         \
    { .rpos = (b) + UNGET, .rend = (b) + UNGET, .wpos = (b) + UNGET, .wend = (b) + UNGET, \
      .buf = (b) + UNGET, .size = bytes, .flags = (fl) | F_STATIC, .fd = number,          \
      .read = fd_read, .write = fd_write, .seek = fd_seek, .close = fd_close }
static FILE f_stdin = STANDARD(in_buf, BUFSIZ, 0, F_CANREAD);
static FILE f_stdout = STANDARD(out_buf, BUFSIZ, 1, F_CANWRITE | F_DETECT);
static FILE f_stderr = STANDARD(err_buf, 1, 2, F_CANWRITE | F_UNBUF);
FILE *const stdin = &f_stdin, *const stdout = &f_stdout, *const stderr = &f_stderr;

static FILE *open_files;                /* everything but the standard three */
static lock_t open_lock;

/* --- Locks --------------------------------------------------------------- */
int ftrylockfile(FILE *f)
{
    int self = __self()->tid;
    unsigned zero = 0;
    if (__atomic_load_n(&f->owner, __ATOMIC_RELAXED) == self) {
        f->depth++;
        return 0;
    }
    if (!__atomic_compare_exchange_n(&f->lock, &zero, 1, 0, __ATOMIC_ACQUIRE, __ATOMIC_RELAXED))
        return -1;
    __atomic_store_n(&f->owner, self, __ATOMIC_RELAXED);
    f->depth = 1;
    return 0;
}
void flockfile(FILE *f)
{
    if (!ftrylockfile(f)) return;
    lock(&f->lock);
    __atomic_store_n(&f->owner, __self()->tid, __ATOMIC_RELAXED);
    f->depth = 1;
}
void funlockfile(FILE *f)
{
    if (--f->depth) return;
    __atomic_store_n(&f->owner, 0, __ATOMIC_RELAXED);
    unlock(&f->lock);
}

/* --- Buffers ------------------------------------------------------------- */
static void idle(FILE *f)
{
    f->rpos = f->rend = f->wpos = f->wend = f->buf;
    f->flags &= ~(unsigned)F_WRITING;
}

static int fail(FILE *f, int code)
{
    f->flags |= F_ERR;
    errno = code;
    return EOF;
}

static int write_all(FILE *f, const unsigned char *p, size_t n, size_t *done)
{
    size_t total = 0;
    int r = 0;
    while (total < n) {
        ssize_t w = f->write(f, p + total, n - total);
        if (w == -EINTR) continue;
        if (w <= 0) {
            r = fail(f, w ? (int)-w : EIO);
            break;
        }
        total += (size_t)w;
    }
    if (done) *done = total;
    return r;
}

int __stdio_flush(FILE *f)
{
    if (!(f->flags & F_WRITING)) return 0;
    size_t n = (size_t)(f->wpos - f->buf), done;
    if (!n) return 0;
    int r = write_all(f, f->buf, n, &done);
    /* After an error (disk full, EAGAIN) keep what was not written. */
    if (r && done) memmove(f->buf, f->buf + done, n - done);
    f->wpos = f->buf + (r ? n - done : 0);
    return r;
}

/* Gives characters that were read ahead back to the file. */
static void drop_input(FILE *f)
{
    if (f->rend > f->rpos) f->seek(f, -(int64_t)(f->rend - f->rpos), SEEK_CUR);
    f->rpos = f->rend = f->buf;
}

int __stdio_prepare_write(FILE *f)
{
    if (f->flags & F_WRITING) return 0;
    if (!(f->flags & F_CANWRITE)) return fail(f, EBADF);
    if (f->flags & F_DETECT) {
        f->flags &= ~(unsigned)F_DETECT;
        int saved = errno;
        struct stat st;                 /* spares files the failing ioctl */
        if (!fstat(f->fd, &st) && S_ISCHR(st.st_mode) && isatty(f->fd)) f->flags |= F_LINE;
        errno = saved;
    }
    drop_input(f);
    f->flags = (f->flags | F_WRITING) & ~(unsigned)F_EOF;
    f->wpos = f->buf;
    f->wend = f->flags & F_UNBUF ? f->buf : f->buf + f->size;
    return 0;
}

size_t __stdio_write(FILE *f, const void *data, size_t n)
{
    const unsigned char *p = data;
    size_t written = 0, part;
    if (!n || __stdio_prepare_write(f)) return 0;
    if (f->flags & F_LINE) {            /* complete lines go out at once */
        const unsigned char *nl = memrchr(p, '\n', n);
        if (nl) {
            size_t head = (size_t)(nl - p) + 1;
            if (head <= (size_t)(f->wend - f->wpos)) {
                memcpy(f->wpos, p, head);
                f->wpos += head;
                if (__stdio_flush(f)) return 0;
            } else {
                if (__stdio_flush(f)) return 0;
                if (write_all(f, p, head, &part)) return part;
            }
            written = head;
        }
    }
    p += written;
    n -= written;
    if (n > (size_t)(f->wend - f->wpos)) {
        if (__stdio_flush(f)) return written;
        if (n >= (size_t)(f->wend - f->wpos)) {
            write_all(f, p, n, &part);
            return written + part;
        }
    }
    memcpy(f->wpos, p, n);
    f->wpos += n;
    return written + n;
}

int __stdio_overflow(FILE *f, int c)
{
    unsigned char byte = (unsigned char)c;
    return __stdio_write(f, &byte, 1) == 1 ? byte : EOF;
}

int __stdio_underflow(FILE *f)
{
    if (f->flags & F_WRITING) {
        if (__stdio_flush(f)) return EOF;
        idle(f);
    }
    if (!(f->flags & F_CANREAD)) return fail(f, EBADF);
    if (f->flags & F_EOF) return EOF;
    if (f->rpos < f->rend) return *f->rpos++;
    /* A prompt without newline must be visible before we wait for input. */
    if (f == stdin && (f_stdout.flags & F_LINE) && !ftrylockfile(stdout)) {
        __stdio_flush(stdout);
        funlockfile(stdout);
    }
    ssize_t n = f->read(f, f->buf, f->flags & F_UNBUF ? 1 : f->size);
    f->rpos = f->rend = f->buf;
    if (n < 0) return fail(f, (int)-n);
    if (!n) {
        f->flags |= F_EOF;
        return EOF;
    }
    f->rend = f->buf + n;
    return *f->rpos++;
}

int64_t __stdio_tell(FILE *f)
{
    /* Text for a file in append mode goes to its end, wherever that is now. */
    int at_end = f->flags & F_WRITING && f->flags & F_APPEND && f->wpos > f->buf;
    int64_t pos = f->seek(f, 0, at_end ? SEEK_END : SEEK_CUR);
    if (pos < 0) {
        errno = (int)-pos;
        return -1;
    }
    if (f->flags & F_WRITING) return pos + (f->wpos - f->buf);
    return pos - (f->rend - f->rpos);
}
int __stdio_seek(FILE *f, int64_t off, int whence)
{
    if (__stdio_flush(f)) return -1;
    if (whence == SEEK_CUR && !(f->flags & F_WRITING)) off -= f->rend - f->rpos;
    int64_t pos = f->seek(f, off, whence);
    if (pos < 0) {
        errno = (int)-pos;
        return -1;
    }
    idle(f);
    f->flags &= ~(unsigned)F_EOF;
    return 0;
}

/* --- Opening ------------------------------------------------------------- */
FILE *__stdio_new(unsigned flags, size_t extra)
{
    size_t head = ALIGN_UP(sizeof(FILE), 16), size = flags & F_OWNBUF ? BUFSIZ : 1;
    FILE *f = calloc(1, head + ALIGN_UP(extra, 16) + UNGET + size);
    if (!f) return 0;
    f->fd = -1;
    f->flags = flags & ~(unsigned)F_OWNBUF;
    f->cookie = (char *)f + head;
    f->buf = (unsigned char *)f + head + ALIGN_UP(extra, 16) + UNGET;
    f->size = size;
    idle(f);
    return f;
}
void __stdio_link(FILE *f)
{
    lock(&open_lock);
    f->prev = 0;
    if ((f->next = open_files)) open_files->prev = f;
    open_files = f;
    unlock(&open_lock);
}

int __stdio_mode(const char *mode, int *oflags)
{
    int plus = !!strchr(mode, '+'), fl;
    switch (*mode) {
    case 'r': fl = plus ? O_RDWR : O_RDONLY; break;
    case 'w': fl = (plus ? O_RDWR : O_WRONLY) | O_CREAT | O_TRUNC; break;
    case 'a': fl = (plus ? O_RDWR : O_WRONLY) | O_CREAT | O_APPEND; break;
    default: errno = EINVAL; return 0;
    }
    if (strchr(mode, 'x')) fl |= O_EXCL;
    if (strchr(mode, 'e')) fl |= O_CLOEXEC;
    *oflags = fl;
    int can = plus ? F_CANREAD | F_CANWRITE : *mode == 'r' ? F_CANREAD : F_CANWRITE;
    return fl & O_APPEND ? can | F_APPEND : can;
}

FILE *fdopen(int fd, const char *mode)
{
    int oflags, can = __stdio_mode(mode, &oflags);
    if (!can) return 0;
    if (fcntl(fd, F_GETFD) < 0) return 0;
    if (oflags & O_CLOEXEC) fcntl(fd, F_SETFD, FD_CLOEXEC);
    if (oflags & O_APPEND) {
        int now = fcntl(fd, F_GETFL);
        if (now >= 0 && !(now & O_APPEND)) fcntl(fd, F_SETFL, now | O_APPEND);
    }
    FILE *f = __stdio_new((unsigned)can | F_DETECT | F_OWNBUF, 0);
    if (!f) return 0;
    f->fd = fd;
    f->read = fd_read;
    f->write = fd_write;
    f->seek = fd_seek;
    f->close = fd_close;
    __stdio_link(f);
    return f;
}

FILE *fopen(const char *restrict path, const char *restrict mode)
{
    int oflags;
    if (!__stdio_mode(mode, &oflags)) return 0;
    int fd = open(path, oflags, 0666);
    if (fd < 0) return 0;
    FILE *f = fdopen(fd, mode);
    if (!f) close(fd);
    return f;
}

static int finish(FILE *f)
{
    int r = __stdio_flush(f);
    if (!(f->flags & F_WRITING)) drop_input(f);
    int c = f->close ? f->close(f) : 0;
    if (c < 0) {
        errno = -c;
        r = EOF;
    }
    return r;
}

int fclose(FILE *f)
{
    FLOCK(f);
    int r = finish(f);
    unsigned flags = f->flags;
    if (flags & F_STATIC) {
        f->fd = -1;
        f->flags &= ~(unsigned)(F_CANREAD | F_CANWRITE);
        idle(f);
    }
    FUNLOCK(f);
    if (flags & F_STATIC) return r;
    lock(&open_lock);
    if (f->next) f->next->prev = f->prev;
    if (f->prev) f->prev->next = f->next;
    else open_files = f->next;
    unlock(&open_lock);
    free(f);
    return r;
}

int fcloseall(void)
{
    int r = 0;
    while (open_files) r |= fclose(open_files);
    return r | fclose(stdin) | fclose(stdout) | fclose(stderr);
}

FILE *freopen(const char *restrict path, const char *restrict mode, FILE *restrict f)
{
    int oflags, can = __stdio_mode(mode, &oflags), fd;
    if (!can) return 0;
    FLOCK(f);
    __stdio_flush(f);
    if (path) {
        fd = open(path, oflags, 0666);
    } else {                            /* only the mode changes */
        fd = f->fd;
        if (fd < 0) errno = EBADF;
        else fcntl(fd, F_SETFL, oflags & (O_APPEND | O_NONBLOCK));
    }
    int ok = fd >= 0;
    if (ok && path && f->fd >= 0) {     /* keep the number: stdout stays 1 */
        if (dup3(fd, f->fd, oflags & O_CLOEXEC) < 0) ok = 0;
        close(fd);
        fd = f->fd;
    }
    if (ok) {
        f->fd = fd;
        f->flags = (f->flags & ~(unsigned)(F_CANREAD | F_CANWRITE | F_APPEND | F_EOF | F_ERR | F_LINE)) |
                   (unsigned)can | (f->flags & F_UNBUF ? 0 : F_DETECT);
        f->read = fd_read, f->write = fd_write, f->seek = fd_seek, f->close = fd_close;
        idle(f);
    }
    FUNLOCK(f);
    if (ok) return f;
    int saved = errno;
    fclose(f);
    errno = saved;
    return 0;
}

int setvbuf(FILE *restrict f, char *restrict buf, int mode, size_t size)
{
    if (mode < _IOFBF || mode > _IONBF) {
        errno = EINVAL;
        return -1;
    }
    FLOCK(f);
    __stdio_flush(f);
    drop_input(f);
    f->flags &= ~(unsigned)(F_LINE | F_UNBUF | F_DETECT);
    if (mode == _IOLBF) f->flags |= F_LINE;
    if (mode == _IONBF) f->flags |= F_UNBUF;
    else if (buf && size > UNGET) f->buf = (unsigned char *)buf + UNGET, f->size = size - UNGET;
    else if (f->size < 2) {             /* stderr becoming buffered */
        static unsigned char bigger[UNGET + BUFSIZ];
        if (f == stderr) f->buf = bigger + UNGET, f->size = BUFSIZ;
    }
    idle(f);
    FUNLOCK(f);
    return 0;
}
void setbuf(FILE *restrict f, char *restrict buf) { setvbuf(f, buf, buf ? _IOFBF : _IONBF, BUFSIZ); }
void setlinebuf(FILE *f) { setvbuf(f, 0, _IOLBF, 0); }

/* --- Flushing ------------------------------------------------------------ */
int fflush_unlocked(FILE *f)
{
    if (!f) return fflush(0);
    if (f->flags & F_WRITING) return __stdio_flush(f);
    drop_input(f);
    return 0;
}
static int flush_one(FILE *f)
{
    FLOCK(f);
    int r = fflush_unlocked(f);
    FUNLOCK(f);
    return r;
}
int fflush(FILE *f)
{
    if (f) return flush_one(f);
    int r = flush_one(stdout) | flush_one(stderr);
    lock(&open_lock);
    for (f = open_files; f; f = f->next)
        if (f->flags & F_WRITING) r |= flush_one(f);
    unlock(&open_lock);
    return r;
}
static void exit_one(FILE *f)
{
    /* A thread that sleeps in getchar() owns the lock and never returns it. */
    for (int tries = 0; ftrylockfile(f); tries++) {
        if (tries == 20) return;
        sched_yield();
    }
    if (f->flags & F_WRITING) __stdio_flush(f);
    else if (f->seek) drop_input(f);
    funlockfile(f);
}
void __stdio_exit(void)
{
    for (FILE *f = open_files; f; f = f->next) exit_one(f);
    exit_one(stdin);
    exit_one(stdout);
    exit_one(stderr);
}
void __stdio_fork(int stage)
{
    if (!stage) {
        lock(&open_lock);
        return;
    }
    if (stage == 2) {                   /* owners other than us are gone */
        FILE *all[] = { stdin, stdout, stderr };
        for (int i = 0; i < 3; i++) all[i]->lock = 0, all[i]->owner = all[i]->depth = 0;
        for (FILE *f = open_files; f; f = f->next) f->lock = 0, f->owner = f->depth = 0;
    }
    unlock(&open_lock);
}

/* --- Position and state -------------------------------------------------- */
int fseeko(FILE *f, off_t off, int whence)
{
    if (whence < SEEK_SET || whence > SEEK_END) {
        errno = EINVAL;
        return -1;
    }
    FLOCK(f);
    int r = __stdio_seek(f, off, whence);
    FUNLOCK(f);
    return r;
}
off_t ftello(FILE *f)
{
    FLOCK(f);
    off_t pos = __stdio_tell(f);
    FUNLOCK(f);
    return pos;
}
int fseek(FILE *f, long off, int whence) { return fseeko(f, off, whence); }
long ftell(FILE *f)
{
    off_t pos = ftello(f);
    if (pos == (long)pos) return (long)pos;
    errno = EOVERFLOW;
    return -1;
}
void rewind(FILE *f)
{
    FLOCK(f);
    __stdio_seek(f, 0, SEEK_SET);
    f->flags &= ~(unsigned)F_ERR;
    FUNLOCK(f);
}
int fgetpos(FILE *restrict f, fpos_t *restrict pos) { return (pos->__pos = ftello(f)) < 0 ? -1 : 0; }
int fsetpos(FILE *f, const fpos_t *pos) { return fseeko(f, pos->__pos, SEEK_SET); }
void clearerr(FILE *f)
{
    FLOCK(f);
    f->flags &= ~(unsigned)(F_EOF | F_ERR);
    FUNLOCK(f);
}
int feof(FILE *f) { return !!(f->flags & F_EOF); }
int ferror(FILE *f) { return !!(f->flags & F_ERR); }
int fileno(FILE *f)
{
    if (f->fd >= 0) return f->fd;
    errno = EBADF;
    return -1;
}
