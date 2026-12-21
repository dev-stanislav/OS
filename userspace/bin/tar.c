/* tar - archives in the ustar format with pax extensions for long names. */
#include <cmd.h>
#include <errno.h>
#include <fcntl.h>
#include <stdlib.h>
#include <string.h>
#include <sys/wait.h>
#include <time.h>
#include <unistd.h>

static const char help[] =
    "Usage: tar -c [-zv] -f ARCHIVE [-C DIRECTORY] FILE...    create\n"
    "       tar -x [-zvkpO] -f ARCHIVE [-C DIRECTORY] [NAME...]  extract\n"
    "       tar -t [-zv] -f ARCHIVE [NAME...]                    list\n"
    "Pack files into an archive and unpack them; \"-f -\" is a pipe.\n\n"
    "  -z  compress with gzip (found out when reading)   -v  print the names\n"
    "  -C DIRECTORY  go there first   -k  keep files that exist\n"
    "  -p  exact permissions          -O  write contents to the output\n"
    "  --strip-components=N  remove N leading directories from the names\n"
    "  --exclude=PATTERN     leave out matching names\n\n"
    "Extracting never writes outside of the directory: names with \"..\" are\n"
    "refused, a leading \"/\" is removed and links are not followed.\n";

struct header {
    char name[100], mode[8], uid[8], gid[8], size[12], mtime[12], checksum[8], type, link[100];
    char magic[6], version[2], user[32], group[32], major[8], minor[8], prefix[155], pad[12];
};
_Static_assert(sizeof(struct header) == 512, "a tar header is one block");

struct member {                         /* a decoded header */
    char *path, *link;
    char type, user[33], group[33];
    unsigned mode;
    long long uid, gid, size, mtime;
};

static int archive = -1;                /* descriptor */
static const char *archive_name = "-";
static bool verbose, keep, exact, to_stdout;
static long long strip;
static const char *excludes[32];
static int exclude_count;
static dev_t archive_dev;               /* so that it does not contain itself */
static ino_t archive_ino;
static mode_t mask;

static bool excluded(const char *path)
{
    for (int i = 0; i < exclude_count; i++)
        if (cmd_match(excludes[i], path, 0) || cmd_match(excludes[i], cmd_basename(path), 0)) return true;
    return false;
}

/* --- writing ------------------------------------------------------------------- */
static uint64_t written;

static void put(const void *data, size_t n)
{
    if (!cmd_write_all(archive, data, n)) cmd_die(2, "%s", archive_name);
    written += n;
}

static void pad(long long size)
{
    static const char zero[512];
    if (size % 512) put(zero, 512 - size % 512);
}

static void put_header(struct header *h)
{
    unsigned sum = 0;
    memset(h->checksum, ' ', 8);
    for (size_t i = 0; i < sizeof(*h); i++) sum += ((unsigned char *)h)[i];
    snprintf(h->checksum, 8, "%06o", sum);
    put(h, sizeof(*h));
}

/* "LENGTH key=value\n", where LENGTH counts its own digits. */
static void pax_record(struct cbuf *b, const char *key, const char *value)
{
    size_t rest = strlen(key) + strlen(value) + 3, total = rest + 1;
    char digits[24];
    while ((size_t)snprintf(digits, sizeof(digits), "%zu", total) + rest != total) total++;
    cbuf_printf(b, "%zu %s=%s\n", total, key, value);
}

/* Octal, or false if the number does not fit. */
static bool octal(char *field, size_t size, long long value)
{
    if (value < 0 || value >> (3 * (size - 1))) return snprintf(field, size, "%0*o", (int)size - 1, 0), false;
    snprintf(field, size, "%0*llo", (int)size - 1, (unsigned long long)value);
    return true;
}

