/* Queries: a source (range, table, CSV/JSON text or another query) followed
 * by transformation steps, loaded into a worksheet table. A table in flight
 * is a JSON object {"cols":[names], "rows":[[cell,...],...]} where a cell is
 * a number, string, bool or null. */
#include "ns_app.h"

#include <ctype.h>

typedef struct {
    NsJson *cols;
    NsJson *rows;
} QT;

static NsJson *val_json(NsValue v, NsBook *b, NsSheet *s, uint32_t r, uint32_t c)
{
    switch (v.t) {
    case NV_NUM: return nj_num(v.n);
    case NV_STR: return nj_strn(v.s->s, v.s->len);
    case NV_BOOL: return nj_bool(v.b);
    case NV_ERR: return nj_str(ns_err_name((NsErr)v.err));
    default: (void)b; (void)s; (void)r; (void)c; return nj_null();
    }
}

static int col_index(const QT *t, const char *name)
{
    for (size_t i = 0; i < t->cols->count; i++)
        if (ns_stricmp(nj_as_str(t->cols->items[i], ""), name) == 0) return (int)i;
    return -1;
}

static void qt_free(QT *t)
{
    nj_free(t->cols);
    nj_free(t->rows);
    t->cols = t->rows = NULL;
}

static char *cell_text(const NsJson *v)
{
    if (!v || v->type == NJ_NULL) return ns_strdup("");
    if (v->type == NJ_STR) return ns_strdup(v->s);
    if (v->type == NJ_BOOL) return ns_strdup(v->b ? "TRUE" : "FALSE");
    char buf[40];
    ns_format_general(v->n, 15, buf, sizeof buf);
    return ns_strdup(buf);
}

static bool is_null(const NsJson *v) { return !v || v->type == NJ_NULL || (v->type == NJ_STR && !v->s[0]); }

static int cell_cmp(const NsJson *a, const NsJson *b)
{
    bool an = is_null(a), bn = is_null(b);
    if (an || bn) return an == bn ? 0 : an ? 1 : -1;
    if (a->type == NJ_NUM && b->type == NJ_NUM) return (a->n > b->n) - (a->n < b->n);
    if (a->type == NJ_NUM) return -1;
    if (b->type == NJ_NUM) return 1;
    char *x = cell_text(a), *y = cell_text(b);
    int c = ns_stricmp(x, y);
    free(x);
    free(y);
    return c;
}

static NsBook *g_book;

static bool load_source(NsBook *b, const NsJson *src, QT *t, int depth, char *err, size_t errlen);

static bool run_steps(NsBook *b, const NsJson *query, QT *t, size_t upto, int depth, char *err, size_t errlen);

static const NsJson *find_query(NsBook *b, const char *name)
{
    NsJson *qs = nj_get(b->meta, "queries");
    for (size_t i = 0; qs && i < qs->count; i++)
        if (ns_stricmp(nj_get_str(qs->items[i], "name", ""), name) == 0) return qs->items[i];
    return NULL;
}

static bool eval_query(NsBook *b, const char *name, QT *t, int depth, char *err, size_t errlen)
{
    if (depth > 16) { snprintf(err, errlen, "queries refer to each other in a loop"); return false; }
    const NsJson *q = find_query(b, name);
    if (!q) { snprintf(err, errlen, "query \"%s\" does not exist", name); return false; }
    if (!load_source(b, nj_get(q, "source"), t, depth + 1, err, errlen)) return false;
    return run_steps(b, q, t, SIZE_MAX, depth + 1, err, errlen);
}

static bool load_range(NsBook *b, NsArea a, bool headers, QT *t)
{
    NsSheet *s = ns_book_sheet_by_id(b, a.sheet_id);
    int64_t mr, mc;
    ns_sheet_used(s, &mr, &mc);
    if ((int64_t)a.r2 > mr) a.r2 = (uint32_t)NS_MAX(mr, (int64_t)a.r1);
    if ((int64_t)a.c2 > mc) a.c2 = (uint32_t)NS_MAX(mc, (int64_t)a.c1);
    t->cols = nj_arr();
    t->rows = nj_arr();
    for (uint32_t c = a.c1; c <= a.c2; c++) {
        char buf[32];
        if (headers) {
            char *h = ns_cell_display(b, s, a.r1, c, NULL);
            if (!*h) { free(h); snprintf(buf, sizeof buf, "Column%u", c - a.c1 + 1); nj_push(t->cols, nj_str(buf)); }
            else nj_push(t->cols, nj_str(h)), free(h);
        } else {
            snprintf(buf, sizeof buf, "Column%u", c - a.c1 + 1);
            nj_push(t->cols, nj_str(buf));
        }
    }
    for (uint32_t r = a.r1 + (headers ? 1 : 0); r <= a.r2; r++) {
        NsJson *row = nj_arr();
        for (uint32_t c = a.c1; c <= a.c2; c++) nj_push(row, val_json(ns_sheet_value(s, r, c), b, s, r, c));
        nj_push(t->rows, row);
    }
    return true;
}

