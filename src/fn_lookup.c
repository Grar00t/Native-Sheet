/* Lookup & Reference, dynamic-array and database functions. */
#include "ns_fn.h"

#include <ctype.h>

/* ---- matching ---- */

static bool lookup_eq(NsValue a, NsValue b, bool wild)
{
    if (a.t == NV_BLANK) a = nv_num(0);
    if (b.t == NV_BLANK) return false;
    if (a.t != b.t) return false;
    switch (a.t) {
    case NV_NUM: return a.n == b.n;
    case NV_BOOL: return a.b == b.b;
    case NV_ERR: return a.err == b.err;
    case NV_STR:
        if (wild) return ns_wildcard_match(a.s->s, a.s->len, b.s->s, b.s->len);
        return ns_strcasecmp_n(a.s->s, a.s->len, b.s->s, b.s->len) == 0;
    default: return false;
    }
}

static bool has_wild(NsValue v)
{
    return v.t == NV_STR && (memchr(v.s->s, '*', v.s->len) || memchr(v.s->s, '?', v.s->len) || memchr(v.s->s, '~', v.s->len));
}

/* A lookup argument: an array, or a reference read in place. Reading in
 * place means a search touches only the cells it compares, where copying the
 * table first costs every cell on every call. */
typedef struct {
    NsArray *a; /* the values, or NULL for a reference */
    NsEval  *e;
    NsSheet *s;
    uint32_t r0, c0; /* top-left cell of a reference */
    uint32_t rows, cols;
} Grid;

static NsValue grid_at(const Grid *g, uint32_t r, uint32_t c)
{
    return g->a ? NS_AT(g->a, r, c) : ns_cell_value_eval(g->e, g->s, g->r0 + r, g->c0 + c);
}

static bool grid_of(NsEval *e, NsValue v, Grid *g, NsErr *err)
{
    memset(g, 0, sizeof *g);
    g->e = e;
    if (v.t == NV_REF) {
        uint32_t r2, c2;
        if (!ns_ref_extent(e, v.r, &g->s, &r2, &c2, err)) return false;
        g->r0 = v.r->r1;
        g->c0 = v.r->c1;
        g->rows = r2 - v.r->r1 + 1;
        g->cols = c2 - v.r->c1 + 1;
        return true;
    }
    g->a = ns_to_array(e, v, err);
    if (!g->a) return false;
    g->rows = g->a->rows;
    g->cols = g->a->cols;
    return true;
}

static bool grid_is_vector(const Grid *g) { return g->rows == 1 || g->cols == 1; }

#define GRID(i, name)                                                   \
    Grid name;                                                          \
    do {                                                                \
        NsErr e_ = NE_VALUE;                                            \
        if (!grid_of(e, argv[i], &name, &e_)) return nv_err(e_);        \
    } while (0)

/* Vector access over a 1-D view of a grid. */
typedef struct {
    const Grid *g;
    bool        by_col; /* vector runs along columns (a row vector) */
    uint32_t    fixed;  /* row or column index of the vector */
    uint32_t    n;
} Vec;

static NsValue vec_at(const Vec *v, uint32_t i) { return v->by_col ? grid_at(v->g, v->fixed, i) : grid_at(v->g, i, v->fixed); }

static Vec vec_of(const Grid *g)
{
    Vec v = {g, g->rows == 1 && g->cols > 1, 0, 0};
    v.n = v.by_col ? g->cols : g->rows;
    return v;
}

/* Binary search: largest index whose value <= x (ascending) or >= x
 * (descending). Returns -1 when none. Values of a different type than x are
 * skipped by moving toward matching types. */
static long bsearch_approx(const Vec *v, NsValue x, bool descending)
{
    long lo = 0, hi = (long)v->n - 1, res = -1;
    while (lo <= hi) {
        long mid = (lo + hi) / 2;
        NsValue m = vec_at(v, (uint32_t)mid);
        int c = nv_compare(m, x);
        if (descending) c = -c;
        if (m.t != x.t && m.t != NV_BLANK && !(x.t == NV_NUM && m.t == NV_NUM)) {
            /* Different type: narrow toward the side that can contain x. */
            if (c < 0) lo = mid + 1;
            else hi = mid - 1;
            continue;
        }
        if (c <= 0) {
            res = mid;
            lo = mid + 1;
        } else {
            hi = mid - 1;
        }
    }
    return res;
}

/* match_mode: 0 exact, -1 exact or next smaller, 1 exact or next larger,
 * 2 wildcard. search_mode: 1 forward, -1 backward, 2 binary asc, -2 binary desc. */
static long xmatch_index(const Vec *v, NsValue x, int match_mode, int search_mode)
{
    if (search_mode == 2 || search_mode == -2) {
        bool desc = search_mode == -2;
        long lo = 0, hi = (long)v->n - 1;
        long found = -1, below = -1, above = -1;
        while (lo <= hi) {
            long mid = (lo + hi) / 2;
            int c = nv_compare(vec_at(v, (uint32_t)mid), x);
            if (c == 0) { found = mid; break; }
            bool go_right = desc ? c > 0 : c < 0;
            if (c < 0) below = mid;
            else above = mid;
            if (go_right) lo = mid + 1;
            else hi = mid - 1;
        }
        if (found >= 0) return found;
        if (match_mode == -1) return below;
        if (match_mode == 1) return above;
        return -1;
    }
    bool wild = match_mode == 2 && has_wild(x);
    long best = -1;
    NsValue bestv = nv_blank();
    for (uint32_t k = 0; k < v->n; k++) {
        uint32_t i = search_mode < 0 ? v->n - 1 - k : k;
        NsValue m = vec_at(v, i);
        if (lookup_eq(x, m, wild)) return (long)i;
        if (match_mode == -1 || match_mode == 1) {
            if (m.t != x.t) continue;
            int c = nv_compare(m, x);
            if (match_mode == -1 && c < 0 && (best < 0 || nv_compare(m, bestv) > 0)) { best = (long)i; bestv = m; }
            if (match_mode == 1 && c > 0 && (best < 0 || nv_compare(m, bestv) < 0)) { best = (long)i; bestv = m; }
        }
    }
    return best;
}

static NsArray *arr(NsEval *e, NsValue v, NsErr *err) { return ns_to_array(e, v, err); }

#define ARR(i, name)                                                    \
    NsArray *name;                                                      \
    do {                                                                \
        NsErr e_ = NE_VALUE;                                            \
        name = arr(e, argv[i], &e_);                                    \
        if (!name) return nv_err(e_);                                   \
    } while (0)

/* ---- classic lookups ---- */

FN(f_vlookup)
{
    NsValue x = ns_scalar(e, argv[0]);
    GRID(1, t);
    NUM(2, col);
    OBOOL(3, approx, true);
    col = trunc(col);
    if (col < 1) return nv_err(NE_VALUE);
    if (col > t.cols) return nv_err(NE_REF);
    if (x.t == NV_ERR) return x;
    Vec v = {&t, false, 0, t.rows};
    long i = approx ? bsearch_approx(&v, x, false) : xmatch_index(&v, x, 2, 1);
    if (i < 0) return nv_err(NE_NA);
    return grid_at(&t, (uint32_t)i, (uint32_t)col - 1);
}