/* A path fits as "prefix/name" with 155 and 100 characters. */
static bool store_name(struct header *h, const char *path)
{
    size_t n = strlen(path);
    if (n <= 100) return memcpy(h->name, path, n), true;
    for (size_t i = n - 101; i < n - 1 && i <= 155; i++) {
        if (path[i] != '/' || !i) continue;
        memcpy(h->prefix, path, i);
        memcpy(h->name, path + i + 1, n - i - 1);
        return true;
    }
    memcpy(h->name, path, 100);
    return false;
}

static struct seen { dev_t dev; ino_t ino; char *path; struct seen *next; } *links;

static int add(const struct cmd_entry *e, void *context)
{
    const struct stat *st = &e->st;
    struct header h = {0};
    struct cbuf pax = {0}, name = {0};
    char text[32];
    char *target = NULL;
    (void)context;
    if (st->st_dev == archive_dev && st->st_ino == archive_ino) {
        cmd_errx("%s is the archive itself: left out", e->path);
        return CMD_WALK_NEXT;
    }
    if (excluded(e->path)) return CMD_WALK_PRUNE;
    static bool told;
    const char *path = e->path;
    while (*path == '/') path++;
    if (path != e->path && !told) told = true, fputs("tar: removing the leading / from names\n", stderr);
    cbuf_str(&name, *path ? path : ".");
    if (S_ISDIR(st->st_mode) && name.s[name.n - 1] != '/') cbuf_putc(&name, '/');
    long long size = 0;
    if (S_ISREG(st->st_mode)) h.type = '0', size = st->st_size;
    else if (S_ISDIR(st->st_mode)) h.type = '5';
    else if (S_ISLNK(st->st_mode)) {
        h.type = '2';
        target = cmd_alloc(4097);
        if (readlink(e->path, target, 4096) < 0) {
            cmd_err("%s", e->path);
            goto out;
        }
    } else if (S_ISFIFO(st->st_mode)) h.type = '6';
    else {
        cmd_errx("%s: this kind of file cannot be stored", e->path);
        goto out;
    }
    if (h.type == '0' && st->st_nlink > 1) {
        struct seen *s = links;
        while (s && !(s->dev == st->st_dev && s->ino == st->st_ino)) s = s->next;
        if (s) h.type = '1', size = 0, target = cmd_strdup(s->path);
        else {
            s = cmd_alloc(sizeof(*s));
            *s = (struct seen){st->st_dev, st->st_ino, cmd_strdup(name.s), links};
            links = s;
        }
    }
    int fd = -1;
    if (h.type == '0' && (fd = open(e->path, O_RDONLY | O_CLOEXEC)) < 0) {
        cmd_err("%s", e->path);
        goto out;
    }
    if (!store_name(&h, name.s)) pax_record(&pax, "path", name.s);
    if (target) {
        size_t n = strlen(target);
        if (n > 100) pax_record(&pax, "linkpath", target);
        memcpy(h.link, target, n > 100 ? 100 : n);
    }
    octal(h.mode, 8, st->st_mode & 07777);
    if (!octal(h.uid, 8, st->st_uid)) snprintf(text, sizeof(text), "%lld", (long long)st->st_uid), pax_record(&pax, "uid", text);
    if (!octal(h.gid, 8, st->st_gid)) snprintf(text, sizeof(text), "%lld", (long long)st->st_gid), pax_record(&pax, "gid", text);
    if (!octal(h.size, 12, size)) snprintf(text, sizeof(text), "%lld", size), pax_record(&pax, "size", text);
    octal(h.mtime, 12, st->st_mtime);
    memcpy(h.magic, "ustar", 6);
    memcpy(h.version, "00", 2);
    snprintf(h.user, sizeof(h.user), "%s", cmd_uid_name(st->st_uid));
    snprintf(h.group, sizeof(h.group), "%s", cmd_gid_name(st->st_gid));
    if (pax.n) {
        struct header x = {.name = "PaxHeaders/entry", .type = 'x', .magic = "ustar", .version = {'0', '0'}};
        octal(x.mode, 8, 0644);
        octal(x.uid, 8, 0);
        octal(x.gid, 8, 0);
        octal(x.size, 12, (long long)pax.n);
        octal(x.mtime, 12, st->st_mtime);
        put_header(&x);
        put(pax.s, pax.n);
        pad((long long)pax.n);
    }
    put_header(&h);
    if (fd >= 0) {
        /* The header promised `size` bytes: a file that changes meanwhile is
         * cut or filled with zeros. */
        static char buf[65536];
        long long left = size;
        while (left > 0) {
            ssize_t n = read(fd, buf, left < (long long)sizeof(buf) ? (size_t)left : sizeof(buf));
            if (n < 0 && errno == EINTR) continue;
            if (n <= 0) {
                cmd_errx("%s became shorter while it was read", e->path);
                memset(buf, 0, sizeof(buf));
                for (; left > 0; left -= n) put(buf, n = left < (long long)sizeof(buf) ? (ssize_t)left : (ssize_t)sizeof(buf));
                break;
            }
            put(buf, n);
            left -= n;
        }
        pad(size);
        close(fd);
    }
    if (verbose) fprintf(!strcmp(archive_name, "-") ? stderr : stdout, "%s\n", name.s);
out:
    free(target);
    cbuf_free(&name);
    cbuf_free(&pax);
    return CMD_WALK_NEXT;
}

