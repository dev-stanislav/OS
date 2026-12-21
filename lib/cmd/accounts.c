/* passwd, group and shadow below /System/Config, passwords, switching user. */
#include <cmd.h>
#include <dirent.h>
#include <errno.h>
#include <fcntl.h>
#include <grp.h>
#include <signal.h>
#include <stdlib.h>
#include <string.h>
#include <sys/file.h>
#include <termios.h>
#include <time.h>
#include <unistd.h>

const char *cmd_config_dir = "/System/Config";

static char *config_path(const char *file)
{
    return cmd_join(cmd_config_dir, file);
}

FILE *cmd_config_open(const char *file)
{
    char *path = config_path(file);
    FILE *f = fopen(path, "re");
    free(path);
    return f;
}

/* Splits "a:b:c" in place; missing fields become "". */
static void split(char *line, char **field, int count)
{
    for (int i = 0; i < count; i++) {
        field[i] = line;
        line += strcspn(line, ":");
        if (*line) *line++ = 0;
    }
}

static bool copy_field(char *out, size_t size, const char *in)
{
    if (strlen(in) >= size) return false;
    strcpy(out, in);
    return true;
}

/* One record line without the newline; over-long lines are skipped whole. */
static bool read_record(FILE *f, char *line, size_t size)
{
    while (fgets(line, (int)size, f)) {
        size_t n = strlen(line);
        if (n && line[n - 1] == '\n') line[--n] = 0;
        else if (n == size - 1) {
            int c;
            while ((c = getc(f)) != EOF && c != '\n') {}
            continue;
        }
        if (n && line[0] != '#') return true;
    }
    return false;
}

bool cmd_user_next(FILE *f, struct cmd_user *u)
{
    char line[600], *field[7];
    long long uid, gid;
    while (read_record(f, line, sizeof(line))) {
        split(line, field, 7);
        /* A damaged line must never turn into uid 0. */
        if (!field[0][0] || !cmd_number(field[2], 0, 0xfffffffeLL, &uid) ||
            !cmd_number(field[3], 0, 0xfffffffeLL, &gid)) continue;
        u->uid = (uid_t)uid;
        u->gid = (gid_t)gid;
        field[4][strcspn(field[4], ",")] = 0;
        if (copy_field(u->name, sizeof(u->name), field[0]) &&
            copy_field(u->full_name, sizeof(u->full_name), field[4]) &&
            copy_field(u->home, sizeof(u->home), field[5]) &&
            copy_field(u->shell, sizeof(u->shell), field[6])) return true;
    }
    return false;
}

bool cmd_group_next(FILE *f, struct cmd_group *g)
{
    char line[700], *field[4];
    long long gid;
    while (read_record(f, line, sizeof(line))) {
        split(line, field, 4);
        if (!field[0][0] || !cmd_number(field[2], 0, 0xfffffffeLL, &gid)) continue;
        g->gid = (gid_t)gid;
        if (copy_field(g->name, sizeof(g->name), field[0]) &&
            copy_field(g->members, sizeof(g->members), field[3])) return true;
    }
    return false;
}

static bool find_user(const char *name, uid_t uid, struct cmd_user *u)
{
    FILE *f = cmd_config_open("passwd");
    bool found = false;
    if (!f) return false;
    while (!found && cmd_user_next(f, u)) found = name ? !strcmp(u->name, name) : u->uid == uid;
    fclose(f);
    return found;
}

static bool find_group(const char *name, gid_t gid, struct cmd_group *g)
{
    FILE *f = cmd_config_open("group");
    bool found = false;
    if (!f) return false;
    while (!found && cmd_group_next(f, g)) found = name ? !strcmp(g->name, name) : g->gid == gid;
    fclose(f);
    return found;
}

bool cmd_user_find(const char *name, struct cmd_user *u) { return find_user(name, 0, u); }
bool cmd_user_by_id(uid_t uid, struct cmd_user *u) { return find_user(NULL, uid, u); }
bool cmd_group_find(const char *name, struct cmd_group *g) { return find_group(name, 0, g); }
bool cmd_group_by_id(gid_t gid, struct cmd_group *g) { return find_group(NULL, gid, g); }

bool cmd_member_of(const struct cmd_group *g, const char *user)
{
    size_t n = strlen(user);
    for (const char *p = g->members; *p;) {
        size_t len = strcspn(p, ",");
        if (len == n && !memcmp(p, user, n)) return true;
        p += len + (p[len] == ',');
    }
    return false;
}

