#ifndef NIIM_PRINTER_H
#define NIIM_PRINTER_H

#include <stddef.h>
#include <stdint.h>

#include "image.h"
#include "transport.h"

#define PRN_RX_CAP 4096

enum printer_proto {
    PRINTER_PROTO_LEGACY = 0, /* B21/D11/D110 flow */
    PRINTER_PROTO_B1,         /* B1-style: 7-byte start, PageStart, 6-byte size */
    PRINTER_PROTO_V4,         /* B1 Pro/B21 Pro: 9-byte start, 13-byte size */
};

struct printer_info {
    int model_id;
    const char *name;
    int dpi;
    int printhead;
    int protocol;
    enum printer_proto proto;
};

struct printer {
    struct transport *t;
    uint8_t rx[PRN_RX_CAP];
    size_t rxlen;
    int verbose;
    int reverse_feed;
};

void printer_init(struct printer *p, struct transport *t, int verbose);

/* Queries the connected printer for its model and protocol version. */
int printer_query_info(struct printer *p, struct printer_info *info, char *err,
                       size_t errsz);

int printer_print_image(struct printer *p, const struct gray_image *img,
                        int density, enum printer_proto proto, int printhead,
                        char *err, size_t errsz);

/* Sends SetReversePrinterFeed (0x1E). Experimental, semantics undocumented. */
int printer_reverse_feed(struct printer *p, char *err, size_t errsz);

#endif
