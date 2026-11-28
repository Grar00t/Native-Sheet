#if defined(_WIN32)
#define _CRT_RAND_S
#define WIN32_LEAN_AND_MEAN
#include <windows.h>
#else
#define _POSIX_C_SOURCE 200809L
#include <fcntl.h>
#include <sys/stat.h>
#include <sys/time.h>
#include <unistd.h>
#endif

#include "ns_base.h"

#include <time.h>

static void ns_oom(void)
{
    fputs("native-sheet: out of memory\n", stderr);
    abort();
}

void *ns_alloc(size_t n)
{
    void *p = calloc(1, n ? n : 1);
    if (!p) ns_oom();
    return p;
}

void *ns_realloc(void *p, size_t n)
{
    void *q = realloc(p, n ? n : 1);
    if (!q) ns_oom();
    return q;
}

char *ns_strdup(const char *s)
{
    return s ? ns_strndup(s, strlen(s)) : NULL;
}

char *ns_strndup(const char *s, size_t n)
{
    char *d = ns_alloc(n + 1);
    if (n) memcpy(d, s, n);
    d[n] = 0;
    return d;
}

void *ns_grow(void *p, size_t *cap, size_t need, size_t elem)
{
    size_t c = *cap ? *cap : 8;
    while (c < need) {
        if (c > SIZE_MAX / 2 / elem) ns_oom();
        c *= 2;
    }
    if (c != *cap) {
        p = ns_realloc(p, c * elem);
        memset((char *)p + *cap * elem, 0, (c - *cap) * elem);
        *cap = c;
    }
    return p;
}

/* ---- buffers ---- */

void nsb_reserve(NsBuf *b, size_t extra)
{
    size_t need = b->len + extra + 1;
    if (need <= b->cap) return;
    size_t c = b->cap ? b->cap : 64;
    while (c < need) c *= 2;
    b->data = ns_realloc(b->data, c);
    b->cap = c;
}

void nsb_put(NsBuf *b, const void *p, size_t n)
{
    nsb_reserve(b, n);
    if (n) memcpy(b->data + b->len, p, n);
    b->len += n;
    b->data[b->len] = 0;
}

void nsb_puts(NsBuf *b, const char *s) { nsb_put(b, s, strlen(s)); }

void nsb_putc(NsBuf *b, char c) { nsb_put(b, &c, 1); }

void nsb_vprintf(NsBuf *b, const char *fmt, va_list ap)
{
    va_list cp;
    va_copy(cp, ap);
    int n = vsnprintf(NULL, 0, fmt, cp);
    va_end(cp);
    if (n < 0) return;
    nsb_reserve(b, (size_t)n);
    vsnprintf(b->data + b->len, (size_t)n + 1, fmt, ap);
    b->len += (size_t)n;
}

void nsb_printf(NsBuf *b, const char *fmt, ...)
{
    va_list ap;
    va_start(ap, fmt);
    nsb_vprintf(b, fmt, ap);
    va_end(ap);
}

void nsb_put_utf8(NsBuf *b, uint32_t cp)
{
    char tmp[4];
    int n = ns_utf8_encode(cp, tmp);
    nsb_put(b, tmp, (size_t)n);
}

void nsb_clear(NsBuf *b)
{
    b->len = 0;
    if (b->data) b->data[0] = 0;
}

void nsb_free(NsBuf *b)
{
    free(b->data);
    b->data = NULL;
    b->len = b->cap = 0;
}

char *nsb_detach(NsBuf *b)
{
    char *d = b->data ? b->data : ns_strdup("");
    b->data = NULL;
    b->len = b->cap = 0;
    return d;
}

const char *nsb_cstr(NsBuf *b) { return b->data ? b->data : ""; }

/* ---- arena ---- */

struct NsArenaBlock {
    NsArenaBlock *next;
    size_t        size;
    size_t        used;
    _Alignas(16) unsigned char data[];
};

#define NS_ARENA_BLOCK (64u * 1024u)

