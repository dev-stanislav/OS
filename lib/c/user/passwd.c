/* /etc/passwd, /etc/group and /etc/shadow.
 *
 * Lines that are not well-formed are skipped, never guessed: a missing uid must
 * not become 0. */
#include "libc.h"
#include <grp.h>
#include <limits.h>
#include <pwd.h>
#include <shadow.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <unistd.h>

#define PASSWD "/etc/passwd"
#define GROUP "/etc/group"
#define SHADOW "/etc/shadow"

/* Splits at ':' into exactly n fields; missing ones (>= min) become "". */
static int split(char *line, char **field, int min, int n)
{
    int count = 0;
    char *end = line + strcspn(line, "\n");
    static char empty[1];
    *end = 0;
    for (;;) {
        if (count == n) return 0;
        field[count++] = line;
        if (!(line = strchr(line, ':'))) break;
        *line++ = 0;
    }
    if (count < min) return 0;
    for (; count < n; count++) field[count] = empty;
    return *field[0] && *field[0] != '#';
}
static int parse_id(const char *s, uint32_t *id)
{
    uint64_t v = 0;
    if (!*s) return 0;
    for (; *s; s++) {
        if (*s < '0' || *s > '9') return 0;
        if ((v = v * 10 + (uint64_t)(*s - '0')) > UINT32_MAX - 1) return 0;
    }
    *id = (uint32_t)v;
    return 1;
}

/* Parsers: turn a line into a structure whose strings point into it.  `room`
 * is the free part of the buffer.  1 ok, 0 malformed, -1 no room. */
static int parse_passwd(char *line, void *out, char *room, size_t size)
{
    struct passwd *pw = out;
    char *f[7];
    (void)room, (void)size;
    if (!split(line, f, 7, 7) || !parse_id(f[2], &pw->pw_uid) || !parse_id(f[3], &pw->pw_gid)) return 0;
    pw->pw_name = f[0], pw->pw_passwd = f[1], pw->pw_gecos = f[4], pw->pw_dir = f[5], pw->pw_shell = f[6];
    return 1;
}
static int parse_group(char *line, void *out, char *room, size_t size)
{
    struct group *gr = out;
    char *f[4];
    if (!split(line, f, 3, 4) || !parse_id(f[2], &gr->gr_gid)) return 0;
    gr->gr_name = f[0], gr->gr_passwd = f[1];
    char *aligned = (char *)ALIGN_UP(room, sizeof(char *));
    size_t pad = (size_t)(aligned - room), max, n = 0;
    if (pad > size) return -1;
    max = (size - pad) / sizeof(char *);
    gr->gr_mem = (char **)aligned;
    for (char *m = f[3], *next; m && *m; m = next) {
        if ((next = strchr(m, ','))) *next++ = 0;
        if (!*m) continue;
        if (n + 1 >= max) return -1;
        gr->gr_mem[n++] = m;
    }
    if (n >= max) return -1;
    gr->gr_mem[n] = NULL;
    return 1;
}
static int parse_shadow(char *line, void *out, char *room, size_t size)
{
    struct spwd *sp = out;
    char *f[9];
    (void)room, (void)size;
    if (!split(line, f, 2, 9)) return 0;
    long *numbers[] = { &sp->sp_lstchg, &sp->sp_min, &sp->sp_max, &sp->sp_warn, &sp->sp_inact, &sp->sp_expire };
    sp->sp_namp = f[0], sp->sp_pwdp = f[1];
    for (int i = 0; i < 6; i++) {
        uint32_t v;
        if (!*f[2 + i]) *numbers[i] = -1;
        else if (parse_id(f[2 + i], &v) && v <= INT32_MAX) *numbers[i] = (long)v;
        else return 0;
    }
    uint32_t flag = 0;
    sp->sp_flag = parse_id(f[8], &flag) ? flag : (unsigned long)-1;
    return 1;
}

/* What to look for; `name` NULL and `any` 0 mean the id. */
struct query {
    const char *name;
    uint32_t id;
    int any;
};
typedef int parser(char *line, void *out, char *room, size_t size);