FN(f_hlookup)
{
    NsValue x = ns_scalar(e, argv[0]);
    GRID(1, t);
    NUM(2, row);
    OBOOL(3, approx, true);
    row = trunc(row);
    if (row < 1) return nv_err(NE_VALUE);
    if (row > t.rows) return nv_err(NE_REF);
    if (x.t == NV_ERR) return x;
    Vec v = {&t, true, 0, t.cols};
    long i = approx ? bsearch_approx(&v, x, false) : xmatch_index(&v, x, 2, 1);
    if (i < 0) return nv_err(NE_NA);
    return grid_at(&t, (uint32_t)row - 1, (uint32_t)i);
}

FN(f_match)
{
    NsValue x = ns_scalar(e, argv[0]);
    GRID(1, a);
    ONUM(2, type, 1);
    if (!grid_is_vector(&a)) return nv_err(NE_NA);
    if (x.t == NV_ERR) return x;
    Vec v = vec_of(&a);
    long i;
    if (type == 0) i = xmatch_index(&v, x, 2, 1);
    else i = bsearch_approx(&v, x, type < 0);
    if (i < 0) return nv_err(NE_NA);
    return nv_num((double)i + 1);
}

FN(f_xmatch)
{
    NsValue x = ns_scalar(e, argv[0]);
    GRID(1, a);
    ONUM(2, mm, 0);
    ONUM(3, sm, 1);
    if (!grid_is_vector(&a)) return nv_err(NE_VALUE);
    if ((mm != 0 && mm != -1 && mm != 1 && mm != 2) || (sm != 1 && sm != -1 && sm != 2 && sm != -2)) return nv_err(NE_VALUE);
    if (x.t == NV_ERR) return x;
    Vec v = vec_of(&a);
    long i = xmatch_index(&v, x, (int)mm, (int)sm);
    if (i < 0) return nv_err(NE_NA);
    return nv_num((double)i + 1);
}

FN(f_xlookup)
{
    NsValue x = ns_scalar(e, argv[0]);
    GRID(1, la);
    GRID(2, ra);
    ONUM(4, mm, 0);
    ONUM(5, sm, 1);
    if (!grid_is_vector(&la)) return nv_err(NE_VALUE);
    if ((mm != 0 && mm != -1 && mm != 1 && mm != 2) || (sm != 1 && sm != -1 && sm != 2 && sm != -2)) return nv_err(NE_VALUE);
    if (x.t == NV_ERR) return x;
    Vec v = vec_of(&la);
    bool vertical = !v.by_col;
    if (vertical && ra.rows != la.rows) return nv_err(NE_VALUE);
    if (!vertical && ra.cols != la.cols) return nv_err(NE_VALUE);
    long i = xmatch_index(&v, x, (int)mm, (int)sm);
    if (i < 0) {
        if (HAS(3)) return argv[3];
        return nv_err(NE_NA);
    }
    if (vertical) {
        if (ra.cols == 1) return grid_at(&ra, (uint32_t)i, 0);
        NsArray *out = ns_array_new(e->arena, 1, ra.cols);
        for (uint32_t c = 0; c < ra.cols; c++) out->v[c] = grid_at(&ra, (uint32_t)i, c);
        return nv_array(out);
    }
    if (ra.rows == 1) return grid_at(&ra, 0, (uint32_t)i);
    NsArray *out = ns_array_new(e->arena, ra.rows, 1);
    for (uint32_t r = 0; r < ra.rows; r++) out->v[r] = grid_at(&ra, r, (uint32_t)i);
    return nv_array(out);
}

FN(f_lookup)
{
    NsValue x = ns_scalar(e, argv[0]);
    GRID(1, a);
    if (x.t == NV_ERR) return x;
    Vec v;
    if (argc > 2) {
        v = vec_of(&a);
    } else if (a.cols > a.rows) {
        v = (Vec){&a, true, 0, a.cols};
    } else {
        v = (Vec){&a, false, 0, a.rows};
    }
    long i = bsearch_approx(&v, x, false);
    if (i < 0) return nv_err(NE_NA);
    if (argc > 2) {
        GRID(2, r);
        Vec rv = vec_of(&r);
        if ((uint32_t)i >= rv.n) return nv_err(NE_NA);
        return vec_at(&rv, (uint32_t)i);
    }
    if (v.by_col) return grid_at(&a, a.rows - 1, (uint32_t)i);
    return grid_at(&a, (uint32_t)i, a.cols - 1);
}

/* ---- references ---- */

FN(f_index)
{
    NsValue src = argv[0];
    ONUM(1, rn, 0);
    ONUM(2, cn, 0);
    rn = trunc(rn);
    cn = trunc(cn);
    if (rn < 0 || cn < 0) return nv_err(NE_VALUE);
    if (src.t == NV_REF) {
        uint32_t h = src.r->r2 - src.r->r1 + 1, w = src.r->c2 - src.r->c1 + 1;
        if (!HAS(2) && (h == 1 || w == 1) && argc < 3) {
            /* One index into a vector. */
            if (h == 1) { cn = rn; rn = 1; } else { cn = 1; }
            if (rn == 0 && h == 1) rn = 1;
        }
        if (rn > h || cn > w) return nv_err(NE_REF);
        uint32_t r1 = src.r->r1, r2 = src.r->r2, c1 = src.r->c1, c2 = src.r->c2;
        if (rn > 0) r1 = r2 = src.r->r1 + (uint32_t)rn - 1;
        if (cn > 0) c1 = c2 = src.r->c1 + (uint32_t)cn - 1;
        return nv_ref(e->arena, src.r->sheet_id, r1, c1, r2, c2);
    }
    ARR(0, a);
    if (!HAS(2) && (a->rows == 1 || a->cols == 1)) {
        if (a->rows == 1) { cn = rn; rn = 1; } else { cn = 1; }
    }
    if (rn > a->rows || cn > a->cols) return nv_err(NE_REF);
    if (rn > 0 && cn > 0) return NS_AT(a, (uint32_t)rn - 1, (uint32_t)cn - 1);
    if (rn > 0) {
        NsArray *out = ns_array_new(e->arena, 1, a->cols);
        for (uint32_t c = 0; c < a->cols; c++) out->v[c] = NS_AT(a, (uint32_t)rn - 1, c);
        return ns_array_or_scalar(out);
    }
    if (cn > 0) {
        NsArray *out = ns_array_new(e->arena, a->rows, 1);
        for (uint32_t r = 0; r < a->rows; r++) out->v[r] = NS_AT(a, r, (uint32_t)cn - 1);
        return ns_array_or_scalar(out);
    }
    return nv_array(a);
}

