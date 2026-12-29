/* SHA-256, SHA-512 (FIPS 180-4), Base64 and the ECMA-376 protection hash. */
#include "ns_app.h"

/* ---- SHA-256 ---- */

static const uint32_t K256[64] = {
    0x428a2f98, 0x71374491, 0xb5c0fbcf, 0xe9b5dba5, 0x3956c25b, 0x59f111f1, 0x923f82a4, 0xab1c5ed5, 0xd807aa98, 0x12835b01,
    0x243185be, 0x550c7dc3, 0x72be5d74, 0x80deb1fe, 0x9bdc06a7, 0xc19bf174, 0xe49b69c1, 0xefbe4786, 0x0fc19dc6, 0x240ca1cc,
    0x2de92c6f, 0x4a7484aa, 0x5cb0a9dc, 0x76f988da, 0x983e5152, 0xa831c66d, 0xb00327c8, 0xbf597fc7, 0xc6e00bf3, 0xd5a79147,
    0x06ca6351, 0x14292967, 0x27b70a85, 0x2e1b2138, 0x4d2c6dfc, 0x53380d13, 0x650a7354, 0x766a0abb, 0x81c2c92e, 0x92722c85,
    0xa2bfe8a1, 0xa81a664b, 0xc24b8b70, 0xc76c51a3, 0xd192e819, 0xd6990624, 0xf40e3585, 0x106aa070, 0x19a4c116, 0x1e376c08,
    0x2748774c, 0x34b0bcb5, 0x391c0cb3, 0x4ed8aa4a, 0x5b9cca4f, 0x682e6ff3, 0x748f82ee, 0x78a5636f, 0x84c87814, 0x8cc70208,
    0x90befffa, 0xa4506ceb, 0xbef9a3f7, 0xc67178f2};

static uint32_t ror32(uint32_t x, int n) { return (x >> n) | (x << (32 - n)); }

static void sha256_block(uint32_t h[8], const uint8_t *p)
{
    uint32_t w[64];
    for (int i = 0; i < 16; i++) w[i] = (uint32_t)p[4 * i] << 24 | (uint32_t)p[4 * i + 1] << 16 | (uint32_t)p[4 * i + 2] << 8 | p[4 * i + 3];
    for (int i = 16; i < 64; i++) {
        uint32_t s0 = ror32(w[i - 15], 7) ^ ror32(w[i - 15], 18) ^ (w[i - 15] >> 3);
        uint32_t s1 = ror32(w[i - 2], 17) ^ ror32(w[i - 2], 19) ^ (w[i - 2] >> 10);
        w[i] = w[i - 16] + s0 + w[i - 7] + s1;
    }
    uint32_t a = h[0], b = h[1], c = h[2], d = h[3], e = h[4], f = h[5], g = h[6], hh = h[7];
    for (int i = 0; i < 64; i++) {
        uint32_t S1 = ror32(e, 6) ^ ror32(e, 11) ^ ror32(e, 25);
        uint32_t ch = (e & f) ^ (~e & g);
        uint32_t t1 = hh + S1 + ch + K256[i] + w[i];
        uint32_t S0 = ror32(a, 2) ^ ror32(a, 13) ^ ror32(a, 22);
        uint32_t mj = (a & b) ^ (a & c) ^ (b & c);
        uint32_t t2 = S0 + mj;
        hh = g; g = f; f = e; e = d + t1; d = c; c = b; b = a; a = t1 + t2;
    }
    h[0] += a; h[1] += b; h[2] += c; h[3] += d; h[4] += e; h[5] += f; h[6] += g; h[7] += hh;
}

void ns_sha256(const void *data, size_t len, uint8_t out[32])
{
    uint32_t h[8] = {0x6a09e667, 0xbb67ae85, 0x3c6ef372, 0xa54ff53a, 0x510e527f, 0x9b05688c, 0x1f83d9ab, 0x5be0cd19};
    const uint8_t *p = data;
    size_t i = 0;
    for (; i + 64 <= len; i += 64) sha256_block(h, p + i);
    uint8_t tail[128] = {0};
    size_t rem = len - i;
    memcpy(tail, p + i, rem);
    tail[rem] = 0x80;
    size_t tl = rem < 56 ? 64 : 128;
    uint64_t bits = (uint64_t)len * 8;
    for (int k = 0; k < 8; k++) tail[tl - 1 - k] = (uint8_t)(bits >> (8 * k));
    sha256_block(h, tail);
    if (tl == 128) sha256_block(h, tail + 64);
    for (int k = 0; k < 8; k++) {
        out[4 * k] = (uint8_t)(h[k] >> 24);
        out[4 * k + 1] = (uint8_t)(h[k] >> 16);
        out[4 * k + 2] = (uint8_t)(h[k] >> 8);
        out[4 * k + 3] = (uint8_t)h[k];
    }
}