static bool load_source(NsBook *b, const NsJson *src, QT *t, int depth, char *err, size_t errlen)
{
    const char *type = nj_get_str(src, "type", "");
    if (!strcmp(type, "range") || !strcmp(type, "table")) {
        NsArea a;
        const char *ref = nj_get_str(src, !strcmp(type, "table") ? "name" : "ref", "");
        bool found = false;
        if (!strcmp(type, "table")) {
            for (size_t i = 0; i < b->nsheets && !found; i++) {
                NsJson *tables = nj_get(b->sheets[i]->meta, "tables");
                for (size_t k = 0; tables && k < tables->count && !found; k++)
                    if (ns_stricmp(nj_get_str(tables->items[k], "name", ""), ref) == 0) {
                        const char *tr = nj_get_str(tables->items[k], "ref", "");
                        found = ns_parse_area(b, b->sheets[i], tr, strlen(tr), &a);
                        if (found && nj_get_bool(tables->items[k], "totals", false) && a.r2 > a.r1) a.r2--;
                    }
            }
        } else {
            found = ns_parse_area(b, b->sheets[b->active < b->nsheets ? b->active : 0], ref, strlen(ref), &a);
        }
        if (!found) { snprintf(err, errlen, "the source \"%s\" was not found", ref); return false; }
        ns_recalc(b, true);
        return load_range(b, a, nj_get_bool(src, "headers", true), t);
    }
    if (!strcmp(type, "csv")) {
        const char *text = nj_get_str(src, "text", "");
        const char *d = nj_get_str(src, "delimiter", "");
        char delim = *d ? (!strcmp(d, "\\t") ? '\t' : d[0]) : ns_csv_detect(text, strlen(text));
        NsJson *rows = ns_csv_parse(text, strlen(text), delim, 1000000);
        t->cols = nj_arr();
        t->rows = nj_arr();
        size_t w = 0;
        for (size_t i = 0; i < rows->count; i++) w = NS_MAX(w, rows->items[i]->count);
        bool headers = nj_get_bool(src, "headers", true) && rows->count > 0;
        for (size_t c = 0; c < w; c++) {
            const char *h = headers ? nj_as_str(nj_at(rows->items[0], c), "") : "";
            char buf[32];
            snprintf(buf, sizeof buf, "Column%zu", c + 1);
            nj_push(t->cols, nj_str(*h ? h : buf));
        }
        for (size_t i = headers ? 1 : 0; i < rows->count; i++) {
            NsJson *row = nj_arr();
            for (size_t c = 0; c < w; c++) {
                const char *v = nj_as_str(nj_at(rows->items[i], c), "");
                double x;
                const char *fmt;
                if (!*v) nj_push(row, nj_null());
                else if (ns_parse_number_text(v, strlen(v), &x, &fmt) && !fmt) nj_push(row, nj_num(x));
                else nj_push(row, nj_str(v));
            }
            nj_push(t->rows, row);
        }
        nj_free(rows);
        return true;
    }
    if (!strcmp(type, "json")) {
        const char *text = nj_get_str(src, "text", "");
        char e2[128];
        NsJson *j = nj_parse(text, strlen(text), e2, sizeof e2);
        if (!j) { snprintf(err, errlen, "the JSON source is not valid: %s", e2); return false; }
        if (j->type == NJ_OBJ) {
            /* A single record. */
            NsJson *arr = nj_arr();
            nj_push(arr, j);
            j = arr;
        }
        if (j->type != NJ_ARR) { nj_free(j); snprintf(err, errlen, "the JSON source must be a list of records"); return false; }
        t->cols = nj_arr();
        t->rows = nj_arr();
        for (size_t i = 0; i < j->count; i++) {
            NsJson *rec = j->items[i];
            if (rec->type != NJ_OBJ) continue;
            for (size_t k = 0; k < rec->count; k++)
                if (col_index(t, rec->keys[k]) < 0) nj_push(t->cols, nj_str(rec->keys[k]));
        }
        for (size_t i = 0; i < j->count; i++) {
            NsJson *rec = j->items[i];
            if (rec->type != NJ_OBJ) continue;
            NsJson *row = nj_arr();
            for (size_t c = 0; c < t->cols->count; c++) {
                NsJson *v = nj_get(rec, nj_as_str(t->cols->items[c], ""));
                if (!v) nj_push(row, nj_null());
                else if (v->type == NJ_ARR || v->type == NJ_OBJ) {
                    char *s = nj_to_string(v);
                    nj_push(row, nj_str(s));
                    free(s);
                } else nj_push(row, nj_clone(v));
            }
            nj_push(t->rows, row);
        }
        nj_free(j);
        return true;
    }
    if (!strcmp(type, "query")) return eval_query(b, nj_get_str(src, "name", ""), t, depth, err, errlen);
    if (!strcmp(type, "blank")) {
        t->cols = nj_arr();
        t->rows = nj_arr();
        nj_push(t->cols, nj_str("Column1"));
        return true;
    }
    snprintf(err, errlen, "unknown source type \"%s\"", type);
    return false;
}

/* ---- step helpers ---- */

static NsJson *cell_at(NsJson *row, int c) { return nj_at(row, (size_t)c); }

static void set_cell(NsJson *row, int c, NsJson *v)
{
    nj_free(row->items[c]);
    row->items[c] = v;
}

static bool need_col(const QT *t, const char *name, int *out, char *err, size_t errlen)
{
    *out = col_index(t, name);
    if (*out < 0) { snprintf(err, errlen, "the column \"%s\" was not found", name); return false; }
    return true;
}

static NsJson *convert(const NsJson *v, const char *type)
{
    if (is_null(v)) return nj_null();
    if (!strcmp(type, "text")) {
        char *s = cell_text(v);
        NsJson *o = nj_str(s);
        free(s);
        return o;
    }
    if (!strcmp(type, "number") || !strcmp(type, "date") || !strcmp(type, "whole")) {
        double x;
        if (v->type == NJ_NUM) x = v->n;
        else if (v->type == NJ_BOOL) x = v->b;
        else if (!ns_parse_number_text(v->s, strlen(v->s), &x, NULL)) return nj_str("#VALUE!");
        if (!strcmp(type, "date")) x = floor(x);
        if (!strcmp(type, "whole")) x = round(x);
        return nj_num(x);
    }
    if (!strcmp(type, "bool")) {
        if (v->type == NJ_BOOL) return nj_bool(v->b);
        if (v->type == NJ_NUM) return nj_bool(v->n != 0);
        if (!ns_stricmp(v->s, "true")) return nj_bool(true);
        if (!ns_stricmp(v->s, "false")) return nj_bool(false);
        return nj_str("#VALUE!");
    }
    return nj_clone(v);
}

static bool match_filter(const NsJson *v, const char *op, const NsJson *val)
{
    if (!strcmp(op, "null")) return is_null(v);
    if (!strcmp(op, "notNull")) return !is_null(v);
    char *a = cell_text(v), *z = cell_text(val);
    bool res = false;
    size_t al = strlen(a), zl = strlen(z);
    if (!strcmp(op, "contains") || !strcmp(op, "notContains")) {
        bool found = false;
        for (size_t i = 0; i + zl <= al && !found; i++)
            if (!ns_strcasecmp_n(a + i, zl, z, zl)) found = true;
        res = !strcmp(op, "contains") ? found : !found;
    } else if (!strcmp(op, "beginsWith")) res = al >= zl && !ns_strcasecmp_n(a, zl, z, zl);
    else if (!strcmp(op, "endsWith")) res = al >= zl && !ns_strcasecmp_n(a + al - zl, zl, z, zl);
    else {
        int c;
        double x;
        if (v && v->type == NJ_NUM && val && (val->type == NJ_NUM || (val->type == NJ_STR && ns_parse_number_text(z, zl, &x, NULL)))) {
            double y = val->type == NJ_NUM ? val->n : x;
            c = (v->n > y) - (v->n < y);
        } else c = ns_stricmp(a, z);
        if (is_null(v)) c = !strcmp(op, "ne") ? 1 : (zl ? -2 : 0);
        if (!strcmp(op, "eq")) res = c == 0;
        else if (!strcmp(op, "ne")) res = c != 0;
        else if (!strcmp(op, "gt")) res = c == 1;
        else if (!strcmp(op, "ge")) res = c == 0 || c == 1;
        else if (!strcmp(op, "lt")) res = c == -1;
        else if (!strcmp(op, "le")) res = c == 0 || c == -1;
    }
    free(a);
    free(z);
    return res;
}