void *ns_arena_alloc(NsArena *a, size_t n)
{
    n = (n + 15u) & ~(size_t)15u;
    if (!n) n = 16;
    NsArenaBlock *b = a->head;
    if (!b || b->size - b->used < n) {
        size_t sz = n > NS_ARENA_BLOCK ? n : NS_ARENA_BLOCK;
        NsArenaBlock *nb = malloc(sizeof(NsArenaBlock) + sz);
        if (!nb) ns_oom();
        nb->size = sz;
        nb->used = 0;
        nb->next = a->head;
        a->head = nb;
        b = nb;
    }
    void *p = b->data + b->used;
    b->used += n;
    a->used_total += n;
    memset(p, 0, n);
    return p;
}

char *ns_arena_strndup(NsArena *a, const char *s, size_t n)
{
    char *d = ns_arena_alloc(a, n + 1);
    if (n) memcpy(d, s, n);
    d[n] = 0;
    return d;
}

void ns_arena_reset(NsArena *a)
{
    NsArenaBlock *b = a->head;
    if (!b) return;
    /* Keep the oldest block (the tail of the list), free the rest. */
    NsArenaBlock *keep = b;
    while (keep->next) keep = keep->next;
    while (b != keep) {
        NsArenaBlock *n = b->next;
        free(b);
        b = n;
    }
    keep->used = 0;
    a->head = keep;
    a->used_total = 0;
}

void ns_arena_free(NsArena *a)
{
    NsArenaBlock *b = a->head;
    while (b) {
        NsArenaBlock *n = b->next;
        free(b);
        b = n;
    }
    a->head = NULL;
    a->used_total = 0;
}

/* ---- UTF-8 ---- */

uint32_t ns_utf8_next(const char *s, size_t len, size_t *pos)
{
    const unsigned char *u = (const unsigned char *)s;
    size_t i = *pos;
    unsigned c = u[i];
    if (c < 0x80) {
        *pos = i + 1;
        return c;
    }
    int n;
    uint32_t cp, min;
    if ((c & 0xE0) == 0xC0) { n = 1; cp = c & 0x1F; min = 0x80; }
    else if ((c & 0xF0) == 0xE0) { n = 2; cp = c & 0x0F; min = 0x800; }
    else if ((c & 0xF8) == 0xF0) { n = 3; cp = c & 0x07; min = 0x10000; }
    else { *pos = i + 1; return 0xFFFD; }
    for (int k = 1; k <= n; k++) {
        if (i + (size_t)k >= len || (u[i + k] & 0xC0) != 0x80) { *pos = i + 1; return 0xFFFD; }
        cp = (cp << 6) | (u[i + k] & 0x3F);
    }
    if (cp < min || cp > 0x10FFFF || (cp >= 0xD800 && cp <= 0xDFFF)) { *pos = i + 1; return 0xFFFD; }
    *pos = i + (size_t)n + 1;
    return cp;
}

size_t ns_utf8_count(const char *s, size_t len)
{
    size_t n = 0, i = 0;
    while (i < len) { ns_utf8_next(s, len, &i); n++; }
    return n;
}

size_t ns_utf8_offset(const char *s, size_t len, size_t index)
{
    size_t i = 0;
    while (index > 0 && i < len) { ns_utf8_next(s, len, &i); index--; }
    return i;
}

int ns_utf8_encode(uint32_t cp, char out[4])
{
    if (cp > 0x10FFFF || (cp >= 0xD800 && cp <= 0xDFFF)) cp = 0xFFFD;
    if (cp < 0x80) { out[0] = (char)cp; return 1; }
    if (cp < 0x800) {
        out[0] = (char)(0xC0 | (cp >> 6));
        out[1] = (char)(0x80 | (cp & 0x3F));
        return 2;
    }
    if (cp < 0x10000) {
        out[0] = (char)(0xE0 | (cp >> 12));
        out[1] = (char)(0x80 | ((cp >> 6) & 0x3F));
        out[2] = (char)(0x80 | (cp & 0x3F));
        return 3;
    }
    out[0] = (char)(0xF0 | (cp >> 18));
    out[1] = (char)(0x80 | ((cp >> 12) & 0x3F));
    out[2] = (char)(0x80 | ((cp >> 6) & 0x3F));
    out[3] = (char)(0x80 | (cp & 0x3F));
    return 4;
}

