/* Text functions. Positions and lengths count Unicode code points. */
#include "ns_fn.h"

#include <ctype.h>

static NsValue mk(NsEval *e, const char *s, size_t n) { return nv_str(e->arena, s, n); }

static NsValue from_buf(NsEval *e, NsBuf *b)
{
    if (b->len > 32767 * 4) { nsb_free(b); return nv_err(NE_VALUE); }
    NsValue v = mk(e, nsb_cstr(b), b->len);
    nsb_free(b);
    return v;
}

FN(f_len) { (void)argc; STR(0, s); return nv_num((double)ns_utf8_count(s->s, s->len)); }

FN(f_left)
{
    STR(0, s);
    ONUM(1, n, 1);
    if (n < 0) return nv_err(NE_VALUE);
    size_t off = ns_utf8_offset(s->s, s->len, (size_t)n);
    return mk(e, s->s, off);
}

FN(f_right)
{
    STR(0, s);
    ONUM(1, n, 1);
    if (n < 0) return nv_err(NE_VALUE);
    size_t total = ns_utf8_count(s->s, s->len);
    size_t k = (size_t)n >= total ? 0 : total - (size_t)n;
    size_t off = ns_utf8_offset(s->s, s->len, k);
    return mk(e, s->s + off, s->len - off);
}

FN(f_mid)
{
    (void)argc;
    STR(0, s);
    NUM(1, start);
    NUM(2, n);
    if (start < 1 || n < 0) return nv_err(NE_VALUE);
    size_t a = ns_utf8_offset(s->s, s->len, (size_t)start - 1);
    size_t b = ns_utf8_offset(s->s + a, s->len - a, (size_t)n);
    return mk(e, s->s + a, b);
}

FN(f_upper)
{
    (void)argc;
    STR(0, s);
    size_t n;
    char *u = ns_str_upper(s->s, s->len, &n);
    NsValue v = mk(e, u, n);
    free(u);
    return v;
}

FN(f_lower)
{
    (void)argc;
    STR(0, s);
    size_t n;
    char *u = ns_str_lower(s->s, s->len, &n);
    NsValue v = mk(e, u, n);
    free(u);
    return v;
}

static bool is_letter(uint32_t cp)
{
    return (cp < 128 && isalpha((int)cp)) || (cp >= 0xC0 && cp != 0xD7 && cp != 0xF7) || ns_cp_upper(cp) != ns_cp_lower(cp);
}

FN(f_proper)
{
    (void)argc;
    STR(0, s);
    NsBuf b = {0};
    size_t i = 0;
    bool prev_letter = false;
    while (i < s->len) {
        uint32_t cp = ns_utf8_next(s->s, s->len, &i);
        bool letter = is_letter(cp);
        nsb_put_utf8(&b, letter ? (prev_letter ? ns_cp_lower(cp) : ns_cp_upper(cp)) : cp);
        prev_letter = letter;
    }
    return from_buf(e, &b);
}

FN(f_trim)
{
    (void)argc;
    STR(0, s);
    NsBuf b = {0};
    bool space = false;
    for (uint32_t i = 0; i < s->len; i++) {
        char c = s->s[i];
        if (c == ' ') { space = b.len > 0; continue; }
        if (space) nsb_putc(&b, ' ');
        space = false;
        nsb_putc(&b, c);
    }
    return from_buf(e, &b);
}

FN(f_clean)
{
    (void)argc;
    STR(0, s);
    NsBuf b = {0};
    for (uint32_t i = 0; i < s->len; i++)
        if ((unsigned char)s->s[i] >= 32) nsb_putc(&b, s->s[i]);
    return from_buf(e, &b);
}

static const uint16_t cp1252_hi[32] = {
    0x20AC, 0x81, 0x201A, 0x0192, 0x201E, 0x2026, 0x2020, 0x2021, 0x02C6, 0x2030, 0x0160, 0x2039, 0x0152, 0x8D, 0x017D, 0x8F,
    0x90, 0x2018, 0x2019, 0x201C, 0x201D, 0x2022, 0x2013, 0x2014, 0x02DC, 0x2122, 0x0161, 0x203A, 0x0153, 0x9D, 0x017E, 0x0178};