FN(f_offset)
{
    NsValue ref = argv[0];
    if (ref.t != NV_REF) return nv_err(NE_VALUE);
    NUM(1, dr);
    NUM(2, dc);
    double h = ref.r->r2 - ref.r->r1 + 1, w = ref.r->c2 - ref.r->c1 + 1;
    if (HAS(3)) { NsErr er = NE_VALUE; if (!ns_to_num(e, argv[3], &h, &er)) return nv_err(er); }
    if (HAS(4)) { NsErr er = NE_VALUE; if (!ns_to_num(e, argv[4], &w, &er)) return nv_err(er); }
    h = trunc(h);
    w = trunc(w);
    if (h == 0 || w == 0) return nv_err(NE_REF);
    double r1 = ref.r->r1 + trunc(dr), c1 = ref.r->c1 + trunc(dc);
    double r2 = r1 + (h > 0 ? h - 1 : h + 1), c2 = c1 + (w > 0 ? w - 1 : w + 1);
    if (r1 < 0 || c1 < 0 || r2 < 0 || c2 < 0 || r1 >= NS_MAX_ROWS || r2 >= NS_MAX_ROWS || c1 >= NS_MAX_COLS || c2 >= NS_MAX_COLS)
        return nv_err(NE_REF);
    e->dynref_hit = true;
    return nv_ref(e->arena, ref.r->sheet_id, (uint32_t)r1, (uint32_t)c1, (uint32_t)r2, (uint32_t)c2);
}

/* R1C1 reference text relative to the current cell. */
static bool parse_r1c1(NsEval *e, const char *s, size_t len, uint32_t sheet, NsValue *out)
{
    size_t i = 0;
    int64_t rr[2], cc[2];
    int parts = 0;
    while (i < len && parts < 2) {
        if (s[i] != 'R' && s[i] != 'r') return false;
        i++;
        int64_t r;
        if (i < len && s[i] == '[') {
            i++;
            char *end;
            long v = strtol(s + i, &end, 10);
            i = (size_t)(end - s);
            if (i >= len || s[i] != ']') return false;
            i++;
            r = (int64_t)e->row + v;
        } else if (i < len && isdigit((unsigned char)s[i])) {
            char *end;
            long v = strtol(s + i, &end, 10);
            i = (size_t)(end - s);
            r = v - 1;
        } else {
            r = e->row;
        }
        if (i >= len || (s[i] != 'C' && s[i] != 'c')) return false;
        i++;
        int64_t c;
        if (i < len && s[i] == '[') {
            i++;
            char *end;
            long v = strtol(s + i, &end, 10);
            i = (size_t)(end - s);
            if (i >= len || s[i] != ']') return false;
            i++;
            c = (int64_t)e->col + v;
        } else if (i < len && isdigit((unsigned char)s[i])) {
            char *end;
            long v = strtol(s + i, &end, 10);
            i = (size_t)(end - s);
            c = v - 1;
        } else {
            c = e->col;
        }
        rr[parts] = r;
        cc[parts] = c;
        parts++;
        if (i < len && s[i] == ':') i++;
    }
    if (i != len || parts == 0) return false;
    if (parts == 1) { rr[1] = rr[0]; cc[1] = cc[0]; }
    for (int k = 0; k < 2; k++)
        if (rr[k] < 0 || cc[k] < 0 || rr[k] >= NS_MAX_ROWS || cc[k] >= NS_MAX_COLS) return false;
    *out = nv_ref(e->arena, sheet, (uint32_t)rr[0], (uint32_t)cc[0], (uint32_t)rr[1], (uint32_t)cc[1]);
    return true;
}

FN(f_indirect)
{
    STR(0, s);
    OBOOL(1, a1, true);
    e->dynref_hit = true;
    if (!a1) {
        /* Optional sheet prefix. */
        const char *bang = memchr(s->s, '!', s->len);
        uint32_t sheet = e->sheet->id;
        const char *p = s->s;
        size_t len = s->len;
        if (bang) {
            const char *nm = s->s;
            size_t nl = (size_t)(bang - s->s);
            if (nl >= 2 && nm[0] == '\'' && nm[nl - 1] == '\'') { nm++; nl -= 2; }
            NsSheet *sh = ns_book_sheet_by_name(e->book, nm, nl);
            if (!sh) return nv_err(NE_REF);
            sheet = sh->id;
            p = bang + 1;
            len = s->len - (size_t)(bang + 1 - s->s);
        }
        NsValue v;
        if (!parse_r1c1(e, p, len, sheet, &v)) return nv_err(NE_REF);
        return v;
    }
    NsArena tmp = {0};
    NsParseError pe;
    NsNode *n = ns_parse_formula(e->book, e->sheet, e->row, e->col, s->s, s->len, &tmp, &pe);
    NsValue out = nv_err(NE_REF);
    if (n && n->kind == NN_REF) {
        out = nv_ref(e->arena, n->u.ref.sheet_id, n->u.ref.r1, n->u.ref.c1, n->u.ref.r2, n->u.ref.c2);
    } else if (n && n->kind == NN_NAME) {
        NsName *nm = ns_name_find(e->book, n->u.str.s, n->u.str.len, e->sheet->id);
        if (nm && nm->ast && nm->ast->kind == NN_REF)
            out = nv_ref(e->arena, nm->ast->u.ref.sheet_id, nm->ast->u.ref.r1, nm->ast->u.ref.c1, nm->ast->u.ref.r2, nm->ast->u.ref.c2);
    }
    ns_arena_free(&tmp);
    return out;
}

FN(f_row)
{
    if (argc == 0 || argv[0].t == NV_MISSING) return nv_num((double)(e->row + e->dr) + 1);
    if (argv[0].t != NV_REF) return nv_err(NE_VALUE);
    NsRef *r = argv[0].r;
    if (r->r1 == r->r2) return nv_num(r->r1 + 1);
    uint32_t h = r->r2 - r->r1 + 1;
    if (h > 1048576) h = 1048576;
    NsArray *a = ns_array_new(e->arena, h, 1);
    for (uint32_t i = 0; i < h; i++) a->v[i] = nv_num(r->r1 + i + 1);
    return nv_array(a);
}

FN(f_column)
{
    if (argc == 0 || argv[0].t == NV_MISSING) return nv_num((double)(e->col + e->dc) + 1);
    if (argv[0].t != NV_REF) return nv_err(NE_VALUE);
    NsRef *r = argv[0].r;
    if (r->c1 == r->c2) return nv_num(r->c1 + 1);
    uint32_t w = r->c2 - r->c1 + 1;
    NsArray *a = ns_array_new(e->arena, 1, w);
    for (uint32_t i = 0; i < w; i++) a->v[i] = nv_num(r->c1 + i + 1);
    return nv_array(a);
}

FN(f_rows)
{
    (void)argc;
    if (argv[0].t == NV_REF) return nv_num(argv[0].r->r2 - argv[0].r->r1 + 1);
    if (argv[0].t == NV_ARR) return nv_num(argv[0].a->rows);
    if (argv[0].t == NV_ERR) return argv[0];
    return nv_num(1);
}

