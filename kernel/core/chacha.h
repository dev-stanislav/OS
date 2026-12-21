#pragma once

#include <kernel/types.h>

/* One 64-byte key stream block; key and nonce as little-endian words. */
void chacha20_block(const u32 key[8], u32 counter, const u32 nonce[3], u8 out[64]);