/* Reads entries from f until one fits.  1 found, 0 end, -errno. */
static int next_entry(FILE *f, parser *parse, void *out, char *buf, size_t size, const struct query *q)
{
    while (size > 1 && fgets(buf, size > INT_MAX ? INT_MAX : (int)size, f)) {
        size_t n = strlen(buf);
        if (n + 1 == size && buf[n - 1] != '\n' && !feof(f)) {
            /* Too long.  Only a problem if it is the entry the caller wants. */
            int ours = q->any || !q->name;
            if (q->name) {
                size_t len = strlen(q->name);
                ours = !strncmp(buf, q->name, len) && buf[len] == ':';
            }
            if (ours) return -ERANGE;
            int c;
            while ((c = getc(f)) != EOF && c != '\n') { }
            continue;
        }
        int r = parse(buf, out, buf + n + 1, size - n - 1);
        if (!r) continue;
        const char *name = *(char **)out;       /* the first member of all three */
        uint32_t id = parse == parse_passwd ? ((struct passwd *)out)->pw_uid
                      : parse == parse_group ? ((struct group *)out)->gr_gid : 0;
        if (q->any || (q->name ? !strcmp(name, q->name) : id == q->id)) return r > 0 ? 1 : -ERANGE;
    }
    if (size <= 1) return -ERANGE;
    return ferror(f) ? -EIO : 0;
}

/* The common part of get*_r(): 0 or an error number. */
static int lookup(const char *path, parser *parse, struct query q, void *out, char *buf, size_t size,
                  void **result)
{
    *result = NULL;
    FILE *f = fopen(path, "re");
    if (!f) return errno == ENOENT || errno == ENOTDIR ? 0 : errno;
    int r = next_entry(f, parse, out, buf, size, &q);
    fclose(f);
    if (r > 0) *result = out;
    return r < 0 ? -r : 0;
}
int getpwnam_r(const char *name, struct passwd *pw, char *buf, size_t size, struct passwd **result)
{
    return lookup(PASSWD, parse_passwd, (struct query){ .name = name }, pw, buf, size, (void **)result);
}
int getpwuid_r(uid_t uid, struct passwd *pw, char *buf, size_t size, struct passwd **result)
{
    return lookup(PASSWD, parse_passwd, (struct query){ .id = uid }, pw, buf, size, (void **)result);
}
int getgrnam_r(const char *name, struct group *gr, char *buf, size_t size, struct group **result)
{
    return lookup(GROUP, parse_group, (struct query){ .name = name }, gr, buf, size, (void **)result);
}
int getgrgid_r(gid_t gid, struct group *gr, char *buf, size_t size, struct group **result)
{
    return lookup(GROUP, parse_group, (struct query){ .id = gid }, gr, buf, size, (void **)result);
}
int getspnam_r(const char *name, struct spwd *sp, char *buf, size_t size, struct spwd **result)
{
    return lookup(SHADOW, parse_shadow, (struct query){ .name = name }, sp, buf, size, (void **)result);
}

/* The static variants share one growing buffer per kind of entry. */
struct store {
    char *buf;
    size_t size;
    FILE *f;                            /* of get*ent() */
};
static struct store passwds, groups, shadows;

static int grow(struct store *s)
{
    size_t size = s->size ? s->size * 2 : 1024;
    char *buf = size > 16 << 20 ? NULL : realloc(s->buf, size);
    if (!buf) return 0;
    s->buf = buf, s->size = size;
    return 1;
}
static void *find(struct store *s, const char *path, parser *parse, struct query q, void *out)
{
    void *result = NULL;
    int err;
    if (!s->size && !grow(s)) return NULL;
    while ((err = lookup(path, parse, q, out, s->buf, s->size, &result)) == ERANGE && grow(s)) { }
    if (err) errno = err;
    return result;
}
static void *next(struct store *s, FILE *f, parser *parse, void *out)
{
    struct query any = { .any = 1 };
    if (!s->size && !grow(s)) return NULL;
    for (;;) {
        off_t start = ftello(f);
        int r = next_entry(f, parse, out, s->buf, s->size, &any);
        if (r > 0) return out;
        if (r != -ERANGE || start < 0) {
            if (r) errno = -r;
            return NULL;
        }
        if (!grow(s) || fseeko(f, start, SEEK_SET)) return NULL;
    }
}
static void *iterate(struct store *s, const char *path, parser *parse, void *out)
{
    if (!s->f && !(s->f = fopen(path, "re"))) return NULL;
    return next(s, s->f, parse, out);
}
static void finish(struct store *s)
{
    if (s->f) fclose(s->f);
    s->f = NULL;
}

