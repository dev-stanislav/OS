/* mount - attach filesystems to the directory tree. */
#include <cmd.h>
#include <errno.h>
#include <minios.h>
#include <stdlib.h>
#include <string.h>

static const char help[] =
    "Usage: mount                              list what is mounted\n"
    "       mount [-t TYPE] [-r] [-o OPTIONS] SOURCE DIRECTORY\n"
    "       mount -o remount,OPTIONS DIRECTORY change the options\n"
    "       mount DIRECTORY | -a               entries of /System/Config/fstab\n"
    "Attach a filesystem to a directory.\n\n"
    "Types: mnfs, fat32, tmpfs, devfs; without -t the kernel looks at the data.\n"
    "Options: ro, rw, nosuid, nodev, noexec, bind, and those of the filesystem.\n";

static void print_flags(uint32_t flags)
{
    printf("%s", flags & MS_RDONLY ? "ro" : "rw");
    if (flags & MS_NOSUID) printf(",nosuid");
    if (flags & MS_NODEV) printf(",nodev");
    if (flags & MS_NOEXEC) printf(",noexec");
}

static bool attach(const char *source, const char *target, const char *type, const char *options, uint32_t flags)
{
    struct cbuf rest = {0};
    cbuf_reset(&rest);
    cmd_mount_options(options, &flags, &rest);
    char *path = realpath(target, NULL);
    bool ok = path && !minios_mount(source, path, type, flags, rest.s);
    if (!ok) cmd_err("%s", path && errno == EINVAL ? source : target);
    cbuf_free(&rest);
    free(path);
    return ok;
}

int main(int argc, char **argv)
{
    int c;
    bool everything = false;
    uint32_t flags = 0;
    const char *type = "";
    struct cbuf options = {0};
    size_t n = 0;
    cmd_init(argc, argv, help);
    cbuf_reset(&options);
    while ((c = cmd_getopt(argc, argv, "t:ro:a", "types:t read-only:r options:o all:a")) != -1) {
        if (c == 't') type = cmd_optarg;
        if (c == 'r') flags |= MS_RDONLY;
        if (c == 'o') cbuf_printf(&options, "%s%s", options.n ? "," : "", cmd_optarg);
        if (c == 'a') everything = true;
    }
    char **arg = argv + cmd_optind;
    int count = argc - cmd_optind;
    if (count > 2 || (everything && count)) cmd_usage("too many arguments");
    struct si_mount *m = minios_sysinfo_list(SYSINFO_MOUNTS, sizeof(*m), 0, &n);
    if (!m) cmd_die(1, "no information about filesystems");
    if (!count && !everything) {
        for (size_t i = 0; i < n; i++) {
            printf("%s on %s type %s (", m[i].source, m[i].target, m[i].fstype);
            print_flags(m[i].flags);
            printf(")%s%s%s\n", m[i].label[0] ? " [" : "", m[i].label, m[i].label[0] ? "]" : "");
        }
        return cmd_finish();
    }
    if (count == 2) {
        attach(arg[0], arg[1], type, options.s, flags);
        return cmd_finish();
    }
    uint32_t wanted = flags;
    struct cbuf rest = {0};
    cbuf_reset(&rest);
    cmd_mount_options(options.s, &wanted, &rest);
    if (count && (wanted & MS_REMOUNT)) {
        char *path = realpath(arg[0], NULL);
        for (size_t i = 0; i < n && path; i++) {
            if (strcmp(m[i].target, path)) continue;
            /* What is not mentioned stays as it is. */
            flags |= m[i].flags;
            attach(m[i].source, m[i].target, m[i].fstype, options.s, flags);
            return cmd_finish();
        }
        cmd_diex(1, "%s is not a mount point", arg[0]);
    }
    struct cmd_fstab e;
    FILE *f = cmd_config_open("fstab");
    bool found = false;
    while (f && cmd_fstab_next(f, &e)) {
        if (count ? strcmp(e.target, arg[0]) && strcmp(e.source, arg[0]) : strstr(e.options, "noauto") != NULL) continue;
        bool mounted = false;
        for (size_t i = 0; i < n; i++) mounted = mounted || !strcmp(m[i].target, e.target);
        found = true;
        if (mounted && count) cmd_errx("%s is already mounted", e.target);
        if (!mounted) attach(e.source, e.target, e.fstype, e.options, flags);
    }
    if (f) fclose(f);
    if (count && !found) cmd_diex(1, "%s is not in fstab", arg[0]);
    return cmd_finish();
}
