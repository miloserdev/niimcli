#include "printer.h"

#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <unistd.h>

#include <sys/select.h>

#include "packet.h"

enum {
    REQ_START_PRINT = 0x01,
    REQ_START_PAGE_PRINT = 0x03,
    REQ_SET_DIMENSION = 0x13,
    REQ_REVERSE_FEED = 0x1E,
    REQ_GET_INFO = 0x40,
    REQ_SET_LABEL_DENSITY = 0x21,
    REQ_SET_LABEL_TYPE = 0x23,
    REQ_GET_PRINT_STATUS = 0xA3,
    REQ_STATUS_DATA = 0xA5,
    REQ_END_PAGE_PRINT = 0xE3,
    REQ_END_PRINT = 0xF3,
    REQ_IMAGE = 0x85,
    RESP_ERROR = 0xDB,
    RESP_UNSUPPORTED = 0x00,
};

static void log_frame(struct printer *p, const char *prefix, const uint8_t *buf,
                      size_t len)
{
    if (!p->verbose)
        return;
    fprintf(stderr, "%s:", prefix);
    for (size_t i = 0; i < len; i++)
        fprintf(stderr, " %02x", buf[i]);
    fputc('\n', stderr);
}

void printer_init(struct printer *p, struct transport *t, int verbose)
{
    p->t = t;
    p->rxlen = 0;
    p->verbose = verbose;
    p->reverse_feed = 0;
}

static int send_packet(struct printer *p, uint8_t type, const uint8_t *data,
                       size_t len, char *err, size_t errsz)
{
    uint8_t frame[PKT_MAX_FRAME];
    size_t n = packet_encode(type, data, len, frame);
    if (n == 0) {
        snprintf(err, errsz, "packet too large (%zu bytes)", len);
        return -1;
    }
    log_frame(p, "send", frame, n);
    if (transport_write_all(p->t, frame, n) != 0) {
        snprintf(err, errsz, "transport write failed");
        return -1;
    }
    return 0;
}

static int extract_packet(struct printer *p, struct packet *pkt)
{
    for (;;) {
        if (p->rxlen < 2)
            return 0;
        if (p->rx[0] != 0x55 || p->rx[1] != 0x55) {
            memmove(p->rx, p->rx + 1, --p->rxlen);
            continue;
        }
        int rc = packet_decode(p->rx, p->rxlen, pkt);
        if (rc == -1)
            return 0;
        if (rc < 0) {
            memmove(p->rx, p->rx + 1, --p->rxlen);
            continue;
        }
        log_frame(p, "recv", p->rx, (size_t)rc);
        memmove(p->rx, p->rx + rc, p->rxlen - (size_t)rc);
        p->rxlen -= (size_t)rc;
        return 1;
    }
}

static int readable_now(struct printer *p)
{
    fd_set fds;
    FD_ZERO(&fds);
    FD_SET(p->t->fd, &fds);
    struct timeval tv = {.tv_sec = 0, .tv_usec = 0};
    return select(p->t->fd + 1, &fds, NULL, NULL, &tv) > 0;
}

static int transceive(struct printer *p, uint8_t req, const uint8_t *data,
                      size_t len, int resp_off, struct packet *resp, char *err,
                      size_t errsz)
{
    if (send_packet(p, req, data, len, err, errsz) != 0)
        return -1;
    uint8_t respcode = (uint8_t)((req + resp_off) & 0xff);

    for (int attempt = 0; attempt < 6; attempt++) {
        if (p->rxlen < PRN_RX_CAP) {
            ssize_t n = transport_read(p->t, p->rx + p->rxlen,
                                       PRN_RX_CAP - p->rxlen);
            if (n > 0)
                p->rxlen += (size_t)n;
            else if (n < 0) {
                snprintf(err, errsz, "transport read failed");
                return -1;
            }
        }
        while (p->rxlen < PRN_RX_CAP && readable_now(p)) {
            ssize_t n = transport_read(p->t, p->rx + p->rxlen,
                                       PRN_RX_CAP - p->rxlen);
            if (n <= 0)
                break;
            p->rxlen += (size_t)n;
        }

        int got = 0;
        struct packet pkt;
        while (extract_packet(p, &pkt)) {
            if (pkt.type == RESP_ERROR) {
                snprintf(err, errsz, "printer reported an error (0xDB)");
                return -1;
            }
            if (pkt.type == RESP_UNSUPPORTED) {
                snprintf(err, errsz, "printer does not support command 0x%02X",
                         req);
                return -1;
            }
            if (pkt.type == respcode) {
                *resp = pkt;
                got = 1;
            }
        }
        if (got)
            return 0;
        usleep(100000);
    }

    snprintf(err, errsz, "timeout waiting for response 0x%02X", respcode);
    return -1;
}

