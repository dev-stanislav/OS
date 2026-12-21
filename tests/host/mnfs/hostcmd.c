/* C library side of the filesystem tests; includes no kernel headers. */
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <sys/stat.h>
#include <sys/wait.h>
#include <unistd.h>

int host_command(const char *command)
{
    fflush(stdout);
    int status = system(command);
    return WIFEXITED(status) ? WEXITSTATUS(status) : 255;
}
void *host_load(const char *path, size_t *size)
{
    FILE *f = fopen(path, "rb");
    if (!f) return NULL;
    fseek(f, 0, SEEK_END);
    *size = (size_t)ftell(f);
    rewind(f);
    void *data = malloc(*size + 1);
    if (data && fread(data, 1, *size, f) != *size) {
        free(data);
        data = NULL;
    }
    fclose(f);
    return data;
}
void host_unload(void *data) { free(data); }
int host_save(const char *path, const void *data, size_t size)
{
    FILE *f = fopen(path, "wb");
    if (!f) return -1;
    size_t n = fwrite(data, 1, size, f);
    return fclose(f) || n != size ? -1 : 0;
}

static char directory[200];
static void clean_up(void)
{
    char command[260];
    snprintf(command, sizeof(command), "rm -rf '%s'", directory);
    if (system(command)) perror("rm");
}
const char *host_tmp(const char *name)
{
    static char paths[8][300];
    static int next;
    if (!directory[0]) {
        snprintf(directory, sizeof(directory), "build/host/tmp-%d", (int)getpid());
        mkdir(directory, 0700);
        atexit(clean_up);
    }
    char *path = paths[next++ % 8];
    snprintf(path, sizeof(paths[0]), "%s/%s", directory, name);
    return path;
}