/* ---- SHA-512 ---- */

static const uint64_t K512[80] = {
    0x428a2f98d728ae22ull, 0x7137449123ef65cdull, 0xb5c0fbcfec4d3b2full, 0xe9b5dba58189dbbcull, 0x3956c25bf348b538ull,
    0x59f111f1b605d019ull, 0x923f82a4af194f9bull, 0xab1c5ed5da6d8118ull, 0xd807aa98a3030242ull, 0x12835b0145706fbeull,
    0x243185be4ee4b28cull, 0x550c7dc3d5ffb4e2ull, 0x72be5d74f27b896full, 0x80deb1fe3b1696b1ull, 0x9bdc06a725c71235ull,
    0xc19bf174cf692694ull, 0xe49b69c19ef14ad2ull, 0xefbe4786384f25e3ull, 0x0fc19dc68b8cd5b5ull, 0x240ca1cc77ac9c65ull,
    0x2de92c6f592b0275ull, 0x4a7484aa6ea6e483ull, 0x5cb0a9dcbd41fbd4ull, 0x76f988da831153b5ull, 0x983e5152ee66dfabull,
    0xa831c66d2db43210ull, 0xb00327c898fb213full, 0xbf597fc7beef0ee4ull, 0xc6e00bf33da88fc2ull, 0xd5a79147930aa725ull,
    0x06ca6351e003826full, 0x142929670a0e6e70ull, 0x27b70a8546d22ffcull, 0x2e1b21385c26c926ull, 0x4d2c6dfc5ac42aedull,
    0x53380d139d95b3dfull, 0x650a73548baf63deull, 0x766a0abb3c77b2a8ull, 0x81c2c92e47edaee6ull, 0x92722c851482353bull,
    0xa2bfe8a14cf10364ull, 0xa81a664bbc423001ull, 0xc24b8b70d0f89791ull, 0xc76c51a30654be30ull, 0xd192e819d6ef5218ull,
    0xd69906245565a910ull, 0xf40e35855771202aull, 0x106aa07032bbd1b8ull, 0x19a4c116b8d2d0c8ull, 0x1e376c085141ab53ull,
    0x2748774cdf8eeb99ull, 0x34b0bcb5e19b48a8ull, 0x391c0cb3c5c95a63ull, 0x4ed8aa4ae3418acbull, 0x5b9cca4f7763e373ull,
    0x682e6ff3d6b2b8a3ull, 0x748f82ee5defb2fcull, 0x78a5636f43172f60ull, 0x84c87814a1f0ab72ull, 0x8cc702081a6439ecull,
    0x90befffa23631e28ull, 0xa4506cebde82bde9ull, 0xbef9a3f7b2c67915ull, 0xc67178f2e372532bull, 0xca273eceea26619cull,
    0xd186b8c721c0c207ull, 0xeada7dd6cde0eb1eull, 0xf57d4f7fee6ed178ull, 0x06f067aa72176fbaull, 0x0a637dc5a2c898a6ull,
    0x113f9804bef90daeull, 0x1b710b35131c471bull, 0x28db77f523047d84ull, 0x32caab7b40c72493ull, 0x3c9ebe0a15c9bebcull,
    0x431d67c49c100d4cull, 0x4cc5d4becb3e42b6ull, 0x597f299cfc657e2aull, 0x5fcb6fab3ad6faecull, 0x6c44198c4a475817ull};

static uint64_t ror64(uint64_t x, int n) { return (x >> n) | (x << (64 - n)); }