FN(f_columns)
{
    (void)argc;
    if (argv[0].t == NV_REF) return nv_num(argv[0].r->c2 - argv[0].r->c1 + 1);
    if (argv[0].t == NV_ARR) return nv_num(argv[0].a->cols);
    if (argv[0].t == NV_ERR) return argv[0];
    return nv_num(1);
}

FN(f_areas)
{
    (void)argc;
    if (argv[0].t != NV_REF) return nv_err(NE_VALUE);
    (void)e;
    return nv_num(1);
}

FN(f_address)
{
    NUM(0, row);
    NUM(1, col);
    ONUM(2, absn, 1);
    OBOOL(3, a1, true);
    row = trunc(row);
    col = trunc(col);
    absn = trunc(absn);
    if (row < 1 || col < 1 || row > NS_MAX_ROWS || col > NS_MAX_COLS || absn < 1 || absn > 4) return nv_err(NE_VALUE);
    NsBuf b = {0};
    if (HAS(4)) {
        NsStr *sheet = ns_to_str(e, argv[4], &(NsErr){NE_VALUE});
        if (sheet) {
            char *nm = ns_strndup(sheet->s, sheet->len);
            ns_quote_sheet_name(&b, nm);
            free(nm);
            nsb_putc(&b, '!');
        }
    }
    bool ar = absn == 1 || absn == 2, ac = absn == 1 || absn == 3;
    if (a1) {
        char cn[8];
        ns_col_name((uint32_t)col - 1, cn);
        nsb_printf(&b, "%s%s%s%.0f", ac ? "$" : "", cn, ar ? "$" : "", row);
    } else {
        if (ar) nsb_printf(&b, "R%.0f", row); else nsb_printf(&b, "R[%.0f]", row);
        if (ac) nsb_printf(&b, "C%.0f", col); else nsb_printf(&b, "C[%.0f]", col);
    }
    NsValue v = nv_str(e->arena, nsb_cstr(&b), b.len);
    nsb_free(&b);
    return v;
}

LAZYFN(f_choose)
{
    NsValue iv = ns_deref(e, ns_eval_node(e, args[0]));
    if (iv.t == NV_ARR) {
        NsArray *out = ns_array_new(e->arena, iv.a->rows, iv.a->cols);
        NsValue *vals = ns_arena_alloc(e->arena, sizeof(NsValue) * (size_t)argc);
        for (int i = 1; i < argc; i++) vals[i] = ns_deref(e, ns_eval_node(e, args[i]));
        for (size_t k = 0; k < (size_t)iv.a->rows * iv.a->cols; k++) {
            double d;
            NsErr err = NE_VALUE;
            if (!ns_to_num(e, iv.a->v[k], &d, &err)) { out->v[k] = nv_err(err); continue; }
            int idx = (int)trunc(d);
            if (idx < 1 || idx >= argc) { out->v[k] = nv_err(NE_VALUE); continue; }
            NsValue v = vals[idx];
            out->v[k] = v.t == NV_ARR ? ns_shape_at(v, (uint32_t)(k / iv.a->cols), (uint32_t)(k % iv.a->cols)) : v;
        }
        return nv_array(out);
    }
    double d;
    NsErr err = NE_VALUE;
    if (!ns_to_num(e, iv, &d, &err)) return nv_err(err);
    int idx = (int)trunc(d);
    if (idx < 1 || idx >= argc) return nv_err(NE_VALUE);
    return ns_eval_node(e, args[idx]);
}

FN(f_formulatext)
{
    (void)argc;
    if (argv[0].t != NV_REF) return nv_err(NE_NA);
    NsSheet *s = ns_book_sheet_by_id(e->book, argv[0].r->sheet_id);
    if (!s) return nv_err(NE_REF);
    NsCell *c = ns_cell_get(s, argv[0].r->r1, argv[0].r->c1);
    if (!c || !c->f) return nv_err(NE_NA);
    NsBuf b = {0};
    nsb_putc(&b, '=');
    nsb_puts(&b, c->f->text);
    NsValue v = nv_str(e->arena, b.data, b.len);
    nsb_free(&b);
    return v;
}

FN(f_hyperlink)
{
    if (HAS(1)) return ns_scalar(e, argv[1]);
    return ns_scalar(e, argv[0]);
}

/* ---- dynamic arrays ---- */

FN(f_transpose)
{
    (void)argc;
    ARR(0, a);
    NsArray *t = ns_array_new(e->arena, a->cols, a->rows);
    for (uint32_t r = 0; r < a->rows; r++)
        for (uint32_t c = 0; c < a->cols; c++) NS_AT(t, c, r) = NS_AT(a, r, c);
    return ns_array_or_scalar(t);
}

FN(f_filter)
{
    ARR(0, a);
    ARR(1, inc);
    bool by_rows;
    if (inc->cols == 1 && inc->rows == a->rows) by_rows = true;
    else if (inc->rows == 1 && inc->cols == a->cols) by_rows = false;
    else return nv_err(NE_VALUE);
    uint32_t n = by_rows ? a->rows : a->cols;
    bool *keep = ns_arena_alloc(e->arena, n ? n : 1);
    uint32_t count = 0;
    for (uint32_t i = 0; i < n; i++) {
        NsValue v = inc->v[i];
        if (v.t == NV_ERR) return v;
        bool b;
        NsErr err = NE_VALUE;
        if (v.t == NV_STR) return nv_err(NE_VALUE);
        if (!ns_to_bool(e, v, &b, &err)) return nv_err(err);
        keep[i] = b;
        count += b;
    }
    if (count == 0) {
        if (HAS(2)) return argv[2];
        return nv_err(NE_CALC);
    }
    NsArray *out = by_rows ? ns_array_new(e->arena, count, a->cols) : ns_array_new(e->arena, a->rows, count);
    uint32_t k = 0;
    for (uint32_t i = 0; i < n; i++) {
        if (!keep[i]) continue;
        if (by_rows)
            for (uint32_t c = 0; c < a->cols; c++) NS_AT(out, k, c) = NS_AT(a, i, c);
        else
            for (uint32_t r = 0; r < a->rows; r++) NS_AT(out, r, k) = NS_AT(a, r, i);
        k++;
    }
    return ns_array_or_scalar(out);
}

typedef struct {
    NsArray  *keys[128];
    int       orders[128];
    int       nkeys;
    bool      by_col;
    uint32_t *idx;
} SortCtx;

static SortCtx *g_sort;

static int sort_cmp(const void *pa, const void *pb)
{
    uint32_t a = *(const uint32_t *)pa, b = *(const uint32_t *)pb;
    for (int k = 0; k < g_sort->nkeys; k++) {
        NsArray *key = g_sort->keys[k];
        NsValue x = g_sort->by_col ? NS_AT(key, 0, a) : NS_AT(key, a, 0);
        NsValue y = g_sort->by_col ? NS_AT(key, 0, b) : NS_AT(key, b, 0);
        /* Blanks sort last regardless of order. */
        bool xb = x.t == NV_BLANK, yb = y.t == NV_BLANK;
        if (xb != yb) return xb ? 1 : -1;
        int c = nv_compare(x, y);
        if (c) return c * g_sort->orders[k];
    }
    return a < b ? -1 : (a > b ? 1 : 0); /* stable */
}