struct id_name {
    struct id_name *next;
    unsigned id;
    char name[CMD_NAME_MAX + 1];
};

static const char *cached_name(struct id_name **cache, unsigned id, bool user)
{
    for (struct id_name *e = *cache; e; e = e->next)
        if (e->id == id) return e->name;
    struct id_name *e = cmd_alloc(sizeof(*e));
    struct cmd_user u;
    struct cmd_group g;
    e->id = id;
    if (user && cmd_user_by_id(id, &u)) strcpy(e->name, u.name);
    else if (!user && cmd_group_by_id(id, &g)) strcpy(e->name, g.name);
    else snprintf(e->name, sizeof(e->name), "%u", id);
    e->next = *cache;
    *cache = e;
    return e->name;
}

const char *cmd_uid_name(uid_t uid)
{
    static struct id_name *cache;
    return cached_name(&cache, uid, true);
}

const char *cmd_gid_name(gid_t gid)
{
    static struct id_name *cache;
    return cached_name(&cache, gid, false);
}

int cmd_groups_of(const struct cmd_user *u, gid_t *out, int max)
{
    int n = 0;
    struct cmd_group g;
    FILE *f = cmd_config_open("group");
    if (max > 0) out[n++] = u->gid;
    if (!f) return n;
    while (n < max && cmd_group_next(f, &g))
        if (g.gid != u->gid && cmd_member_of(&g, u->name)) out[n++] = g.gid;
    fclose(f);
    return n;
}

bool cmd_is_wheel(uid_t uid)
{
    struct cmd_user u;
    gid_t groups[64];
    if (uid == 0) return true;
    if (!cmd_user_by_id(uid, &u)) return false;
    for (int n = cmd_groups_of(&u, groups, 64); n-- > 0;)
        if (groups[n] == 0) return true;
    return false;
}

bool cmd_valid_account_name(const char *name)
{
    size_t n = strlen(name);
    if (!n || n > CMD_NAME_MAX || name[0] == '-') return false;
    if (name[0] >= '0' && name[0] <= '9') return false;
    return strspn(name, "abcdefghijklmnopqrstuvwxyzABCDEFGHIJKLMNOPQRSTUVWXYZ0123456789_-.") == n;
}

/* --- editing ------------------------------------------------------------------- */
static bool has_key(const char *line, const char *key)
{
    size_t n = strlen(key);
    return !strncmp(line, key, n) && line[n] == ':';
}

bool cmd_config_record(const char *file, const char *key, char *out, size_t size)
{
    FILE *f = cmd_config_open(file);
    bool found = false;
    if (!f) return false;
    while (!found && read_record(f, out, size)) found = has_key(out, key);
    fclose(f);
    return found;
}

bool cmd_config_update(const char *file, const char *key, const char *line)
{
    if (line && strchr(line, '\n')) return errno = EINVAL, false;
    char *path = config_path(file), *lock_path = config_path(".accounts.lock");
    struct cbuf temp = {0}, text = {0}, old = {0};
    struct stat st;
    bool ok = false, done = false;
    FILE *in = NULL;
    int out = -1, error;
    int lock = open(lock_path, O_RDWR | O_CREAT | O_CLOEXEC, 0600);
    if (lock < 0 || flock(lock, LOCK_EX)) goto end;
    cbuf_printf(&temp, "%s.new", path);
    if (!(in = fopen(path, "re")) || fstat(fileno(in), &st)) goto end;
    while (cmd_getline(in, &old, NULL)) {
        if (!has_key(old.s, key)) {
            cbuf_printf(&text, "%s\n", old.s);
        } else if (line && !done) {
            cbuf_printf(&text, "%s\n", line);
            done = true;
        }
    }
    if (ferror(in)) goto end;
    if (line && !done) cbuf_printf(&text, "%s\n", line);
    /* Written beside the original and renamed: a crash leaves one of the two
     * complete files, never a half-written account database. */
    unlink(temp.s);
    out = open(temp.s, O_WRONLY | O_CREAT | O_EXCL | O_CLOEXEC, 0600);
    if (out < 0) goto end;
    ok = cmd_write_all(out, text.n ? text.s : "", text.n) &&
         !fchown(out, st.st_uid, st.st_gid) && !fchmod(out, st.st_mode & 0777) &&
         !fsync(out) && !rename(temp.s, path);
end:
    error = errno;
    if (out >= 0) close(out);
    if (!ok && out >= 0) unlink(temp.s);
    if (in) fclose(in);
    if (lock >= 0) close(lock);
    if (text.s) memset(text.s, 0, text.cap);
    cbuf_free(&temp);
    cbuf_free(&text);
    cbuf_free(&old);
    free(path);
    free(lock_path);
    errno = error;
    return ok;
}