static void sha512_block(uint64_t h[8], const uint8_t *p)
{
    uint64_t w[80];
    for (int i = 0; i < 16; i++) {
        uint64_t v = 0;
        for (int k = 0; k < 8; k++) v = (v << 8) | p[8 * i + k];
        w[i] = v;
    }
    for (int i = 16; i < 80; i++) {
        uint64_t s0 = ror64(w[i - 15], 1) ^ ror64(w[i - 15], 8) ^ (w[i - 15] >> 7);
        uint64_t s1 = ror64(w[i - 2], 19) ^ ror64(w[i - 2], 61) ^ (w[i - 2] >> 6);
        w[i] = w[i - 16] + s0 + w[i - 7] + s1;
    }
    uint64_t a = h[0], b = h[1], c = h[2], d = h[3], e = h[4], f = h[5], g = h[6], hh = h[7];
    for (int i = 0; i < 80; i++) {
        uint64_t S1 = ror64(e, 14) ^ ror64(e, 18) ^ ror64(e, 41);
        uint64_t ch = (e & f) ^ (~e & g);
        uint64_t t1 = hh + S1 + ch + K512[i] + w[i];
        uint64_t S0 = ror64(a, 28) ^ ror64(a, 34) ^ ror64(a, 39);
        uint64_t mj = (a & b) ^ (a & c) ^ (b & c);
        uint64_t t2 = S0 + mj;
        hh = g; g = f; f = e; e = d + t1; d = c; c = b; b = a; a = t1 + t2;
    }
    h[0] += a; h[1] += b; h[2] += c; h[3] += d; h[4] += e; h[5] += f; h[6] += g; h[7] += hh;
}

void ns_sha512(const void *data, size_t len, uint8_t out[64])
{
    uint64_t h[8] = {0x6a09e667f3bcc908ull, 0xbb67ae8584caa73bull, 0x3c6ef372fe94f82bull, 0xa54ff53a5f1d36f1ull,
                     0x510e527fade682d1ull, 0x9b05688c2b3e6c1full, 0x1f83d9abfb41bd6bull, 0x5be0cd19137e2179ull};
    const uint8_t *p = data;
    size_t i = 0;
    for (; i + 128 <= len; i += 128) sha512_block(h, p + i);
    uint8_t tail[256] = {0};
    size_t rem = len - i;
    memcpy(tail, p + i, rem);
    tail[rem] = 0x80;
    size_t tl = rem < 112 ? 128 : 256;
    uint64_t bits = (uint64_t)len * 8;
    for (int k = 0; k < 8; k++) tail[tl - 1 - k] = (uint8_t)(bits >> (8 * k));
    sha512_block(h, tail);
    if (tl == 256) sha512_block(h, tail + 128);
    for (int k = 0; k < 8; k++)
        for (int j = 0; j < 8; j++) out[8 * k + j] = (uint8_t)(h[k] >> (56 - 8 * j));
}

/* ---- Base64 and hex ---- */

static const char b64[] = "ABCDEFGHIJKLMNOPQRSTUVWXYZabcdefghijklmnopqrstuvwxyz0123456789+/";

void ns_base64(const uint8_t *d, size_t len, NsBuf *out)
{
    for (size_t i = 0; i < len; i += 3) {
        uint32_t v = (uint32_t)d[i] << 16 | (i + 1 < len ? (uint32_t)d[i + 1] << 8 : 0) | (i + 2 < len ? d[i + 2] : 0);
        nsb_putc(out, b64[v >> 18 & 63]);
        nsb_putc(out, b64[v >> 12 & 63]);
        nsb_putc(out, i + 1 < len ? b64[v >> 6 & 63] : '=');
        nsb_putc(out, i + 2 < len ? b64[v & 63] : '=');
    }
}

bool ns_base64_decode(const char *s, size_t len, NsBuf *out)
{
    uint32_t v = 0;
    int bits = 0;
    for (size_t i = 0; i < len; i++) {
        char c = s[i];
        if (c == '=' || c == '\n' || c == '\r' || c == ' ') continue;
        const char *p = strchr(b64, c);
        if (!p || !c) return false;
        v = v << 6 | (uint32_t)(p - b64);
        bits += 6;
        if (bits >= 8) {
            bits -= 8;
            nsb_putc(out, (char)(v >> bits & 0xFF));
        }
    }
    return true;
}

void ns_hex(const uint8_t *d, size_t len, char *out)
{
    static const char hx[] = "0123456789abcdef";
    for (size_t i = 0; i < len; i++) {
        out[2 * i] = hx[d[i] >> 4];
        out[2 * i + 1] = hx[d[i] & 15];
    }
    out[2 * len] = 0;
}

/* ---- protection ---- */