static int command(struct printer *p, uint8_t req, const uint8_t *data, size_t len,
                   int resp_off, struct packet *resp, char *err, size_t errsz)
{
    struct packet pkt;
    return transceive(p, req, data, len, resp_off, resp ? resp : &pkt, err, errsz);
}

int printer_reverse_feed(struct printer *p, char *err, size_t errsz)
{
    /* SetReversePrinterFeed payload captured from the official app */
    static const uint8_t rf[9] = {0x01, 0x00, 0x01, 0x00, 0x00,
                                  0x02, 0xF8, 0x01, 0xF4};
    struct packet resp;
    return command(p, REQ_REVERSE_FEED, rf, sizeof(rf), 1, &resp, err, errsz);
}

struct model_entry {
    int id;
    const char *name;
    int dpi;
    int head;
    enum printer_proto proto;
};

static const struct model_entry MODELS[] = {
    {4096, "B1", 203, 384, PRINTER_PROTO_B1},
    {4097, "B1 Pro", 300, 567, PRINTER_PROTO_V4},
    {4098, "B1 SE", 203, 384, PRINTER_PROTO_B1},
    {768, "B21", 203, 384, PRINTER_PROTO_LEGACY},
    {785, "B21 Pro", 300, 591, PRINTER_PROTO_V4},
    {769, "B21 L2B", 203, 384, PRINTER_PROTO_LEGACY},
    {771, "B21 C2B", 203, 384, PRINTER_PROTO_B1},
    {775, "B21 C2B", 203, 384, PRINTER_PROTO_B1},
    {777, "B21S", 203, 384, PRINTER_PROTO_LEGACY},
    {776, "B21S C2B", 203, 384, PRINTER_PROTO_LEGACY},
    {512, "D11", 203, 96, PRINTER_PROTO_LEGACY},
    {514, "D11S", 203, 96, PRINTER_PROTO_LEGACY},
    {528, "D11_H", 300, 142, PRINTER_PROTO_V4},
    {531, "D11 Pro", 300, 142, PRINTER_PROTO_V4},
    {2304, "D110", 203, 96, PRINTER_PROTO_LEGACY},
    {2305, "D110", 203, 96, PRINTER_PROTO_LEGACY},
    {2320, "D110M", 203, 96, PRINTER_PROTO_B1},
    {3586, "N1", 203, 96, PRINTER_PROTO_B1},
    {2560, "D101", 203, 192, PRINTER_PROTO_B1},
    {4608, "M2-H", 300, 567, PRINTER_PROTO_B1},
    {5120, "C1", 300, 178, PRINTER_PROTO_V4},
    {5121, "EP1C", 300, 178, PRINTER_PROTO_V4},
};

int printer_query_info(struct printer *p, struct printer_info *info, char *err,
                       size_t errsz)
{
    memset(info, 0, sizeof(*info));
    info->model_id = -1;
    info->name = "unknown";
    info->proto = PRINTER_PROTO_LEGACY;

    uint8_t one = 1;
    struct packet resp;
    if (command(p, REQ_STATUS_DATA, &one, 1, 16, &resp, err, errsz) != 0)
        return -1;
    if (resp.len >= 13)
        info->protocol = resp.data[11] * 100 + resp.data[12];

    uint8_t sub = 0x08;
    if (command(p, REQ_GET_INFO, &sub, 1, 8, &resp, err, errsz) != 0)
        return -1;
    int id = -1;
    if (resp.len == 1)
        id = resp.data[0] << 8;
    else if (resp.len >= 2)
        id = (resp.data[0] << 8) | resp.data[1];
    info->model_id = id;

    for (size_t i = 0; i < sizeof(MODELS) / sizeof(MODELS[0]); i++) {
        if (MODELS[i].id == id) {
            info->name = MODELS[i].name;
            info->dpi = MODELS[i].dpi;
            info->printhead = MODELS[i].head;
            info->proto = MODELS[i].proto;
            break;
        }
    }
    return 0;
}

static int send_image_rows(struct printer *p, const uint8_t *bits, int h,
                           size_t stride, int auto_counts, int printhead,
                           char *err, size_t errsz)
{
    uint8_t row[6 + 256];
    size_t chunk = (size_t)(printhead > 0 ? printhead : 384) / 8 / 3;
    int split = auto_counts && chunk > 0 && stride <= chunk * 3;

    for (int y = 0; y < h; y++) {
        const uint8_t *src = bits + (size_t)y * stride;
        row[0] = (uint8_t)(y >> 8);
        row[1] = (uint8_t)y;
        row[2] = 0;
        row[3] = 0;
        row[4] = 0;
        if (auto_counts) {
            if (split) {
                for (size_t i = 0; i < stride; i++) {
                    size_t ci = i / chunk;
                    if (ci > 2)
                        break;
                    row[2 + ci] =
                        (uint8_t)(row[2 + ci] + __builtin_popcount(src[i]));
                }
            } else {
                unsigned total = 0;
                for (size_t i = 0; i < stride; i++)
                    total += (unsigned)__builtin_popcount(src[i]);
                row[2] = 0;
                row[3] = (uint8_t)total;
                row[4] = (uint8_t)(total >> 8);
            }
        }
        row[5] = 1;
        memcpy(row + 6, src, stride);
        if (send_packet(p, REQ_IMAGE, row, 6 + stride, err, errsz) != 0)
            return -1;
    }
    return 0;
}