/* Custom column formulas: [Column] references become LET variables. */
static NsJson *eval_custom(NsBook *b, const QT *t, NsJson *row, const char *formula)
{
    NsBuf body = {0}, lets = {0};
    size_t len = strlen(formula), i = formula[0] == '=' ? 1 : 0;
    int nvars = 0;
    bool bad = false;
    while (i < len) {
        char ch = formula[i];
        if (ch == '"') {
            size_t st = i++;
            while (i < len) {
                if (formula[i] == '"') {
                    if (i + 1 < len && formula[i + 1] == '"') { i += 2; continue; }
                    i++;
                    break;
                }
                i++;
            }
            nsb_put(&body, formula + st, i - st);
            continue;
        }
        if (ch == '[') {
            size_t st = ++i;
            while (i < len && formula[i] != ']') i++;
            char *nm = ns_strndup(formula + st, i - st);
            i++;
            int c = col_index(t, nm);
            free(nm);
            if (c < 0) { bad = true; break; }
            NsJson *v = cell_at(row, c);
            nsb_printf(&lets, "_q%d,", nvars);
            if (is_null(v)) nsb_puts(&lets, "\"\"");
            else if (v->type == NJ_NUM) nsb_printf(&lets, "%.17g", v->n);
            else if (v->type == NJ_BOOL) nsb_puts(&lets, v->b ? "TRUE" : "FALSE");
            else {
                nsb_putc(&lets, '"');
                for (const char *p = v->s; *p; p++) {
                    if (*p == '"') nsb_putc(&lets, '"');
                    nsb_putc(&lets, *p);
                }
                nsb_putc(&lets, '"');
            }
            nsb_putc(&lets, ',');
            nsb_printf(&body, "_q%d", nvars++);
            continue;
        }
        nsb_putc(&body, ch);
        i++;
    }
    NsJson *out;
    if (bad) out = nj_str("#NAME?");
    else {
        NsBuf f = {0};
        if (nvars) nsb_printf(&f, "LET(%s%s)", nsb_cstr(&lets), nsb_cstr(&body));
        else nsb_printf(&f, "(%s)", nsb_cstr(&body));
        NsArena a = {0};
        bool ok;
        NsValue v = ns_eval_text(b, b->sheets[0], 0, 0, nsb_cstr(&f), &a, &ok);
        if (v.t == NV_ARR && v.a->rows) v = v.a->v[0];
        out = !ok ? nj_str("#NAME?") : val_json(v, b, NULL, 0, 0);
        ns_arena_free(&a);
        nsb_free(&f);
    }
    nsb_free(&body);
    nsb_free(&lets);
    return out;
}

static char *proper(const char *s)
{
    size_t n = strlen(s), i = 0;
    NsBuf o = {0};
    bool start = true;
    while (i < n) {
        uint32_t cp = ns_utf8_next(s, n, &i);
        bool letter = (cp >= 'a' && cp <= 'z') || (cp >= 'A' && cp <= 'Z') || cp >= 0xC0;
        nsb_put_utf8(&o, letter ? (start ? ns_cp_upper(cp) : ns_cp_lower(cp)) : cp);
        start = !letter;
    }
    return nsb_detach(&o);
}

static NsJson *transform(const NsJson *v, const char *fn)
{
    if (is_null(v)) return nj_null();
    if (!strcmp(fn, "upper") || !strcmp(fn, "lower") || !strcmp(fn, "trim") || !strcmp(fn, "clean") || !strcmp(fn, "proper") || !strcmp(fn, "length")) {
        char *s = cell_text(v);
        NsJson *o;
        size_t l;
        if (!strcmp(fn, "upper")) { char *u = ns_str_upper(s, strlen(s), &l); o = nj_str(u); free(u); }
        else if (!strcmp(fn, "lower")) { char *u = ns_str_lower(s, strlen(s), &l); o = nj_str(u); free(u); }
        else if (!strcmp(fn, "proper")) { char *u = proper(s); o = nj_str(u); free(u); }
        else if (!strcmp(fn, "length")) o = nj_num((double)ns_utf8_count(s, strlen(s)));
        else {
            NsBuf b = {0};
            bool space = false;
            for (const char *p = s; *p; p++) {
                unsigned char ch = (unsigned char)*p;
                if (!strcmp(fn, "clean")) { if (ch >= 32) nsb_putc(&b, (char)ch); continue; }
                if (ch == ' ') { space = b.len > 0; continue; }
                if (space) { nsb_putc(&b, ' '); space = false; }
                nsb_putc(&b, (char)ch);
            }
            o = nj_str(nsb_cstr(&b));
            nsb_free(&b);
        }
        free(s);
        return o;
    }
    if (v->type != NJ_NUM) return nj_str("#VALUE!");
    double x = v->n;
    int y, m, d;
    if (!strcmp(fn, "round")) return nj_num(ns_round_digits(x, 0));
    if (!strcmp(fn, "abs")) return nj_num(fabs(x));
    if (!strcmp(fn, "negate")) return nj_num(-x);
    if (!strcmp(fn, "year") || !strcmp(fn, "month") || !strcmp(fn, "day") || !strcmp(fn, "quarter")) {
        if (!ns_serial_to_ymd(x, &y, &m, &d)) return nj_str("#NUM!");
        return nj_num(!strcmp(fn, "year") ? y : !strcmp(fn, "month") ? m : !strcmp(fn, "day") ? d : (m - 1) / 3 + 1);
    }
    return nj_clone(v);
}

typedef struct {
    double sum, count, nums, min, max;
    NsJson *distinct;
} QAgg;

