/* Host variant: the C library's types plus the MiniOS additions. */
#pragma once
#include <dirent.h>
#include <fcntl.h>
#include <poll.h>
#include <stdint.h>
#include <sys/file.h>
#include <sys/mount.h>
#include <sys/stat.h>
#include <sys/uio.h>
#include <unistd.h>
#define MINIOS_NAME_MAX 255
#define MINIOS_PATH_MAX 1024
#define FSW_CREATE 0x01
#define FSW_DELETE 0x02
#define FSW_MODIFY 0x04
#define FSW_ATTRIB 0x08
#define FSW_RENAME 0x10
#define FSW_OVERFLOW 0x8000
struct fs_event {
    uint32_t mask;
    uint32_t name_len;
    char name[256];
};