static NsArray *slice_key(NsEval *e, NsArray *a, uint32_t index, bool by_col)
{
    NsArray *k = by_col ? ns_array_new(e->arena, 1, a->cols) : ns_array_new(e->arena, a->rows, 1);
    if (by_col) for (uint32_t c = 0; c < a->cols; c++) k->v[c] = NS_AT(a, index, c);
    else for (uint32_t r = 0; r < a->rows; r++) k->v[r] = NS_AT(a, r, index);
    return k;
}

static NsValue apply_order(NsEval *e, NsArray *a, SortCtx *ctx)
{
    uint32_t n = ctx->by_col ? a->cols : a->rows;
    ctx->idx = ns_arena_alloc(e->arena, sizeof(uint32_t) * (n ? n : 1));
    for (uint32_t i = 0; i < n; i++) ctx->idx[i] = i;
    SortCtx *saved = g_sort;
    g_sort = ctx;
    ns_sort(ctx->idx, n, sizeof(uint32_t), sort_cmp);
    g_sort = saved;
    NsArray *out = ns_array_new(e->arena, a->rows, a->cols);
    for (uint32_t i = 0; i < n; i++) {
        uint32_t src = ctx->idx[i];
        if (ctx->by_col) for (uint32_t r = 0; r < a->rows; r++) NS_AT(out, r, i) = NS_AT(a, r, src);
        else for (uint32_t c = 0; c < a->cols; c++) NS_AT(out, i, c) = NS_AT(a, src, c);
    }
    return ns_array_or_scalar(out);
}

FN(f_sort)
{
    ARR(0, a);
    OBOOL(3, by_col, false);
    SortCtx ctx;
    memset(&ctx, 0, sizeof ctx);
    ctx.by_col = by_col;
    NsArray *ix = NULL, *ord = NULL;
    NsErr err = NE_VALUE;
    if (HAS(1)) { ix = arr(e, argv[1], &err); if (!ix) return nv_err(err); }
    if (HAS(2)) { ord = arr(e, argv[2], &err); if (!ord) return nv_err(err); }
    uint32_t nk = ix ? ix->rows * ix->cols : 1;
    if (nk > 128) return nv_err(NE_VALUE);
    for (uint32_t k = 0; k < nk; k++) {
        double i = 1, o = 1;
        if (ix && !ns_to_num(e, ix->v[k], &i, &err)) return nv_err(err);
        if (ord) {
            NsValue ov = ord->v[ord->rows * ord->cols == 1 ? 0 : k % (ord->rows * ord->cols)];
            if (!ns_to_num(e, ov, &o, &err)) return nv_err(err);
        }
        i = trunc(i);
        if (o != 1 && o != -1) return nv_err(NE_VALUE);
        uint32_t limit = by_col ? a->rows : a->cols;
        if (i < 1 || i > limit) return nv_err(NE_VALUE);
        ctx.keys[ctx.nkeys] = slice_key(e, a, (uint32_t)i - 1, by_col);
        ctx.orders[ctx.nkeys++] = (int)o;
    }
    return apply_order(e, a, &ctx);
}

FN(f_sortby)
{
    ARR(0, a);
    SortCtx ctx;
    memset(&ctx, 0, sizeof ctx);
    for (int i = 1; i < argc; i += 2) {
        NsErr err = NE_VALUE;
        NsArray *k = arr(e, argv[i], &err);
        if (!k) return nv_err(err);
        double o = 1;
        if (i + 1 < argc && argv[i + 1].t != NV_MISSING && !ns_to_num(e, argv[i + 1], &o, &err)) return nv_err(err);
        if (o != 1 && o != -1) return nv_err(NE_VALUE);
        bool by_col = k->rows == 1 && k->cols > 1;
        if (i == 1) ctx.by_col = by_col;
        if (by_col != ctx.by_col) return nv_err(NE_VALUE);
        if ((by_col ? k->cols : k->rows) != (by_col ? a->cols : a->rows)) return nv_err(NE_VALUE);
        if (ctx.nkeys >= 128) return nv_err(NE_VALUE);
        ctx.keys[ctx.nkeys] = k;
        ctx.orders[ctx.nkeys++] = (int)o;
    }
    return apply_order(e, a, &ctx);
}

static bool rows_equal(NsArray *a, uint32_t i, uint32_t j, bool by_col)
{
    uint32_t n = by_col ? a->rows : a->cols;
    for (uint32_t k = 0; k < n; k++) {
        NsValue x = by_col ? NS_AT(a, k, i) : NS_AT(a, i, k);
        NsValue y = by_col ? NS_AT(a, k, j) : NS_AT(a, j, k);
        if (x.t != y.t) {
            if (!((x.t == NV_BLANK && y.t == NV_STR && y.s->len == 0) || (y.t == NV_BLANK && x.t == NV_STR && x.s->len == 0))) return false;
            continue;
        }
        if (nv_compare(x, y) != 0) return false;
    }
    return true;
}

FN(f_unique)
{
    ARR(0, a);
    OBOOL(1, by_col, false);
    OBOOL(2, once, false);
    uint32_t n = by_col ? a->cols : a->rows;
    uint32_t *keep = ns_arena_alloc(e->arena, sizeof(uint32_t) * (n ? n : 1));
    uint32_t count = 0;
    /* Hash rows to keep this near-linear on large inputs. */
    size_t buckets = 1;
    while (buckets < (size_t)n * 2) buckets <<= 1;
    int64_t *table = ns_arena_alloc(e->arena, sizeof(int64_t) * buckets);
    for (size_t i = 0; i < buckets; i++) table[i] = -1;
    uint32_t *occ = ns_arena_alloc(e->arena, sizeof(uint32_t) * (n ? n : 1));
    uint32_t *first = ns_arena_alloc(e->arena, sizeof(uint32_t) * (n ? n : 1));
    for (uint32_t i = 0; i < n; i++) {
        uint64_t h = 1469598103934665603ull;
        uint32_t m = by_col ? a->rows : a->cols;
        for (uint32_t k = 0; k < m; k++) {
            NsValue x = by_col ? NS_AT(a, k, i) : NS_AT(a, i, k);
            uint64_t part = 0;
            if (x.t == NV_NUM) part = ns_hash_bytes(&x.n, sizeof x.n);
            else if (x.t == NV_STR) {
                size_t ln;
                char *lw = ns_str_lower(x.s->s, x.s->len, &ln);
                part = ns_hash_bytes(lw, ln);
                free(lw);
            } else if (x.t == NV_BOOL) part = x.b ? 7 : 11;
            else if (x.t == NV_ERR) part = 1000 + x.err;
            h = (h ^ part) * 1099511628211ull;
        }
        size_t slot = (size_t)h & (buckets - 1);
        int64_t found = -1;
        while (table[slot] >= 0) {
            uint32_t j = (uint32_t)table[slot];
            if (rows_equal(a, first[j], i, by_col)) { found = j; break; }
            slot = (slot + 1) & (buckets - 1);
        }
        if (found >= 0) {
            occ[found]++;
        } else {
            table[slot] = count;
            first[count] = i;
            occ[count] = 1;
            count++;
        }
    }
    uint32_t outn = 0;
    for (uint32_t j = 0; j < count; j++)
        if (!once || occ[j] == 1) keep[outn++] = first[j];
    if (outn == 0) return nv_err(NE_CALC);
    NsArray *out = by_col ? ns_array_new(e->arena, a->rows, outn) : ns_array_new(e->arena, outn, a->cols);
    for (uint32_t j = 0; j < outn; j++) {
        if (by_col) for (uint32_t r = 0; r < a->rows; r++) NS_AT(out, r, j) = NS_AT(a, r, keep[j]);
        else for (uint32_t c = 0; c < a->cols; c++) NS_AT(out, j, c) = NS_AT(a, keep[j], c);
    }
    return ns_array_or_scalar(out);
}

