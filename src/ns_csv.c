/* CSV (RFC 4180) import and export. */
#include "ns_io.h"

/* Calls fn(field, len, row, col) for each field. Returns rows parsed. */
typedef bool (*CsvField)(void *ctx, const char *s, size_t len, size_t row, size_t col);

static size_t csv_walk(const char *text, size_t len, char delim, size_t max_rows, CsvField fn, void *ctx)
{
    size_t i = 0, row = 0, col = 0;
    if (len >= 3 && (unsigned char)text[0] == 0xEF && (unsigned char)text[1] == 0xBB && (unsigned char)text[2] == 0xBF) i = 3;
    NsBuf field = {0};
    bool any = false;
    while (i < len && row < max_rows) {
        nsb_clear(&field);
        bool quoted = false;
        if (text[i] == '"') {
            quoted = true;
            i++;
            while (i < len) {
                if (text[i] == '"') {
                    if (i + 1 < len && text[i + 1] == '"') { nsb_putc(&field, '"'); i += 2; continue; }
                    i++;
                    break;
                }
                nsb_putc(&field, text[i++]);
            }
            /* Text after the closing quote up to the delimiter is kept. */
            while (i < len && text[i] != delim && text[i] != '\n' && text[i] != '\r') nsb_putc(&field, text[i++]);
        } else {
            while (i < len && text[i] != delim && text[i] != '\n' && text[i] != '\r') nsb_putc(&field, text[i++]);
        }
        (void)quoted;
        any = true;
        if (!fn(ctx, nsb_cstr(&field), field.len, row, col)) break;
        if (i < len && text[i] == delim) { i++; col++; if (i == len) { fn(ctx, "", 0, row, col); } continue; }
        if (i < len && text[i] == '\r') i++;
        if (i < len && text[i] == '\n') i++;
        row++;
        col = 0;
        any = false;
    }
    nsb_free(&field);
    return row + (any ? 1 : 0);
}

char ns_csv_detect(const char *text, size_t len)
{
    static const char cands[] = {',', ';', '\t', '|'};
    size_t lines = 0, i = 0;
    size_t counts[4][20] = {{0}};
    bool q = false;
    while (i < len && lines < 20) {
        char c = text[i++];
        if (c == '"') q = !q;
        else if (!q && c == '\n') lines++;
        else if (!q)
            for (int k = 0; k < 4; k++) if (c == cands[k]) counts[k][lines]++;
    }
    if (lines == 0 || (i == len && text[len - 1] != '\n')) lines++;
    if (lines > 20) lines = 20;
    int best = 0;
    double best_score = -1;
    for (int k = 0; k < 4; k++) {
        double sum = 0, consistent = 0;
        for (size_t l = 0; l < lines; l++) {
            sum += (double)counts[k][l];
            if (counts[k][l] && counts[k][l] == counts[k][0]) consistent++;
        }
        double score = sum ? consistent * 1000 + sum : 0;
        if (score > best_score) { best_score = score; best = k; }
    }
    return best_score > 0 ? cands[best] : ',';
}

typedef struct {
    NsBook  *b;
    NsSheet *s;
    uint32_t r0, c0;
    bool     as_text;
    size_t   maxcol;
    size_t   rows;
    char    *err;
    size_t   errlen;
    bool     failed;
} ImportCtx;

static bool import_field(void *ctx, const char *s, size_t len, size_t row, size_t col)
{
    ImportCtx *c = ctx;
    uint64_t r = c->r0 + row, k = c->c0 + col;
    if (r >= NS_MAX_ROWS || k >= NS_MAX_COLS) {
        snprintf(c->err, c->errlen, "the data does not fit on the sheet (row %llu, column %llu)", (unsigned long long)r + 1,
                 (unsigned long long)k + 1);
        c->failed = true;
        return false;
    }
    if (col + 1 > c->maxcol) c->maxcol = col + 1;
    if (row + 1 > c->rows) c->rows = row + 1;
    if (!len) return true;
    if (c->as_text || (len > 0 && s[0] == '=')) {
        /* Formulas in data files are kept as text: a CSV is data. */
        NsArena a = {0};
        ns_set_value(c->b, c->s, (uint32_t)r, (uint32_t)k, nv_str(&a, s, len));
        ns_arena_free(&a);
        return true;
    }
    char err[160];
    if (!ns_set_input(c->b, c->s, (uint32_t)r, (uint32_t)k, s, len, true, err, sizeof err)) {
        NsArena a = {0};
        ns_set_value(c->b, c->s, (uint32_t)r, (uint32_t)k, nv_str(&a, s, len));
        ns_arena_free(&a);
    }
    return true;
}