/* --- reading ------------------------------------------------------------------------- */
/* False at the end of the archive. */
static bool get(void *data, size_t n)
{
    char *p = data, *start = p;
    while (n > 0) {
        ssize_t got = read(archive, p, n);
        if (got < 0 && errno == EINTR) continue;
        if (got < 0) cmd_die(2, "%s", archive_name);
        if (got == 0 && p != start) cmd_diex(2, "%s: unexpected end of the archive", archive_name);
        if (got == 0) return false;
        p += got;
        n -= got;
    }
    return true;
}

/* Passes the contents of a member (and its padding) to fd, or drops them. */
static bool pass(long long size, int fd)
{
    static char buf[65536];
    bool ok = true;
    long long padding = (512 - size % 512) % 512;
    while (size > 0) {
        size_t n = size < (long long)sizeof(buf) ? (size_t)size : sizeof(buf);
        if (!get(buf, n)) cmd_diex(2, "%s: unexpected end of the archive", archive_name);
        if (fd >= 0 && ok) ok = cmd_write_all(fd, buf, n);
        size -= n;
    }
    if (padding && !get(buf, padding)) cmd_diex(2, "%s: unexpected end of the archive", archive_name);
    return ok;
}

/* Octal text, or binary when the first bit is set (GNU).  -1: damaged. */
static long long number(const char *field, size_t size)
{
    const unsigned char *s = (const unsigned char *)field;
    long long v = 0;
    if (*s & 0x80) {
        if (*s & 0x40) return -1;
        v = *s & 0x3f;
        for (size_t i = 1; i < size; i++) {
            if (v >> 54) return -1;
            v = v << 8 | s[i];
        }
        return v;
    }
    size_t i = 0;
    while (i < size && s[i] == ' ') i++;
    for (; i < size && s[i] >= '0' && s[i] <= '7'; i++) {
        if (v >> 58) return -1;
        v = v * 8 + s[i] - '0';
    }
    return i < size && s[i] && s[i] != ' ' ? -1 : v;
}

static char *read_text(long long size)
{
    if (size < 0 || size > 1 << 20) cmd_diex(2, "%s: damaged archive", archive_name);
    char *s = cmd_alloc((size_t)size + 1);
    long long padding = (512 - size % 512) % 512;
    char waste[512];
    if (!get(s, (size_t)size) || !get(waste, (size_t)padding)) cmd_diex(2, "%s: unexpected end of the archive", archive_name);
    return s;
}

/* Overrides from pax records; NULL and -1 mean "not given". */
struct extra {
    char *path, *link;
    long long size, mtime, uid, gid;
};