static NsValue subarray(NsEval *e, NsArray *a, uint32_t r0, uint32_t c0, uint32_t h, uint32_t w)
{
    if (h == 0 || w == 0) return nv_err(NE_CALC);
    NsArray *out = ns_array_new(e->arena, h, w);
    for (uint32_t r = 0; r < h; r++)
        for (uint32_t c = 0; c < w; c++) NS_AT(out, r, c) = NS_AT(a, r0 + r, c0 + c);
    return ns_array_or_scalar(out);
}

FN(f_take)
{
    ARR(0, a);
    ONUM(1, rows, a->rows);
    ONUM(2, cols, a->cols);
    rows = trunc(rows);
    cols = trunc(cols);
    if (rows == 0 || cols == 0) return nv_err(NE_CALC);
    uint32_t h = (uint32_t)NS_MIN(fabs(rows), (double)a->rows), w = (uint32_t)NS_MIN(fabs(cols), (double)a->cols);
    uint32_t r0 = rows < 0 ? a->rows - h : 0, c0 = cols < 0 ? a->cols - w : 0;
    return subarray(e, a, r0, c0, h, w);
}

FN(f_drop)
{
    ARR(0, a);
    ONUM(1, rows, 0);
    ONUM(2, cols, 0);
    rows = trunc(rows);
    cols = trunc(cols);
    if (fabs(rows) >= a->rows || fabs(cols) >= a->cols) return nv_err(NE_CALC);
    uint32_t h = a->rows - (uint32_t)fabs(rows), w = a->cols - (uint32_t)fabs(cols);
    uint32_t r0 = rows > 0 ? (uint32_t)rows : 0, c0 = cols > 0 ? (uint32_t)cols : 0;
    return subarray(e, a, r0, c0, h, w);
}

static NsValue choose_lines(NsEval *e, int argc, NsValue *argv, bool cols)
{
    ARR(0, a);
    uint32_t total = cols ? a->cols : a->rows;
    uint32_t *pick = NULL;
    size_t n = 0, cap = 0;
    for (int i = 1; i < argc; i++) {
        NsErr err = NE_VALUE;
        NsArray *ix = arr(e, argv[i], &err);
        if (!ix) { free(pick); return nv_err(err); }
        for (size_t k = 0; k < (size_t)ix->rows * ix->cols; k++) {
            double d;
            if (!ns_to_num(e, ix->v[k], &d, &err)) { free(pick); return nv_err(err); }
            d = trunc(d);
            if (d == 0 || fabs(d) > total) { free(pick); return nv_err(NE_VALUE); }
            uint32_t p = d > 0 ? (uint32_t)d - 1 : total - (uint32_t)(-d);
            NS_PUSH(pick, n, cap, p);
        }
    }
    NsArray *out = cols ? ns_array_new(e->arena, a->rows, (uint32_t)n) : ns_array_new(e->arena, (uint32_t)n, a->cols);
    for (size_t j = 0; j < n; j++) {
        if (cols) for (uint32_t r = 0; r < a->rows; r++) NS_AT(out, r, j) = NS_AT(a, r, pick[j]);
        else for (uint32_t c = 0; c < a->cols; c++) NS_AT(out, j, c) = NS_AT(a, pick[j], c);
    }
    free(pick);
    return ns_array_or_scalar(out);
}

FN(f_choosecols) { return choose_lines(e, argc, argv, true); }
FN(f_chooserows) { return choose_lines(e, argc, argv, false); }

FN(f_expand)
{
    ARR(0, a);
    ONUM(1, rows, a->rows);
    ONUM(2, cols, a->cols);
    NsValue pad = HAS(3) ? ns_scalar(e, argv[3]) : nv_err(NE_NA);
    rows = trunc(rows);
    cols = trunc(cols);
    if (rows < a->rows || cols < a->cols) return nv_err(NE_VALUE);
    if (rows * cols > 1048576.0 * 16) return nv_err(NE_NUM);
    NsArray *out = ns_array_new(e->arena, (uint32_t)rows, (uint32_t)cols);
    for (uint32_t r = 0; r < out->rows; r++)
        for (uint32_t c = 0; c < out->cols; c++)
            NS_AT(out, r, c) = (r < a->rows && c < a->cols) ? NS_AT(a, r, c) : pad;
    return ns_array_or_scalar(out);
}

static NsValue stack(NsEval *e, int argc, NsValue *argv, bool horizontal)
{
    NsArray **parts = ns_arena_alloc(e->arena, sizeof(NsArray *) * (size_t)argc);
    uint32_t total = 0, other = 0;
    for (int i = 0; i < argc; i++) {
        NsErr err = NE_VALUE;
        parts[i] = arr(e, argv[i], &err);
        if (!parts[i]) return nv_err(err);
        total += horizontal ? parts[i]->cols : parts[i]->rows;
        uint32_t o = horizontal ? parts[i]->rows : parts[i]->cols;
        if (o > other) other = o;
    }
    NsArray *out = horizontal ? ns_array_new(e->arena, other, total) : ns_array_new(e->arena, total, other);
    uint32_t pos = 0;
    for (int i = 0; i < argc; i++) {
        NsArray *p = parts[i];
        for (uint32_t r = 0; r < (horizontal ? other : p->rows); r++)
            for (uint32_t c = 0; c < (horizontal ? p->cols : other); c++) {
                NsValue v = (r < p->rows && c < p->cols) ? NS_AT(p, r, c) : nv_err(NE_NA);
                if (horizontal) NS_AT(out, r, pos + c) = v;
                else NS_AT(out, pos + r, c) = v;
            }
        pos += horizontal ? p->cols : p->rows;
    }
    return ns_array_or_scalar(out);
}

FN(f_hstack) { return stack(e, argc, argv, true); }
FN(f_vstack) { return stack(e, argc, argv, false); }

