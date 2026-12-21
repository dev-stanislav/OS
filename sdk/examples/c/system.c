/* What only MiniOS has, from <minios.h>: accounting data of the kernel,
 * programs started without fork(), memory that processes share. */
#include <errno.h>
#include <minios.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <sys/mman.h>
#include <sys/wait.h>
#include <unistd.h>

#define MIB (1024 * 1024)

static int compare(const void *a, const void *b)
{
    const struct si_proc *x = a, *y = b;
    return x->rss < y->rss ? 1 : x->rss > y->rss ? -1 : x->pid - y->pid;
}

static void show_system(void)
{
    struct si_system system;
    struct si_memory memory;

    if (minios_sysinfo(SYSINFO_SYSTEM, &system, sizeof(system), 0) < 0 ||
        minios_sysinfo(SYSINFO_MEMORY, &memory, sizeof(memory), 0) < 0) {
        fprintf(stderr, "system: %s\n", strerror(errno));
        exit(1);
    }
    printf("%s %s on %s (%s)\n", system.os_name, system.version, system.hostname, system.arch);
    printf("processor: %s, %u MHz, %u CPU\n", system.cpu_brand, system.cpu_mhz, system.ncpu);
    printf("running for %llu s\n", (unsigned long long)(system.uptime_ns / 1000000000));
    printf("memory: %llu MiB, %llu MiB free, %llu MiB in programs\n", (unsigned long long)memory.total / MIB,
           (unsigned long long)memory.free / MIB, (unsigned long long)memory.user / MIB);
}

static void show_processes(int limit)
{
    size_t count;
    struct si_proc *list = minios_sysinfo_list(SYSINFO_PROCS, sizeof(*list), 0, &count);

    if (!list) {
        fprintf(stderr, "system: %s\n", strerror(errno));
        exit(1);
    }
    qsort(list, count, sizeof(*list), compare);
    printf("%zu processes, the largest:\n", count);
    printf("  PID STATE  MEMORY NAME\n");
    for (size_t i = 0; i < count && i < (size_t)limit; i++)
        printf("%5d %5c %5llu K %s%s\n", list[i].pid, list[i].state, (unsigned long long)list[i].rss / 1024,
               list[i].name, list[i].pid == getpid() ? " (this program)" : "");
    free(list);
}

/* Starts this program again.  The child gets the standard descriptors and,
 * as number 3, the memory that both use. */
static int share_with_child(char *program)
{
    int memory = minios_shm_create("example", 4096), status;
    if (memory < 0) return -1;
    char *text = mmap(NULL, 4096, PROT_READ | PROT_WRITE, MAP_SHARED, memory, 0);
    if (text == MAP_FAILED) return -1;
    strcpy(text, "question");

    const struct spawn_fdmap descriptors[] = { { 0, 0 }, { 1, 1 }, { 2, 2 }, { memory, 3 } };
    char *argv[] = { program, "child", NULL };
    const struct spawn_args args = {
        .path = program,
        .argv = argv,
        .envp = environ,
        .fdmap = descriptors,
        .nfdmap = 4,
    };
    pid_t pid = minios_spawn(&args);
    if (pid < 0 || waitpid(pid, &status, 0) != pid) return -1;
    printf("child process: %s, \"%s\"\n", status ? "failed" : "finished", text);
    munmap(text, 4096);
    close(memory);
    return 0;
}

static int child(void)
{
    char *text = mmap(NULL, 4096, PROT_READ | PROT_WRITE, MAP_SHARED, 3, 0);
    if (text == MAP_FAILED || strcmp(text, "question")) return 1;
    strcpy(text, "answer");
    return 0;
}

int main(int argc, char **argv)
{
    if (argc == 2 && !strcmp(argv[1], "child")) return child();
    show_system();
    show_processes(argc > 1 ? atoi(argv[1]) : 5);
    if (!strchr(argv[0], '/')) return 0;    /* found in PATH, the file is unknown */
    if (share_with_child(argv[0])) {
        fprintf(stderr, "system: shared memory: %s\n", strerror(errno));
        return 1;
    }
    return 0;
}