int printer_print_image(struct printer *p, const struct gray_image *img,
                        int density, enum printer_proto proto, int printhead,
                        char *err, size_t errsz)
{
    if (img->w <= 0 || img->h <= 0 || img->w > 2040) {
        snprintf(err, errsz, "bad image geometry %dx%d", img->w, img->h);
        return -1;
    }
    size_t stride = ((size_t)img->w + 7) / 8;
    if (stride + 6 > PKT_MAX_DATA) {
        snprintf(err, errsz, "image row too wide for one packet");
        return -1;
    }

    uint8_t *bits = malloc(stride * (size_t)img->h);
    if (!bits) {
        snprintf(err, errsz, "out of memory");
        return -1;
    }
    if (image_to_bitmap(img, bits, stride) != 0) {
        free(bits);
        snprintf(err, errsz, "out of memory");
        return -1;
    }

    uint8_t one = 1;
    uint8_t dens = (uint8_t)density;
    if (command(p, REQ_SET_LABEL_DENSITY, &dens, 1, 16, NULL, err, errsz) != 0)
        goto fail;
    if (command(p, REQ_SET_LABEL_TYPE, &one, 1, 16, NULL, err, errsz) != 0)
        goto fail;
    if (p->reverse_feed) {
        char rf_err[256];
        if (printer_reverse_feed(p, rf_err, sizeof(rf_err)) != 0)
            fprintf(stderr, "warning: reverse feed not applied: %s\n", rf_err);
    }

    uint8_t start[9] = {0x00, 0x01, 0x00, 0x00, 0x00, 0x00, 0x00, 0x01, 0x00};
    size_t start_len = 9;
    uint8_t dim[13] = {0};
    size_t dim_len = 13;
    int page_w = proto == PRINTER_PROTO_LEGACY ? img->w : (int)stride * 8;
    dim[0] = (uint8_t)(img->h >> 8);
    dim[1] = (uint8_t)img->h;
    dim[2] = (uint8_t)(page_w >> 8);
    dim[3] = (uint8_t)page_w;
    dim[5] = 1;
    if (proto == PRINTER_PROTO_B1) {
        start_len = 7;
        dim_len = 6;
    } else if (proto == PRINTER_PROTO_LEGACY) {
        start[0] = 0x01;
        start_len = 1;
        dim_len = 4;
    }

    if (command(p, REQ_START_PRINT, start, start_len, 1, NULL, err, errsz) != 0)
        goto fail;
    if (proto == PRINTER_PROTO_V4) {
        /* B1 Pro/B21 Pro want a one-way status packet after PrintStart */
        if (send_packet(p, REQ_GET_PRINT_STATUS, &one, 1, err, errsz) != 0)
            goto fail;
        usleep(30000);
    }
    if (proto != PRINTER_PROTO_V4 &&
        command(p, REQ_START_PAGE_PRINT, &one, 1, 1, NULL, err, errsz) != 0)
        goto fail;
    if (command(p, REQ_SET_DIMENSION, dim, dim_len, 1, NULL, err, errsz) != 0)
        goto fail;

    if (send_image_rows(p, bits, img->h, stride,
                        proto != PRINTER_PROTO_LEGACY, printhead, err,
                        errsz) != 0)
        goto fail;

    if (command(p, REQ_END_PAGE_PRINT, &one, 1, 1, NULL, err, errsz) != 0)
        goto fail;

    if (proto != PRINTER_PROTO_LEGACY) {
        /* printing starts after PageEnd; wait for it via print status */
        for (int attempt = 0; attempt < 150; attempt++) {
            struct packet resp;
            if (command(p, REQ_GET_PRINT_STATUS, &one, 1, 16, &resp, err,
                        errsz) != 0)
                goto fail;
            if (resp.len >= 2 && ((resp.data[0] << 8) | resp.data[1]) >= 1)
                break;
            usleep(300000);
        }
    } else {
        usleep(300000);
    }

    for (int attempt = 0; attempt < 10; attempt++) {
        struct packet resp;
        if (command(p, REQ_END_PRINT, &one, 1, 1, &resp, err, errsz) != 0)
            goto fail;
        if (resp.len > 0 && resp.data[0] != 0) {
            free(bits);
            return 0;
        }
        usleep(100000);
    }

    snprintf(err, errsz, "printer did not finish the page");
fail:
    free(bits);
    return -1;
}