bool ns_csv_import(NsBook *b, NsSheet *s, const char *text, size_t len, char delim, uint32_t r0, uint32_t c0, bool as_text,
                   size_t *rows, size_t *cols, char *err, size_t errlen)
{
    if (!ns_utf8_valid(text, len)) {
        snprintf(err, errlen, "the file is not UTF-8 text");
        return false;
    }
    ImportCtx c = {b, s, r0, c0, as_text, 0, 0, err, errlen, false};
    csv_walk(text, len, delim, NS_MAX_ROWS, import_field, &c);
    if (rows) *rows = c.rows;
    if (cols) *cols = c.maxcol;
    return !c.failed;
}

typedef struct {
    NsJson *rows;
    NsJson *cur;
    size_t  cur_row;
} ParseCtx;

static bool parse_field(void *ctx, const char *s, size_t len, size_t row, size_t col)
{
    (void)col;
    ParseCtx *p = ctx;
    if (!p->cur || row != p->cur_row) {
        p->cur = nj_arr();
        nj_push(p->rows, p->cur);
        p->cur_row = row;
    }
    nj_push(p->cur, nj_strn(s, len));
    return true;
}

NsJson *ns_csv_parse(const char *text, size_t len, char delim, size_t max_rows)
{
    ParseCtx p = {nj_arr(), NULL, 0};
    csv_walk(text, len, delim, max_rows, parse_field, &p);
    return p.rows;
}

static void put_field(NsBuf *out, const char *s, size_t len, char delim, bool is_text)
{
    bool risky = is_text && len && strchr("=+-@\t\r", s[0]);
    bool quote = risky || (len && (s[0] == ' ' || s[len - 1] == ' '));
    for (size_t i = 0; i < len && !quote; i++)
        if (s[i] == delim || s[i] == '"' || s[i] == '\n' || s[i] == '\r') quote = true;
    if (!quote) { nsb_put(out, s, len); return; }
    nsb_putc(out, '"');
    if (risky) nsb_putc(out, '\''); /* stops other programs evaluating it as a formula */
    for (size_t i = 0; i < len; i++) {
        if (s[i] == '"') nsb_putc(out, '"');
        nsb_putc(out, s[i]);
    }
    nsb_putc(out, '"');
}

char *ns_csv_export(NsBook *b, NsSheet *s, char delim, size_t *len)
{
    ns_recalc(b, true);
    NsBuf out = {0};
    int64_t mr, mc;
    ns_sheet_used(s, &mr, &mc);
    for (int64_t r = 0; r <= mr; r++) {
        for (int64_t c = 0; c <= mc; c++) {
            if (c) nsb_putc(&out, delim);
            NsValue v = ns_sheet_value(s, (uint32_t)r, (uint32_t)c);
            char tmp[64];
            switch (v.t) {
            case NV_NUM: {
                const char *code = ns_numfmt_code(b, ns_style_get(b, ns_cell_style(s, (uint32_t)r, (uint32_t)c))->numfmt);
                if (ns_numfmt_is_date(code)) {
                    char *d = ns_value_display(b, v, ns_cell_style(s, (uint32_t)r, (uint32_t)c), NULL);
                    put_field(&out, d, strlen(d), delim, false);
                    free(d);
                } else {
                    ns_format_general(v.n, 15, tmp, sizeof tmp);
                    nsb_puts(&out, tmp);
                }
                break;
            }
            case NV_STR: put_field(&out, v.s->s, v.s->len, delim, true); break;
            case NV_BOOL: nsb_puts(&out, v.b ? "TRUE" : "FALSE"); break;
            case NV_ERR: nsb_puts(&out, ns_err_name((NsErr)v.err)); break;
            default: break;
            }
        }
        nsb_puts(&out, "\r\n");
    }
    if (len) *len = out.len;
    return out.data ? nsb_detach(&out) : ns_strdup("");
}
