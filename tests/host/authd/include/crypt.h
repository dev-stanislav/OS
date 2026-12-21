/* The part of lib/c/include/crypt.h that authd uses. */
#pragma once
#ifdef __cplusplus
extern "C" {
#endif
#define CRYPT_OUTPUT_SIZE 256
char *crypt_r(const char *key, const char *setting, char out[CRYPT_OUTPUT_SIZE]);
char *crypt_gensalt(const char *prefix, unsigned long count, char out[CRYPT_OUTPUT_SIZE]);
int crypt_verify(const char *key, const char *hash);
#ifdef __cplusplus
}
#endif
