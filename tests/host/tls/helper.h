/* Shared by the TLS and HTTP suites: checks and the Python test servers. */
#pragma once
#include <dirent.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <sys/stat.h>
#include <sys/wait.h>
#include <time.h>
#include <unistd.h>

static int checks, failures;
#define CHECK(condition)                                                                   \
    do {                                                                                   \
        checks++;                                                                          \
        if (!(condition)) {                                                                \
            failures++;                                                                    \
            printf("%s:%d: FAILED: %s\n", __FILE__, __LINE__, #condition);                 \
        }                                                                                  \
    } while (0)

static struct {
    char name[48];
    int port;
} servers[96];
static int nservers, server_stdin = -1;
static pid_t server_pid;
static char test_dir[256];

static inline int port_of(const char *name)
{
    for (int i = 0; i < nservers; i++)
        if (!strcmp(servers[i].name, name)) return servers[i].port;
    printf("no test server called %s\n", name);
    exit(1);
}
static inline void remove_tree(const char *path)
{
    DIR *d = opendir(path);
    for (struct dirent *e; d && (e = readdir(d));) {
        char child[1024];
        if (!strcmp(e->d_name, ".") || !strcmp(e->d_name, "..")) continue;
        snprintf(child, sizeof(child), "%s/%s", path, e->d_name);
        if (unlink(child) < 0) remove_tree(child);
    }
    if (d) closedir(d);
    rmdir(path);
}
/* Starts `script` with a new temporary directory, which also becomes the root
 * of the MiniOS file system (trust store). */
static inline void start_servers(const char *script)
{
    const char *tmp = getenv("TMPDIR");
    int to[2], from[2];
    snprintf(test_dir, sizeof(test_dir), "%s/minios-net-XXXXXX", tmp ? tmp : "/tmp");
    if (!mkdtemp(test_dir) || pipe(to) < 0 || pipe(from) < 0) {
        perror("start_servers");
        exit(1);
    }
    setenv("MINIOS_ROOT", test_dir, 1);
    server_pid = fork();
    if (server_pid == 0) {
        dup2(to[0], 0);
        dup2(from[1], 1);
        for (int fd = 3; fd < 20; fd++) close(fd);
        setenv("PYTHONDONTWRITEBYTECODE", "1", 1);
        execlp("python3", "python3", script, test_dir, (char *)NULL);
        _exit(127);
    }
    close(to[0]);
    close(from[1]);
    server_stdin = to[1];
    FILE *f = fdopen(from[0], "r");
    char name[48];
    while (f && fscanf(f, "%47s", name) == 1 && strcmp(name, "ready") && nservers < 96) {
        snprintf(servers[nservers].name, sizeof(servers[0].name), "%s", name);
        if (fscanf(f, "%d", &servers[nservers++].port) != 1) break;
    }
    if (f) fclose(f);
    if (strcmp(name, "ready")) {
        printf("the test servers did not start\n");
        exit(1);
    }
}
static inline int finish(void)
{
    close(server_stdin);
    if (server_pid) waitpid(server_pid, NULL, 0);
    if (test_dir[0] && !getenv("KEEP")) remove_tree(test_dir);
    printf("%d checks, %d failed\n", checks, failures);
    return failures ? 1 : 0;
}