static NsValue to_line(NsEval *e, int argc, NsValue *argv, bool column)
{
    ARR(0, a);
    ONUM(1, ignore, 0);
    OBOOL(2, by_col, false);
    NsArray *out = column ? ns_array_new(e->arena, a->rows * a->cols, 1) : ns_array_new(e->arena, 1, a->rows * a->cols);
    uint32_t k = 0;
    uint32_t outer = by_col ? a->cols : a->rows, inner = by_col ? a->rows : a->cols;
    for (uint32_t i = 0; i < outer; i++)
        for (uint32_t j = 0; j < inner; j++) {
            NsValue v = by_col ? NS_AT(a, j, i) : NS_AT(a, i, j);
            int ig = (int)ignore;
            if ((ig == 1 || ig == 3) && v.t == NV_BLANK) continue;
            if ((ig == 2 || ig == 3) && v.t == NV_ERR) continue;
            out->v[k++] = v;
        }
    if (k == 0) return nv_err(NE_CALC);
    if (column) out->rows = k;
    else out->cols = k;
    return ns_array_or_scalar(out);
}

FN(f_tocol) { return to_line(e, argc, argv, true); }
FN(f_torow) { return to_line(e, argc, argv, false); }

static NsValue wrap(NsEval *e, int argc, NsValue *argv, bool rows)
{
    ARR(0, a);
    NUM(1, count);
    NsValue pad = HAS(2) ? ns_scalar(e, argv[2]) : nv_err(NE_NA);
    if (!ns_is_vector(a)) return nv_err(NE_VALUE);
    count = trunc(count);
    if (count < 1) return nv_err(NE_NUM);
    uint32_t n = a->rows * a->cols, w = (uint32_t)count, h = (n + w - 1) / w;
    NsArray *out = rows ? ns_array_new(e->arena, h, w) : ns_array_new(e->arena, w, h);
    for (uint32_t i = 0; i < h * w; i++) {
        NsValue v = i < n ? a->v[i] : pad;
        if (rows) out->v[i] = v;
        else NS_AT(out, i % w, i / w) = v;
    }
    return ns_array_or_scalar(out);
}

FN(f_wraprows) { return wrap(e, argc, argv, true); }
FN(f_wrapcols) { return wrap(e, argc, argv, false); }

/* ---- database functions ---- */

static int db_field(NsEval *e, NsArray *db, NsValue field)
{
    field = ns_scalar(e, field);
    if (field.t == NV_NUM) {
        int k = (int)trunc(field.n);
        return (k >= 1 && (uint32_t)k <= db->cols) ? k - 1 : -1;
    }
    if (field.t != NV_STR) return -1;
    for (uint32_t c = 0; c < db->cols; c++) {
        NsValue h = NS_AT(db, 0, c);
        if (h.t == NV_STR && ns_strcasecmp_n(h.s->s, h.s->len, field.s->s, field.s->len) == 0) return (int)c;
    }
    return -1;
}

static bool db_row_matches(NsEval *e, NsArray *db, uint32_t row, NsArray *crit)
{
    if (crit->rows < 2) return true;
    for (uint32_t cr = 1; cr < crit->rows; cr++) {
        bool all = true, any_condition = false;
        for (uint32_t cc = 0; cc < crit->cols && all; cc++) {
            NsValue cond = NS_AT(crit, cr, cc);
            if (cond.t == NV_BLANK) continue;
            any_condition = true;
            int col = db_field(e, db, NS_AT(crit, 0, cc));
            if (col < 0) { all = false; break; }
            NsCriteria c;
            ns_criteria_parse(e, cond, &c);
            if (!ns_criteria_match(&c, NS_AT(db, row, (uint32_t)col))) all = false;
        }
        if (all) return true;
        (void)any_condition;
    }
    return false;
}

static NsValue database(NsEval *e, int argc, NsValue *argv, int kind)
{
    (void)argc;
    ARR(0, db);
    ARR(2, crit);
    int col = -1;
    if (argv[1].t != NV_MISSING && argv[1].t != NV_BLANK) {
        col = db_field(e, db, argv[1]);
        if (col < 0) return nv_err(NE_VALUE);
    } else if (kind != 2 && kind != 3) {
        return nv_err(NE_VALUE);
    }
    NumList l = {0};
    double counta = 0;
    NsValue got = nv_err(NE_VALUE);
    int gets = 0;
    for (uint32_t r = 1; r < db->rows; r++) {
        if (!db_row_matches(e, db, r, crit)) continue;
        if (col < 0) { counta++; nl_push(&l, 0); continue; }
        NsValue v = NS_AT(db, r, (uint32_t)col);
        if (v.t != NV_BLANK) counta++;
        if (v.t == NV_NUM) nl_push(&l, v.n);
        got = v;
        gets++;
    }
    double res = 0;
    switch (kind) {
    case 0: /* DSUM */ for (size_t i = 0; i < l.n; i++) res += l.v[i]; break;
    case 1: /* DAVERAGE */
        if (!l.n) { nl_free(&l); return nv_err(NE_DIV0); }
        for (size_t i = 0; i < l.n; i++) res += l.v[i];
        res /= (double)l.n;
        break;
    case 2: /* DCOUNT */ res = col < 0 ? counta : (double)l.n; break;
    case 3: /* DCOUNTA */ res = counta; break;
    case 4: /* DMAX */ for (size_t i = 0; i < l.n; i++) if (i == 0 || l.v[i] > res) res = l.v[i]; break;
    case 5: /* DMIN */ for (size_t i = 0; i < l.n; i++) if (i == 0 || l.v[i] < res) res = l.v[i]; break;
    case 6: /* DPRODUCT */ res = l.n ? 1 : 0; for (size_t i = 0; i < l.n; i++) res *= l.v[i]; break;
    case 7: case 8: case 9: case 10: { /* DSTDEV DSTDEVP DVAR DVARP */
        bool sample = kind == 7 || kind == 9;
        if (l.n < (sample ? 2u : 1u)) { nl_free(&l); return nv_err(NE_DIV0); }
        double m = 0, s = 0;
        for (size_t i = 0; i < l.n; i++) m += l.v[i];
        m /= (double)l.n;
        for (size_t i = 0; i < l.n; i++) s += (l.v[i] - m) * (l.v[i] - m);
        res = s / (double)(l.n - (sample ? 1 : 0));
        if (kind == 7 || kind == 8) res = sqrt(res);
        break;
    }
    case 11: /* DGET */
        nl_free(&l);
        if (gets == 0) return nv_err(NE_VALUE);
        if (gets > 1) return nv_err(NE_NUM);
        return got;
    }
    nl_free(&l);
    RET(res);
}

FN(f_dsum) { return database(e, argc, argv, 0); }
FN(f_daverage) { return database(e, argc, argv, 1); }
FN(f_dcount) { return database(e, argc, argv, 2); }
FN(f_dcounta) { return database(e, argc, argv, 3); }
FN(f_dmax) { return database(e, argc, argv, 4); }
FN(f_dmin) { return database(e, argc, argv, 5); }
FN(f_dproduct) { return database(e, argc, argv, 6); }
FN(f_dstdev) { return database(e, argc, argv, 7); }
FN(f_dstdevp) { return database(e, argc, argv, 8); }
FN(f_dvar) { return database(e, argc, argv, 9); }
FN(f_dvarp) { return database(e, argc, argv, 10); }
FN(f_dget) { return database(e, argc, argv, 11); }