bool ns_utf8_valid(const char *s, size_t len)
{
    size_t i = 0;
    while (i < len) {
        size_t before = i;
        uint32_t cp = ns_utf8_next(s, len, &i);
        if (cp == 0xFFFD && !(i - before == 3 && (unsigned char)s[before] == 0xEF)) return false;
    }
    return true;
}

/* ---- case mapping ---- */

uint32_t ns_cp_upper(uint32_t c)
{
    if (c >= 'a' && c <= 'z') return c - 32;
    if (c < 0x80) return c;
    if (c >= 0xE0 && c <= 0xFE && c != 0xF7) return c - 32;
    if (c == 0xFF) return 0x178;
    if (c >= 0x100 && c <= 0x137 && (c & 1) && c != 0x131) return c - 1;
    if (c >= 0x139 && c <= 0x148 && !(c & 1)) return c - 1;
    if (c >= 0x14A && c <= 0x177 && (c & 1)) return c - 1;
    if (c >= 0x179 && c <= 0x17E && !(c & 1)) return c - 1;
    if (c >= 0x3B1 && c <= 0x3C9 && c != 0x3C2) return c - 32;
    if (c == 0x3C2) return 0x3A3;
    if (c >= 0x430 && c <= 0x44F) return c - 32;
    if (c >= 0x450 && c <= 0x45F) return c - 80;
    return c;
}

uint32_t ns_cp_lower(uint32_t c)
{
    if (c >= 'A' && c <= 'Z') return c + 32;
    if (c < 0x80) return c;
    if (c >= 0xC0 && c <= 0xDE && c != 0xD7) return c + 32;
    if (c == 0x178) return 0xFF;
    if (c >= 0x100 && c <= 0x137 && !(c & 1) && c != 0x130) return c + 1;
    if (c == 0x130) return 'i';
    if (c >= 0x139 && c <= 0x148 && (c & 1)) return c + 1;
    if (c >= 0x14A && c <= 0x177 && !(c & 1)) return c + 1;
    if (c >= 0x179 && c <= 0x17E && (c & 1)) return c + 1;
    if (c >= 0x391 && c <= 0x3A9 && c != 0x3A2) return c + 32;
    if (c >= 0x410 && c <= 0x42F) return c + 32;
    if (c >= 0x400 && c <= 0x40F) return c + 80;
    return c;
}

static char *ns_str_map(const char *s, size_t len, size_t *out_len, uint32_t (*fn)(uint32_t))
{
    NsBuf b = {0};
    nsb_reserve(&b, len);
    size_t i = 0;
    while (i < len) nsb_put_utf8(&b, fn(ns_utf8_next(s, len, &i)));
    if (out_len) *out_len = b.len;
    return nsb_detach(&b);
}

char *ns_str_upper(const char *s, size_t len, size_t *out_len) { return ns_str_map(s, len, out_len, ns_cp_upper); }
char *ns_str_lower(const char *s, size_t len, size_t *out_len) { return ns_str_map(s, len, out_len, ns_cp_lower); }

int ns_strcasecmp_n(const char *a, size_t alen, const char *b, size_t blen)
{
    size_t i = 0, j = 0;
    while (i < alen && j < blen) {
        uint32_t x = ns_cp_lower(ns_utf8_next(a, alen, &i));
        uint32_t y = ns_cp_lower(ns_utf8_next(b, blen, &j));
        if (x != y) return x < y ? -1 : 1;
    }
    if (i < alen) return 1;
    if (j < blen) return -1;
    return 0;
}

int ns_stricmp(const char *a, const char *b) { return ns_strcasecmp_n(a, strlen(a), b, strlen(b)); }

/* ---- wildcards ---- */