static void parse_pax(char *s, long long size, struct extra *x)
{
    char *end = s + size;
    while (s < end) {
        char *key;
        long len = strtol(s, &key, 10);
        if (len < 5 || len > end - s || *key != ' ' || s[len - 1] != '\n') return;
        s[len - 1] = 0;
        char *value = strchr(++key, '=');
        if (!value) return;
        *value++ = 0;
        long long n;
        if (!strcmp(key, "path")) free(x->path), x->path = cmd_strdup(value);
        if (!strcmp(key, "linkpath")) free(x->link), x->link = cmd_strdup(value);
        if (!strcmp(key, "size") && cmd_number(value, 0, 1ll << 50, &n)) x->size = n;
        if (!strcmp(key, "uid") && cmd_number(value, 0, 0xfffffffell, &n)) x->uid = n;
        if (!strcmp(key, "gid") && cmd_number(value, 0, 0xfffffffell, &n)) x->gid = n;
        if (!strcmp(key, "mtime")) x->mtime = strtoll(value, NULL, 10);
        s += len;
    }
}

/* The next member; its contents follow in the stream. */
static bool next_member(struct member *m)
{
    struct extra x = {.size = -1, .mtime = -1, .uid = -1, .gid = -1};
    struct header h;
    for (int empty = 0;;) {
        if (!get(&h, sizeof(h))) return false;
        static const struct header zero;
        if (!memcmp(&h, &zero, sizeof(h))) {
            if (++empty == 2) return false;
            continue;
        }
        unsigned sum = 8 * ' ';
        for (size_t i = 0; i < sizeof(h); i++) if (i < 148 || i >= 156) sum += ((unsigned char *)&h)[i];
        long long size = number(h.size, 12);
        if (number(h.checksum, 8) != (long long)sum || size < 0)
            cmd_diex(2, "%s: this is not a tar archive, or it is damaged", archive_name);
        if (h.type == 'x' || h.type == 'g' || h.type == 'L' || h.type == 'K') {
            char *s = read_text(size);
            if (h.type == 'x') parse_pax(s, size, &x);
            if (h.type == 'L') free(x.path), x.path = cmd_strdup(s);
            if (h.type == 'K') free(x.link), x.link = cmd_strdup(s);
            free(s);
            continue;
        }
        struct cbuf path = {0};
        cbuf_reset(&path);
        if (!memcmp(h.magic, "ustar", 6) && h.prefix[0]) cbuf_printf(&path, "%.155s/", h.prefix);
        cbuf_printf(&path, "%.100s", h.name);
        m->path = x.path ? x.path : cmd_strdup(path.s);
        m->link = x.link ? x.link : cmd_strndup(h.link, strnlen(h.link, 100));
        cbuf_free(&path);
        m->type = h.type ? h.type : '0';
        m->size = x.size >= 0 ? x.size : size;
        if (m->type >= '1' && m->type <= '6') m->size = 0;
        m->mode = (unsigned)number(h.mode, 8) & 07777;
        m->uid = x.uid >= 0 ? x.uid : number(h.uid, 8);
        m->gid = x.gid >= 0 ? x.gid : number(h.gid, 8);
        m->mtime = x.mtime >= 0 ? x.mtime : number(h.mtime, 12);
        snprintf(m->user, sizeof(m->user), "%.32s", h.user);
        snprintf(m->group, sizeof(m->group), "%.32s", h.group);
        size_t n = strlen(m->path);
        if (m->type == '0' && n && m->path[n - 1] == '/') m->type = '5';        /* very old archives */
        return true;
    }
}

/* The name below the current directory, or NULL if it leads out of it. */
static char *safe_path(const char *path, long long skip)
{
    struct cbuf out = {0};
    cbuf_reset(&out);
    while (*path) {
        size_t n = strcspn(path, "/");
        if (n == 2 && !memcmp(path, "..", 2)) return cbuf_free(&out), NULL;
        if (n && !(n == 1 && *path == '.') && skip-- <= 0) {
            if (out.n) cbuf_putc(&out, '/');
            cbuf_add(&out, path, n);
        }
        path += n;
        while (*path == '/') path++;
    }
    return out.s;
}

