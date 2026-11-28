/* Shared primitives: allocation, growable buffers, arenas, UTF-8 and case
 * folding, small string helpers, randomness and time.
 *
 * Allocation failure policy: ns_alloc/ns_realloc abort the process with a
 * message. Every other module relies on that and does not check for NULL. */
#ifndef NS_BASE_H
#define NS_BASE_H

#include <math.h>
#include <stdarg.h>
#include <stdbool.h>
#include <stddef.h>
#include <stdint.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

#define NS_MAX_ROWS 1048576u
#define NS_MAX_COLS 16384u

#define NS_MIN(a, b) ((a) < (b) ? (a) : (b))
#define NS_MAX(a, b) ((a) > (b) ? (a) : (b))
#define NS_COUNT(a) (sizeof(a) / sizeof((a)[0]))

void *ns_alloc(size_t n);               /* zeroed */
void *ns_realloc(void *p, size_t n);
char *ns_strdup(const char *s);          /* NULL -> NULL */
char *ns_strndup(const char *s, size_t n);

/* Grow *cap until it holds need elements of size elem; returns new pointer. */
void *ns_grow(void *p, size_t *cap, size_t need, size_t elem);
#define NS_PUSH(arr, n, cap, val)                                      \
    do {                                                               \
        if ((n) + 1 > (cap)) (arr) = ns_grow((arr), &(cap), (n) + 1, sizeof(*(arr))); \
        (arr)[(n)++] = (val);                                          \
    } while (0)

/* Growable byte buffer. data is always NUL terminated when non-NULL. */
typedef struct NsBuf {
    char  *data;
    size_t len;
    size_t cap;
} NsBuf;

void  nsb_reserve(NsBuf *b, size_t extra);
void  nsb_put(NsBuf *b, const void *p, size_t n);
void  nsb_puts(NsBuf *b, const char *s);
void  nsb_putc(NsBuf *b, char c);
void  nsb_printf(NsBuf *b, const char *fmt, ...);
void  nsb_vprintf(NsBuf *b, const char *fmt, va_list ap);
void  nsb_put_utf8(NsBuf *b, uint32_t cp);
void  nsb_clear(NsBuf *b);
void  nsb_free(NsBuf *b);
char *nsb_detach(NsBuf *b);             /* caller owns; buffer is reset */
const char *nsb_cstr(NsBuf *b);         /* "" when empty */

/* Bump allocator made of linked blocks. Reset keeps the first block. */
typedef struct NsArenaBlock NsArenaBlock;
typedef struct NsArena {
    NsArenaBlock *head;
    size_t        used_total;
} NsArena;

void *ns_arena_alloc(NsArena *a, size_t n);   /* zeroed, 16-byte aligned */
char *ns_arena_strndup(NsArena *a, const char *s, size_t n);
void  ns_arena_reset(NsArena *a);
void  ns_arena_free(NsArena *a);

/* UTF-8. Decoding replaces malformed sequences with U+FFFD and advances one
 * byte, so loops always terminate. */
uint32_t ns_utf8_next(const char *s, size_t len, size_t *pos);
size_t   ns_utf8_count(const char *s, size_t len);
size_t   ns_utf8_offset(const char *s, size_t len, size_t index); /* byte offset of code point index */
int      ns_utf8_encode(uint32_t cp, char out[4]);
bool     ns_utf8_valid(const char *s, size_t len);

/* Simple case mapping for ASCII, Latin-1, Latin Extended-A, Greek and
 * Cyrillic. Other scripts are returned unchanged. */
uint32_t ns_cp_upper(uint32_t cp);
uint32_t ns_cp_lower(uint32_t cp);
char    *ns_str_upper(const char *s, size_t len, size_t *out_len); /* heap */
char    *ns_str_lower(const char *s, size_t len, size_t *out_len); /* heap */

/* Case-insensitive comparison by folded code points. */
int  ns_strcasecmp_n(const char *a, size_t alen, const char *b, size_t blen);
int  ns_stricmp(const char *a, const char *b);

/* Wildcard match used by COUNTIF/MATCH/SEARCH: '*' any run, '?' one code
 * point, '~' escapes the next character. Case-insensitive. */
bool ns_wildcard_match(const char *pat, size_t plen, const char *s, size_t slen);
/* Returns byte offset of first wildcard match of pat inside s at or after
 * start, or -1. */
long ns_wildcard_find(const char *pat, size_t plen, const char *s, size_t slen, size_t start);

/* Column letters <-> zero-based index. */
int  ns_col_name(uint32_t col, char out[8]);
bool ns_parse_col(const char *s, size_t len, uint32_t *col);
/* "B12" -> col 1 row 11; accepts optional $ markers. */
bool ns_parse_cell_ref(const char *s, size_t len, uint32_t *row, uint32_t *col);

/* Randomness: xoshiro256** seeded from the OS entropy source. */
void     ns_random_seed_os(void);
uint64_t ns_random_u64(void);
double   ns_random_unit(void);  /* [0,1) */
bool     ns_os_random_bytes(void *out, size_t n);

/* Wall clock as a spreadsheet serial in local time, and as Unix seconds. */
double ns_now_serial(void);
double ns_unix_time(void);
void   ns_iso_timestamp(char out[32]); /* UTC, 2026-01-31T12:34:56Z */

/* File helpers. Returns heap buffer (NUL terminated) or NULL. */
/* File system access with UTF-8 paths on every platform. On Windows the
 * narrow C library functions use the legacy code page, so these convert to
 * UTF-16 and call the wide functions; elsewhere they are the C functions. */
FILE *ns_fopen(const char *path, const char *mode);
int   ns_remove(const char *path);
char *ns_getenv(const char *name);            /* UTF-8 copy or NULL; free() it */
#if defined(_WIN32)
#include <wchar.h>
wchar_t *ns_to_wide(const char *utf8);        /* free() the result */
char    *ns_from_wide(const wchar_t *wide);   /* free() the result */
#endif

char *ns_read_file(const char *path, size_t *len);
bool  ns_write_file_atomic(const char *path, const void *data, size_t len);
bool  ns_write_file_private(const char *path, const void *data, size_t len); /* mode 0600 */

uint64_t ns_hash_bytes(const void *p, size_t n); /* FNV-1a 64 */

/* qsort that accepts n == 0 with a NULL base (plain qsort is undefined then). */
void ns_sort(void *base, size_t n, size_t size, int (*cmp)(const void *, const void *));

#endif
