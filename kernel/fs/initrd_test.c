/* ustar unpacking: a correct archive, and damaged ones. */
#include "test_util.h"

#include <kernel/log.h>

static u8 *tar;
static size_t tar_size;
#define TAR_MAX 32768

static void field(size_t at, const char *text) { memcpy(tar + tar_size + at, text, strlen(text)); }
static void sum(size_t at)
{
    u32 total = 0;
    char text[8];
    memset(tar + at + 148, ' ', 8);
    for (int i = 0; i < 512; i++) total += tar[at + i];
    snprintf(text, sizeof(text), "%06o", total);
    memcpy(tar + at + 148, text, 7);
}
static void entry(char type, const char *prefix, const char *name, const char *link,
                  const char *mode, const char *data)
{
    char size[12];
    size_t n = data ? strlen(data) : 0;
    memset(tar + tar_size, 0, 512);
    field(0, name);
    field(100, mode);
    field(108, "0000012");      /* uid 10 */
    field(116, "0000024");      /* gid 20 */
    snprintf(size, sizeof(size), "%011o", (unsigned)n);
    field(124, size);
    field(136, "00000001750");  /* 1000 s */
    tar[tar_size + 156] = (u8)type;
    if (link) field(157, link);
    field(257, "ustar");
    memcpy(tar + tar_size + 263, "00", 2);
    field(345, prefix);
    sum(tar_size);
    tar_size += 512;
    if (n) {
        memset(tar + tar_size, 0, ALIGN_UP(n, 512));
        memcpy(tar + tar_size, data, n);
        tar_size += ALIGN_UP(n, 512);
    }
}
static void begin(void)
{
    if (!tar) tar = kmalloc(TAR_MAX);
    memset(tar, 0, TAR_MAX);
    tar_size = 0;
}

/* initrd_unpack() writes below "/", so the names here start with kt/. */
KTEST(initrd_unpack)
{
    struct stat st;
    KEXPECT_EQ(kt_enter(), 0);
    begin();
    entry('5', "", "./kt/dir/", NULL, "0000750", NULL);
    entry('0', "", "/kt/dir/file", NULL, "0004644", "hello");
    entry('0', "kt/some/long/prefix", "name", NULL, "0000600", "prefixed");
    entry('2', "", "kt/link", "dir/file", "0000777", NULL);
    entry('1', "", "kt/hard", "kt/dir/file", "0000644", NULL);
    entry('6', "", "kt/fifo", NULL, "0000620", NULL);
    entry('3', "", "kt/device", NULL, "0000620", NULL); /* skipped */
    entry(0, "", "kt/empty", NULL, "0000644", NULL);
    KEXPECT_EQ(initrd_unpack(tar, tar_size + 1024), 0);
    KEXPECT_EQ(initrd_unpack(tar, tar_size), 0 - EEXIST);       /* hard link exists */
    KEXPECT(!strcmp(kt_read("link"), "hello"));
    KEXPECT(!strcmp(kt_read("some/long/prefix/name"), "prefixed"));
    KEXPECT_EQ(kt_stat("dir", &st), 0);
    KEXPECT(st.st_mode == (S_IFDIR | 0750) && st.st_uid == 10 && st.st_gid == 20);
    KEXPECT_EQ(kt_stat("hard", &st), 0);
    KEXPECT(st.st_mode == (S_IFREG | 04644) && st.st_nlink == 2 && st.st_size == 5);
    KEXPECT_EQ(st.st_mtim.tv_sec, 1000);
    KEXPECT_EQ(kt_stat("link", &st), 0);
    KEXPECT(S_ISLNK(st.st_mode) && st.st_uid == 10);
    KEXPECT_EQ(kt_stat("fifo", &st), 0);
    KEXPECT(S_ISFIFO(st.st_mode));
    KEXPECT_EQ(kt_stat("device", &st), -ENOENT);
    KEXPECT_EQ(kt_leave(), 0);
}
KTEST(initrd_hostile)
{
    KEXPECT_EQ(kt_enter(), 0);
    log_set_console_level(LOG_PANIC);   /* the errors below are wanted */
    begin();
    entry('0', "", "kt/../../etc", NULL, "0000644", "x");
    KEXPECT_EQ(initrd_unpack(tar, tar_size), -EINVAL);
    begin();
    entry('1', "", "kt/x", "../y", "0000644", NULL);
    KEXPECT_EQ(initrd_unpack(tar, tar_size), -EINVAL);
    begin();
    entry('0', "", "kt/f", NULL, "0000644", "data");
    KEXPECT_EQ(initrd_unpack(tar, 512), -EINVAL);       /* contents missing */
    tar[0] ^= 1;
    KEXPECT_EQ(initrd_unpack(tar, tar_size), -EINVAL);  /* checksum */
    begin();
    entry('0', "", "kt/f", NULL, "0000644", NULL);
    memcpy(tar + 124, "77777777777", 11);
    sum(0);
    KEXPECT_EQ(initrd_unpack(tar, tar_size), -EINVAL);  /* 8 GiB */
    memset(tar + 124, 0xff, 12);
    sum(0);
    KEXPECT_EQ(initrd_unpack(tar, tar_size), -EINVAL);  /* base-256 */
    KEXPECT_EQ(initrd_unpack(tar, 100), 0);             /* no header at all */
    /* Any corruption that keeps the checksum right: must return, not crash. */
    u32 seed = 1;
    for (int round = 0; round < 300; round++) {
        begin();
        entry('5', "", "kt/d", NULL, "0000755", NULL);
        size_t at = tar_size;
        entry('0', "kt", "d/file", NULL, "0000644", "contents");
        for (int i = 0; i < 6; i++) {
            seed = seed * 1103515245u + 12345u;
            u32 pos = (seed >> 8) % 512;
            if (pos < 16 || pos >= 345) continue;       /* stay below kt/ */
            tar[at + pos] = (u8)(seed >> 24);
        }
        sum(at);
        initrd_unpack(tar, tar_size);
        cond_resched();
    }
    log_set_console_level(LOG_WARN);
    kfree(tar);
    tar = NULL;
    KEXPECT_EQ(kt_leave(), 0);
}