FN(f_char)
{
    (void)argc;
    NUM(0, n);
    n = trunc(n);
    if (n < 1 || n > 255) return nv_err(NE_VALUE);
    uint32_t cp = (n >= 128 && n < 160) ? cp1252_hi[(int)n - 128] : (uint32_t)n;
    char tmp[4];
    int k = ns_utf8_encode(cp, tmp);
    return mk(e, tmp, (size_t)k);
}

FN(f_code)
{
    (void)argc;
    STR(0, s);
    if (!s->len) return nv_err(NE_VALUE);
    size_t i = 0;
    uint32_t cp = ns_utf8_next(s->s, s->len, &i);
    if (cp < 128 || (cp >= 160 && cp < 256)) return nv_num(cp);
    for (int k = 0; k < 32; k++) if (cp1252_hi[k] == cp) return nv_num(128 + k);
    return nv_num('?');
}

FN(f_unichar)
{
    (void)argc;
    NUM(0, n);
    n = trunc(n);
    if (n < 1 || n > 0x10FFFF || (n >= 0xD800 && n <= 0xDFFF)) return nv_err(NE_VALUE);
    char tmp[4];
    int k = ns_utf8_encode((uint32_t)n, tmp);
    return mk(e, tmp, (size_t)k);
}

FN(f_unicode)
{
    (void)argc;
    STR(0, s);
    if (!s->len) return nv_err(NE_VALUE);
    size_t i = 0;
    return nv_num(ns_utf8_next(s->s, s->len, &i));
}

FN(f_exact)
{
    (void)argc;
    STR(0, a);
    STR(1, b);
    return nv_bool(a->len == b->len && memcmp(a->s, b->s, a->len) == 0);
}

typedef struct { NsBuf *b; NsErr err; } CatCtx;

static bool cat_visit(void *ctx, NsValue v, bool fr, uint32_t r, uint32_t c)
{
    (void)fr; (void)r; (void)c;
    CatCtx *cc = ctx;
    char tmp[64];
    switch (v.t) {
    case NV_STR: nsb_put(cc->b, v.s->s, v.s->len); break;
    case NV_NUM: ns_format_general(v.n, 15, tmp, sizeof tmp); nsb_puts(cc->b, tmp); break;
    case NV_BOOL: nsb_puts(cc->b, v.b ? "TRUE" : "FALSE"); break;
    case NV_ERR: cc->err = (NsErr)v.err; return false;
    default: break;
    }
    return true;
}

FN(f_concat)
{
    NsBuf b = {0};
    CatCtx cc = {&b, NE_NONE};
    for (int i = 0; i < argc; i++) {
        if (argv[i].t == NV_REF || argv[i].t == NV_ARR) {
            NsErr err = NE_VALUE;
            NsArray *a = ns_to_array(e, argv[i], &err);
            if (!a) { nsb_free(&b); return nv_err(err); }
            ns_foreach(e, nv_array(a), true, cat_visit, &cc);
        } else {
            cat_visit(&cc, argv[i], false, 0, 0);
        }
        if (cc.err) { nsb_free(&b); return nv_err(cc.err); }
    }
    return from_buf(e, &b);
}

FN(f_concatenate)
{
    NsBuf b = {0};
    CatCtx cc = {&b, NE_NONE};
    for (int i = 0; i < argc; i++) {
        cat_visit(&cc, argv[i], false, 0, 0);
        if (cc.err) { nsb_free(&b); return nv_err(cc.err); }
    }
    return from_buf(e, &b);
}

FN(f_textjoin)
{
    BOOLV(1, ignore_empty);
    NsErr err = NE_VALUE;
    NsArray *delims = ns_to_array(e, argv[0], &err);
    if (!delims) return nv_err(err);
    NsBuf b = {0};
    size_t k = 0;
    bool first = true;
    for (int i = 2; i < argc; i++) {
        NsArray *a = ns_to_array(e, argv[i], &err);
        if (!a) { nsb_free(&b); return nv_err(err); }
        for (size_t j = 0; j < (size_t)a->rows * a->cols; j++) {
            NsValue v = a->v[j];
            if (v.t == NV_ERR) { nsb_free(&b); return v; }
            bool empty = v.t == NV_BLANK || v.t == NV_MISSING || (v.t == NV_STR && v.s->len == 0);
            if (empty && ignore_empty) continue;
            if (!first) {
                NsValue d = delims->v[k++ % ((size_t)delims->rows * delims->cols)];
                NsStr *ds = ns_to_str(e, d, &err);
                if (!ds) { nsb_free(&b); return nv_err(err); }
                nsb_put(&b, ds->s, ds->len);
            }
            first = false;
            CatCtx cc = {&b, NE_NONE};
            cat_visit(&cc, v, false, 0, 0);
        }
    }
    return from_buf(e, &b);
}

