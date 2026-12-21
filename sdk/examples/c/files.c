/* Files and directories: makes a directory with some files, reads them, lists
 * them and removes everything again. */
#include <dirent.h>
#include <errno.h>
#include <fcntl.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <sys/stat.h>
#include <unistd.h>

static void fail(const char *what)
{
    fprintf(stderr, "files: %s: %s\n", what, strerror(errno));
    exit(1);
}

static void write_text(const char *name, int lines)
{
    FILE *file = fopen(name, "w");
    if (!file) fail(name);
    for (int i = 1; i <= lines; i++) fprintf(file, "%s, line %d\n", name, i);
    if (fclose(file)) fail(name);           /* also reports a full disk */
}

static int compare(const void *a, const void *b) { return strcmp(*(char *const *)a, *(char *const *)b); }

/* Prints the names, types and sizes of the files, sorted. */
static void list(const char *directory)
{
    char *names[100];
    int count = 0;
    struct dirent *entry;
    DIR *dir = opendir(directory);

    if (!dir) fail(directory);
    while ((entry = readdir(dir)) && count < 100)
        if (strcmp(entry->d_name, ".") && strcmp(entry->d_name, "..")) names[count++] = strdup(entry->d_name);
    closedir(dir);
    qsort(names, count, sizeof(*names), compare);
    for (int i = 0; i < count; i++) {
        struct stat info;
        if (lstat(names[i], &info)) fail(names[i]);
        printf("  %-12s %s %ld\n", names[i], S_ISDIR(info.st_mode) ? "directory" : S_ISLNK(info.st_mode) ? "link" : "file",
               S_ISREG(info.st_mode) ? (long)info.st_size : 0L);
        free(names[i]);
    }
}

int main(void)
{
    char directory[] = "/Temporary/files-XXXXXX", line[80], target[80];
    FILE *file;
    int fd;
    ssize_t length;

    if (!mkdtemp(directory) || chdir(directory)) fail(directory);
    write_text("one.txt", 3);
    write_text("two.txt", 100);
    if (mkdir("inside", 0755)) fail("inside");
    if (symlink("one.txt", "link")) fail("link");
    if (rename("two.txt", "three.txt")) fail("two.txt");
    printf("files:\n");
    list(".");

    file = fopen("link", "r+");             /* standard input and output */
    if (!file) fail("link");
    while (fgets(line, sizeof(line), file)) printf("%s", line);
    fseek(file, 0, SEEK_SET);
    fputs("ONE", file);
    fseek(file, -7, SEEK_END);
    printf("position %ld, rest: ", ftell(file));
    while (fgets(line, sizeof(line), file)) printf("%s", line);
    fclose(file);

    fd = open("one.txt", O_RDWR | O_APPEND); /* system calls */
    if (fd < 0) fail("one.txt");
    if (write(fd, "appended\n", 9) != 9) fail("write");
    if (lseek(fd, 0, SEEK_SET)) fail("lseek");
    length = read(fd, line, 7);
    printf("%.*s\n", (int)length, line);
    close(fd);
    length = readlink("link", target, sizeof(target) - 1);
    target[length < 0 ? 0 : length] = 0;
    printf("link to %s\n", target);

    if (!fopen("missing.txt", "r")) printf("missing.txt: %s\n", strerror(errno));
    if (rmdir("inside") || unlink("link") || unlink("one.txt") || unlink("three.txt")) fail("remove");
    list(".");
    if (chdir("/") || rmdir(directory)) fail(directory);
    printf("removed\n");
    return 0;
}
