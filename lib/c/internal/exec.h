#ifndef LIBC_EXEC_H
#define LIBC_EXEC_H

/* Calls attempt() for each PATH candidate until it returns something other
 * than ENOENT, ENOTDIR or EACCES; returns that error (0 = success). */
int __search_path(const char *file, int (*attempt)(const char *path, void *ctx), void *ctx);
/* {"sh", path, argv[1]...}; free() it. */
char **__script_argv(const char *path, char *const argv[]);

#endif
