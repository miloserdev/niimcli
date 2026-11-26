#ifndef NIIM_INFLATE_H
#define NIIM_INFLATE_H

#include <stddef.h>
#include <stdint.h>

/*
 * Decompresses a zlib stream (RFC 1950 / DEFLATE, RFC 1951).
 * On success returns 0 and stores a malloc'ed buffer in *out / *outlen.
 * On failure returns a negative error code.
 */
int zlib_inflate(const uint8_t *in, size_t inlen, uint8_t **out, size_t *outlen);

#endif