/* Creates the directories above the file.  None of them may be a link: an
 * archive could contain "x -> /etc" and then "x/passwd". */
static bool prepare_parents(char *path, bool create)
{
    for (char *slash = path; (slash = strchr(slash, '/')); slash++) {
        struct stat st;
        *slash = 0;
        bool ok = lstat(path, &st) ? create && !mkdir(path, 0777) : S_ISDIR(st.st_mode);
        if (!ok) cmd_errx("%s is not a directory", path);
        *slash = '/';
        if (!ok) return false;
    }
    return true;
}

static struct dir { char *path; struct member m; struct dir *next; } *dirs;

static void set_attributes(const char *path, const struct member *m)
{
    struct cmd_user u;
    struct cmd_group g;
    if (!geteuid() && m->uid >= 0 && m->gid >= 0) {
        uid_t uid = m->user[0] && cmd_user_find(m->user, &u) ? u.uid : (uid_t)m->uid;
        gid_t gid = m->group[0] && cmd_group_find(m->group, &g) ? g.gid : (gid_t)m->gid;
        if (lchown(path, uid, gid)) cmd_err("%s", path);
    }
    if (m->type == '2') return;
    /* Without -p no set-uid programs appear by surprise. */
    chmod(path, exact ? m->mode : m->mode & 0777 & ~mask);
    struct timespec t[2] = {{.tv_nsec = UTIME_OMIT}, {.tv_sec = (time_t)m->mtime}};
    if (m->mtime >= 0) utimensat(AT_FDCWD, path, t, AT_SYMLINK_NOFOLLOW);
}

static void extract(struct member *m)
{
    char *path = safe_path(m->path, strip), *target = NULL;
    struct stat st;
    int fd = -1;
    bool ok = false, regular = m->type == '0' || m->type == '7';
    if (!path) cmd_errx("%s: names with .. are not extracted", m->path);
    if (!path || !*path) goto skip;
    if (to_stdout) {
        if (regular) fflush(stdout), pass(m->size, 1), m->size = 0;
        goto skip;
    }
    if (!prepare_parents(path, true)) goto skip;
    bool exists = !lstat(path, &st);
    if (m->type == '5') {
        if (!(exists && S_ISDIR(st.st_mode)) && ((exists && unlink(path)) || mkdir(path, 0700))) {
            cmd_err("%s", path);
            goto skip;
        }
        /* The mode comes last: it may forbid writing into the directory. */
        struct dir *d = cmd_alloc(sizeof(*d));
        *d = (struct dir){.path = cmd_strdup(path), .m = *m, .next = dirs};
        d->m.path = d->m.link = NULL;
        dirs = d;
        ok = true;
        goto skip;
    }
    if (exists && keep) {
        cmd_errx("%s exists", path);
        goto skip;
    }
    if (exists && (S_ISDIR(st.st_mode) ? rmdir(path) : unlink(path))) {
        cmd_err("%s", path);
        goto skip;
    }
    switch (m->type) {
    case '0': case '7':
        fd = open(path, O_WRONLY | O_CREAT | O_EXCL | O_NOFOLLOW | O_CLOEXEC, 0600);
        ok = fd >= 0 && pass(m->size, fd);
        if (fd >= 0) m->size = 0;
        if (!ok) cmd_err("%s", path);
        if (fd >= 0 && close(fd) && ok) cmd_err("%s", path), ok = false;
        break;
    case '1':
        /* The same rules hold for the target of a hard link. */
        target = safe_path(m->link, strip);
        ok = target && *target && prepare_parents(target, false) && !lstat(target, &st) &&
             S_ISREG(st.st_mode) && !link(target, path);
        if (!ok) cmd_errx("%s: cannot link to %s", path, m->link);
        goto skip;                              /* attributes came with the target */
    case '2':
        ok = !symlink(m->link, path);
        if (!ok) cmd_err("%s", path);
        break;
    case '6':
        ok = !mkfifo(path, 0600);
        if (!ok) cmd_err("%s", path);
        break;
    default: cmd_errx("%s: unknown kind of entry, left out", path);
    }
    if (ok) set_attributes(path, m);
skip:
    if (m->size) pass(m->size, -1);
    if (verbose && ok) puts(path);
    free(path);
    free(target);
}