static bool wm(const char *p, size_t pl, size_t pi, const char *s, size_t sl, size_t si, int depth)
{
    if (depth > 10000) return false;
    while (pi < pl) {
        char pc = p[pi];
        if (pc == '*') {
            while (pi < pl && p[pi] == '*') pi++;
            if (pi == pl) return true;
            size_t k = si;
            for (;;) {
                if (wm(p, pl, pi, s, sl, k, depth + 1)) return true;
                if (k >= sl) return false;
                ns_utf8_next(s, sl, &k);
            }
        }
        if (si >= sl) return false;
        if (pc == '?') {
            pi++;
            ns_utf8_next(s, sl, &si);
            continue;
        }
        if (pc == '~' && pi + 1 < pl && (p[pi + 1] == '*' || p[pi + 1] == '?' || p[pi + 1] == '~')) pi++;
        uint32_t a = ns_cp_lower(ns_utf8_next(p, pl, &pi));
        uint32_t b = ns_cp_lower(ns_utf8_next(s, sl, &si));
        if (a != b) return false;
    }
    return si == sl;
}

bool ns_wildcard_match(const char *pat, size_t plen, const char *s, size_t slen)
{
    return wm(pat, plen, 0, s, slen, 0, 0);
}

long ns_wildcard_find(const char *pat, size_t plen, const char *s, size_t slen, size_t start)
{
    /* A match starting at offset i: pattern followed by implicit '*'. */
    char *p2 = ns_alloc(plen + 2);
    memcpy(p2, pat, plen);
    p2[plen] = '*';
    long found = -1;
    size_t i = start;
    while (i <= slen) {
        if (wm(p2, plen + 1, 0, s, slen, i, 0)) { found = (long)i; break; }
        if (i == slen) break;
        ns_utf8_next(s, slen, &i);
    }
    free(p2);
    return found;
}

/* ---- A1 helpers ---- */

int ns_col_name(uint32_t col, char out[8])
{
    char tmp[8];
    int n = 0;
    uint32_t v = col + 1;
    while (v > 0 && n < 7) {
        v--;
        tmp[n++] = (char)('A' + v % 26);
        v /= 26;
    }
    for (int i = 0; i < n; i++) out[i] = tmp[n - 1 - i];
    out[n] = 0;
    return n;
}

bool ns_parse_col(const char *s, size_t len, uint32_t *col)
{
    if (len == 0 || len > 3) return false;
    uint32_t v = 0;
    for (size_t i = 0; i < len; i++) {
        char c = s[i];
        if (c >= 'a' && c <= 'z') c = (char)(c - 32);
        if (c < 'A' || c > 'Z') return false;
        v = v * 26 + (uint32_t)(c - 'A' + 1);
    }
    if (v == 0 || v > NS_MAX_COLS) return false;
    *col = v - 1;
    return true;
}

bool ns_parse_cell_ref(const char *s, size_t len, uint32_t *row, uint32_t *col)
{
    size_t i = 0;
    if (i < len && s[i] == '$') i++;
    size_t cs = i;
    while (i < len && ((s[i] >= 'A' && s[i] <= 'Z') || (s[i] >= 'a' && s[i] <= 'z'))) i++;
    if (!ns_parse_col(s + cs, i - cs, col)) return false;
    if (i < len && s[i] == '$') i++;
    if (i >= len || s[i] < '1' || s[i] > '9') return false;
    uint64_t r = 0;
    while (i < len && s[i] >= '0' && s[i] <= '9') {
        r = r * 10 + (uint64_t)(s[i] - '0');
        if (r > NS_MAX_ROWS) return false;
        i++;
    }
    if (i != len) return false;
    *row = (uint32_t)(r - 1);
    return true;
}

/* ---- random ---- */

static uint64_t g_rng[4] = {0x9E3779B97F4A7C15ull, 0xBF58476D1CE4E5B9ull, 0x94D049BB133111EBull, 0x2545F4914F6CDD1Dull};

static uint64_t rotl(uint64_t x, int k) { return (x << k) | (x >> (64 - k)); }

uint64_t ns_random_u64(void)
{
    uint64_t *s = g_rng;
    uint64_t result = rotl(s[1] * 5, 7) * 9;
    uint64_t t = s[1] << 17;
    s[2] ^= s[0];
    s[3] ^= s[1];
    s[1] ^= s[2];
    s[0] ^= s[3];
    s[2] ^= t;
    s[3] = rotl(s[3], 45);
    return result;
}

double ns_random_unit(void) { return (double)(ns_random_u64() >> 11) * (1.0 / 9007199254740992.0); }

