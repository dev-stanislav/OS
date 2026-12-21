/* Recognising an MNFS volume without mounting it (root=auto, installer). */
#pragma once

#include <kernel/types.h>

struct block_device;
/* True for a valid MNFS 2 superblock; copies the label (may be NULL). */
bool mnfs_probe(struct block_device *bd, char *label, size_t size);
