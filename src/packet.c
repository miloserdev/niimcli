#include "packet.h"

#include <string.h>

size_t packet_encode(uint8_t type, const uint8_t *data, size_t len, uint8_t *out)
{
    if (len > PKT_MAX_DATA)
        return 0;
    size_t n = 0;
    out[n++] = 0x55;
    out[n++] = 0x55;
    out[n++] = type;
    out[n++] = (uint8_t)len;
    uint8_t xor_ = type ^ (uint8_t)len;
    for (size_t i = 0; i < len; i++) {
        out[n++] = data[i];
        xor_ ^= data[i];
    }
    out[n++] = xor_;
    out[n++] = 0xAA;
    out[n++] = 0xAA;
    return n;
}

int packet_decode(const uint8_t *buf, size_t buflen, struct packet *pkt)
{
    if (buflen < 4)
        return -1;
    if (buf[0] != 0x55 || buf[1] != 0x55)
        return -2;
    size_t frame = (size_t)buf[3] + 7;
    if (buflen < frame)
        return -1;
    if (buf[frame - 2] != 0xAA || buf[frame - 1] != 0xAA)
        return -2;

    uint8_t xor_ = buf[2] ^ buf[3];
    for (size_t i = 0; i < buf[3]; i++)
        xor_ ^= buf[4 + i];
    if (xor_ != buf[4 + buf[3]])
        return -2;

    pkt->type = buf[2];
    pkt->len = buf[3];
    memcpy(pkt->data, buf + 4, pkt->len);
    return (int)frame;
}