FN(f_rept)
{
    (void)argc;
    STR(0, s);
    NUM(1, n);
    n = trunc(n);
    if (n < 0) return nv_err(NE_VALUE);
    if ((double)s->len * n > 32767 * 4.0) return nv_err(NE_VALUE);
    NsBuf b = {0};
    for (long i = 0; i < (long)n; i++) nsb_put(&b, s->s, s->len);
    return from_buf(e, &b);
}

/* Byte offset of the k-th (1-based) code point start, or len. */
static size_t cp_off(const NsStr *s, size_t k) { return ns_utf8_offset(s->s, s->len, k); }

FN(f_find)
{
    STR(0, needle);
    STR(1, hay);
    ONUM(2, start, 1);
    size_t total = ns_utf8_count(hay->s, hay->len);
    if (start < 1 || start > (double)total + 1) return nv_err(NE_VALUE);
    size_t off = cp_off(hay, (size_t)start - 1);
    if (needle->len == 0) return nv_num(start);
    for (size_t i = off; i + needle->len <= hay->len; i++) {
        if (memcmp(hay->s + i, needle->s, needle->len) == 0) return nv_num((double)ns_utf8_count(hay->s, i) + 1);
    }
    return nv_err(NE_VALUE);
}

FN(f_search)
{
    STR(0, needle);
    STR(1, hay);
    ONUM(2, start, 1);
    size_t total = ns_utf8_count(hay->s, hay->len);
    if (start < 1 || start > (double)total + 1) return nv_err(NE_VALUE);
    size_t off = cp_off(hay, (size_t)start - 1);
    if (needle->len == 0) return nv_num(start);
    long pos = ns_wildcard_find(needle->s, needle->len, hay->s, hay->len, off);
    if (pos < 0) return nv_err(NE_VALUE);
    return nv_num((double)ns_utf8_count(hay->s, (size_t)pos) + 1);
}

FN(f_substitute)
{
    STR(0, s);
    STR(1, old);
    STR(2, nw);
    ONUM(3, inst, 0);
    if (HAS(3) && inst < 1) return nv_err(NE_VALUE);
    if (old->len == 0) return mk(e, s->s, s->len);
    NsBuf b = {0};
    size_t i = 0;
    long count = 0;
    while (i < s->len) {
        if (i + old->len <= s->len && memcmp(s->s + i, old->s, old->len) == 0) {
            count++;
            if (!HAS(3) || count == (long)inst) {
                nsb_put(&b, nw->s, nw->len);
                i += old->len;
                continue;
            }
        }
        nsb_putc(&b, s->s[i++]);
    }
    return from_buf(e, &b);
}

FN(f_replace)
{
    (void)argc;
    STR(0, s);
    NUM(1, start);
    NUM(2, n);
    STR(3, nw);
    if (start < 1 || n < 0) return nv_err(NE_VALUE);
    size_t a = cp_off(s, (size_t)start - 1);
    size_t b2 = a + ns_utf8_offset(s->s + a, s->len - a, (size_t)n);
    NsBuf b = {0};
    nsb_put(&b, s->s, a);
    nsb_put(&b, nw->s, nw->len);
    nsb_put(&b, s->s + b2, s->len - b2);
    return from_buf(e, &b);
}

FN(f_t)
{
    (void)argc;
    NsValue v = ns_scalar(e, argv[0]);
    if (v.t == NV_STR) return v;
    if (v.t == NV_ERR) return v;
    return mk(e, "", 0);
}

FN(f_text)
{
    (void)argc;
    NsValue v = ns_scalar(e, argv[0]);
    STR(1, fmt);
    if (v.t == NV_ERR) return v;
    if (v.t == NV_STR) {
        double d;
        if (ns_parse_number_text(v.s->s, v.s->len, &d, NULL)) v = nv_num(d);
    }
    if (v.t == NV_BOOL) return mk(e, v.b ? "TRUE" : "FALSE", v.b ? 4 : 5);
    if (v.t == NV_BLANK) v = nv_num(0);
    NsBuf b = {0};
    ns_numfmt_render(fmt->s, v, &b, NULL);
    return from_buf(e, &b);
}