bool ns_os_random_bytes(void *out, size_t n)
{
    unsigned char *p = out;
#if defined(_WIN32)
    while (n > 0) {
        unsigned int v;
        if (rand_s(&v) != 0) return false;
        size_t k = n < sizeof v ? n : sizeof v;
        memcpy(p, &v, k);
        p += k;
        n -= k;
    }
    return true;
#else
    int fd = open("/dev/urandom", O_RDONLY);
    if (fd < 0) return false;
    while (n > 0) {
        ssize_t r = read(fd, p, n);
        if (r <= 0) { close(fd); return false; }
        p += r;
        n -= (size_t)r;
    }
    close(fd);
    return true;
#endif
}

void ns_random_seed_os(void)
{
    uint64_t seed[4];
    if (!ns_os_random_bytes(seed, sizeof seed)) {
        seed[0] = (uint64_t)time(NULL);
        seed[1] = (uint64_t)clock();
        seed[2] = (uint64_t)(uintptr_t)&seed;
        seed[3] = 0x6A09E667F3BCC908ull;
    }
    for (int i = 0; i < 4; i++) g_rng[i] = seed[i] | (i == 0);
}

/* ---- time ---- */

double ns_unix_time(void)
{
#if defined(_WIN32)
    FILETIME ft;
    GetSystemTimeAsFileTime(&ft);
    uint64_t t = ((uint64_t)ft.dwHighDateTime << 32) | ft.dwLowDateTime;
    return (double)(t - 116444736000000000ull) / 1e7;
#else
    struct timeval tv;
    gettimeofday(&tv, NULL);
    return (double)tv.tv_sec + (double)tv.tv_usec / 1e6;
#endif
}

double ns_now_serial(void)
{
    double now = ns_unix_time();
    time_t secs = (time_t)now;
    struct tm lt;
#if defined(_WIN32)
    localtime_s(&lt, &secs);
#else
    localtime_r(&secs, &lt);
#endif
    /* Days from 1899-12-30 (serial 0 in the 1900 system after Feb 1900). */
    int y = lt.tm_year + 1900, m = lt.tm_mon + 1, d = lt.tm_mday;
    /* civil-to-days (Howard Hinnant), epoch 1970-01-01 */
    y -= m <= 2;
    long era = (y >= 0 ? y : y - 399) / 400;
    long yoe = y - era * 400;
    long doy = (153 * (m + (m > 2 ? -3 : 9)) + 2) / 5 + d - 1;
    long doe = yoe * 365 + yoe / 4 - yoe / 100 + doy;
    long days = era * 146097 + doe - 719468;
    double frac = (lt.tm_hour * 3600.0 + lt.tm_min * 60.0 + lt.tm_sec + (now - (double)secs)) / 86400.0;
    return (double)days + 25569.0 + frac;
}

void ns_iso_timestamp(char out[32])
{
    time_t secs = (time_t)ns_unix_time();
    struct tm g;
#if defined(_WIN32)
    gmtime_s(&g, &secs);
#else
    gmtime_r(&secs, &g);
#endif
    strftime(out, 32, "%Y-%m-%dT%H:%M:%SZ", &g);
}

/* ---- files ---- */

#if defined(_WIN32)
wchar_t *ns_to_wide(const char *s)
{
    int n = MultiByteToWideChar(CP_UTF8, 0, s, -1, NULL, 0);
    if (n <= 0) return NULL;
    wchar_t *w = ns_alloc(sizeof(wchar_t) * (size_t)n);
    MultiByteToWideChar(CP_UTF8, 0, s, -1, w, n);
    return w;
}

char *ns_from_wide(const wchar_t *w)
{
    int n = WideCharToMultiByte(CP_UTF8, 0, w, -1, NULL, 0, NULL, NULL);
    if (n <= 0) return NULL;
    char *s = ns_alloc((size_t)n);
    WideCharToMultiByte(CP_UTF8, 0, w, -1, s, n, NULL, NULL);
    return s;
}

FILE *ns_fopen(const char *path, const char *mode)
{
    wchar_t *wp = ns_to_wide(path), *wm = ns_to_wide(mode);
    FILE *f = wp && wm ? _wfopen(wp, wm) : NULL;
    free(wp);
    free(wm);
    return f;
}

