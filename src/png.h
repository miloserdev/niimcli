#ifndef NIIM_PNG_H
#define NIIM_PNG_H

#include <stddef.h>
#include <stdint.h>

#include "image.h"

/* Decodes a PNG file image (non-interlaced) to 8-bit grayscale. */
int png_decode(const uint8_t *data, size_t len, struct gray_image *img,
               char *err, size_t errsz);

#endif