static void group_thousands(const char *digits, NsBuf *b)
{
    size_t n = strlen(digits);
    for (size_t i = 0; i < n; i++) {
        nsb_putc(b, digits[i]);
        size_t right = n - i - 1;
        if (right > 0 && right % 3 == 0) nsb_putc(b, ',');
    }
}

static NsValue fixed_text(NsEval *e, double x, double dec, bool commas, bool dollar)
{
    dec = trunc(dec);
    if (dec > 127) return nv_err(NE_VALUE);
    double r = ns_round_digits(x, dec);
    char tmp[400];
    snprintf(tmp, sizeof tmp, "%.*f", dec > 0 ? (int)dec : 0, fabs(r));
    char *dot = strchr(tmp, '.');
    NsBuf b = {0};
    bool neg = r < 0;
    if (neg) nsb_putc(&b, dollar ? '(' : '-');
    if (dollar) nsb_putc(&b, '$');
    if (dot) *dot = 0;
    if (commas) group_thousands(tmp, &b);
    else nsb_puts(&b, tmp);
    if (dot) { nsb_putc(&b, '.'); nsb_puts(&b, dot + 1); }
    if (neg && dollar) nsb_putc(&b, ')');
    return from_buf(e, &b);
}

FN(f_fixed)
{
    NUM(0, x);
    ONUM(1, dec, 2);
    OBOOL(2, nocommas, false);
    return fixed_text(e, x, dec, !nocommas, false);
}

FN(f_dollar)
{
    NUM(0, x);
    ONUM(1, dec, 2);
    return fixed_text(e, x, dec, true, true);
}

FN(f_value)
{
    (void)argc;
    NsValue v = ns_scalar(e, argv[0]);
    if (v.t == NV_NUM) return v;
    if (v.t == NV_BLANK) return nv_num(0);
    if (v.t != NV_STR) return nv_err(v.t == NV_ERR ? (NsErr)v.err : NE_VALUE);
    double d;
    if (ns_parse_number_text(v.s->s, v.s->len, &d, NULL)) return nv_num(d);
    return nv_err(NE_VALUE);
}

FN(f_numbervalue)
{
    STR(0, s);
    OSTR(1, dsep, ".");
    OSTR(2, gsep, ",");
    char dc = dsep->len ? dsep->s[0] : '.', gc = gsep->len ? gsep->s[0] : ',';
    if (dc == gc) return nv_err(NE_VALUE);
    NsBuf b = {0};
    int pct = 0;
    bool seen_dec = false;
    for (uint32_t i = 0; i < s->len; i++) {
        char c = s->s[i];
        if (c == ' ' || c == '\t' || c == '\n') continue;
        if (c == gc && !seen_dec) continue;
        if (c == dc) { if (seen_dec) { nsb_free(&b); return nv_err(NE_VALUE); } seen_dec = true; nsb_putc(&b, '.'); continue; }
        if (c == '%') { pct++; continue; }
        nsb_putc(&b, c);
    }
    if (!b.len) { nsb_free(&b); return nv_num(0); }
    char *end;
    double d = strtod(b.data, &end);
    bool ok = *end == 0;
    nsb_free(&b);
    if (!ok) return nv_err(NE_VALUE);
    for (int i = 0; i < pct; i++) d /= 100;
    RET(d);
}

/* Finds delimiter occurrences. Delimiter argument may be an array. */
typedef struct {
    NsStr **d;
    size_t  n;
    bool    ci;
} Delims;

static bool delims_from(NsEval *e, NsValue v, bool ci, Delims *out, NsErr *err)
{
    NsArray *a = ns_to_array(e, v, err);
    if (!a) return false;
    out->n = (size_t)a->rows * a->cols;
    out->d = ns_arena_alloc(e->arena, sizeof(NsStr *) * (out->n ? out->n : 1));
    out->ci = ci;
    for (size_t i = 0; i < out->n; i++) {
        out->d[i] = ns_to_str(e, a->v[i], err);
        if (!out->d[i]) return false;
    }
    return true;
}

