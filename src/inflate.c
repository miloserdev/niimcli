#include "inflate.h"

#include <stdlib.h>
#include <string.h>

#define MAXBITS 15
#define MAX_OUT (512u * 1024u * 1024u)

struct bits {
    const uint8_t *in;
    size_t len;
    size_t pos;
    uint32_t buf;
    int cnt;
    int err;
};

struct outbuf {
    uint8_t *buf;
    size_t len;
    size_t cap;
};

struct huffman {
    short count[16];
    short symbol[288];
};

struct state {
    struct bits b;
    struct outbuf out;
};

static void br_init(struct bits *b, const uint8_t *in, size_t len)
{
    memset(b, 0, sizeof(*b));
    b->in = in;
    b->len = len;
}

static void br_align(struct bits *b)
{
    b->buf = 0;
    b->cnt = 0;
}

static int br_bits(struct bits *b, int need)
{
    while (b->cnt < need) {
        if (b->pos >= b->len) {
            b->err = 1;
            return 0;
        }
        b->buf |= (uint32_t)b->in[b->pos++] << b->cnt;
        b->cnt += 8;
    }
    int val = (int)(b->buf & ((1u << need) - 1));
    b->buf >>= need;
    b->cnt -= need;
    return val;
}

static int out_grow(struct outbuf *o, size_t need)
{
    if (o->cap >= need)
        return 0;
    if (need > MAX_OUT)
        return -1;
    size_t cap = o->cap ? o->cap : 4096;
    while (cap < need) {
        if (cap > MAX_OUT / 2)
            cap = MAX_OUT;
        else
            cap *= 2;
        if (cap < need && cap == MAX_OUT)
            return -1;
    }
    uint8_t *p = realloc(o->buf, cap);
    if (!p)
        return -1;
    o->buf = p;
    o->cap = cap;
    return 0;
}

static int out_put(struct outbuf *o, uint8_t byte)
{
    if (out_grow(o, o->len + 1) != 0)
        return -1;
    o->buf[o->len++] = byte;
    return 0;
}

static int out_copy(struct outbuf *o, size_t dist, size_t len)
{
    if (dist == 0 || dist > o->len)
        return -1;
    if (out_grow(o, o->len + len) != 0)
        return -1;
    size_t src = o->len - dist;
    for (size_t i = 0; i < len; i++)
        o->buf[o->len++] = o->buf[src + i];
    return 0;
}

static int construct(struct huffman *h, const short *length, int n)
{
    for (int len = 0; len <= MAXBITS; len++)
        h->count[len] = 0;
    for (int sym = 0; sym < n; sym++)
        h->count[length[sym]]++;
    if (h->count[0] == n)
        return 0;

    int left = 1;
    for (int len = 1; len <= MAXBITS; len++) {
        left <<= 1;
        left -= h->count[len];
        if (left < 0)
            return left;
    }

    short offs[MAXBITS + 1];
    offs[1] = 0;
    for (int len = 1; len < MAXBITS; len++)
        offs[len + 1] = offs[len] + h->count[len];
    for (int sym = 0; sym < n; sym++)
        if (length[sym] != 0)
            h->symbol[offs[length[sym]]++] = (short)sym;
    return left;
}

static int decode(struct bits *b, const struct huffman *h)
{
    int code = 0, first = 0, index = 0;
    for (int len = 1; len <= MAXBITS; len++) {
        code |= br_bits(b, 1);
        if (b->err)
            return -1;
        int count = h->count[len];
        if (code - count < first)
            return h->symbol[index + (code - first)];
        index += count;
        first += count;
        first <<= 1;
        code <<= 1;
    }
    return -2;
}

static int inflate_codes(struct state *s, const struct huffman *lencode,
                         const struct huffman *distcode)
{
    static const short lens[29] = {3, 4, 5, 6, 7, 8, 9, 10, 11, 13, 15, 17, 19,
                                   23, 27, 31, 35, 43, 51, 59, 67, 83, 99, 115,
                                   131, 163, 195, 227, 258};
    static const short lext[29] = {0, 0, 0, 0, 0, 0, 0, 0, 1, 1, 1, 1, 2, 2, 2,
                                   2, 3, 3, 3, 3, 4, 4, 4, 4, 5, 5, 5, 5, 0};
    static const short dists[30] = {1, 2, 3, 4, 5, 7, 9, 13, 17, 25, 33, 49, 65,
                                    97, 129, 193, 257, 385, 513, 769, 1025, 1537,
                                    2049, 3073, 4097, 6145, 8193, 12289, 16385,
                                    24577};
    static const short dext[30] = {0, 0, 0, 0, 1, 1, 2, 2, 3, 3, 4, 4, 5, 5, 6,
                                   6, 7, 7, 8, 8, 9, 9, 10, 10, 11, 11, 12, 12,
                                   13, 13};

    for (;;) {
        int sym = decode(&s->b, lencode);
        if (sym < 0)
            return -3;
        if (sym < 256) {
            if (out_put(&s->out, (uint8_t)sym) != 0)
                return -4;
        } else if (sym > 256) {
            sym -= 257;
            if (sym >= 29)
                return -3;
            size_t len = (size_t)(lens[sym] + br_bits(&s->b, lext[sym]));
            if (s->b.err)
                return -3;
            int dsym = decode(&s->b, distcode);
            if (dsym < 0 || dsym >= 30)
                return -3;
            size_t dist = (size_t)(dists[dsym] + br_bits(&s->b, dext[dsym]));
            if (s->b.err)
                return -3;
            if (out_copy(&s->out, dist, len) != 0)
                return -4;
        } else {
            return 0;
        }
    }
}