/* --- passwords -------------------------------------------------------------------- */
enum { ROUNDS = 20000, MAX_ROUNDS = 1000000, SALT = 16 };
static const char digits64[] = "ABCDEFGHIJKLMNOPQRSTUVWXYZabcdefghijklmnopqrstuvwxyz0123456789./";

static void encode64(const uint8_t *in, size_t n, char *out)
{
    for (size_t i = 0; i < n; i += 3) {
        uint32_t v = in[i] << 16 | (i + 1 < n ? in[i + 1] << 8 : 0) | (i + 2 < n ? in[i + 2] : 0);
        size_t chars = n - i >= 3 ? 4 : n - i + 1;
        for (size_t c = 0; c < chars; c++) *out++ = digits64[v >> (18 - 6 * c) & 63];
    }
    *out = 0;
}

static int decode64(const char *in, size_t len, uint8_t *out, size_t size)
{
    uint32_t v = 0;
    size_t n = 0, bits = 0;
    for (size_t i = 0; i < len; i++) {
        const char *d = in[i] == '+' ? digits64 + 62 : in[i] ? strchr(digits64, in[i]) : NULL;
        if (!d) return -1;
        v = v << 6 | (uint32_t)(d - digits64);
        bits += 6;
        if (bits >= 8) {
            if (n >= size) return -1;
            bits -= 8;
            out[n++] = (uint8_t)(v >> bits);
        }
    }
    return (int)n;
}

bool cmd_password_hash(const char *password, char *out, size_t size)
{
    uint8_t salt[SALT], hash[32];
    char salt_text[32], hash_text[64];
    int fd = open("/dev/urandom", O_RDONLY | O_CLOEXEC);
    bool ok = fd >= 0 && read(fd, salt, sizeof(salt)) == sizeof(salt);
    if (fd >= 0) close(fd);
    if (!ok) return false;
    cmd_pbkdf2_sha256(password, strlen(password), salt, sizeof(salt), ROUNDS, hash, sizeof(hash));
    encode64(salt, sizeof(salt), salt_text);
    encode64(hash, sizeof(hash), hash_text);
    return (size_t)snprintf(out, size, "$pbkdf2-sha256$%d$%s$%s", ROUNDS, salt_text, hash_text) < size;
}

bool cmd_password_matches(const char *password, const char *hash)
{
    static const char prefix[] = "$pbkdf2-sha256$";
    uint8_t salt[64], want[32], got[32];
    if (strncmp(hash, prefix, sizeof(prefix) - 1)) return false;
    char *end;
    long rounds = strtol(hash + sizeof(prefix) - 1, &end, 10);
    if (rounds < 1 || rounds > MAX_ROUNDS || *end != '$') return false;
    const char *salt_text = end + 1, *hash_text = strchr(salt_text, '$');
    if (!hash_text) return false;
    int salt_len = decode64(salt_text, hash_text - salt_text, salt, sizeof(salt));
    hash_text++;
    if (salt_len < 0 || decode64(hash_text, strcspn(hash_text, "="), want, sizeof(want)) != 32) return false;
    cmd_pbkdf2_sha256(password, strlen(password), salt, salt_len, (unsigned)rounds, got, 32);
    uint8_t difference = 0;             /* constant time comparison */
    for (int i = 0; i < 32; i++) difference |= got[i] ^ want[i];
    return !difference;
}

bool cmd_password_check(const char *user, const char *password)
{
    char line[600], *field[2];
    if (!cmd_config_record("shadow", user, line, sizeof(line))) {
        /* Take as long as for a real account, so names cannot be probed. */
        uint8_t waste[32];
        cmd_pbkdf2_sha256(password, strlen(password), "none", 4, ROUNDS, waste, 32);
        return false;
    }
    split(line, field, 2);
    return cmd_password_matches(password, field[1]);
}

bool cmd_password_set(const char *user, const char *password)
{
    char line[600], hash[200], updated[900];
    const char *rest = ":0:99999:7:::";
    if (!cmd_password_hash(password, hash, sizeof(hash))) return false;
    if (cmd_config_record("shadow", user, line, sizeof(line))) {
        char *p = strchr(line, ':');
        if (p) p = strchr(p + 1, ':');          /* after the old hash */
        if (p) p = strchr(p + 1, ':');          /* after the day of change */
        if (p) rest = p;
    }
    snprintf(updated, sizeof(updated), "%s:%s:%lld%s", user, hash, (long long)time(NULL) / 86400, rest);
    return cmd_config_update("shadow", user, updated);
}