static bool step(NsBook *b, const NsJson *st, QT *t, int depth, char *err, size_t errlen)
{
    const char *op = nj_get_str(st, "op", "");
    int c;
    if (!strcmp(op, "promoteHeaders")) {
        if (!t->rows->count) return true;
        NsJson *first = nj_take_at(t->rows, 0);
        for (size_t i = 0; i < t->cols->count; i++) {
            char *h = cell_text(nj_at(first, i));
            if (*h) { nj_free(t->cols->items[i]); t->cols->items[i] = nj_str(h); }
            free(h);
        }
        nj_free(first);
    } else if (!strcmp(op, "demoteHeaders")) {
        NsJson *row = nj_arr();
        for (size_t i = 0; i < t->cols->count; i++) {
            nj_push(row, nj_clone(t->cols->items[i]));
            char buf[32];
            snprintf(buf, sizeof buf, "Column%zu", i + 1);
            nj_free(t->cols->items[i]);
            t->cols->items[i] = nj_str(buf);
        }
        nj_insert(t->rows, 0, row);
    } else if (!strcmp(op, "removeColumns") || !strcmp(op, "keepColumns")) {
        NsJson *cols = nj_get(st, "cols");
        bool keep = !strcmp(op, "keepColumns");
        for (size_t i = 0; cols && i < cols->count; i++)
            if (col_index(t, nj_as_str(cols->items[i], "")) < 0) { snprintf(err, errlen, "the column \"%s\" was not found", nj_as_str(cols->items[i], "")); return false; }
        for (int i = (int)t->cols->count - 1; i >= 0; i--) {
            bool listed = false;
            for (size_t k = 0; cols && k < cols->count; k++)
                if (!ns_stricmp(nj_as_str(cols->items[k], ""), nj_as_str(t->cols->items[i], ""))) listed = true;
            if (listed != keep) {
                nj_remove_at(t->cols, (size_t)i);
                for (size_t r = 0; r < t->rows->count; r++) nj_remove_at(t->rows->items[r], (size_t)i);
            }
        }
    } else if (!strcmp(op, "renameColumn")) {
        if (!need_col(t, nj_get_str(st, "from", ""), &c, err, errlen)) return false;
        const char *to = nj_get_str(st, "to", "");
        int other = col_index(t, to);
        if (!*to || (other >= 0 && other != c)) { snprintf(err, errlen, "the column name \"%s\" is empty or already used", to); return false; }
        nj_free(t->cols->items[c]);
        t->cols->items[c] = nj_str(to);
    } else if (!strcmp(op, "reorderColumns")) {
        NsJson *cols = nj_get(st, "cols");
        size_t n = t->cols->count;
        int *perm = ns_alloc(sizeof(int) * (n + 1));
        size_t k = 0;
        bool *used = ns_alloc(n + 1);
        for (size_t i = 0; cols && i < cols->count; i++) {
            int ci = col_index(t, nj_as_str(cols->items[i], ""));
            if (ci >= 0 && !used[ci]) { perm[k++] = ci; used[ci] = true; }
        }
        for (size_t i = 0; i < n; i++) if (!used[i]) perm[k++] = (int)i;
        NsJson *nc = nj_arr();
        for (size_t i = 0; i < n; i++) nj_push(nc, nj_clone(t->cols->items[perm[i]]));
        nj_free(t->cols);
        t->cols = nc;
        for (size_t r = 0; r < t->rows->count; r++) {
            NsJson *row = t->rows->items[r], *nr = nj_arr();
            for (size_t i = 0; i < n; i++) nj_push(nr, nj_clone(nj_at(row, (size_t)perm[i])));
            nj_free(row);
            t->rows->items[r] = nr;
        }
        free(perm);
        free(used);
    } else if (!strcmp(op, "changeType")) {
        if (!need_col(t, nj_get_str(st, "col", ""), &c, err, errlen)) return false;
        const char *type = nj_get_str(st, "type", "any");
        for (size_t r = 0; r < t->rows->count; r++) set_cell(t->rows->items[r], c, convert(cell_at(t->rows->items[r], c), type));
    } else if (!strcmp(op, "filter")) {
        if (!need_col(t, nj_get_str(st, "col", ""), &c, err, errlen)) return false;
        const char *cmp = nj_get_str(st, "cmp", "eq");
        NsJson *val = nj_get(st, "value");
        for (int r = (int)t->rows->count - 1; r >= 0; r--)
            if (!match_filter(cell_at(t->rows->items[r], c), cmp, val)) nj_remove_at(t->rows, (size_t)r);
    } else if (!strcmp(op, "sort")) {
        NsJson *keys = nj_get(st, "keys");
        NsJson *one = NULL;
        if (!keys) {
            one = nj_arr();
            NsJson *k = nj_obj();
            nj_set(k, "col", nj_str(nj_get_str(st, "col", "")));
            nj_set(k, "desc", nj_bool(nj_get_bool(st, "desc", false)));
            nj_push(one, k);
            keys = one;
        }
        int kc[16];
        bool kd[16];
        size_t nk = NS_MIN(keys->count, 16);
        for (size_t i = 0; i < nk; i++) {
            if (!need_col(t, nj_get_str(keys->items[i], "col", ""), &kc[i], err, errlen)) { nj_free(one); return false; }
            kd[i] = nj_get_bool(keys->items[i], "desc", false);
        }
        /* Stable insertion sort by merge passes. */
        size_t n = t->rows->count;
        NsJson **tmp = ns_alloc(sizeof(NsJson *) * (n + 1));
        for (size_t w = 1; w < n; w *= 2) {
            for (size_t lo = 0; lo < n; lo += 2 * w) {
                size_t mid = NS_MIN(lo + w, n), hi = NS_MIN(lo + 2 * w, n), i = lo, j = mid, k = lo;
                while (i < mid && j < hi) {
                    int cmpv = 0;
                    for (size_t q = 0; q < nk && !cmpv; q++) {
                        cmpv = cell_cmp(cell_at(t->rows->items[j], kc[q]), cell_at(t->rows->items[i], kc[q]));
                        if (kd[q]) cmpv = -cmpv;
                    }
                    tmp[k++] = cmpv < 0 ? t->rows->items[j++] : t->rows->items[i++];
                }
                while (i < mid) tmp[k++] = t->rows->items[i++];
                while (j < hi) tmp[k++] = t->rows->items[j++];
            }
            memcpy(t->rows->items, tmp, sizeof(NsJson *) * n);
        }
        free(tmp);
        nj_free(one);
    } else if (!strcmp(op, "removeDuplicates")) {
        NsJson *cols = nj_get(st, "cols");
        int ci[64];
        size_t nci = 0;
        for (size_t i = 0; cols && i < cols->count && nci < 64; i++)
            if (!need_col(t, nj_as_str(cols->items[i], ""), &ci[nci++], err, errlen)) return false;
        NsJson *seen = nj_obj();
        for (size_t r = 0; r < t->rows->count;) {
            NsBuf key = {0};
            NsJson *row = t->rows->items[r];
            size_t n = nci ? nci : row->count;
            for (size_t k = 0; k < n; k++) {
                char *s = cell_text(nj_at(row, nci ? (size_t)ci[k] : k));
                size_t l;
                char *low = ns_str_lower(s, strlen(s), &l);
                nsb_puts(&key, low);
                nsb_putc(&key, '\x1f');
                free(s);
                free(low);
            }
            if (nj_get(seen, nsb_cstr(&key))) nj_remove_at(t->rows, r);
            else { nj_set(seen, nsb_cstr(&key), nj_bool(true)); r++; }
            nsb_free(&key);
        }
        nj_free(seen);
    } else if (!strcmp(op, "removeBlankRows")) {
        for (int r = (int)t->rows->count - 1; r >= 0; r--) {
            NsJson *row = t->rows->items[r];
            bool blank = true;
            for (size_t k = 0; k < row->count && blank; k++) if (!is_null(row->items[k])) blank = false;
            if (blank) nj_remove_at(t->rows, (size_t)r);
        }
    } else if (!strcmp(op, "keepTop") || !strcmp(op, "removeTop") || !strcmp(op, "keepBottom") || !strcmp(op, "removeBottom")) {
        size_t n = (size_t)NS_MAX(0, nj_get_int(st, "n", 0)), total = t->rows->count;
        if (n > total) n = total;
        if (!strcmp(op, "keepTop")) while (t->rows->count > n) nj_remove_at(t->rows, t->rows->count - 1);
        else if (!strcmp(op, "removeTop")) for (size_t i = 0; i < n; i++) nj_remove_at(t->rows, 0);
        else if (!strcmp(op, "keepBottom")) while (t->rows->count > n) nj_remove_at(t->rows, 0);
        else for (size_t i = 0; i < n; i++) nj_remove_at(t->rows, t->rows->count - 1);
    } else if (!strcmp(op, "fillDown") || !strcmp(op, "fillUp")) {
        if (!need_col(t, nj_get_str(st, "col", ""), &c, err, errlen)) return false;
        bool down = !strcmp(op, "fillDown");
        NsJson *last = NULL;
        size_t n = t->rows->count;
        for (size_t k = 0; k < n; k++) {
            size_t r = down ? k : n - 1 - k;
            NsJson *v = cell_at(t->rows->items[r], c);
            if (is_null(v)) { if (last) set_cell(t->rows->items[r], c, nj_clone(last)); }
            else last = v;
        }
    } else if (!strcmp(op, "replaceValues")) {
        if (!need_col(t, nj_get_str(st, "col", ""), &c, err, errlen)) return false;
        const char *find = nj_get_str(st, "find", ""), *rep = nj_get_str(st, "replace", "");
        bool whole = nj_get_bool(st, "whole", false);
        size_t fl = strlen(find);
        for (size_t r = 0; r < t->rows->count; r++) {
            NsJson *v = cell_at(t->rows->items[r], c);
            char *s = cell_text(v);
            if (whole || !fl) {
                if (!strcmp(s, find)) {
                    double x;
                    if (v && v->type == NJ_NUM && ns_parse_number_text(rep, strlen(rep), &x, NULL)) set_cell(t->rows->items[r], c, nj_num(x));
                    else set_cell(t->rows->items[r], c, *rep ? nj_str(rep) : nj_null());
                }
            } else if (v && v->type == NJ_STR && strstr(s, find)) {
                NsBuf o = {0};
                for (const char *p = s; *p;) {
                    if (!strncmp(p, find, fl)) { nsb_puts(&o, rep); p += fl; }
                    else nsb_putc(&o, *p++);
                }
                set_cell(t->rows->items[r], c, nj_str(nsb_cstr(&o)));
                nsb_free(&o);
            }
            free(s);
        }
    } else if (!strcmp(op, "transform")) {
        if (!need_col(t, nj_get_str(st, "col", ""), &c, err, errlen)) return false;
        const char *fn = nj_get_str(st, "fn", "");
        for (size_t r = 0; r < t->rows->count; r++) set_cell(t->rows->items[r], c, transform(cell_at(t->rows->items[r], c), fn));
    } else if (!strcmp(op, "splitColumn")) {
        if (!need_col(t, nj_get_str(st, "col", ""), &c, err, errlen)) return false;
        const char *d = nj_get_str(st, "delimiter", ",");
        size_t dl = strlen(d);
        if (!dl) { snprintf(err, errlen, "enter a delimiter"); return false; }
        size_t parts = 1;
        for (size_t r = 0; r < t->rows->count; r++) {
            char *s = cell_text(cell_at(t->rows->items[r], c));
            size_t k = 1;
            for (const char *p = strstr(s, d); p; p = strstr(p + dl, d)) k++;
            parts = NS_MAX(parts, k);
            free(s);
        }
        if (parts > 256) parts = 256;
        const char *base = nj_as_str(t->cols->items[c], "Column");
        char *basecopy = ns_strdup(base);
        for (size_t k = 0; k < parts; k++) {
            char buf[300];
            snprintf(buf, sizeof buf, "%s.%zu", basecopy, k + 1);
            if (k == 0) { nj_free(t->cols->items[c]); t->cols->items[c] = nj_str(buf); }
            else nj_insert(t->cols, (size_t)c + k, nj_str(buf));
        }
        free(basecopy);
        for (size_t r = 0; r < t->rows->count; r++) {
            NsJson *row = t->rows->items[r];
            char *s = cell_text(cell_at(row, c));
            bool was_null = is_null(cell_at(row, c));
            const char *p = s;
            for (size_t k = 0; k < parts; k++) {
                const char *q = p ? strstr(p, d) : NULL;
                if (k == parts - 1) q = NULL;
                NsJson *v;
                if (!p || was_null) v = nj_null();
                else {
                    size_t len = q ? (size_t)(q - p) : strlen(p);
                    double x;
                    const char *fmt;
                    if (ns_parse_number_text(p, len, &x, &fmt) && !fmt) v = nj_num(x);
                    else v = nj_strn(p, len);
                }
                if (k == 0) set_cell(row, c, v);
                else nj_insert(row, (size_t)c + k, v);
                p = q ? q + dl : NULL;
            }
            free(s);
        }
    } else if (!strcmp(op, "mergeColumns")) {
        NsJson *cols = nj_get(st, "cols");
        if (!cols || cols->count < 2) { snprintf(err, errlen, "select at least two columns to merge"); return false; }
        int ci[64];
        size_t n = NS_MIN(cols->count, 64);
        for (size_t i = 0; i < n; i++) if (!need_col(t, nj_as_str(cols->items[i], ""), &ci[i], err, errlen)) return false;
        const char *sep = nj_get_str(st, "separator", "");
        for (size_t r = 0; r < t->rows->count; r++) {
            NsBuf o = {0};
            for (size_t i = 0; i < n; i++) {
                char *s = cell_text(cell_at(t->rows->items[r], ci[i]));
                if (i) nsb_puts(&o, sep);
                nsb_puts(&o, s);
                free(s);
            }
            nj_push(t->rows->items[r], nj_str(nsb_cstr(&o)));
            nsb_free(&o);
        }
        nj_push(t->cols, nj_str(nj_get_str(st, "name", "Merged")));
        /* Remove the merged source columns, highest index first. */
        for (size_t i = 0; i < n; i++)
            for (size_t j = i + 1; j < n; j++) if (ci[j] > ci[i]) { int x = ci[i]; ci[i] = ci[j]; ci[j] = x; }
        for (size_t i = 0; i < n; i++) {
            nj_remove_at(t->cols, (size_t)ci[i]);
            for (size_t r = 0; r < t->rows->count; r++) nj_remove_at(t->rows->items[r], (size_t)ci[i]);
        }
    } else if (!strcmp(op, "addColumn")) {
        const char *name = nj_get_str(st, "name", "Custom");
        if (col_index(t, name) >= 0) { snprintf(err, errlen, "the column \"%s\" already exists", name); return false; }
        const char *f = nj_get_str(st, "formula", "");
        for (size_t r = 0; r < t->rows->count; r++) nj_push(t->rows->items[r], eval_custom(b, t, t->rows->items[r], f));
        nj_push(t->cols, nj_str(name));
    } else if (!strcmp(op, "addIndex")) {
        double start = nj_get_num(st, "start", 1), inc = nj_get_num(st, "step", 1);
        for (size_t r = 0; r < t->rows->count; r++) nj_push(t->rows->items[r], nj_num(start + inc * (double)r));
        nj_push(t->cols, nj_str(nj_get_str(st, "name", "Index")));
    } else if (!strcmp(op, "groupBy")) {
        NsJson *keys = nj_get(st, "keys"), *aggs = nj_get(st, "aggs");
        int kc[32], ac[32];
        size_t nk = keys ? NS_MIN(keys->count, 32) : 0, na = aggs ? NS_MIN(aggs->count, 32) : 0;
        for (size_t i = 0; i < nk; i++) if (!need_col(t, nj_as_str(keys->items[i], ""), &kc[i], err, errlen)) return false;
        for (size_t i = 0; i < na; i++) {
            const char *fn = nj_get_str(aggs->items[i], "fn", "sum");
            if (!strcmp(fn, "countRows")) { ac[i] = -1; continue; }
            if (!need_col(t, nj_get_str(aggs->items[i], "col", ""), &ac[i], err, errlen)) return false;
        }
        NsJson *index = nj_obj(), *out = nj_arr();
        QAgg *acc = NULL;
        size_t ngroups = 0, cap = 0;
        for (size_t r = 0; r < t->rows->count; r++) {
            NsJson *row = t->rows->items[r];
            NsBuf key = {0};
            for (size_t i = 0; i < nk; i++) {
                char *s = cell_text(cell_at(row, kc[i]));
                size_t l;
                char *low = ns_str_lower(s, strlen(s), &l);
                nsb_puts(&key, low);
                nsb_putc(&key, '\x1f');
                free(s);
                free(low);
            }
            NsJson *gi = nj_get(index, nsb_cstr(&key));
            size_t g;
            if (gi) g = (size_t)gi->n;
            else {
                g = ngroups++;
                nj_set(index, nsb_cstr(&key), nj_num((double)g));
                NsJson *orow = nj_arr();
                for (size_t i = 0; i < nk; i++) nj_push(orow, nj_clone(cell_at(row, kc[i])));
                nj_push(out, orow);
                if (na > 0) {
                    if (ngroups * na > cap) {
                        size_t nc = NS_MAX(cap * 2, ngroups * na + 16);
                        acc = ns_realloc(acc, sizeof(QAgg) * nc);
                        cap = nc;
                    }
                    memset(&acc[g * na], 0, sizeof(QAgg) * na);
                }
            }
            nsb_free(&key);
            for (size_t i = 0; acc && i < na; i++) {
                QAgg *a = &acc[g * na + i];
                a->count++;
                if (ac[i] < 0) continue;
                NsJson *v = cell_at(row, ac[i]);
                if (!strcmp(nj_get_str(aggs->items[i], "fn", "sum"), "countDistinct")) {
                    if (!a->distinct) a->distinct = nj_obj();
                    char *s = cell_text(v);
                    nj_set(a->distinct, s, nj_bool(true));
                    free(s);
                }
                if (v && v->type == NJ_NUM) {
                    if (!a->nums || v->n < a->min) a->min = v->n;
                    if (!a->nums || v->n > a->max) a->max = v->n;
                    a->nums++;
                    a->sum += v->n;
                }
            }
        }
        for (size_t g = 0; g < ngroups; g++)
            for (size_t i = 0; i < na; i++) {
                QAgg *a = &acc[g * na + i];
                const char *fn = nj_get_str(aggs->items[i], "fn", "sum");
                NsJson *v;
                if (!strcmp(fn, "count") || !strcmp(fn, "countRows")) v = nj_num(a->count);
                else if (!strcmp(fn, "countDistinct")) v = nj_num(a->distinct ? (double)a->distinct->count : 0);
                else if (!strcmp(fn, "average")) v = a->nums ? nj_num(a->sum / a->nums) : nj_null();
                else if (!strcmp(fn, "min")) v = a->nums ? nj_num(a->min) : nj_null();
                else if (!strcmp(fn, "max")) v = a->nums ? nj_num(a->max) : nj_null();
                else v = nj_num(a->sum);
                nj_push(out->items[g], v);
                nj_free(a->distinct);
            }
        free(acc);
        nj_free(index);
        NsJson *ncols = nj_arr();
        for (size_t i = 0; i < nk; i++) nj_push(ncols, nj_clone(t->cols->items[kc[i]]));
        for (size_t i = 0; i < na; i++) {
            const char *nm = nj_get_str(aggs->items[i], "name", NULL);
            char buf[300];
            if (!nm) {
                snprintf(buf, sizeof buf, "%s of %s", nj_get_str(aggs->items[i], "fn", "sum"), nj_get_str(aggs->items[i], "col", "rows"));
                nm = buf;
            }
            nj_push(ncols, nj_str(nm));
        }
        qt_free(t);
        t->cols = ncols;
        t->rows = out;
    } else if (!strcmp(op, "unpivot")) {
        NsJson *cols = nj_get(st, "cols");
        bool others = nj_get_bool(st, "others", false);
        size_t n = t->cols->count;
        bool *sel = ns_alloc(n + 1);
        for (size_t i = 0; cols && i < cols->count; i++) {
            int ci;
            if (!need_col(t, nj_as_str(cols->items[i], ""), &ci, err, errlen)) { free(sel); return false; }
            sel[ci] = true;
        }
        if (others) for (size_t i = 0; i < n; i++) sel[i] = !sel[i];
        NsJson *ncols = nj_arr(), *nrows = nj_arr();
        for (size_t i = 0; i < n; i++) if (!sel[i]) nj_push(ncols, nj_clone(t->cols->items[i]));
        nj_push(ncols, nj_str(nj_get_str(st, "attribute", "Attribute")));
        nj_push(ncols, nj_str(nj_get_str(st, "value", "Value")));
        for (size_t r = 0; r < t->rows->count; r++) {
            NsJson *row = t->rows->items[r];
            for (size_t i = 0; i < n; i++) {
                if (!sel[i] || is_null(cell_at(row, (int)i))) continue;
                NsJson *nr = nj_arr();
                for (size_t k = 0; k < n; k++) if (!sel[k]) nj_push(nr, nj_clone(cell_at(row, (int)k)));
                nj_push(nr, nj_clone(t->cols->items[i]));
                nj_push(nr, nj_clone(cell_at(row, (int)i)));
                nj_push(nrows, nr);
            }
        }
        free(sel);
        qt_free(t);
        t->cols = ncols;
        t->rows = nrows;
    } else if (!strcmp(op, "pivotColumn")) {
        int pc, vc;
        if (!need_col(t, nj_get_str(st, "col", ""), &pc, err, errlen) || !need_col(t, nj_get_str(st, "values", ""), &vc, err, errlen)) return false;
        const char *fn = nj_get_str(st, "fn", "sum");
        NsJson *newcols = nj_arr();
        for (size_t r = 0; r < t->rows->count; r++) {
            char *s = cell_text(cell_at(t->rows->items[r], pc));
            bool have = false;
            for (size_t k = 0; k < newcols->count && !have; k++) if (!ns_stricmp(nj_as_str(newcols->items[k], ""), s)) have = true;
            if (!have && newcols->count < 1000) nj_push(newcols, nj_str(s));
            free(s);
        }
        size_t n = t->cols->count;
        NsJson *index = nj_obj(), *nrows = nj_arr(), *ncols = nj_arr();
        for (size_t i = 0; i < n; i++) if ((int)i != pc && (int)i != vc) nj_push(ncols, nj_clone(t->cols->items[i]));
        size_t base = ncols->count;
        for (size_t k = 0; k < newcols->count; k++) nj_push(ncols, nj_clone(newcols->items[k]));
        for (size_t r = 0; r < t->rows->count; r++) {
            NsJson *row = t->rows->items[r];
            NsBuf key = {0};
            for (size_t i = 0; i < n; i++) {
                if ((int)i == pc || (int)i == vc) continue;
                char *s = cell_text(cell_at(row, (int)i));
                nsb_puts(&key, s);
                nsb_putc(&key, '\x1f');
                free(s);
            }
            NsJson *gi = nj_get(index, nsb_cstr(&key));
            NsJson *orow;
            if (gi) orow = nrows->items[(size_t)gi->n];
            else {
                nj_set(index, nsb_cstr(&key), nj_num((double)nrows->count));
                orow = nj_arr();
                for (size_t i = 0; i < n; i++) if ((int)i != pc && (int)i != vc) nj_push(orow, nj_clone(cell_at(row, (int)i)));
                for (size_t k = 0; k < newcols->count; k++) nj_push(orow, nj_null());
                nj_push(nrows, orow);
            }
            nsb_free(&key);
            char *s = cell_text(cell_at(row, pc));
            size_t k;
            for (k = 0; k < newcols->count; k++) if (!ns_stricmp(nj_as_str(newcols->items[k], ""), s)) break;
            free(s);
            if (k == newcols->count) continue;
            NsJson *cur = orow->items[base + k], *v = cell_at(row, vc);
            if (!strcmp(fn, "count")) set_cell(orow, (int)(base + k), nj_num((is_null(cur) ? 0 : cur->n) + (is_null(v) ? 0 : 1)));
            else if (!strcmp(fn, "none")) set_cell(orow, (int)(base + k), nj_clone(v));
            else if (v && v->type == NJ_NUM) {
                double prev = is_null(cur) ? NAN : cur->n, x = v->n;
                double res = isnan(prev) ? x : !strcmp(fn, "min") ? fmin(prev, x) : !strcmp(fn, "max") ? fmax(prev, x) : prev + x;
                set_cell(orow, (int)(base + k), nj_num(res));
            }
        }
        nj_free(index);
        nj_free(newcols);
        qt_free(t);
        t->cols = ncols;
        t->rows = nrows;
    } else if (!strcmp(op, "transpose")) {
        size_t n = t->cols->count, m = t->rows->count;
        NsJson *ncols = nj_arr(), *nrows = nj_arr();
        for (size_t r = 0; r < m; r++) {
            char buf[32];
            snprintf(buf, sizeof buf, "Column%zu", r + 1);
            nj_push(ncols, nj_str(buf));
        }
        for (size_t c2 = 0; c2 < n; c2++) {
            NsJson *row = nj_arr();
            for (size_t r = 0; r < m; r++) nj_push(row, nj_clone(cell_at(t->rows->items[r], (int)c2)));
            nj_push(nrows, row);
        }
        qt_free(t);
        t->cols = ncols;
        t->rows = nrows;
    } else if (!strcmp(op, "append")) {
        NsJson *qs = nj_get(st, "queries");
        for (size_t i = 0; qs && i < qs->count; i++) {
            QT o = {0};
            if (!eval_query(b, nj_as_str(qs->items[i], ""), &o, depth + 1, err, errlen)) return false;
            for (size_t k = 0; k < o.cols->count; k++)
                if (col_index(t, nj_as_str(o.cols->items[k], "")) < 0) {
                    nj_push(t->cols, nj_clone(o.cols->items[k]));
                    for (size_t r = 0; r < t->rows->count; r++) nj_push(t->rows->items[r], nj_null());
                }
            for (size_t r = 0; r < o.rows->count; r++) {
                NsJson *row = nj_arr();
                for (size_t k = 0; k < t->cols->count; k++) {
                    int oc = col_index(&o, nj_as_str(t->cols->items[k], ""));
                    nj_push(row, oc >= 0 ? nj_clone(cell_at(o.rows->items[r], oc)) : nj_null());
                }
                nj_push(t->rows, row);
            }
            qt_free(&o);
        }
    } else if (!strcmp(op, "merge")) {
        QT o = {0};
        if (!eval_query(b, nj_get_str(st, "query", ""), &o, depth + 1, err, errlen)) return false;
        int lc, rc;
        if (!need_col(t, nj_get_str(st, "left", ""), &lc, err, errlen) || !need_col(&o, nj_get_str(st, "right", ""), &rc, err, errlen)) {
            qt_free(&o);
            return false;
        }
        const char *kind = nj_get_str(st, "kind", "left");
        const char *prefix = nj_get_str(st, "prefix", nj_get_str(st, "query", "Right"));
        bool anti_left = !strcmp(kind, "leftAnti"), inner = !strcmp(kind, "inner"), full = !strcmp(kind, "full");
        bool *matched_right = ns_alloc(o.rows->count + 1);
        NsJson *nrows = nj_arr();
        size_t lw = t->cols->count, rw = o.cols->count;
        for (size_t r = 0; r < t->rows->count; r++) {
            NsJson *row = t->rows->items[r];
            bool any = false;
            for (size_t k = 0; k < o.rows->count; k++) {
                if (cell_cmp(cell_at(row, lc), cell_at(o.rows->items[k], rc)) != 0 || is_null(cell_at(row, lc))) continue;
                any = true;
                matched_right[k] = true;
                if (anti_left) break;
                NsJson *nr = nj_clone(row);
                for (size_t c2 = 0; c2 < rw; c2++) nj_push(nr, nj_clone(cell_at(o.rows->items[k], (int)c2)));
                nj_push(nrows, nr);
            }
            if (!any && !inner) {
                NsJson *nr = nj_clone(row);
                if (!anti_left)
                    for (size_t c2 = 0; c2 < rw; c2++) nj_push(nr, nj_null());
                nj_push(nrows, nr);
            }
        }
        if (full)
            for (size_t k = 0; k < o.rows->count; k++) {
                if (matched_right[k]) continue;
                NsJson *nr = nj_arr();
                for (size_t c2 = 0; c2 < lw; c2++) nj_push(nr, nj_null());
                for (size_t c2 = 0; c2 < rw; c2++) nj_push(nr, nj_clone(cell_at(o.rows->items[k], (int)c2)));
                nj_push(nrows, nr);
            }
        if (!anti_left)
            for (size_t c2 = 0; c2 < rw; c2++) {
                char buf[512];
                snprintf(buf, sizeof buf, "%s.%s", prefix, nj_as_str(o.cols->items[c2], ""));
                nj_push(t->cols, nj_str(buf));
            }
        nj_free(t->rows);
        t->rows = nrows;
        free(matched_right);
        qt_free(&o);
    } else {
        snprintf(err, errlen, "unknown step \"%s\"", op);
        return false;
    }
    return true;
}

