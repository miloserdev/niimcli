#ifndef NIIM_PACKET_H
#define NIIM_PACKET_H

#include <stddef.h>
#include <stdint.h>

#define PKT_MAX_DATA 255
#define PKT_MAX_FRAME (PKT_MAX_DATA + 7)

struct packet {
    uint8_t type;
    uint8_t len;
    uint8_t data[PKT_MAX_DATA];
};

/* Encodes a frame: 55 55 <type> <len> <data...> <xor> AA AA. Returns frame size. */
size_t packet_encode(uint8_t type, const uint8_t *data, size_t len, uint8_t *out);

/*
 * Decodes one frame from the start of buf. Returns frame size on success,
 * -1 if more data is needed, -2 if the frame is invalid.
 */
int packet_decode(const uint8_t *buf, size_t buflen, struct packet *pkt);

#endif
