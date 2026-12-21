/* Deflate (RFC 1951), zlib (RFC 1950) and gzip (RFC 1952) for C and C++.
 * Streaming: input and output may be cut at any byte. */
#ifndef ARCHIVE_DEFLATE_H
#define ARCHIVE_DEFLATE_H

#include <stdbool.h>
#include <stddef.h>
#include <stdint.h>

#ifdef __cplusplus
extern "C" {
#endif

enum arc_format { ARC_RAW, ARC_ZLIB, ARC_GZIP };
enum arc_result {
    ARC_OK = 0,                 /* more input or more room for output is needed */
    ARC_END = 1,                /* the stream is complete */
    ARC_ERROR = -1              /* damaged data, see arc_inflate_error() */
};

/* Start with 0; pass the previous result to continue. */
uint32_t arc_crc32(uint32_t crc, const void *data, size_t size);
/* Start with 1. */
uint32_t arc_adler32(uint32_t adler, const void *data, size_t size);

/* --- Decompression ----------------------------------------------------------
 * The functions advance *in and *out and decrease the counters.  ARC_OK with
 * unused output space means that all input was consumed.  At the end the
 * checksum and length of zlib and gzip streams have been verified. */
typedef struct arc_inflate arc_inflate;
arc_inflate *arc_inflate_new(enum arc_format format);       /* NULL: no memory */
void arc_inflate_free(arc_inflate *s);
int arc_inflate_run(arc_inflate *s, const uint8_t **in, size_t *in_left, uint8_t **out,
                    size_t *out_left);
/* After ARC_END: bytes behind the stream that were already taken from the input
 * (at most 8).  arc_inflate_next() starts another stream (gzip member) with them. */
size_t arc_inflate_pending(const arc_inflate *s);
/* First pending byte, or -1. */
int arc_inflate_peek(const arc_inflate *s);
void arc_inflate_next(arc_inflate *s);
const char *arc_inflate_error(const arc_inflate *s);        /* "" without an error */
uint64_t arc_inflate_total(const arc_inflate *s);           /* bytes of this stream */
/* Original name ("" = none) and time (0 = none) from a gzip header. */
const char *arc_inflate_name(const arc_inflate *s);
uint32_t arc_inflate_mtime(const arc_inflate *s);

/* --- Compression ------------------------------------------------------------
 * level 0 (store) ... 9 (smallest), -1 = default (6).  Call with finish = true
 * once all input was passed, until ARC_END is returned. */
typedef struct arc_deflate arc_deflate;
arc_deflate *arc_deflate_new(enum arc_format format, int level);
void arc_deflate_free(arc_deflate *s);
void arc_deflate_gzip_header(arc_deflate *s, const char *name, uint32_t mtime);
int arc_deflate_run(arc_deflate *s, const uint8_t **in, size_t *in_left, uint8_t **out,
                    size_t *out_left, bool finish);

/* --- Whole buffers ----------------------------------------------------------
 * The result is allocated with malloc() (one extra zero byte follows it).
 * Decompression fails when the result would be larger than limit. */
bool arc_compress(enum arc_format format, int level, const void *data, size_t size,
                  uint8_t **out, size_t *out_size);
bool arc_decompress(enum arc_format format, const void *data, size_t size, size_t limit,
                    uint8_t **out, size_t *out_size);

#ifdef __cplusplus
}
#endif
#endif