static struct passwd pw;
struct passwd *getpwnam(const char *name)
{
    return find(&passwds, PASSWD, parse_passwd, (struct query){ .name = name }, &pw);
}
struct passwd *getpwuid(uid_t uid) { return find(&passwds, PASSWD, parse_passwd, (struct query){ .id = uid }, &pw); }
struct passwd *getpwent(void) { return iterate(&passwds, PASSWD, parse_passwd, &pw); }
struct passwd *fgetpwent(FILE *f) { return next(&passwds, f, parse_passwd, &pw); }
void setpwent(void) { finish(&passwds); }
void endpwent(void) { finish(&passwds); }

static struct group gr;
struct group *getgrnam(const char *name)
{
    return find(&groups, GROUP, parse_group, (struct query){ .name = name }, &gr);
}
struct group *getgrgid(gid_t gid) { return find(&groups, GROUP, parse_group, (struct query){ .id = gid }, &gr); }
struct group *getgrent(void) { return iterate(&groups, GROUP, parse_group, &gr); }
struct group *fgetgrent(FILE *f) { return next(&groups, f, parse_group, &gr); }
void setgrent(void) { finish(&groups); }
void endgrent(void) { finish(&groups); }

static struct spwd sp;
struct spwd *getspnam(const char *name)
{
    return find(&shadows, SHADOW, parse_shadow, (struct query){ .name = name }, &sp);
}
struct spwd *getspent(void) { return iterate(&shadows, SHADOW, parse_shadow, &sp); }
struct spwd *fgetspent(FILE *f) { return next(&shadows, f, parse_shadow, &sp); }
void setspent(void) { finish(&shadows); }
void endspent(void) { finish(&shadows); }

/* Writing.  A ':' or a line break inside a field would create other users. */
static int clean(const char *s) { return s && !strpbrk(s, ":\n"); }

int putpwent(const struct passwd *p, FILE *f)
{
    if (!clean(p->pw_name) || !*p->pw_name || !clean(p->pw_passwd) || !clean(p->pw_gecos)
        || !clean(p->pw_dir) || !clean(p->pw_shell)) {
        errno = EINVAL;
        return -1;
    }
    return fprintf(f, "%s:%s:%u:%u:%s:%s:%s\n", p->pw_name, p->pw_passwd, p->pw_uid, p->pw_gid, p->pw_gecos,
                   p->pw_dir, p->pw_shell) < 0 ? -1 : 0;
}
int putspent(const struct spwd *s, FILE *f)
{
    const long v[] = { s->sp_lstchg, s->sp_min, s->sp_max, s->sp_warn, s->sp_inact, s->sp_expire };
    if (!clean(s->sp_namp) || !*s->sp_namp || !clean(s->sp_pwdp)) {
        errno = EINVAL;
        return -1;
    }
    fprintf(f, "%s:%s:", s->sp_namp, s->sp_pwdp);
    for (int i = 0; i < 6; i++) v[i] < 0 ? fputs(":", f) : fprintf(f, "%ld:", v[i]);
    if (s->sp_flag != (unsigned long)-1) fprintf(f, "%lu", s->sp_flag);
    return putc('\n', f) == EOF || ferror(f) ? -1 : 0;
}

int getgrouplist(const char *user, gid_t group, gid_t *list, int *n)
{
    int count = 0, max = *n;
    if (count < max) list[count] = group;
    count++;
    FILE *f = fopen(GROUP, "re");
    struct store s = { 0 };
    struct group g;
    while (f && next(&s, f, parse_group, &g)) {
        if (g.gr_gid == group) continue;
        for (char **m = g.gr_mem; *m; m++)
            if (!strcmp(*m, user)) {
                int seen = 0;
                for (int i = 0; i < count && i < max; i++) seen |= list[i] == g.gr_gid;
                if (seen) break;
                if (count < max) list[count] = g.gr_gid;
                count++;
                break;
            }
    }
    if (f) fclose(f);
    free(s.buf);
    *n = count;
    return count > max ? -1 : count;
}
int initgroups(const char *user, gid_t group)
{
    gid_t list[NGROUPS_MAX];
    int n = NGROUPS_MAX;
    if (getgrouplist(user, group, list, &n) < 0) n = NGROUPS_MAX;
    return setgroups((size_t)n, list);
}