static bool run_steps(NsBook *b, const NsJson *query, QT *t, size_t upto, int depth, char *err, size_t errlen)
{
    NsJson *steps = nj_get(query, "steps");
    for (size_t i = 0; steps && i < steps->count && i < upto; i++) {
        char e2[300];
        if (!step(b, steps->items[i], t, depth, e2, sizeof e2)) {
            snprintf(err, errlen, "step %zu (%s): %s", i + 1, nj_get_str(steps->items[i], "op", "?"), e2);
            return false;
        }
    }
    return true;
}

NsJson *ns_query_preview(NsBook *b, const NsJson *query, size_t max_rows, char *err, size_t errlen)
{
    g_book = b;
    QT t = {0};
    size_t upto = (size_t)nj_get_int(query, "previewStep", -1);
    if (!load_source(b, nj_get(query, "source"), &t, 0, err, errlen)) return NULL;
    if (!run_steps(b, query, &t, upto, 0, err, errlen)) { qt_free(&t); return NULL; }
    NsJson *out = nj_obj();
    size_t total = t.rows->count;
    while (t.rows->count > max_rows) nj_remove_at(t.rows, t.rows->count - 1);
    nj_set(out, "cols", t.cols);
    nj_set(out, "rows", t.rows);
    nj_set(out, "total", nj_num((double)total));
    return out;
}