/* Longest delimiter matching at byte i; returns its length or 0. */
static size_t delim_at(const Delims *d, const char *s, size_t len, size_t i)
{
    size_t best = 0;
    for (size_t k = 0; k < d->n; k++) {
        size_t n = d->d[k]->len;
        if (!n || i + n > len) continue;
        bool m = d->ci ? ns_strcasecmp_n(s + i, n, d->d[k]->s, n) == 0 : memcmp(s + i, d->d[k]->s, n) == 0;
        if (m && n > best) best = n;
    }
    return best;
}

static NsValue text_side(NsEval *e, int argc, NsValue *argv, bool before)
{
    STR(0, s);
    OINT(2, inst, 1);
    ONUM(3, mode, 0);
    ONUM(4, match_end, 0);
    NsErr err = NE_VALUE;
    Delims d;
    if (!delims_from(e, argv[1], mode != 0, &d, &err)) return nv_err(err);
    if (inst == 0 || (size_t)llabs(inst) > s->len + 1) return nv_err(NE_VALUE);
    /* positions of matches: start and end */
    size_t *starts = ns_arena_alloc(e->arena, sizeof(size_t) * (s->len + 2));
    size_t *ends = ns_arena_alloc(e->arena, sizeof(size_t) * (s->len + 2));
    size_t nm = 0;
    bool empty_delim = false;
    for (size_t k = 0; k < d.n; k++) if (d.d[k]->len == 0) empty_delim = true;
    if (empty_delim) {
        /* Empty delimiter matches at the start (or end when searching backwards). */
        size_t pos = inst > 0 ? 0 : s->len;
        return before ? mk(e, s->s, pos) : mk(e, s->s + pos, s->len - pos);
    }
    for (size_t i = 0; i < s->len;) {
        size_t n = delim_at(&d, s->s, s->len, i);
        if (n) { starts[nm] = i; ends[nm] = i + n; nm++; i += n; }
        else i++;
    }
    if (match_end != 0) { starts[nm] = s->len; ends[nm] = s->len; nm++; }
    size_t idx;
    if (inst > 0) {
        if ((size_t)inst > nm) goto notfound;
        idx = (size_t)inst - 1;
    } else {
        if ((size_t)(-inst) > nm) goto notfound;
        idx = nm - (size_t)(-inst);
    }
    if (before) return mk(e, s->s, starts[idx]);
    return mk(e, s->s + ends[idx], s->len - ends[idx]);
notfound:
    if (HAS(5)) return ns_scalar(e, argv[5]);
    return nv_err(NE_NA);
}

FN(f_textbefore) { return text_side(e, argc, argv, true); }
FN(f_textafter) { return text_side(e, argc, argv, false); }

FN(f_textsplit)
{
    STR(0, s);
    OBOOL(3, ignore_empty, false);
    ONUM(4, mode, 0);
    NsValue pad = HAS(5) ? ns_scalar(e, argv[5]) : nv_err(NE_NA);
    NsErr err = NE_VALUE;
    Delims cd = {0}, rd = {0};
    bool have_cols = HAS(1), have_rows = HAS(2);
    if (have_cols && !delims_from(e, argv[1], mode != 0, &cd, &err)) return nv_err(err);
    if (have_rows && !delims_from(e, argv[2], mode != 0, &rd, &err)) return nv_err(err);
    if (!have_cols && !have_rows) return nv_err(NE_VALUE);
    /* First split rows, then columns. */
    typedef struct { size_t a, b; } Span;
    Span *rows = ns_arena_alloc(e->arena, sizeof(Span) * (s->len + 2));
    size_t nr = 0, st = 0;
    for (size_t i = 0; i <= s->len;) {
        size_t n = (have_rows && i < s->len) ? delim_at(&rd, s->s, s->len, i) : 0;
        if (n || i == s->len) {
            if (!(ignore_empty && i == st)) rows[nr++] = (Span){st, i};
            if (i == s->len) break;
            i += n;
            st = i;
        } else {
            i++;
        }
    }
    if (nr == 0) return nv_err(NE_CALC);
    Span **cells = ns_arena_alloc(e->arena, sizeof(Span *) * nr);
    size_t *ncells = ns_arena_alloc(e->arena, sizeof(size_t) * nr);
    size_t maxc = 0;
    for (size_t r = 0; r < nr; r++) {
        Span *cs = ns_arena_alloc(e->arena, sizeof(Span) * (rows[r].b - rows[r].a + 2));
        size_t nc = 0, cst = rows[r].a;
        for (size_t i = rows[r].a; i <= rows[r].b;) {
            size_t n = (have_cols && i < rows[r].b) ? delim_at(&cd, s->s, rows[r].b, i) : 0;
            if (n || i == rows[r].b) {
                if (!(ignore_empty && i == cst)) cs[nc++] = (Span){cst, i};
                if (i == rows[r].b) break;
                i += n;
                cst = i;
            } else {
                i++;
            }
        }
        cells[r] = cs;
        ncells[r] = nc;
        if (nc > maxc) maxc = nc;
    }
    if (maxc == 0) return nv_err(NE_CALC);
    NsArray *a = ns_array_new(e->arena, (uint32_t)nr, (uint32_t)maxc);
    for (size_t r = 0; r < nr; r++)
        for (size_t c = 0; c < maxc; c++)
            NS_AT(a, r, c) = c < ncells[r] ? mk(e, s->s + cells[r][c].a, cells[r][c].b - cells[r][c].a) : pad;
    return ns_array_or_scalar(a);
}

