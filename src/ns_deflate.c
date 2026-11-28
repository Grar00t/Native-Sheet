/* DEFLATE decoder and encoder (RFC 1951) and CRC-32. */
#include "ns_io.h"

static uint32_t crc_table[256];
static bool crc_ready;

uint32_t ns_crc32(const void *data, size_t n, uint32_t crc)
{
    if (!crc_ready) {
        for (uint32_t i = 0; i < 256; i++) {
            uint32_t c = i;
            for (int k = 0; k < 8; k++) c = (c & 1) ? 0xEDB88320u ^ (c >> 1) : c >> 1;
            crc_table[i] = c;
        }
        crc_ready = true;
    }
    const uint8_t *p = data;
    crc = ~crc;
    for (size_t i = 0; i < n; i++) crc = crc_table[(crc ^ p[i]) & 0xFF] ^ (crc >> 8);
    return ~crc;
}

static const uint16_t len_base[29] = {3, 4, 5, 6, 7, 8, 9, 10, 11, 13, 15, 17, 19, 23, 27, 31,
                                      35, 43, 51, 59, 67, 83, 99, 115, 131, 163, 195, 227, 258};
static const uint8_t len_extra[29] = {0, 0, 0, 0, 0, 0, 0, 0, 1, 1, 1, 1, 2, 2, 2, 2, 3, 3, 3, 3, 4, 4, 4, 4, 5, 5, 5, 5, 0};
static const uint16_t dist_base[30] = {1, 2, 3, 4, 5, 7, 9, 13, 17, 25, 33, 49, 65, 97, 129, 193,
                                       257, 385, 513, 769, 1025, 1537, 2049, 3073, 4097, 6145, 8193, 12289, 16385, 24577};
static const uint8_t dist_extra[30] = {0, 0, 0, 0, 1, 1, 2, 2, 3, 3, 4, 4, 5, 5, 6, 6, 7, 7, 8, 8, 9, 9, 10, 10, 11, 11, 12, 12, 13, 13};

/* ===================================================================== */
/* Decoder                                                                */
/* ===================================================================== */

typedef struct {
    uint16_t count[16];
    uint16_t symbol[288];
} Huff;

typedef struct {
    const uint8_t *in;
    size_t         inlen, pos;
    uint32_t       bitbuf;
    int            bitcnt;
    NsBuf         *out;
    size_t         max_out;
    const char    *err;
} Inf;

static bool need(Inf *s, int n)
{
    while (s->bitcnt < n) {
        if (s->pos >= s->inlen) { s->err = "truncated data"; return false; }
        s->bitbuf |= (uint32_t)s->in[s->pos++] << s->bitcnt;
        s->bitcnt += 8;
    }
    return true;
}

static bool bits(Inf *s, int n, uint32_t *v)
{
    if (n == 0) { *v = 0; return true; }
    if (!need(s, n)) return false;
    *v = s->bitbuf & ((1u << n) - 1);
    s->bitbuf >>= n;
    s->bitcnt -= n;
    return true;
}

static int decode(Inf *s, const Huff *h)
{
    int code = 0, first = 0, index = 0;
    for (int len = 1; len <= 15; len++) {
        uint32_t b;
        if (!bits(s, 1, &b)) return -1;
        code |= (int)b;
        int count = h->count[len];
        if (code - count < first) return h->symbol[index + (code - first)];
        index += count;
        first += count;
        first <<= 1;
        code <<= 1;
    }
    s->err = "invalid Huffman code";
    return -1;
}

static bool build(Huff *h, const uint8_t *lengths, int n)
{
    memset(h->count, 0, sizeof h->count);
    for (int i = 0; i < n; i++) h->count[lengths[i]]++;
    if (h->count[0] == n) return true;
    int left = 1;
    for (int len = 1; len <= 15; len++) {
        left <<= 1;
        left -= h->count[len];
        if (left < 0) return false;
    }
    uint16_t offs[16];
    offs[1] = 0;
    for (int len = 1; len < 15; len++) offs[len + 1] = (uint16_t)(offs[len] + h->count[len]);
    for (int i = 0; i < n; i++)
        if (lengths[i]) h->symbol[offs[lengths[i]]++] = (uint16_t)i;
    return true;
}

static bool emit_byte(Inf *s, uint8_t c)
{
    if (s->out->len >= s->max_out) { s->err = "decompressed data exceeds the size limit"; return false; }
    nsb_put(s->out, &c, 1);
    return true;
}