static int inflate_stored(struct state *s)
{
    br_align(&s->b);
    int len = br_bits(&s->b, 16);
    int nlen = br_bits(&s->b, 16);
    if (s->b.err)
        return -3;
    if (len != (~nlen & 0xffff))
        return -5;
    for (int i = 0; i < len; i++) {
        int c = br_bits(&s->b, 8);
        if (s->b.err)
            return -3;
        if (out_put(&s->out, (uint8_t)c) != 0)
            return -4;
    }
    return 0;
}

static int inflate_fixed(struct state *s)
{
    static short llens[288], dlens[30];
    static int ready = 0;
    static struct huffman lencode, distcode;
    if (!ready) {
        int i = 0;
        for (; i < 144; i++)
            llens[i] = 8;
        for (; i < 256; i++)
            llens[i] = 9;
        for (; i < 280; i++)
            llens[i] = 7;
        for (; i < 288; i++)
            llens[i] = 8;
        for (i = 0; i < 30; i++)
            dlens[i] = 5;
        construct(&lencode, llens, 288);
        construct(&distcode, dlens, 30);
        ready = 1;
    }
    return inflate_codes(s, &lencode, &distcode);
}

static int inflate_dynamic(struct state *s)
{
    static const short order[19] = {16, 17, 18, 0, 8,  7, 9,  6, 10, 5,
                                    11, 4,  12, 3, 13, 2, 14, 1, 15};
    struct huffman lencode, distcode;
    short lengths[320];

    int nlen = br_bits(&s->b, 5) + 257;
    int ndist = br_bits(&s->b, 5) + 1;
    int ncode = br_bits(&s->b, 4) + 4;
    if (s->b.err)
        return -6;
    if (nlen > 286 || ndist > 30)
        return -6;

    int index = 0;
    for (; index < ncode; index++)
        lengths[order[index]] = (short)br_bits(&s->b, 3);
    for (; index < 19; index++)
        lengths[order[index]] = 0;
    if (s->b.err)
        return -6;

    int err = construct(&lencode, lengths, 19);
    if (err != 0)
        return -7;

    index = 0;
    while (index < nlen + ndist) {
        int sym = decode(&s->b, &lencode);
        if (sym < 0)
            return -7;
        if (sym < 16) {
            lengths[index++] = (short)sym;
            continue;
        }
        short len = 0;
        int rep;
        if (sym == 16) {
            if (index == 0)
                return -8;
            len = lengths[index - 1];
            rep = br_bits(&s->b, 2) + 3;
        } else if (sym == 17) {
            rep = br_bits(&s->b, 3) + 3;
        } else {
            rep = br_bits(&s->b, 7) + 11;
        }
        if (s->b.err)
            return -8;
        if (index + rep > nlen + ndist)
            return -8;
        while (rep--)
            lengths[index++] = len;
    }
    if (lengths[256] == 0)
        return -9;

    err = construct(&lencode, lengths, nlen);
    if (err != 0 && (err < 0 || nlen != lencode.count[0] + lencode.count[1]))
        return -10;
    err = construct(&distcode, lengths + nlen, ndist);
    if (err != 0 && (err < 0 || ndist != distcode.count[0] + distcode.count[1]))
        return -10;

    return inflate_codes(s, &lencode, &distcode);
}

static uint32_t adler32(const uint8_t *data, size_t len)
{
    uint32_t a = 1, b = 0;
    while (len > 0) {
        size_t n = len < 5552 ? len : 5552;
        len -= n;
        while (n--) {
            a += *data++;
            b += a;
        }
        a %= 65521;
        b %= 65521;
    }
    return (b << 16) | a;
}

int zlib_inflate(const uint8_t *in, size_t inlen, uint8_t **out, size_t *outlen)
{
    if (inlen < 6)
        return -1;
    uint8_t cmf = in[0], flg = in[1];
    if ((cmf & 0x0f) != 8)
        return -2;
    if ((cmf >> 4) > 7)
        return -2;
    if ((((unsigned)cmf << 8) + flg) % 31 != 0)
        return -2;
    if (flg & 0x20)
        return -2;

    struct state s;
    memset(&s, 0, sizeof(s));
    br_init(&s.b, in + 2, inlen - 2);

    int last;
    do {
        last = br_bits(&s.b, 1);
        int type = br_bits(&s.b, 2);
        if (s.b.err) {
            free(s.out.buf);
            return -3;
        }
        int err = 0;
        if (type == 0)
            err = inflate_stored(&s);
        else if (type == 1)
            err = inflate_fixed(&s);
        else if (type == 2)
            err = inflate_dynamic(&s);
        else
            err = -3;
        if (err != 0) {
            free(s.out.buf);
            return err;
        }
    } while (!last);

    size_t adler_pos = 2 + s.b.pos;
    if (adler_pos + 4 > inlen || adler32(s.out.buf, s.out.len) !=
            (((uint32_t)in[adler_pos] << 24) | ((uint32_t)in[adler_pos + 1] << 16) |
             ((uint32_t)in[adler_pos + 2] << 8) | in[adler_pos + 3])) {
        free(s.out.buf);
        return -11;
    }

    if (!s.out.buf) {
        s.out.buf = malloc(1);
        if (!s.out.buf)
            return -12;
    }
    *out = s.out.buf;
    *outlen = s.out.len;
    return 0;
}
