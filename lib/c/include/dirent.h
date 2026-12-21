#ifndef _DIRENT_H
#define _DIRENT_H

#include <minios/fs.h>
#include <sys/types.h>

struct dirent {
    ino_t d_ino;
    off_t d_off;
    uint16_t d_reclen;
    uint8_t d_type;             /* DT_* */
    char d_name[MINIOS_NAME_MAX + 1];
};
#define d_fileno d_ino
#define _D_EXACT_NAMLEN(d) strlen((d)->d_name)
#define DTTOIF(type) ((type) << 12)

typedef struct __dirstream DIR;

__BEGIN_DECLS
DIR *opendir(const char *path);
DIR *fdopendir(int fd);
struct dirent *readdir(DIR *dir);
int readdir_r(DIR *__restrict dir, struct dirent *__restrict entry,
              struct dirent **__restrict result);
int closedir(DIR *dir);
void rewinddir(DIR *dir);
long telldir(DIR *dir);
void seekdir(DIR *dir, long pos);
int dirfd(DIR *dir);
int alphasort(const struct dirent **a, const struct dirent **b);
int versionsort(const struct dirent **a, const struct dirent **b);
int scandir(const char *path, struct dirent ***list,
            int (*filter)(const struct dirent *),
            int (*compare)(const struct dirent **, const struct dirent **));
__END_DECLS

#endif