static bool codes(Inf *s, const Huff *lit, const Huff *dist)
{
    for (;;) {
        int sym = decode(s, lit);
        if (sym < 0) return false;
        if (sym < 256) {
            if (!emit_byte(s, (uint8_t)sym)) return false;
            continue;
        }
        if (sym == 256) return true;
        sym -= 257;
        if (sym >= 29) { s->err = "invalid length code"; return false; }
        uint32_t extra;
        if (!bits(s, len_extra[sym], &extra)) return false;
        size_t len = len_base[sym] + extra;
        int ds = decode(s, dist);
        if (ds < 0) return false;
        if (ds >= 30) { s->err = "invalid distance code"; return false; }
        if (!bits(s, dist_extra[ds], &extra)) return false;
        size_t d = dist_base[ds] + extra;
        if (d > s->out->len) { s->err = "distance too far back"; return false; }
        if (s->out->len + len > s->max_out) { s->err = "decompressed data exceeds the size limit"; return false; }
        nsb_reserve(s->out, len);
        char *o = s->out->data;
        size_t at = s->out->len;
        for (size_t i = 0; i < len; i++) o[at + i] = o[at + i - d];
        s->out->len += len;
        o[s->out->len] = 0;
    }
}

bool ns_inflate(const uint8_t *in, size_t inlen, NsBuf *out, size_t max_out, char *err, size_t errlen)
{
    Inf s = {in, inlen, 0, 0, 0, out, max_out, NULL};
    Huff lit, dist;
    uint32_t last, type;
    do {
        if (!bits(&s, 1, &last) || !bits(&s, 2, &type)) break;
        if (type == 0) {
            s.bitbuf = 0;
            s.bitcnt = 0;
            if (s.pos + 4 > s.inlen) { s.err = "truncated stored block"; break; }
            uint32_t len = s.in[s.pos] | (uint32_t)s.in[s.pos + 1] << 8;
            uint32_t nlen = s.in[s.pos + 2] | (uint32_t)s.in[s.pos + 3] << 8;
            s.pos += 4;
            if ((len ^ 0xFFFF) != nlen) { s.err = "corrupt stored block"; break; }
            if (s.pos + len > s.inlen) { s.err = "truncated stored block"; break; }
            if (out->len + len > max_out) { s.err = "decompressed data exceeds the size limit"; break; }
            nsb_put(out, s.in + s.pos, len);
            s.pos += len;
        } else if (type == 1) {
            uint8_t l[288];
            int i = 0;
            for (; i < 144; i++) l[i] = 8;
            for (; i < 256; i++) l[i] = 9;
            for (; i < 280; i++) l[i] = 7;
            for (; i < 288; i++) l[i] = 8;
            build(&lit, l, 288);
            for (i = 0; i < 30; i++) l[i] = 5;
            build(&dist, l, 30);
            if (!codes(&s, &lit, &dist)) break;
        } else if (type == 2) {
            uint32_t nlen, ndist, ncode;
            if (!bits(&s, 5, &nlen) || !bits(&s, 5, &ndist) || !bits(&s, 4, &ncode)) break;
            nlen += 257;
            ndist += 1;
            ncode += 4;
            if (nlen > 286 || ndist > 30) { s.err = "bad dynamic block counts"; break; }
            static const uint8_t order[19] = {16, 17, 18, 0, 8, 7, 9, 6, 10, 5, 11, 4, 12, 3, 13, 2, 14, 1, 15};
            uint8_t lengths[320] = {0};
            uint32_t v;
            bool ok = true;
            for (uint32_t i = 0; i < ncode; i++) {
                if (!bits(&s, 3, &v)) { ok = false; break; }
                lengths[order[i]] = (uint8_t)v;
            }
            if (!ok) break;
            Huff lencode;
            if (!build(&lencode, lengths, 19)) { s.err = "bad code length code"; break; }
            uint32_t idx = 0;
            while (idx < nlen + ndist) {
                int sym = decode(&s, &lencode);
                if (sym < 0) { ok = false; break; }
                if (sym < 16) { lengths[idx++] = (uint8_t)sym; continue; }
                uint8_t prev = 0;
                uint32_t rep;
                if (sym == 16) {
                    if (idx == 0) { s.err = "repeat with no previous length"; ok = false; break; }
                    prev = lengths[idx - 1];
                    if (!bits(&s, 2, &rep)) { ok = false; break; }
                    rep += 3;
                } else if (sym == 17) {
                    if (!bits(&s, 3, &rep)) { ok = false; break; }
                    rep += 3;
                } else {
                    if (!bits(&s, 7, &rep)) { ok = false; break; }
                    rep += 11;
                }
                if (idx + rep > nlen + ndist) { s.err = "too many lengths"; ok = false; break; }
                while (rep--) lengths[idx++] = prev;
            }
            if (!ok) break;
            if (lengths[256] == 0) { s.err = "missing end-of-block code"; break; }
            if (!build(&lit, lengths, (int)nlen) || !build(&dist, lengths + nlen, (int)ndist)) {
                s.err = "bad Huffman lengths";
                break;
            }
            if (!codes(&s, &lit, &dist)) break;
        } else {
            s.err = "invalid block type";
            break;
        }
    } while (!last && !s.err);
    if (!s.err && !last) s.err = "truncated data";
    if (s.err) {
        if (err) snprintf(err, errlen, "%s", s.err);
        return false;
    }
    return true;
}

