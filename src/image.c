#include "image.h"

#include <ctype.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

#include "png.h"

#define LUMA(r, g, b) (((int)(r) * 19595 + (int)(g) * 38470 + (int)(b) * 7471 + 0x8000) >> 16)

struct pnm {
    const uint8_t *p;
    size_t n;
    size_t pos;
};

static int pnm_skip(struct pnm *s)
{
    for (;;) {
        while (s->pos < s->n && isspace(s->p[s->pos]))
            s->pos++;
        if (s->pos < s->n && s->p[s->pos] == '#') {
            while (s->pos < s->n && s->p[s->pos] != '\n')
                s->pos++;
            continue;
        }
        return 0;
    }
}

static int pnm_uint(struct pnm *s, long *out)
{
    pnm_skip(s);
    if (s->pos >= s->n || !isdigit(s->p[s->pos]))
        return -1;
    long v = 0;
    while (s->pos < s->n && isdigit(s->p[s->pos])) {
        v = v * 10 + (s->p[s->pos] - '0');
        if (v > 100000000L)
            return -1;
        s->pos++;
    }
    *out = v;
    return 0;
}

static int pnm_decode(const uint8_t *data, size_t len, struct gray_image *img,
                      char *err, size_t errsz)
{
    struct pnm s = {data, len, 0};
    if (len < 2 || data[0] != 'P')
        return -1;
    int kind = data[1] - '0';
    if (kind != 4 && kind != 5 && kind != 6) {
        snprintf(err, errsz, "unsupported PNM type P%d", kind);
        return -1;
    }
    s.pos = 2;

    long w, h, maxval = 255;
    if (pnm_uint(&s, &w) != 0 || pnm_uint(&s, &h) != 0 ||
        (kind != 4 && pnm_uint(&s, &maxval) != 0)) {
        snprintf(err, errsz, "bad PNM header");
        return -1;
    }
    if (w <= 0 || h <= 0 || w > (1 << 20) || h > (1 << 20) || maxval < 1 ||
        maxval > 255) {
        snprintf(err, errsz, "unsupported PNM geometry");
        return -1;
    }
    if (s.pos >= s.n || !isspace(s.p[s.pos])) {
        snprintf(err, errsz, "bad PNM header");
        return -1;
    }
    s.pos++;

    size_t rowbytes = kind == 4 ? ((size_t)w + 7) / 8
                                : (size_t)w * (kind == 6 ? 3 : 1);
    size_t need = rowbytes * (size_t)h;
    if (s.n - s.pos < need) {
        snprintf(err, errsz, "truncated PNM data");
        return -1;
    }

    uint8_t *px = malloc((size_t)w * (size_t)h);
    if (!px) {
        snprintf(err, errsz, "out of memory");
        return -1;
    }
    const uint8_t *src = s.p + s.pos;
    for (long y = 0; y < h; y++) {
        const uint8_t *row = src + (size_t)y * rowbytes;
        uint8_t *out = px + (size_t)y * (size_t)w;
        for (long x = 0; x < w; x++) {
            int g;
            if (kind == 4) {
                int bit = (row[x >> 3] >> (7 - (x & 7))) & 1;
                g = bit ? 0 : 255;
            } else if (kind == 5) {
                g = (int)row[x] * 255 / maxval;
            } else {
                g = LUMA(row[x * 3], row[x * 3 + 1], row[x * 3 + 2]);
            }
            out[x] = (uint8_t)g;
        }
    }
    img->w = (int)w;
    img->h = (int)h;
    img->px = px;
    return 0;
}

int image_load_file(const char *path, struct gray_image *img, char *err,
                    size_t errsz)
{
    FILE *f = fopen(path, "rb");
    if (!f) {
        snprintf(err, errsz, "cannot open %s", path);
        return -1;
    }
    if (fseek(f, 0, SEEK_END) != 0) {
        fclose(f);
        snprintf(err, errsz, "cannot read %s", path);
        return -1;
    }
    long sz = ftell(f);
    rewind(f);
    if (sz <= 0) {
        fclose(f);
        snprintf(err, errsz, "%s is empty", path);
        return -1;
    }
    uint8_t *buf = malloc((size_t)sz);
    if (!buf) {
        fclose(f);
        snprintf(err, errsz, "out of memory");
        return -1;
    }
    size_t got = fread(buf, 1, (size_t)sz, f);
    fclose(f);
    if (got != (size_t)sz) {
        free(buf);
        snprintf(err, errsz, "cannot read %s", path);
        return -1;
    }

    static const uint8_t png_sig[8] = {0x89, 'P', 'N', 'G', '\r', '\n', 0x1a, '\n'};
    int rc;
    if ((size_t)sz >= 8 && memcmp(buf, png_sig, 8) == 0) {
        rc = png_decode(buf, (size_t)sz, img, err, errsz);
    } else if (sz >= 2 && buf[0] == 'P' && buf[1] >= '1' && buf[1] <= '6') {
        rc = pnm_decode(buf, (size_t)sz, img, err, errsz);
    } else {
        snprintf(err, errsz, "unsupported image format (use PNG or PNM)");
        rc = -1;
    }
    free(buf);
    return rc;
}

void image_free(struct gray_image *img)
{
    free(img->px);
    img->px = NULL;
    img->w = img->h = 0;
}

