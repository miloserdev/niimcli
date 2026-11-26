#include "png.h"

#include <stdio.h>
#include <stdlib.h>
#include <string.h>

#include "inflate.h"

static uint32_t rd32(const uint8_t *p)
{
    return ((uint32_t)p[0] << 24) | ((uint32_t)p[1] << 16) |
           ((uint32_t)p[2] << 8) | p[3];
}

static uint32_t crc_table[256];
static int crc_ready;

static void crc_init(void)
{
    for (uint32_t n = 0; n < 256; n++) {
        uint32_t c = n;
        for (int k = 0; k < 8; k++)
            c = (c & 1) ? 0xedb88320u ^ (c >> 1) : c >> 1;
        crc_table[n] = c;
    }
    crc_ready = 1;
}

static uint32_t crc32_update(uint32_t crc, const uint8_t *buf, size_t len)
{
    if (!crc_ready)
        crc_init();
    crc = ~crc;
    for (size_t i = 0; i < len; i++)
        crc = crc_table[(crc ^ buf[i]) & 0xff] ^ (crc >> 8);
    return ~crc;
}

/* Pillow/ITU-R 601-2 fixed point luma, matches Image.convert("L") byte for byte */
#define LUMA(r, g, b) (((int)(r) * 19595 + (int)(g) * 38470 + (int)(b) * 7471 + 0x8000) >> 16)

/* Alpha is composited onto white paper. */
static int over_white(int g, int a)
{
    if (a >= 255)
        return g;
    if (a <= 0)
        return 255;
    return (g * a + 255 * (255 - a) + 127) / 255;
}

static int paeth(int a, int b, int c)
{
    int p = a + b - c;
    int pa = p > a ? p - a : a - p;
    int pb = p > b ? p - b : b - p;
    int pc = p > c ? p - c : c - p;
    if (pa <= pb && pa <= pc)
        return a;
    if (pb <= pc)
        return b;
    return c;
}

static int unfilter(uint8_t *raw, int h, size_t rowbytes, int bpp, char *err,
                    size_t errsz)
{
    for (int y = 0; y < h; y++) {
        uint8_t *line = raw + (size_t)y * (rowbytes + 1);
        uint8_t ft = line[0];
        uint8_t *cur = line + 1;
        uint8_t *prev = y > 0 ? raw + (size_t)(y - 1) * (rowbytes + 1) + 1 : NULL;

        switch (ft) {
        case 0:
            break;
        case 1:
            for (size_t i = (size_t)bpp; i < rowbytes; i++)
                cur[i] = (uint8_t)(cur[i] + cur[i - bpp]);
            break;
        case 2:
            if (prev)
                for (size_t i = 0; i < rowbytes; i++)
                    cur[i] = (uint8_t)(cur[i] + prev[i]);
            break;
        case 3:
            for (size_t i = 0; i < rowbytes; i++) {
                int left = i >= (size_t)bpp ? cur[i - bpp] : 0;
                int up = prev ? prev[i] : 0;
                cur[i] = (uint8_t)(cur[i] + ((left + up) >> 1));
            }
            break;
        case 4:
            for (size_t i = 0; i < rowbytes; i++) {
                int left = i >= (size_t)bpp ? cur[i - bpp] : 0;
                int up = prev ? prev[i] : 0;
                int ul = (prev && i >= (size_t)bpp) ? prev[i - bpp] : 0;
                cur[i] = (uint8_t)(cur[i] + paeth(left, up, ul));
            }
            break;
        default:
            snprintf(err, errsz, "bad PNG filter type %u on row %d", ft, y);
            return -1;
        }
    }
    return 0;
}

static uint8_t sample8(const uint8_t *row, int idx, int depth)
{
    if (depth == 8)
        return row[idx];
    if (depth == 16)
        return row[idx * 2];
    int bit = idx * depth;
    int shift = 8 - depth - (bit & 7);
    return (uint8_t)((row[bit >> 3] >> shift) & ((1 << depth) - 1));
}

static int append_idat(uint8_t **buf, size_t *len, size_t *cap, const uint8_t *data,
                       size_t n)
{
    if (*len + n > *cap) {
        size_t newcap = *cap ? *cap : 8192;
        while (newcap < *len + n)
            newcap *= 2;
        uint8_t *p = realloc(*buf, newcap);
        if (!p)
            return -1;
        *buf = p;
        *cap = newcap;
    }
    memcpy(*buf + *len, data, n);
    *len += n;
    return 0;
}