int ns_remove(const char *path)
{
    wchar_t *wp = ns_to_wide(path);
    int r = wp ? _wremove(wp) : -1;
    free(wp);
    return r;
}

char *ns_getenv(const char *name)
{
    wchar_t *wn = ns_to_wide(name);
    const wchar_t *v = wn ? _wgetenv(wn) : NULL;
    free(wn);
    return v ? ns_from_wide(v) : NULL;
}
#else
FILE *ns_fopen(const char *path, const char *mode) { return fopen(path, mode); }
int ns_remove(const char *path) { return remove(path); }
char *ns_getenv(const char *name) { return ns_strdup(getenv(name)); }
#endif

char *ns_read_file(const char *path, size_t *len)
{
    FILE *f = ns_fopen(path, "rb");
    if (!f) return NULL;
    NsBuf b = {0};
    char tmp[65536];
    size_t n;
    while ((n = fread(tmp, 1, sizeof tmp, f)) > 0) nsb_put(&b, tmp, n);
    bool err = ferror(f) != 0;
    fclose(f);
    if (err) { nsb_free(&b); return NULL; }
    if (len) *len = b.len;
    return nsb_detach(&b);
}

/* Writes to a new temporary file next to the target, then renames it over
 * the target, so a crash never leaves a half-written workbook. The temporary
 * file is created exclusively (an existing file or symbolic link with that
 * name makes the write fail instead of being followed). An overwritten file
 * keeps its permissions; a private file is readable by the owner only. */
static bool write_atomic(const char *path, const void *data, size_t len, bool private_file)
{
    NsBuf tmp = {0};
    unsigned char rnd[8];
    if (!ns_os_random_bytes(rnd, sizeof rnd)) {
        uint64_t v = ns_random_u64();
        memcpy(rnd, &v, sizeof rnd);
    }
    nsb_printf(&tmp, "%s.", path);
    for (size_t i = 0; i < sizeof rnd; i++) nsb_printf(&tmp, "%02x", rnd[i]);
    nsb_puts(&tmp, ".tmp");
#if defined(_WIN32)
    (void)private_file; /* the per-user temporary folder is already private */
    FILE *f = ns_fopen(tmp.data, "wbx");
#else
    struct stat st;
    bool keep_mode = !private_file && stat(path, &st) == 0 && S_ISREG(st.st_mode);
    int fd = open(tmp.data, O_WRONLY | O_CREAT | O_EXCL | O_CLOEXEC, private_file ? 0600 : 0666);
    FILE *f = NULL;
    if (fd >= 0) {
        if (keep_mode) (void)fchmod(fd, st.st_mode & 07777);
        f = fdopen(fd, "wb");
        if (!f) { close(fd); ns_remove(tmp.data); }
    }
#endif
    if (!f) { nsb_free(&tmp); return false; }
    bool ok = fwrite(data, 1, len, f) == len;
    ok = (fflush(f) == 0) && ok;
    ok = (fclose(f) == 0) && ok;
    if (ok) {
#if defined(_WIN32)
        wchar_t *wfrom = ns_to_wide(tmp.data), *wto = ns_to_wide(path);
        ok = wfrom && wto && MoveFileExW(wfrom, wto, MOVEFILE_REPLACE_EXISTING | MOVEFILE_WRITE_THROUGH) != 0;
        free(wfrom);
        free(wto);
#else
        ok = rename(tmp.data, path) == 0;
#endif
    }
    if (!ok) ns_remove(tmp.data);
    nsb_free(&tmp);
    return ok;
}

bool ns_write_file_atomic(const char *path, const void *data, size_t len) { return write_atomic(path, data, len, false); }
bool ns_write_file_private(const char *path, const void *data, size_t len) { return write_atomic(path, data, len, true); }

uint64_t ns_hash_bytes(const void *p, size_t n)
{
    const unsigned char *u = p;
    uint64_t h = 0xcbf29ce484222325ull;
    for (size_t i = 0; i < n; i++) {
        h ^= u[i];
        h *= 0x100000001b3ull;
    }
    return h;
}

void ns_sort(void *base, size_t n, size_t size, int (*cmp)(const void *, const void *))
{
    if (n > 1) qsort(base, n, size, cmp);
}
