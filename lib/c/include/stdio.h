#ifndef _STDIO_H
#define _STDIO_H

#include <stdarg.h>
#include <stddef.h>
#include <minios/fs.h>          /* SEEK_* */
#include <sys/types.h>

#define EOF (-1)
#define BUFSIZ 4096
#define FILENAME_MAX 1024
#define FOPEN_MAX 1000
#define TMP_MAX 238328
#define L_tmpnam 32
#define P_tmpdir "/Temporary"
#define _IOFBF 0
#define _IOLBF 1
#define _IONBF 2

typedef struct __file FILE;
typedef struct { off_t __pos; } fpos_t;

__BEGIN_DECLS
extern FILE *const stdin, *const stdout, *const stderr;
#define stdin stdin
#define stdout stdout
#define stderr stderr

FILE *fopen(const char *__restrict path, const char *__restrict mode);
FILE *fdopen(int fd, const char *mode);
FILE *freopen(const char *__restrict path, const char *__restrict mode, FILE *__restrict f);
int fclose(FILE *f);
int fcloseall(void);
int fflush(FILE *f);
void setbuf(FILE *__restrict f, char *__restrict buf);
void setlinebuf(FILE *f);
int setvbuf(FILE *__restrict f, char *__restrict buf, int mode, size_t size);

int printf(const char *__restrict fmt, ...) __printflike(1, 2);
int fprintf(FILE *__restrict f, const char *__restrict fmt, ...) __printflike(2, 3);
int dprintf(int fd, const char *__restrict fmt, ...) __printflike(2, 3);
int sprintf(char *__restrict s, const char *__restrict fmt, ...) __printflike(2, 3);
int snprintf(char *__restrict s, size_t n, const char *__restrict fmt, ...) __printflike(3, 4);
int asprintf(char **__restrict s, const char *__restrict fmt, ...) __printflike(2, 3);
int vprintf(const char *__restrict fmt, va_list ap) __printflike(1, 0);
int vfprintf(FILE *__restrict f, const char *__restrict fmt, va_list ap) __printflike(2, 0);
int vdprintf(int fd, const char *__restrict fmt, va_list ap) __printflike(2, 0);
int vsprintf(char *__restrict s, const char *__restrict fmt, va_list ap) __printflike(2, 0);
int vsnprintf(char *__restrict s, size_t n, const char *__restrict fmt, va_list ap)
    __printflike(3, 0);
int vasprintf(char **__restrict s, const char *__restrict fmt, va_list ap) __printflike(2, 0);

int scanf(const char *__restrict fmt, ...) __scanflike(1, 2);
int fscanf(FILE *__restrict f, const char *__restrict fmt, ...) __scanflike(2, 3);
int sscanf(const char *__restrict s, const char *__restrict fmt, ...) __scanflike(2, 3);
int vscanf(const char *__restrict fmt, va_list ap) __scanflike(1, 0);
int vfscanf(FILE *__restrict f, const char *__restrict fmt, va_list ap) __scanflike(2, 0);
int vsscanf(const char *__restrict s, const char *__restrict fmt, va_list ap) __scanflike(2, 0);

int fgetc(FILE *f);
int getc(FILE *f);
int getchar(void);
char *fgets(char *__restrict s, int n, FILE *__restrict f);
int fputc(int c, FILE *f);
int putc(int c, FILE *f);
int putchar(int c);
int fputs(const char *__restrict s, FILE *__restrict f);
int puts(const char *s);
int ungetc(int c, FILE *f);
ssize_t getline(char **__restrict line, size_t *__restrict size, FILE *__restrict f);
ssize_t getdelim(char **__restrict line, size_t *__restrict size, int delim,
                 FILE *__restrict f);
size_t fread(void *__restrict buf, size_t size, size_t n, FILE *__restrict f);
size_t fwrite(const void *__restrict buf, size_t size, size_t n, FILE *__restrict f);

int fseek(FILE *f, long offset, int whence);
long ftell(FILE *f);
int fseeko(FILE *f, off_t offset, int whence);
off_t ftello(FILE *f);
void rewind(FILE *f);
int fgetpos(FILE *__restrict f, fpos_t *__restrict pos);
int fsetpos(FILE *f, const fpos_t *pos);

void clearerr(FILE *f);
int feof(FILE *f);
int ferror(FILE *f);
int fileno(FILE *f);
void perror(const char *prefix);

FILE *popen(const char *command, const char *mode);
int pclose(FILE *f);
FILE *tmpfile(void);
char *tmpnam(char *s);
char *ctermid(char *s);
FILE *fmemopen(void *__restrict buf, size_t size, const char *__restrict mode);
FILE *open_memstream(char **buf, size_t *size);
int remove(const char *path);
int rename(const char *from, const char *to);

void flockfile(FILE *f);
int ftrylockfile(FILE *f);
void funlockfile(FILE *f);
int getc_unlocked(FILE *f);
int getchar_unlocked(void);
int putc_unlocked(int c, FILE *f);
int putchar_unlocked(int c);
int fputs_unlocked(const char *__restrict s, FILE *__restrict f);
size_t fread_unlocked(void *__restrict buf, size_t size, size_t n, FILE *__restrict f);
size_t fwrite_unlocked(const void *__restrict buf, size_t size, size_t n,
                       FILE *__restrict f);
int fflush_unlocked(FILE *f);
__END_DECLS

#endif
