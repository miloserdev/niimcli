#ifndef NIIM_IMAGE_H
#define NIIM_IMAGE_H

#include <stddef.h>
#include <stdint.h>

struct gray_image {
    int w, h;
    uint8_t *px;
};

/* Loads PNG or binary PNM (P4/P5/P6) and converts to 8-bit grayscale. */
int image_load_file(const char *path, struct gray_image *img, char *err, size_t errsz);
void image_free(struct gray_image *img);

/* Rotates clockwise in place (expand). degrees must be 0, 90, 180 or 270. */
int image_rotate_cw(struct gray_image *img, int degrees);

/* Resizes in place, averaging source pixels by area (good for downscaling). */
int image_resize(struct gray_image *img, int new_w, int new_h);

/*
 * Inverts the image, applies Pillow-compatible Floyd-Steinberg dithering and
 * packs rows MSB-first. bit == 1 means a printed (black) dot.
 * stride must be at least (w + 7) / 8.
 */
int image_to_bitmap(const struct gray_image *img, uint8_t *bits, size_t stride);

#endif