bool cmd_read_password(const char *prompt, char *out, size_t size)
{
    int fd = open("/dev/tty", O_RDWR | O_CLOEXEC);
    int in = fd >= 0 ? fd : 0;
    struct termios old, quiet;
    bool tty = !tcgetattr(in, &old), ok = false;
    size_t n = 0;
    if (tty) {
        quiet = old;
        /* Signals are read as bytes: dying here would leave echo off. */
        quiet.c_lflag &= ~(tcflag_t)(ECHO | ISIG);
        tcsetattr(in, TCSAFLUSH, &quiet);
        fflush(stdout);
        cmd_write_all(fd >= 0 ? fd : 2, prompt, strlen(prompt));
    }
    for (;;) {
        char c;
        ssize_t got = read(in, &c, 1);
        if (got < 0 && errno == EINTR) continue;
        if (got <= 0) {
            ok = n > 0;
            break;
        }
        if (tty && c == 3) break;
        if (c == '\n' || c == '\r') {
            ok = true;
            break;
        }
        if (n + 1 < size) out[n++] = c;
    }
    out[n] = 0;
    if (tty) {
        cmd_write_all(fd >= 0 ? fd : 2, "\n", 1);
        tcsetattr(in, TCSANOW, &old);
    }
    if (fd >= 0) close(fd);
    return ok;
}

bool cmd_become(const struct cmd_user *u, bool clean_environment)
{
    gid_t groups[64];
    int n = cmd_groups_of(u, groups, 64);
    /* Order matters: after setuid() the other two are no longer allowed. */
    if (setgroups(n, groups) || setgid(u->gid) || setuid(u->uid)) return false;
    if (clean_environment) {
        const char *term = getenv("TERM"), *tz = getenv("TZ"), *lang = getenv("LANG");
        char *keep[3] = {term ? cmd_strdup(term) : NULL, tz ? cmd_strdup(tz) : NULL,
                         lang ? cmd_strdup(lang) : NULL};
        static const char *const names[3] = {"TERM", "TZ", "LANG"};
        clearenv();
        for (int i = 0; i < 3; i++)
            if (keep[i]) setenv(names[i], keep[i], 1);
        setenv("PATH", "/System/Commands:/Library/Commands", 1);
    }
    setenv("USER", u->name, 1);
    setenv("LOGNAME", u->name, 1);
    setenv("HOME", u->home[0] ? u->home : "/", 1);
    setenv("SHELL", u->shell[0] ? u->shell : "/System/Commands/sh", 1);
    return true;
}

static int give_away(const struct cmd_entry *e, void *context)
{
    const struct cmd_user *u = context;
    if (lchown(e->path, u->uid, u->gid)) cmd_err("%s", e->path);
    return CMD_WALK_NEXT;
}

bool cmd_create_home(const struct cmd_user *u, const char *home)
{
    static const char *const folders[] = {
        "Desktop", "Documents", "Downloads", "Pictures", "Music", "Library",
    };
    struct stat st;
    if (!lstat(home, &st)) return true;
    char *skel = config_path("skel"), *parent = cmd_strdup(home), *slash = strrchr(parent, '/');
    bool ok = true;
    if (slash && slash != parent) *slash = 0, ok = cmd_mkdirs(parent, 0755);
    /* Private until it is complete and belongs to the user. */
    ok = ok && !mkdir(home, 0700);
    struct cmd_copy how = {.recursive = true, .force = true, .no_deref = true};
    DIR *d = ok ? opendir(skel) : NULL;
    for (struct dirent *e; d && (e = readdir(d));) {
        if (!strcmp(e->d_name, ".") || !strcmp(e->d_name, "..")) continue;
        char *from = cmd_join(skel, e->d_name), *to = cmd_join(home, e->d_name);
        ok = cmd_copy(from, to, &how) && ok;
        free(from);
        free(to);
    }
    if (d) closedir(d);
    for (size_t i = 0; ok && i < CMD_COUNT(folders); i++) {
        char *path = cmd_join(home, folders[i]);
        ok = !mkdir(path, 0755) || errno == EEXIST;
        free(path);
    }
    if (ok) cmd_walk(home, 0, give_away, (void *)(uintptr_t)u);
    free(skel);
    free(parent);
    return ok;
}
