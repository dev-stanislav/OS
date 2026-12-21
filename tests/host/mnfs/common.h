#pragma once
#include "../kshim.h"
#include "testfs.h"
#include "../../../kernel/fs/mnfs/mnfs.h"

#include <kernel/ktest.h>
#include <kernel/log.h>
#include <kernel/mm.h>
#include <kernel/mnfs.h>
#include <kernel/string.h>

/* An empty volume made by tools/mnfs.py; kept for later calls. */
const u8 *empty_volume(u32 mb, const char *options, size_t *size);
/* tools/mnfs.py fsck on the current contents of the disk. */
int fsck_disk(struct disk *d);
int fsck_image(const void *data, size_t size);
struct disk *fresh_disk(u32 mb, const char *options);
void fill(u8 *buf, size_t n, u32 seed);         /* recognisable contents */