int image_rotate_cw(struct gray_image *img, int degrees)
{
    if (degrees == 0)
        return 0;
    if (degrees != 90 && degrees != 180 && degrees != 270)
        return -1;

    int w = img->w, h = img->h;
    uint8_t *out = malloc((size_t)w * (size_t)h);
    if (!out)
        return -1;

    int dw = degrees == 180 ? w : h;
    int dh = degrees == 180 ? h : w;
    for (int dy = 0; dy < dh; dy++) {
        uint8_t *orow = out + (size_t)dy * dw;
        for (int dx = 0; dx < dw; dx++) {
            int sx, sy;
            if (degrees == 90) {
                sx = dy;
                sy = h - 1 - dx;
            } else if (degrees == 180) {
                sx = w - 1 - dx;
                sy = h - 1 - dy;
            } else {
                sx = w - 1 - dy;
                sy = dx;
            }
            orow[dx] = img->px[(size_t)sy * w + sx];
        }
    }
    free(img->px);
    img->px = out;
    img->w = dw;
    img->h = dh;
    return 0;
}

static void resample_window(int src, int dst, int d, int *i0, int *i1,
                            double *center, double *fs)
{
    double scale = (double)src / (double)dst;
    *fs = scale < 1.0 ? 1.0 : scale;
    *center = ((double)d + 0.5) * scale;
    double support = 0.5 * (*fs);
    int a = (int)(*center - support + 0.5);
    if (a < 0)
        a = 0;
    int b = (int)(*center + support + 0.5);
    if (b > src)
        b = src;
    *i0 = a;
    *i1 = b;
}

static double box_weight(int i, double center, double fs)
{
    double arg = ((double)i - center + 0.5) / fs;
    return (arg > -0.5 && arg <= 0.5) ? 1.0 : 0.0;
}

int image_resize(struct gray_image *img, int nw, int nh)
{
    if (nw <= 0 || nh <= 0)
        return -1;
    if (nw == img->w && nh == img->h)
        return 0;

    int sw = img->w, sh = img->h;
    uint8_t *tmp = malloc((size_t)nw * (size_t)sh);
    if (!tmp)
        return -1;

    for (int y = 0; y < sh; y++) {
        const uint8_t *s = img->px + (size_t)y * sw;
        uint8_t *d = tmp + (size_t)y * nw;
        for (int x = 0; x < nw; x++) {
            int i0, i1;
            double center, fs;
            resample_window(sw, nw, x, &i0, &i1, &center, &fs);
            double sum = 0, wsum = 0;
            for (int i = i0; i < i1; i++) {
                double w = box_weight(i, center, fs);
                if (w > 0) {
                    sum += (double)s[i] * w;
                    wsum += w;
                }
            }
            int v = wsum > 0 ? (int)(sum / wsum + 0.5) : 0;
            d[x] = (uint8_t)(v > 255 ? 255 : v);
        }
    }

    uint8_t *out = malloc((size_t)nw * (size_t)nh);
    double *acc = malloc((size_t)nw * sizeof(double));
    if (!out || !acc) {
        free(tmp);
        free(out);
        free(acc);
        return -1;
    }

    for (int y = 0; y < nh; y++) {
        int i0, i1;
        double center, fs;
        resample_window(sh, nh, y, &i0, &i1, &center, &fs);
        memset(acc, 0, (size_t)nw * sizeof(double));
        double wsum = 0;
        for (int i = i0; i < i1; i++) {
            double w = box_weight(i, center, fs);
            if (w <= 0)
                continue;
            const uint8_t *s = tmp + (size_t)i * nw;
            for (int x = 0; x < nw; x++)
                acc[x] += (double)s[x] * w;
            wsum += w;
        }
        uint8_t *d = out + (size_t)y * nw;
        for (int x = 0; x < nw; x++) {
            int v = wsum > 0 ? (int)(acc[x] / wsum + 0.5) : 0;
            d[x] = (uint8_t)(v > 255 ? 255 : v);
        }
    }

    free(tmp);
    free(acc);
    free(img->px);
    img->px = out;
    img->w = nw;
    img->h = nh;
    return 0;
}

int image_to_bitmap(const struct gray_image *img, uint8_t *bits, size_t stride)
{
    int w = img->w, h = img->h;
    int *errors = calloc((size_t)w + 1, sizeof(int));
    if (!errors)
        return -1;

    for (int y = 0; y < h; y++) {
        uint8_t *orow = bits + (size_t)y * stride;
        memset(orow, 0, stride);
        const uint8_t *in = img->px + (size_t)y * w;
        int l = 0, l0 = 0, l1 = 0;

        for (int x = 0; x < w; x++) {
            l = (255 - in[x]) + (l + errors[x + 1]) / 16;
            if (l < 0)
                l = 0;
            else if (l > 255)
                l = 255;
            int out = l > 128 ? 255 : 0;
            if (out)
                orow[x >> 3] |= (uint8_t)(0x80u >> (x & 7));
            l -= out;
            int l2 = l;
            int d2 = l + l;
            l += d2;
            errors[x] = l + l0;
            l += d2;
            l0 = l + l1;
            l1 = l2;
            l += d2;
        }
        errors[w] = l0;
    }

    free(errors);
    return 0;
}