static void value_text(NsEval *e, NsValue v, bool strict, NsBuf *b)
{
    char tmp[64];
    switch (v.t) {
    case NV_NUM: ns_format_general(v.n, 15, tmp, sizeof tmp); nsb_puts(b, tmp); break;
    case NV_BOOL: nsb_puts(b, v.b ? "TRUE" : "FALSE"); break;
    case NV_ERR: nsb_puts(b, ns_err_name((NsErr)v.err)); break;
    case NV_STR:
        if (strict) {
            nsb_putc(b, '"');
            for (uint32_t i = 0; i < v.s->len; i++) {
                if (v.s->s[i] == '"') nsb_putc(b, '"');
                nsb_putc(b, v.s->s[i]);
            }
            nsb_putc(b, '"');
        } else {
            nsb_put(b, v.s->s, v.s->len);
        }
        break;
    default: break;
    }
    (void)e;
}

FN(f_valuetotext)
{
    ONUM(1, fmt, 0);
    NsBuf b = {0};
    value_text(e, ns_scalar(e, argv[0]), fmt != 0, &b);
    return from_buf(e, &b);
}

FN(f_arraytotext)
{
    ONUM(1, fmt, 0);
    NsErr err = NE_VALUE;
    NsArray *a = ns_to_array(e, argv[0], &err);
    if (!a) return nv_err(err);
    NsBuf b = {0};
    bool strict = fmt != 0;
    if (strict) nsb_putc(&b, '{');
    for (uint32_t r = 0; r < a->rows; r++) {
        for (uint32_t c = 0; c < a->cols; c++) {
            if (r || c) nsb_puts(&b, strict ? (c == 0 ? ";" : ",") : ", ");
            value_text(e, NS_AT(a, r, c), strict, &b);
        }
    }
    if (strict) nsb_putc(&b, '}');
    return from_buf(e, &b);
}

FN(f_encodeurl)
{
    (void)argc;
    STR(0, s);
    NsBuf b = {0};
    static const char hex[] = "0123456789ABCDEF";
    for (uint32_t i = 0; i < s->len; i++) {
        unsigned char c = (unsigned char)s->s[i];
        if (isalnum(c) || c == '-' || c == '_' || c == '.' || c == '~') nsb_putc(&b, (char)c);
        else { nsb_putc(&b, '%'); nsb_putc(&b, hex[c >> 4]); nsb_putc(&b, hex[c & 15]); }
    }
    return from_buf(e, &b);
}

#define TX(name, mn, mx, sc, rf, fl, fn, args, desc) {name, mn, mx, NS_CAT_TEXT, fl, sc, rf, fn, NULL, args, desc}