int png_decode(const uint8_t *data, size_t len, struct gray_image *img,
               char *err, size_t errsz)
{
    static const uint8_t sig[8] = {0x89, 'P', 'N', 'G', '\r', '\n', 0x1a, '\n'};
    if (len < 8 || memcmp(data, sig, 8) != 0) {
        snprintf(err, errsz, "not a PNG file");
        return -1;
    }

    int w = -1, h = -1, depth = 0, ctype = -1;
    uint8_t palette[256 * 3];
    uint8_t trns[256];
    int pal_len = 0, trns_len = 0;
    uint8_t *idat = NULL;
    size_t idat_len = 0, idat_cap = 0;

    size_t pos = 8;
    while (pos + 12 <= len) {
        uint32_t clen = rd32(data + pos);
        const uint8_t *type = data + pos + 4;
        if (clen > len - pos - 12) {
            snprintf(err, errsz, "truncated PNG chunk");
            goto fail;
        }
        const uint8_t *chunk = data + pos + 8;
        uint32_t crc = crc32_update(0, type, (size_t)clen + 4);
        if (crc != rd32(chunk + clen)) {
            snprintf(err, errsz, "bad CRC in PNG chunk %.4s", (const char *)type);
            goto fail;
        }

        if (memcmp(type, "IHDR", 4) == 0) {
            if (clen != 13) {
                snprintf(err, errsz, "bad IHDR");
                goto fail;
            }
            w = (int)rd32(chunk);
            h = (int)rd32(chunk + 4);
            depth = chunk[8];
            ctype = chunk[9];
            int compression = chunk[10];
            int filter = chunk[11];
            int interlace = chunk[12];
            if (w <= 0 || h <= 0 || w > (1 << 20) || h > (1 << 20)) {
                snprintf(err, errsz, "unsupported PNG dimensions %dx%d", w, h);
                goto fail;
            }
            if (depth != 1 && depth != 2 && depth != 4 && depth != 8 && depth != 16) {
                snprintf(err, errsz, "unsupported PNG bit depth %d", depth);
                goto fail;
            }
            if (ctype != 0 && ctype != 2 && ctype != 3 && ctype != 4 && ctype != 6) {
                snprintf(err, errsz, "unsupported PNG color type %d", ctype);
                goto fail;
            }
            if (compression != 0 || filter != 0) {
                snprintf(err, errsz, "unsupported PNG compression/filter method");
                goto fail;
            }
            if (interlace != 0) {
                snprintf(err, errsz, "interlaced PNG is not supported");
                goto fail;
            }
            if (ctype != 3 && depth < 8 && ctype != 0) {
                snprintf(err, errsz, "invalid bit depth for color type");
                goto fail;
            }
        } else if (memcmp(type, "PLTE", 4) == 0) {
            if (clen > 256 * 3 || clen % 3 != 0) {
                snprintf(err, errsz, "bad PLTE chunk");
                goto fail;
            }
            memcpy(palette, chunk, clen);
            pal_len = (int)(clen / 3);
        } else if (memcmp(type, "tRNS", 4) == 0) {
            if (ctype == 3) {
                trns_len = clen > 256 ? 256 : (int)clen;
                memcpy(trns, chunk, trns_len);
            }
        } else if (memcmp(type, "IDAT", 4) == 0) {
            if (append_idat(&idat, &idat_len, &idat_cap, chunk, clen) != 0) {
                snprintf(err, errsz, "out of memory");
                goto fail;
            }
        } else if (memcmp(type, "IEND", 4) == 0) {
            pos += 12;
            break;
        } else if (!(type[0] & 0x20)) {
            snprintf(err, errsz, "unsupported critical PNG chunk %.4s",
                     (const char *)type);
            goto fail;
        }
        pos += (size_t)clen + 12;
    }

    if (w < 0 || ctype < 0) {
        snprintf(err, errsz, "missing IHDR");
        goto fail;
    }
    if (ctype == 3 && pal_len == 0) {
        snprintf(err, errsz, "palette PNG without PLTE");
        goto fail;
    }
    if (idat_len == 0) {
        snprintf(err, errsz, "no IDAT data");
        goto fail;
    }

    int channels = ctype == 0 ? 1 : ctype == 2 ? 3 : ctype == 3 ? 1 : ctype == 4 ? 2 : 4;
    size_t rowbytes = ((size_t)w * (size_t)channels * (size_t)depth + 7) / 8;
    int bpp = (channels * depth + 7) / 8;
    if (bpp < 1)
        bpp = 1;
    size_t expected = (rowbytes + 1) * (size_t)h;

    uint8_t *raw = NULL;
    size_t raw_len = 0;
    int rc = zlib_inflate(idat, idat_len, &raw, &raw_len);
    if (rc != 0) {
        snprintf(err, errsz, "PNG zlib decompression failed (%d)", rc);
        goto fail;
    }
    if (raw_len < expected) {
        snprintf(err, errsz, "PNG data too short (%zu < %zu)", raw_len, expected);
        free(raw);
        goto fail;
    }
    if (unfilter(raw, h, rowbytes, bpp, err, errsz) != 0) {
        free(raw);
        goto fail;
    }

    size_t npix = (size_t)(uint32_t)w * (size_t)(uint32_t)h;
    uint8_t *px = malloc(npix);
    if (!px) {
        free(raw);
        snprintf(err, errsz, "out of memory");
        goto fail;
    }

    int maxval = (1 << (depth < 8 ? depth : 8)) - 1;
    for (int y = 0; y < h; y++) {
        const uint8_t *row = raw + (size_t)y * (rowbytes + 1) + 1;
        uint8_t *out = px + (size_t)y * (size_t)w;
        for (int x = 0; x < w; x++) {
            int g;
            switch (ctype) {
            case 0: {
                int v = sample8(row, x, depth);
                if (depth < 8)
                    v = v * 255 / maxval;
                g = v;
                break;
            }
            case 2:
                g = LUMA(sample8(row, x * 3, depth), sample8(row, x * 3 + 1, depth),
                         sample8(row, x * 3 + 2, depth));
                break;
            case 3: {
                int idx = sample8(row, x, depth);
                if (idx >= pal_len)
                    idx = 0;
                g = LUMA(palette[idx * 3], palette[idx * 3 + 1], palette[idx * 3 + 2]);
                if (idx < trns_len)
                    g = over_white(g, trns[idx]);
                break;
            }
            case 4: {
                int v = sample8(row, x * 2, depth);
                int a = sample8(row, x * 2 + 1, depth);
                g = over_white(v, a);
                break;
            }
            default:
                g = LUMA(sample8(row, x * 4, depth), sample8(row, x * 4 + 1, depth),
                         sample8(row, x * 4 + 2, depth));
                g = over_white(g, sample8(row, x * 4 + 3, depth));
                break;
            }
            out[x] = (uint8_t)g;
        }
    }

    free(raw);
    free(idat);
    img->w = w;
    img->h = h;
    img->px = px;
    return 0;

fail:
    free(idat);
    return -1;
}
