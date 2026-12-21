#pragma once
#include <signal.h>
#include <stdint.h>
#include <sys/mman.h>
#include <sys/wait.h>
struct spawn_fdmap {
    int32_t parent_fd;
    int32_t child_fd;
};
struct spawn_args {
    const char *path;
    char *const *argv;
    char *const *envp;
    const char *cwd;
    const struct spawn_fdmap *fdmap;
    uint32_t nfdmap;
    uint32_t flags;
    int32_t pgid;
    int32_t nice;
    uint32_t uid, gid;
};
#define SPAWN_SETPGID 0x01
#define SPAWN_SETSID 0x02
#define SPAWN_SETCTTY 0x04
#define SPAWN_SETCRED 0x08
#define SPAWN_SETNICE 0x10
#define SPAWN_DEFSIGNALS 0x20