static void list(const struct member *m)
{
    if (verbose) {
        char mode[11], when[24], owner[80];
        static const char types[] = "0-1-2l3c4b5d6p7-";
        const char *t = strchr(types, m->type);
        time_t mtime = (time_t)m->mtime;
        cmd_mode_string(mode, m->mode);
        mode[0] = t ? t[1] : '?';
        if (m->user[0]) snprintf(owner, sizeof(owner), "%s/%s", m->user, m->group);
        else snprintf(owner, sizeof(owner), "%lld/%lld", m->uid, m->gid);
        strftime(when, sizeof(when), "%Y-%m-%d %H:%M", localtime(&mtime));
        printf("%s %-12s %9lld %s ", mode, owner, m->size, when);
    }
    cmd_print_safe(stdout, m->path, strlen(m->path));
    if (verbose && m->type == '2') printf(" -> "), cmd_print_safe(stdout, m->link, strlen(m->link));
    if (verbose && m->type == '1') printf(" link to "), cmd_print_safe(stdout, m->link, strlen(m->link));
    putchar('\n');
    if (m->size) pass(m->size, -1);
}

/* A name selects itself and everything below it. */
static bool selected(const char *path, char **names, bool *used, int count)
{
    bool found = !count;
    for (int i = 0; i < count; i++) {
        size_t n = strlen(names[i]);
        while (n && names[i][n - 1] == '/') n--;
        if ((!strncmp(path, names[i], n) && (!path[n] || path[n] == '/')) || cmd_match(names[i], path, 0)) used[i] = found = true;
    }
    return found && !excluded(path);
}

/* --- gzip as a filter ------------------------------------------------------------------- */
static pid_t start_gzip(bool compress)
{
    int fds[2];
    if (pipe2(fds, O_CLOEXEC)) cmd_die(2, "pipe");
    pid_t pid = fork();
    if (pid < 0) cmd_die(2, "cannot start gzip");
    if (pid == 0) {
        dup2(compress ? fds[0] : archive, 0);
        dup2(compress ? archive : fds[1], 1);
        execlp("gzip", "gzip", compress ? "-c" : "-dc", (char *)NULL);
        cmd_err("gzip");
        _exit(127);
    }
    if (archive > 2) close(archive);
    close(fds[compress ? 0 : 1]);
    archive = fds[compress ? 1 : 0];
    return pid;
}

static void finish_gzip(pid_t pid)
{
    int status;
    /* A reader that stops at the end mark leaves gzip with a closed pipe. */
    close(archive);
    while (waitpid(pid, &status, 0) < 0 && errno == EINTR) {}
    if (!(WIFEXITED(status) && !WEXITSTATUS(status))) cmd_errx("gzip failed");
}

/* "tar xzf a.tgz": letters without a dash, their arguments follow in order. */
static void split_old_style(int *argc, char ***argv)
{
    if (*argc < 2 || (*argv)[1][0] == '-') return;
    const char *letters = (*argv)[1];
    char **out = cmd_alloc((*argc + 2 * strlen(letters) + 2) * sizeof(*out));
    int n = 0, i = 2;
    out[n++] = (*argv)[0];
    for (; *letters; letters++) {
        char option[3] = {'-', *letters, 0};
        out[n++] = cmd_strdup(option);
        if (strchr("fC", *letters) && i < *argc) out[n++] = (*argv)[i++];
    }
    while (i < *argc) out[n++] = (*argv)[i++];
    *argc = n;
    *argv = out;
}