#define LK(name, mn, mx, sc, rf, fl, fn, args, desc) {name, mn, mx, NS_CAT_LOOKUP, fl, sc, rf, fn, NULL, args, desc}
#define DB(name, fn, desc) {name, 3, 3, NS_CAT_DB, 0, 0, 0, fn, NULL, "database, field, criteria", desc}

const NsFunc ns_fn_lookup[] = {
    LK("ADDRESS", 2, 5, S_(5), 0, 0, f_address, "row_num, column_num, [abs_num], [a1], [sheet_text]", "Cell address as text"),
    LK("AREAS", 1, 1, 0, R_(0), 0, f_areas, "reference", "Number of areas in a reference"),
    {"CHOOSE", 2, 255, NS_CAT_LOOKUP, 0, 0, 0, NULL, f_choose, "index_num, value1, [value2], ...", "Choose a value by position"},
    LK("CHOOSECOLS", 2, 255, 0, 0, FN_XLFN, f_choosecols, "array, col_num1, [col_num2], ...", "Selected columns of an array"),
    LK("CHOOSEROWS", 2, 255, 0, 0, FN_XLFN, f_chooserows, "array, row_num1, [row_num2], ...", "Selected rows of an array"),
    LK("COLUMN", 0, 1, 0, R_(0), 0, f_column, "[reference]", "Column number of a reference"),
    LK("COLUMNS", 1, 1, 0, R_(0), 0, f_columns, "array", "Number of columns"),
    LK("DROP", 2, 3, 0, 0, FN_XLFN, f_drop, "array, rows, [columns]", "Remove rows or columns from the start or end"),
    LK("EXPAND", 2, 4, 0, 0, FN_XLFN, f_expand, "array, rows, [columns], [pad_with]", "Pad an array to a size"),
    LK("FILTER", 2, 3, 0, 0, FN_XLFN | FN_XLWS, f_filter, "array, include, [if_empty]", "Rows or columns that meet a condition"),
    LK("FORMULATEXT", 1, 1, 0, R_(0), FN_XLFN, f_formulatext, "reference", "Formula of a cell as text"),
    LK("HLOOKUP", 3, 4, S_(1), R_(1), 0, f_hlookup, "lookup_value, table_array, row_index_num, [range_lookup]", "Look up in the top row"),
    LK("HSTACK", 1, 255, 0, 0, FN_XLFN, f_hstack, "array1, [array2], ...", "Join arrays side by side"),
    LK("HYPERLINK", 1, 2, S_(2), 0, 0, f_hyperlink, "link_location, [friendly_name]", "Clickable link"),
    LK("INDEX", 2, 4, S_(3) & ~1u, R_(0), 0, f_index, "array, row_num, [column_num], [area_num]", "Value or reference at a position"),
    LK("INDIRECT", 1, 2, S_(2), 0, FN_VOLATILE | FN_DYNREF, f_indirect, "ref_text, [a1]", "Reference from text"),
    LK("LOOKUP", 2, 3, S_(1), R_(1) | R_(2), 0, f_lookup, "lookup_value, lookup_vector, [result_vector]", "Approximate lookup in a vector"),
    LK("MATCH", 2, 3, S_(1), R_(1), 0, f_match, "lookup_value, lookup_array, [match_type]", "Position of a value"),
    LK("OFFSET", 3, 5, S_(5) & ~1u, R_(0), FN_VOLATILE | FN_DYNREF, f_offset, "reference, rows, cols, [height], [width]", "Reference offset from another"),
    LK("ROW", 0, 1, 0, R_(0), 0, f_row, "[reference]", "Row number of a reference"),
    LK("ROWS", 1, 1, 0, R_(0), 0, f_rows, "array", "Number of rows"),
    LK("SORT", 1, 4, 0, 0, FN_XLFN | FN_XLWS, f_sort, "array, [sort_index], [sort_order], [by_col]", "Sorted array"),
    LK("SORTBY", 2, 255, 0, 0, FN_XLFN, f_sortby, "array, by_array1, [sort_order1], ...", "Array sorted by other arrays"),
    LK("TAKE", 2, 3, 0, 0, FN_XLFN, f_take, "array, rows, [columns]", "Rows or columns from the start or end"),
    LK("TOCOL", 1, 3, 0, 0, FN_XLFN, f_tocol, "array, [ignore], [scan_by_column]", "Array as one column"),
    LK("TOROW", 1, 3, 0, 0, FN_XLFN, f_torow, "array, [ignore], [scan_by_column]", "Array as one row"),
    LK("TRANSPOSE", 1, 1, 0, 0, 0, f_transpose, "array", "Swap rows and columns"),
    LK("UNIQUE", 1, 3, 0, 0, FN_XLFN, f_unique, "array, [by_col], [exactly_once]", "Distinct rows or columns"),
    LK("VLOOKUP", 3, 4, S_(1), R_(1), 0, f_vlookup, "lookup_value, table_array, col_index_num, [range_lookup]", "Look up in the first column"),
    LK("VSTACK", 1, 255, 0, 0, FN_XLFN, f_vstack, "array1, [array2], ...", "Join arrays top to bottom"),
    LK("WRAPCOLS", 2, 3, 0, 0, FN_XLFN, f_wrapcols, "vector, wrap_count, [pad_with]", "Wrap a vector into columns"),
    LK("WRAPROWS", 2, 3, 0, 0, FN_XLFN, f_wraprows, "vector, wrap_count, [pad_with]", "Wrap a vector into rows"),
    LK("XLOOKUP", 3, 6, S_(1), R_(1) | R_(2), FN_XLFN, f_xlookup, "lookup_value, lookup_array, return_array, [if_not_found], [match_mode], [search_mode]", "Look up and return from another array"),
    LK("XMATCH", 2, 4, S_(1), R_(1), FN_XLFN, f_xmatch, "lookup_value, lookup_array, [match_mode], [search_mode]", "Position of a value with match modes"),
    DB("DAVERAGE", f_daverage, "Average of matching database records"),
    DB("DCOUNT", f_dcount, "Count of numbers in matching records"),
    DB("DCOUNTA", f_dcounta, "Count of non-empty values in matching records"),
    DB("DGET", f_dget, "Single value from the one matching record"),
    DB("DMAX", f_dmax, "Largest value in matching records"),
    DB("DMIN", f_dmin, "Smallest value in matching records"),
    DB("DPRODUCT", f_dproduct, "Product of values in matching records"),
    DB("DSTDEV", f_dstdev, "Sample standard deviation of matching records"),
    DB("DSTDEVP", f_dstdevp, "Population standard deviation of matching records"),
    DB("DSUM", f_dsum, "Sum of matching records"),
    DB("DVAR", f_dvar, "Sample variance of matching records"),
    DB("DVARP", f_dvarp, "Population variance of matching records"),
};
const size_t ns_fn_lookup_count = NS_COUNT(ns_fn_lookup);