static void table_name_for(NsBook *b, const char *base, char *out, size_t cap)
{
    char clean[200];
    size_t k = 0;
    for (const char *p = base; *p && k + 1 < sizeof clean; p++) {
        unsigned char ch = (unsigned char)*p;
        clean[k++] = (isalnum(ch) || ch == '_' || ch >= 0x80) ? (char)ch : '_';
    }
    clean[k] = 0;
    if (!k || isdigit((unsigned char)clean[0])) snprintf(out, cap, "Table_%s", clean);
    else snprintf(out, cap, "%s", clean);
    (void)b;
}

bool ns_query_run(NsBook *b, NsJson *query, char *err, size_t errlen)
{
    g_book = b;
    QT t = {0};
    if (!load_source(b, nj_get(query, "source"), &t, 0, err, errlen)) return false;
    if (!run_steps(b, query, &t, SIZE_MAX, 0, err, errlen)) { qt_free(&t); return false; }
    NsJson *load = nj_get(query, "load");
    nj_set(query, "rowsLoaded", nj_num((double)t.rows->count));
    char ts[32];
    ns_iso_timestamp(ts);
    nj_set(query, "refreshed", nj_str(ts));
    if (!load || !nj_get_bool(load, "enabled", true)) { qt_free(&t); return true; }
    NsSheet *s = ns_book_sheet_by_id(b, (uint32_t)nj_get_int(load, "sheet", 0));
    if (!s) {
        char *nm = ns_book_unique_sheet_name(b, nj_get_str(query, "name", "Query"));
        s = ns_book_add_sheet(b, nm, -1);
        free(nm);
        if (!s) { qt_free(&t); snprintf(err, errlen, "could not add a sheet"); return false; }
        nj_set(load, "sheet", nj_num(s->id));
    }
    uint32_t r0 = (uint32_t)nj_get_int(load, "r", 0), c0 = (uint32_t)nj_get_int(load, "c", 0);
    size_t w = t.cols->count, h = t.rows->count;
    if (!w) { qt_free(&t); snprintf(err, errlen, "the query returned no columns"); return false; }
    if (r0 + h >= NS_MAX_ROWS || c0 + w > NS_MAX_COLS) { qt_free(&t); snprintf(err, errlen, "the result does not fit on the sheet"); return false; }
    /* Remove the previous result table. */
    NsJson *tables = nj_ensure_arr(s->meta, "tables");
    const char *tname_old = nj_get_str(load, "table", "");
    for (size_t i = 0; i < tables->count; i++) {
        if (ns_stricmp(nj_get_str(tables->items[i], "name", ""), tname_old)) continue;
        const char *ref = nj_get_str(tables->items[i], "ref", "");
        NsArea a;
        if (ns_parse_area(b, s, ref, strlen(ref), &a))
            for (uint32_t r = a.r1; r <= a.r2; r++)
                for (uint32_t c = a.c1; c <= a.c2; c++) ns_clear_contents(b, s, r, c);
        nj_remove_at(tables, i);
        break;
    }
    /* Check for other content in the way. */
    for (uint32_t r = r0; r <= r0 + h; r++)
        for (uint32_t c = c0; c < c0 + w; c++) {
            NsCell *cell = ns_cell_get(s, r, c);
            if (cell && ns_cell_has_content(cell)) {
                char col[8];
                ns_col_name(c, col);
                snprintf(err, errlen, "the result would overwrite data in %s%u", col, r + 1);
                qt_free(&t);
                return false;
            }
        }
    NsArena a = {0};
    NsJson *tcols = nj_arr();
    for (size_t c = 0; c < w; c++) {
        const char *nm = nj_as_str(t.cols->items[c], "");
        ns_set_value(b, s, r0, c0 + (uint32_t)c, nv_cstr(&a, nm));
        NsJson *tc = nj_obj();
        nj_set(tc, "name", nj_str(nm));
        nj_push(tcols, tc);
    }
    for (size_t r = 0; r < h; r++)
        for (size_t c = 0; c < w; c++) {
            NsJson *v = cell_at(t.rows->items[r], (int)c);
            uint32_t rr = r0 + 1 + (uint32_t)r, cc = c0 + (uint32_t)c;
            if (is_null(v)) continue;
            if (v->type == NJ_NUM) ns_set_value(b, s, rr, cc, nv_num(v->n));
            else if (v->type == NJ_BOOL) ns_set_value(b, s, rr, cc, nv_bool(v->b));
            else {
                NsErr e;
                if (ns_err_parse(v->s, strlen(v->s), &e)) ns_set_value(b, s, rr, cc, nv_err(e));
                else ns_set_value(b, s, rr, cc, nv_cstr(&a, v->s));
            }
        }
    ns_arena_free(&a);
    char tname[256];
    if (*tname_old) snprintf(tname, sizeof tname, "%s", tname_old);
    else table_name_for(b, nj_get_str(query, "name", "Query"), tname, sizeof tname);
    NsJson *tab = nj_obj();
    nj_set(tab, "name", nj_str(tname));
    NsArea area = {s->id, r0, c0, r0 + (uint32_t)NS_MAX(h, 1), c0 + (uint32_t)w - 1};
    char *ref = ns_area_to_text(b, &area, false, false);
    nj_set(tab, "ref", nj_str(ref));
    free(ref);
    nj_set(tab, "header", nj_bool(true));
    nj_set(tab, "totals", nj_bool(false));
    nj_set(tab, "columns", tcols);
    nj_set(tab, "style", nj_str("TableStyleMedium2"));
    nj_set(tab, "bandedRows", nj_bool(true));
    nj_set(tab, "filterButton", nj_bool(true));
    nj_set(tab, "query", nj_str(nj_get_str(query, "name", "")));
    nj_push(tables, tab);
    nj_set(load, "table", nj_str(tname));
    qt_free(&t);
    ns_book_reparse_all(b);
    ns_recalc(b, true);
    return true;
}