int main(int argc, char **argv)
{
    int c, action = 0;
    bool gzip = false;
    const char *directory = NULL;
    pid_t helper = 0;
    cmd_usage_status = 2;
    cmd_init(argc, argv, help);
    split_old_style(&argc, &argv);
    while ((c = cmd_getopt(argc, argv, "cxtzvkpOf:C:S:E:", "create:c extract:x get:x list:t gzip:z verbose:v keep-old-files:k "
                           "preserve-permissions:p to-stdout:O file:f directory:C strip-components:S exclude:E")) != -1) {
        switch (c) {
        case 'c': case 'x': case 't':
            if (action && action != c) cmd_usage("only one of -c, -x and -t is possible");
            action = c;
            break;
        case 'z': gzip = true; break;
        case 'v': verbose = true; break;
        case 'k': keep = true; break;
        case 'p': exact = true; break;
        case 'O': to_stdout = true; break;
        case 'f': archive_name = cmd_optarg; break;
        case 'C': directory = cmd_optarg; break;
        case 'S': if (!cmd_number(cmd_optarg, 0, 1000, &strip)) cmd_usage("--strip-components needs a number"); break;
        case 'E':
            if (exclude_count == (int)CMD_COUNT(excludes)) cmd_diex(2, "too many patterns");
            excludes[exclude_count++] = cmd_optarg;
        }
    }
    if (!action) cmd_usage("one of -c, -x and -t is needed");
    int count = argc - cmd_optind;
    char **names = argv + cmd_optind;
    bool pipe = !strcmp(archive_name, "-");
    umask(mask = umask(0));
    if (action == 'c') {
        if (!count) cmd_usage("nothing to pack");
        struct stat st;
        archive = pipe ? 1 : open(archive_name, O_WRONLY | O_CREAT | O_TRUNC | O_CLOEXEC, 0666);
        if (archive < 0) cmd_die(2, "%s", archive_name);
        if (pipe && isatty(1)) cmd_diex(2, "an archive is not written to a terminal: use -f");
        if (!fstat(archive, &st) && S_ISREG(st.st_mode)) archive_dev = st.st_dev, archive_ino = st.st_ino;
        if (gzip) helper = start_gzip(true);
        if (directory && chdir(directory)) cmd_die(2, "%s", directory);
        for (int i = 0; i < count; i++) cmd_walk(names[i], 0, add, NULL);
        static const char zero[1024];
        put(zero, sizeof(zero));
        while (written % 10240) put(zero, 512);
        if (helper) finish_gzip(helper);
        else if (!pipe && close(archive)) cmd_die(2, "%s", archive_name);
        return cmd_finish() ? 2 : 0;
    }
    archive = pipe ? 0 : open(archive_name, O_RDONLY | O_CLOEXEC);
    if (archive < 0) cmd_die(2, "%s", archive_name);
    if (!gzip && !pipe) {
        unsigned char magic[2] = {0};
        if (read(archive, magic, 2) == 2 && magic[0] == 0x1f && magic[1] == 0x8b) gzip = true;
        lseek(archive, 0, SEEK_SET);
    }
    if (gzip) helper = start_gzip(false);
    if (directory && chdir(directory)) cmd_die(2, "%s", directory);
    bool *used = cmd_alloc(count + 1);
    struct member m;
    while (next_member(&m)) {
        if (!selected(m.path, names, used, count)) {
            if (m.size) pass(m.size, -1);
        } else if (action == 't') list(&m);
        else extract(&m);
        free(m.path);
        free(m.link);
    }
    /* Read what is left, or the writing side of the pipe would complain. */
    static char rest[4096];
    while ((helper || pipe) && read(archive, rest, sizeof(rest)) > 0) {}
    for (struct dir *d = dirs; d; d = d->next) set_attributes(d->path, &d->m);
    for (int i = 0; i < count; i++) if (!used[i]) cmd_errx("%s is not in the archive", names[i]);
    if (helper) finish_gzip(helper);
    return cmd_finish() ? 2 : 0;
}