void ns_password_hash(const char *password, const uint8_t *salt, size_t salt_len, uint32_t spin, uint8_t out[64])
{
    NsBuf b = {0};
    nsb_put(&b, salt, salt_len);
    size_t i = 0, len = strlen(password);
    while (i < len) {
        uint32_t cp = ns_utf8_next(password, len, &i);
        if (cp >= 0x10000) {
            cp -= 0x10000;
            uint16_t hi = (uint16_t)(0xD800 + (cp >> 10)), lo = (uint16_t)(0xDC00 + (cp & 0x3FF));
            uint8_t u[4] = {(uint8_t)hi, (uint8_t)(hi >> 8), (uint8_t)lo, (uint8_t)(lo >> 8)};
            nsb_put(&b, u, 4);
        } else {
            uint8_t u[2] = {(uint8_t)cp, (uint8_t)(cp >> 8)};
            nsb_put(&b, u, 2);
        }
    }
    uint8_t h[64 + 4];
    ns_sha512(b.data, b.len, h);
    nsb_free(&b);
    for (uint32_t k = 0; k < spin; k++) {
        h[64] = (uint8_t)k;
        h[65] = (uint8_t)(k >> 8);
        h[66] = (uint8_t)(k >> 16);
        h[67] = (uint8_t)(k >> 24);
        ns_sha512(h, 68, h);
    }
    memcpy(out, h, 64);
}

static void key(char *out, size_t n, const char *prefix, const char *name)
{
    if (prefix && *prefix) {
        snprintf(out, n, "%s%c%s", prefix, name[0] - 32, name + 1);
    } else {
        snprintf(out, n, "%s", name);
    }
}

void ns_protect_set(NsJson *obj, const char *password, const char *prefix)
{
    char k[64];
    static const char *const names[] = {"algorithmName", "hashValue", "saltValue", "spinCount", "password"};
    for (size_t i = 0; i < NS_COUNT(names); i++) { key(k, sizeof k, prefix, names[i]); nj_remove_key(obj, k); }
    if (!password || !*password) return;
    uint8_t salt[16], hash[64];
    if (!ns_os_random_bytes(salt, sizeof salt))
        for (int i = 0; i < 16; i++) salt[i] = (uint8_t)ns_random_u64();
    uint32_t spin = 100000;
    ns_password_hash(password, salt, sizeof salt, spin, hash);
    NsBuf s = {0}, h = {0};
    ns_base64(salt, sizeof salt, &s);
    ns_base64(hash, sizeof hash, &h);
    key(k, sizeof k, prefix, "algorithmName");
    nj_set(obj, k, nj_str("SHA-512"));
    key(k, sizeof k, prefix, "hashValue");
    nj_set(obj, k, nj_str(nsb_cstr(&h)));
    key(k, sizeof k, prefix, "saltValue");
    nj_set(obj, k, nj_str(nsb_cstr(&s)));
    key(k, sizeof k, prefix, "spinCount");
    nj_set(obj, k, nj_str("100000"));
    nsb_free(&s);
    nsb_free(&h);
}

static uint16_t legacy_hash(const char *pw)
{
    size_t len = strlen(pw);
    uint32_t h = 0;
    for (size_t i = len; i-- > 0;) {
        h = ((h >> 14) & 1) | ((h << 1) & 0x7FFF);
        h ^= (unsigned char)pw[i];
    }
    h = ((h >> 14) & 1) | ((h << 1) & 0x7FFF);
    h ^= (uint32_t)len;
    h ^= 0xCE4B;
    return (uint16_t)h;
}

bool ns_protect_check(const NsJson *obj, const char *password, const char *prefix)
{
    char k[64];
    key(k, sizeof k, prefix, "hashValue");
    const char *hv = nj_get_str(obj, k, NULL);
    key(k, sizeof k, prefix, "password");
    const char *legacy = nj_get_str(obj, k, NULL);
    if (!password) password = "";
    if (hv) {
        key(k, sizeof k, prefix, "saltValue");
        const char *sv = nj_get_str(obj, k, "");
        key(k, sizeof k, prefix, "spinCount");
        uint32_t spin = (uint32_t)atol(nj_get_str(obj, k, "100000"));
        key(k, sizeof k, prefix, "algorithmName");
        const char *alg = nj_get_str(obj, k, "SHA-512");
        if (strcmp(alg, "SHA-512") != 0 || spin > 10000000) return false;
        NsBuf salt = {0}, want = {0};
        bool ok = ns_base64_decode(sv, strlen(sv), &salt) && ns_base64_decode(hv, strlen(hv), &want) && want.len == 64;
        if (ok) {
            uint8_t got[64];
            ns_password_hash(password, (const uint8_t *)salt.data, salt.len, spin, got);
            uint8_t diff = 0;
            for (int i = 0; i < 64; i++) diff |= (uint8_t)(got[i] ^ (uint8_t)want.data[i]);
            ok = diff == 0;
        }
        nsb_free(&salt);
        nsb_free(&want);
        return ok;
    }
    if (legacy) {
        char buf[8];
        snprintf(buf, sizeof buf, "%04X", legacy_hash(password));
        return ns_stricmp(buf, legacy) == 0;
    }
    return true; /* protected without a password */
}