const NsFunc ns_fn_text[] = {
    TX("ARRAYTOTEXT", 1, 2, S_(2) & ~1u, 0, FN_XLFN, f_arraytotext, "array, [format]", "Array as text"),
    TX("CHAR", 1, 1, S_(1), 0, 0, f_char, "number", "Character for a code (Windows-1252)"),
    TX("CLEAN", 1, 1, S_(1), 0, 0, f_clean, "text", "Remove non-printing characters"),
    TX("CODE", 1, 1, S_(1), 0, 0, f_code, "text", "Code of the first character (Windows-1252)"),
    TX("CONCAT", 1, 255, 0, SALL, FN_XLFN, f_concat, "text1, [text2], ...", "Join text, including ranges"),
    TX("CONCATENATE", 1, 255, SALL, 0, 0, f_concatenate, "text1, [text2], ...", "Join text"),
    TX("DOLLAR", 1, 2, S_(2), 0, 0, f_dollar, "number, [decimals]", "Number as currency text"),
    TX("EXACT", 2, 2, S_(2), 0, 0, f_exact, "text1, text2", "Case-sensitive equality"),
    TX("FIND", 2, 3, S_(3), 0, 0, f_find, "find_text, within_text, [start_num]", "Case-sensitive position of text"),
    TX("FIXED", 1, 3, S_(3), 0, 0, f_fixed, "number, [decimals], [no_commas]", "Number as text with fixed decimals"),
    TX("LEFT", 1, 2, S_(2), 0, 0, f_left, "text, [num_chars]", "Leftmost characters"),
    TX("LEN", 1, 1, S_(1), 0, 0, f_len, "text", "Number of characters"),
    TX("LOWER", 1, 1, S_(1), 0, 0, f_lower, "text", "Lowercase"),
    TX("MID", 3, 3, S_(3), 0, 0, f_mid, "text, start_num, num_chars", "Characters from the middle"),
    TX("NUMBERVALUE", 1, 3, S_(3), 0, FN_XLFN, f_numbervalue, "text, [decimal_separator], [group_separator]", "Locale-independent text to number"),
    TX("PROPER", 1, 1, S_(1), 0, 0, f_proper, "text", "Capitalise each word"),
    TX("REPLACE", 4, 4, S_(4), 0, 0, f_replace, "old_text, start_num, num_chars, new_text", "Replace characters by position"),
    TX("REPT", 2, 2, S_(2), 0, 0, f_rept, "text, number_times", "Repeat text"),
    TX("RIGHT", 1, 2, S_(2), 0, 0, f_right, "text, [num_chars]", "Rightmost characters"),
    TX("SEARCH", 2, 3, S_(3), 0, 0, f_search, "find_text, within_text, [start_num]", "Case-insensitive position with wildcards"),
    TX("SUBSTITUTE", 3, 4, S_(4), 0, 0, f_substitute, "text, old_text, new_text, [instance_num]", "Replace text by content"),
    TX("T", 1, 1, S_(1), 0, FN_ERRARGS, f_t, "value", "Text if the value is text, otherwise empty"),
    TX("TEXT", 2, 2, S_(2), 0, 0, f_text, "value, format_text", "Format a value as text"),
    TX("TEXTAFTER", 2, 6, (S_(6) & ~2u), 0, FN_XLFN, f_textafter, "text, delimiter, [instance_num], [match_mode], [match_end], [if_not_found]", "Text after a delimiter"),
    TX("TEXTBEFORE", 2, 6, (S_(6) & ~2u), 0, FN_XLFN, f_textbefore, "text, delimiter, [instance_num], [match_mode], [match_end], [if_not_found]", "Text before a delimiter"),
    TX("TEXTJOIN", 3, 255, S_(2) & ~1u, SALL & ~3u, FN_XLFN, f_textjoin, "delimiter, ignore_empty, text1, ...", "Join text with a delimiter"),
    TX("TEXTSPLIT", 2, 6, S_(1), 0, FN_XLFN, f_textsplit, "text, col_delimiter, [row_delimiter], [ignore_empty], [match_mode], [pad_with]", "Split text into an array"),
    TX("TRIM", 1, 1, S_(1), 0, 0, f_trim, "text", "Remove extra spaces"),
    TX("UNICHAR", 1, 1, S_(1), 0, FN_XLFN, f_unichar, "number", "Character for a Unicode code point"),
    TX("UNICODE", 1, 1, S_(1), 0, FN_XLFN, f_unicode, "text", "Code point of the first character"),
    TX("UPPER", 1, 1, S_(1), 0, 0, f_upper, "text", "Uppercase"),
    TX("VALUE", 1, 1, S_(1), 0, 0, f_value, "text", "Text to number (dates and times included)"),
    TX("VALUETOTEXT", 1, 2, S_(2), 0, FN_XLFN | FN_ERRARGS, f_valuetotext, "value, [format]", "Value as text"),
    {"ENCODEURL", 1, 1, NS_CAT_WEB, 0, S_(1), 0, f_encodeurl, NULL, "text", "Percent-encode text for a URL"},
};
const size_t ns_fn_text_count = NS_COUNT(ns_fn_text);