/* ===================================================================== */
/* Encoder: LZ77 + fixed Huffman                                          */
/* ===================================================================== */

typedef struct {
    NsBuf   *out;
    uint32_t bitbuf;
    int      bitcnt;
} Bits;

static void put_bits(Bits *b, uint32_t v, int n)
{
    b->bitbuf |= v << b->bitcnt;
    b->bitcnt += n;
    while (b->bitcnt >= 8) {
        char c = (char)(b->bitbuf & 0xFF);
        nsb_put(b->out, &c, 1);
        b->bitbuf >>= 8;
        b->bitcnt -= 8;
    }
}

static uint32_t reverse(uint32_t v, int n)
{
    uint32_t r = 0;
    for (int i = 0; i < n; i++) { r = (r << 1) | (v & 1); v >>= 1; }
    return r;
}

static void put_lit(Bits *b, int sym)
{
    if (sym < 144) put_bits(b, reverse(0x30 + (uint32_t)sym, 8), 8);
    else if (sym < 256) put_bits(b, reverse(0x190 + (uint32_t)(sym - 144), 9), 9);
    else if (sym < 280) put_bits(b, reverse((uint32_t)(sym - 256), 7), 7);
    else put_bits(b, reverse(0xC0 + (uint32_t)(sym - 280), 8), 8);
}

static void put_match(Bits *b, size_t len, size_t dist)
{
    int li = 28;
    while (li > 0 && len_base[li] > len) li--;
    put_lit(b, 257 + li);
    put_bits(b, (uint32_t)(len - len_base[li]), len_extra[li]);
    int di = 29;
    while (di > 0 && dist_base[di] > dist) di--;
    put_bits(b, reverse((uint32_t)di, 5), 5);
    put_bits(b, (uint32_t)(dist - dist_base[di]), dist_extra[di]);
}

#define WSIZE 32768
#define HBITS 15
#define HSIZE (1 << HBITS)
#define MAX_CHAIN 64

void ns_deflate(const uint8_t *in, size_t len, NsBuf *out)
{
    Bits b = {out, 0, 0};
    put_bits(&b, 1, 1); /* final block */
    put_bits(&b, 1, 2); /* fixed Huffman */
    int32_t *head = malloc(sizeof(int32_t) * HSIZE);
    int32_t *prev = malloc(sizeof(int32_t) * WSIZE);
    if (!head || !prev) { free(head); free(prev); abort(); }
    for (size_t i = 0; i < HSIZE; i++) head[i] = -1;
    size_t i = 0;
    while (i < len) {
        size_t best_len = 0, best_dist = 0;
        if (i + 3 <= len) {
            uint32_t h = ((uint32_t)in[i] << 10 ^ (uint32_t)in[i + 1] << 5 ^ in[i + 2]) & (HSIZE - 1);
            int32_t cand = head[h];
            int chain = 0;
            size_t maxlen = len - i < 258 ? len - i : 258;
            while (cand >= 0 && i - (size_t)cand <= WSIZE && chain++ < MAX_CHAIN) {
                const uint8_t *a = in + cand, *c = in + i;
                if (a[best_len] == c[best_len]) {
                    size_t l = 0;
                    while (l < maxlen && a[l] == c[l]) l++;
                    if (l > best_len) {
                        best_len = l;
                        best_dist = i - (size_t)cand;
                        if (l == maxlen) break;
                    }
                }
                int32_t nx = prev[cand & (WSIZE - 1)];
                if (nx >= cand) break;
                cand = nx;
            }
            prev[i & (WSIZE - 1)] = head[h];
            head[h] = (int32_t)i;
        }
        if (best_len >= 3) {
            put_match(&b, best_len, best_dist);
            /* Index the skipped positions so later matches can find them. */
            for (size_t k = 1; k < best_len && i + k + 3 <= len; k++) {
                size_t p = i + k;
                uint32_t h = ((uint32_t)in[p] << 10 ^ (uint32_t)in[p + 1] << 5 ^ in[p + 2]) & (HSIZE - 1);
                prev[p & (WSIZE - 1)] = head[h];
                head[h] = (int32_t)p;
            }
            i += best_len;
        } else {
            put_lit(&b, in[i]);
            i++;
        }
    }
    put_lit(&b, 256);
    if (b.bitcnt) put_bits(&b, 0, 8 - b.bitcnt);
    free(head);
    free(prev);
}
