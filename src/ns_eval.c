/* Formula evaluation. */
#include "ns_core.h"

#define MAX_EVAL_DEPTH 2000
#define MAX_LAMBDA_DEPTH 1000
#define MATERIALISE_LIMIT 100000u

NsValue ns_calc_dirty_formula(NsBook *b, NsFormula *f); /* ns_calc.c */

void ns_eval_init(NsEval *e, NsBook *b, NsSheet *s, uint32_t row, uint32_t col, NsArena *arena)
{
    memset(e, 0, sizeof *e);
    e->book = b;
    e->sheet = s;
    e->row = row;
    e->col = col;
    e->arena = arena;
}

static inline bool bit(uint32_t mask, uint32_t i) { return i >= 31 ? (mask >> 31) & 1u : (mask >> i) & 1u; }

/* ===================================================================== */
/* Cell access                                                            */
/* ===================================================================== */

NsValue ns_cell_value_eval(NsEval *e, NsSheet *s, uint32_t r, uint32_t c)
{
    NsCell *cell = ns_cell_get(s, r, c);
    NsFormula *f = NULL;
    if (cell && cell->f) f = cell->f;
    else if ((!cell || cell->v.t == NV_BLANK) && s->nspills) {
        /* A dirty spilling formula may need evaluation to know its extent;
         * owners are found among current spills. */
        f = ns_spill_owner(s, r, c);
        if (!f) {
            for (size_t i = 0; i < s->nspills; i++) {
                NsFormula *g = s->spills[i];
                if ((g->flags & NS_F_DIRTY) && r >= g->row && c >= g->col && r < g->row + NS_MAX(g->want_r, 1) &&
                    c < g->col + NS_MAX(g->want_c, 1)) { f = g; break; }
            }
        }
    }
    if (f && (f->flags & NS_F_DIRTY)) {
        if (f->flags & NS_F_ACTIVE) {
            e->book->circular = true;
            e->book->circ_sheet = f->sheet->id;
            e->book->circ_row = f->row;
            e->book->circ_col = f->col;
        } else {
            ns_calc_dirty_formula(e->book, f);
        }
    }
    return ns_sheet_value(s, r, c);
}

/* ===================================================================== */
/* Coercion                                                               */
/* ===================================================================== */

NsValue ns_scalar(NsEval *e, NsValue v)
{
    if (v.t == NV_REF) {
        NsSheet *s = ns_book_sheet_by_id(e->book, v.r->sheet_id);
        if (!s) return nv_err(NE_REF);
        return ns_cell_value_eval(e, s, v.r->r1, v.r->c1);
    }
    if (v.t == NV_ARR) return v.a->rows && v.a->cols ? v.a->v[0] : nv_blank();
    return v;
}

bool ns_to_num(NsEval *e, NsValue v, double *out, NsErr *err)
{
    v = ns_scalar(e, v);
    switch (v.t) {
    case NV_NUM: *out = v.n; return true;
    case NV_BOOL: *out = v.b ? 1 : 0; return true;
    case NV_BLANK: case NV_MISSING: *out = 0; return true;
    case NV_ERR: *err = (NsErr)v.err; return false;
    case NV_STR: {
        double d;
        if (v.s->len && ns_parse_number_text(v.s->s, v.s->len, &d, NULL)) { *out = d; return true; }
        *err = NE_VALUE;
        return false;
    }
    default: *err = NE_VALUE; return false;
    }
}

bool ns_to_int(NsEval *e, NsValue v, long long *out, NsErr *err)
{
    double d;
    if (!ns_to_num(e, v, &d, err)) return false;
    if (!(d > -9.2e18 && d < 9.2e18)) { *err = NE_NUM; return false; }
    *out = (long long)trunc(d);
    return true;
}

bool ns_to_bool(NsEval *e, NsValue v, bool *out, NsErr *err)
{
    v = ns_scalar(e, v);
    switch (v.t) {
    case NV_BOOL: *out = v.b; return true;
    case NV_NUM: *out = v.n != 0; return true;
    case NV_BLANK: case NV_MISSING: *out = false; return true;
    case NV_ERR: *err = (NsErr)v.err; return false;
    case NV_STR:
        if (v.s->len == 4 && ns_strcasecmp_n(v.s->s, 4, "TRUE", 4) == 0) { *out = true; return true; }
        if (v.s->len == 5 && ns_strcasecmp_n(v.s->s, 5, "FALSE", 5) == 0) { *out = false; return true; }
        *err = NE_VALUE;
        return false;
    default: *err = NE_VALUE; return false;
    }
}

NsStr *ns_to_str(NsEval *e, NsValue v, NsErr *err)
{
    v = ns_scalar(e, v);
    char tmp[64];
    switch (v.t) {
    case NV_STR: return v.s;
    case NV_NUM: ns_format_general(v.n, 15, tmp, sizeof tmp); return ns_str_new(e->arena, tmp, strlen(tmp));
    case NV_BOOL: return ns_str_new(e->arena, v.b ? "TRUE" : "FALSE", v.b ? 4 : 5);
    case NV_BLANK: case NV_MISSING: return ns_str_new(e->arena, "", 0);
    case NV_ERR: *err = (NsErr)v.err; return NULL;
    default: *err = NE_VALUE; return NULL;
    }
}

/* ===================================================================== */
/* References and arrays                                                  */
/* ===================================================================== */

static void sheet_extent(NsSheet *s, uint32_t *maxr, uint32_t *maxc)
{
    int64_t mr, mc;
    ns_sheet_used(s, &mr, &mc);
    *maxr = mr < 0 ? 0 : (uint32_t)mr;
    *maxc = mc < 0 ? 0 : (uint32_t)mc;
}

/* Clip a reference to a size worth materialising. */
static void clip_ref(NsSheet *s, const NsRef *r, uint32_t *r2, uint32_t *c2)
{
    *r2 = r->r2;
    *c2 = r->c2;
    uint64_t area = (uint64_t)(r->r2 - r->r1 + 1) * (r->c2 - r->c1 + 1);
    if (area <= MATERIALISE_LIMIT) return;
    uint32_t mr, mc;
    sheet_extent(s, &mr, &mc);
    if (*r2 > mr) *r2 = NS_MAX(mr, r->r1);
    if (*c2 > mc) *c2 = NS_MAX(mc, r->c1);
}

bool ns_ref_extent(NsEval *e, const NsRef *r, NsSheet **s, uint32_t *r2, uint32_t *c2, NsErr *err)
{
    *s = ns_book_sheet_by_id(e->book, r->sheet_id);
    if (!*s) { *err = NE_REF; return false; }
    clip_ref(*s, r, r2, c2);
    uint64_t n = (uint64_t)(*r2 - r->r1 + 1) * (*c2 - r->c1 + 1);
    if (n > 20000000u) { *err = NE_NUM; return false; }
    return true;
}

NsArray *ns_to_array(NsEval *e, NsValue v, NsErr *err)
{
    if (v.t == NV_ARR) return v.a;
    if (v.t == NV_REF) {
        NsSheet *s;
        uint32_t r2, c2;
        if (!ns_ref_extent(e, v.r, &s, &r2, &c2, err)) return NULL;
        NsArray *arr = ns_array_new(e->arena, r2 - v.r->r1 + 1, c2 - v.r->c1 + 1);
        for (uint32_t r = v.r->r1; r <= r2; r++) {
            if (!s->nspills && (r >= s->nrows || !s->rows[r].n)) continue;
            for (uint32_t c = v.r->c1; c <= c2; c++)
                NS_AT(arr, r - v.r->r1, c - v.r->c1) = ns_cell_value_eval(e, s, r, c);
        }
        return arr;
    }
    NsArray *arr = ns_array_new(e->arena, 1, 1);
    arr->v[0] = v;
    return arr;
}

NsValue ns_deref(NsEval *e, NsValue v)
{
    if (v.t != NV_REF) return v;
    if (v.r->r1 == v.r->r2 && v.r->c1 == v.r->c2) return ns_scalar(e, v);
    NsErr err = NE_VALUE;
    NsArray *a = ns_to_array(e, v, &err);
    return a ? nv_array(a) : nv_err(err);
}

bool ns_foreach(NsEval *e, NsValue v, bool visit_blank, NsVisit fn, void *ctx)
{
    if (v.t == NV_ARR) {
        size_t n = (size_t)v.a->rows * v.a->cols;
        for (size_t i = 0; i < n; i++)
            if (!fn(ctx, v.a->v[i], false, (uint32_t)(i / v.a->cols), (uint32_t)(i % v.a->cols))) return false;
        return true;
    }
    if (v.t != NV_REF) return fn(ctx, v, false, 0, 0);
    NsSheet *s = ns_book_sheet_by_id(e->book, v.r->sheet_id);
    if (!s) return fn(ctx, nv_err(NE_REF), true, 0, 0);
    const NsRef *ref = v.r;
    if (visit_blank) {
        uint32_t r2, c2;
        clip_ref(s, ref, &r2, &c2);
        for (uint32_t r = ref->r1; r <= r2; r++)
            for (uint32_t c = ref->c1; c <= c2; c++)
                if (!fn(ctx, ns_cell_value_eval(e, s, r, c), true, r - ref->r1, c - ref->c1)) return false;
        return true;
    }
    bool spills = false;
    for (size_t i = 0; i < s->nspills; i++) {
        NsFormula *f = s->spills[i];
        uint32_t h = NS_MAX(f->spill_r, f->want_r), w = NS_MAX(f->spill_c, f->want_c);
        if (f->row <= ref->r2 && f->row + h > ref->r1 && f->col <= ref->c2 && f->col + w > ref->c1) { spills = true; break; }
    }
    uint32_t rend = NS_MIN(ref->r2, s->nrows ? s->nrows - 1 : 0);
    if (spills) {
        uint32_t r2, c2;
        clip_ref(s, ref, &r2, &c2);
        for (uint32_t r = ref->r1; r <= r2; r++)
            for (uint32_t c = ref->c1; c <= c2; c++) {
                NsValue x = ns_cell_value_eval(e, s, r, c);
                if (x.t == NV_BLANK) continue;
                if (!fn(ctx, x, true, r - ref->r1, c - ref->c1)) return false;
            }
        return true;
    }
    if (!s->nrows) return true;
    for (uint32_t r = ref->r1; r <= rend; r++) {
        NsRow *row = &s->rows[r];
        for (uint32_t i = 0; i < row->n; i++) {
            NsCell *cell = &row->cells[i];
            if (cell->col < ref->c1) continue;
            if (cell->col > ref->c2) break;
            NsValue x;
            if (cell->f) {
                uint32_t col = cell->col;
                x = ns_cell_value_eval(e, s, r, col);
                row = &s->rows[r]; /* storage may move during nested evaluation */
                if (i >= row->n || row->cells[i].col != col) {
                    /* Row changed shape; restart scanning this row after col. */
                    if (x.t != NV_BLANK && !fn(ctx, x, true, r - ref->r1, col - ref->c1)) return false;
                    uint32_t j = 0;
                    while (j < row->n && row->cells[j].col <= col) j++;
                    i = j - 1;
                    continue;
                }
            } else {
                x = cell->v;
            }
            if (x.t == NV_BLANK) continue;
            if (!fn(ctx, x, true, r - ref->r1, cell->col - ref->c1)) return false;
        }
    }
    return true;
}

/* ===================================================================== */
/* Tables                                                                 */
/* ===================================================================== */

static NsJson *find_table(NsBook *b, NsSheet *home, const char *name, uint32_t row, uint32_t col, NsSheet **owner, NsArea *area)
{
    for (size_t i = 0; i < b->nsheets; i++) {
        NsSheet *s = b->sheets[i];
        NsJson *tables = nj_get(s->meta, "tables");
        if (!tables) continue;
        for (size_t k = 0; k < tables->count; k++) {
            NsJson *t = tables->items[k];
            const char *ref = nj_get_str(t, "ref", "");
            NsArea a;
            if (!ns_parse_area(b, s, ref, strlen(ref), &a)) continue;
            bool match;
            if (name) match = ns_stricmp(nj_get_str(t, "name", ""), name) == 0;
            else match = s == home && row >= a.r1 && row <= a.r2 && col >= a.c1 && col <= a.c2;
            if (match) {
                *owner = s;
                *area = a;
                return t;
            }
        }
    }
    return NULL;
}

static int table_col_index(NsJson *t, const char *name)
{
    NsJson *cols = nj_get(t, "columns");
    if (!cols) return -1;
    for (size_t i = 0; i < cols->count; i++)
        if (ns_stricmp(nj_get_str(cols->items[i], "name", ""), name) == 0) return (int)i;
    return -1;
}

bool ns_table_area(NsBook *b, NsSheet *home, uint32_t row, uint32_t col, const NsNode *st, NsArea *out)
{
    NsSheet *owner;
    NsArea a;
    NsJson *t = find_table(b, home, st->u.st.table, row, col, &owner, &a);
    if (!t) return false;
    bool header = nj_get_bool(t, "header", true);
    bool totals = nj_get_bool(t, "totals", false);
    uint32_t data1 = a.r1 + (header ? 1 : 0);
    uint32_t data2 = totals ? a.r2 - 1 : a.r2;
    uint8_t spec = st->u.st.spec;
    uint32_t r1, r2;
    if (spec & NS_ST_ALL) { r1 = a.r1; r2 = a.r2; }
    else if (spec & NS_ST_THISROW) {
        if (home != owner || row < data1 || row > data2) return false;
        r1 = r2 = row;
    } else {
        bool h = spec & NS_ST_HEADERS, d = spec & NS_ST_DATA, tt = spec & NS_ST_TOTALS;
        if (h && !header) return false;
        if (tt && !totals) return false;
        if (h && !d && !tt) r1 = r2 = a.r1;
        else if (tt && !d && !h) r1 = r2 = a.r2;
        else {
            r1 = h ? a.r1 : data1;
            r2 = tt ? a.r2 : data2;
        }
        if (r2 < r1) {
            /* Table with an empty body: point at the first body row. */
            r2 = r1;
        }
    }
    uint32_t c1 = a.c1, c2 = a.c2;
    if (st->u.st.col1) {
        int i1 = table_col_index(t, st->u.st.col1);
        if (i1 < 0) return false;
        int i2 = st->u.st.col2 ? table_col_index(t, st->u.st.col2) : i1;
        if (i2 < 0) return false;
        c1 = a.c1 + (uint32_t)NS_MIN(i1, i2);
        c2 = a.c1 + (uint32_t)NS_MAX(i1, i2);
    }
    out->sheet_id = owner->id;
    out->r1 = r1;
    out->r2 = r2;
    out->c1 = c1;
    out->c2 = c2;
    return true;
}

/* ===================================================================== */
/* Operators                                                              */
/* ===================================================================== */

static NsValue arith(NsEval *e, char op, NsValue a, NsValue b)
{
    if (a.t == NV_ERR) return a;
    if (b.t == NV_ERR) return b;
    if (op == '&') {
        NsErr err = NE_VALUE;
        NsStr *x = ns_to_str(e, a, &err);
        if (!x) return nv_err(err);
        NsStr *y = ns_to_str(e, b, &err);
        if (!y) return nv_err(err);
        NsStr *r = ns_arena_alloc(e->arena, sizeof(NsStr) + x->len + y->len + 1);
        r->len = x->len + y->len;
        memcpy(r->s, x->s, x->len);
        memcpy(r->s + x->len, y->s, y->len);
        NsValue v = nv_blank();
        v.t = NV_STR;
        v.s = r;
        return v;
    }
    if (strchr("=<>nlg", op)) {
        int c = nv_compare(a, b);
        bool res;
        switch (op) {
        case '=': res = c == 0; break;
        case 'n': res = c != 0; break;
        case '<': res = c < 0; break;
        case '>': res = c > 0; break;
        case 'l': res = c <= 0; break;
        default: res = c >= 0; break;
        }
        return nv_bool(res);
    }
    double x, y;
    NsErr err = NE_VALUE;
    if (!ns_to_num(e, a, &x, &err)) return nv_err(err);
    if (!ns_to_num(e, b, &y, &err)) return nv_err(err);
    double r;
    switch (op) {
    case '+': r = x + y; break;
    case '-': r = x - y; break;
    case '*': r = x * y; break;
    case '/':
        if (y == 0) return nv_err(NE_DIV0);
        r = x / y;
        break;
    case '^':
        if (x == 0 && y == 0) return nv_err(NE_NUM);
        if (x == 0 && y < 0) return nv_err(NE_DIV0);
        if (x < 0 && y != floor(y)) {
            /* Odd roots of negatives are real: (-8)^(1/3) = -2. */
            double inv = 1.0 / y;
            if (fabs(inv - round(inv)) < 1e-9 && ((long long)round(inv)) % 2 != 0) r = -pow(-x, y);
            else return nv_err(NE_NUM);
        } else {
            r = pow(x, y);
        }
        break;
    default: return nv_err(NE_VALUE);
    }
    if (!isfinite(r)) return nv_err(NE_NUM);
    return nv_num(r);
}

static NsValue broadcast2(NsEval *e, char op, NsValue a, NsValue b)
{
    NsArray *A = a.t == NV_ARR ? a.a : NULL, *B = b.t == NV_ARR ? b.a : NULL;
    uint32_t ar = A ? A->rows : 1, ac = A ? A->cols : 1, br = B ? B->rows : 1, bc = B ? B->cols : 1;
    uint32_t rows = NS_MAX(ar, br), cols = NS_MAX(ac, bc);
    NsArray *out = ns_array_new(e->arena, rows, cols);
    for (uint32_t r = 0; r < rows; r++) {
        for (uint32_t c = 0; c < cols; c++) {
            NsValue x, y;
            if (A) {
                uint32_t rr = ar == 1 ? 0 : r, cc = ac == 1 ? 0 : c;
                x = (rr < ar && cc < ac) ? NS_AT(A, rr, cc) : nv_err(NE_NA);
            } else x = a;
            if (B) {
                uint32_t rr = br == 1 ? 0 : r, cc = bc == 1 ? 0 : c;
                y = (rr < br && cc < bc) ? NS_AT(B, rr, cc) : nv_err(NE_NA);
            } else y = b;
            NS_AT(out, r, c) = (x.t == NV_ERR && x.err == NE_NA && A && (r >= ar && ar != 1)) ? x : arith(e, op, x, y);
        }
    }
    return nv_array(out);
}

static NsValue eval_binary(NsEval *e, NsNode *n)
{
    char op = (char)n->op;
    NsValue a = ns_eval_node(e, n->args[0]);
    NsValue b = ns_eval_node(e, n->args[1]);
    if (op == ':') {
        if (a.t != NV_REF || b.t != NV_REF) return nv_err(NE_VALUE);
        if (a.r->sheet_id != b.r->sheet_id) return nv_err(NE_REF);
        return nv_ref(e->arena, a.r->sheet_id, NS_MIN(a.r->r1, b.r->r1), NS_MIN(a.r->c1, b.r->c1),
                      NS_MAX(a.r->r2, b.r->r2), NS_MAX(a.r->c2, b.r->c2));
    }
    a = ns_deref(e, a);
    b = ns_deref(e, b);
    if (a.t == NV_LAMBDA || b.t == NV_LAMBDA) return nv_err(NE_CALC);
    if (a.t == NV_ARR || b.t == NV_ARR) return broadcast2(e, op, a, b);
    return arith(e, op, a, b);
}

static NsValue map1(NsEval *e, NsValue v, NsValue (*fn)(NsEval *, NsValue))
{
    if (v.t != NV_ARR) return fn(e, v);
    NsArray *out = ns_array_new(e->arena, v.a->rows, v.a->cols);
    size_t n = (size_t)v.a->rows * v.a->cols;
    for (size_t i = 0; i < n; i++) out->v[i] = fn(e, v.a->v[i]);
    return nv_array(out);
}

static NsValue neg1(NsEval *e, NsValue v)
{
    if (v.t == NV_ERR) return v;
    double d;
    NsErr err = NE_VALUE;
    if (!ns_to_num(e, v, &d, &err)) return nv_err(err);
    return nv_num(-d);
}

static NsValue pos1(NsEval *e, NsValue v) { (void)e; return v; }

static NsValue pct1(NsEval *e, NsValue v)
{
    if (v.t == NV_ERR) return v;
    double d;
    NsErr err = NE_VALUE;
    if (!ns_to_num(e, v, &d, &err)) return nv_err(err);
    return nv_num(d / 100.0);
}

static NsValue implicit_intersection(NsEval *e, NsValue v)
{
    if (v.t == NV_ARR) return v.a->rows && v.a->cols ? v.a->v[0] : nv_blank();
    if (v.t != NV_REF) return v;
    const NsRef *r = v.r;
    uint32_t row = (uint32_t)((int64_t)e->row + e->dr), col = (uint32_t)((int64_t)e->col + e->dc);
    if (r->r1 == r->r2 && r->c1 == r->c2) return ns_scalar(e, v);
    if (r->c1 == r->c2 && row >= r->r1 && row <= r->r2)
        return ns_cell_value_eval(e, ns_book_sheet_by_id(e->book, r->sheet_id), row, r->c1);
    if (r->r1 == r->r2 && col >= r->c1 && col <= r->c2)
        return ns_cell_value_eval(e, ns_book_sheet_by_id(e->book, r->sheet_id), r->r1, col);
    return nv_err(NE_VALUE);
}

/* ===================================================================== */
/* Names, lambdas and calls                                               */
/* ===================================================================== */

static NsValue *scope_lookup(NsEval *e, const char *name, uint32_t len)
{
    for (NsScope *s = e->scope; s; s = s->parent)
        if (s->len == len && ns_strcasecmp_n(s->name, s->len, name, len) == 0) return &s->v;
    return NULL;
}

static NsValue eval_defined_name(NsEval *e, NsName *nm)
{
    if (!nm->ast) return nv_err(NE_NAME);
    if (e->depth > MAX_EVAL_DEPTH - 50) return nv_err(NE_NUM);
    NsEval sub = *e;
    sub.scope = NULL; /* names do not see LET bindings of the caller */
    if (nm->scope) sub.sheet = ns_book_sheet_by_id(e->book, nm->scope);
    if (!sub.sheet) sub.sheet = e->sheet;
    sub.dr = 0;
    sub.dc = 0;
    NsValue v = ns_eval_node(&sub, nm->ast);
    e->volatile_hit |= sub.volatile_hit;
    return v;
}

static NsValue eval_name(NsEval *e, NsNode *n)
{
    NsValue *bound = scope_lookup(e, n->u.str.s, n->u.str.len);
    if (bound) return *bound;
    NsName *nm = ns_name_find(e->book, n->u.str.s, n->u.str.len, e->sheet->id);
    if (nm) return eval_defined_name(e, nm);
    /* A table name alone means its data body. */
    NsNode tmp = {0};
    tmp.kind = NN_STRUCT;
    char *tname = ns_arena_strndup(e->arena, n->u.str.s, n->u.str.len);
    tmp.u.st.table = tname;
    tmp.u.st.spec = NS_ST_DATA;
    NsArea a;
    if (ns_table_area(e->book, e->sheet, e->row, e->col, &tmp, &a)) return nv_ref(e->arena, a.sheet_id, a.r1, a.c1, a.r2, a.c2);
    return nv_err(NE_NAME);
}

NsValue ns_call_lambda(NsEval *e, NsLambda *l, int argc, NsValue *argv)
{
    if ((uint32_t)argc > l->nparams) return nv_err(NE_VALUE);
    if (e->calls >= MAX_LAMBDA_DEPTH) return nv_err(NE_NUM);
    NsScope *scope = l->closure;
    for (uint32_t i = 0; i < l->nparams; i++) {
        NsScope *s = ns_arena_alloc(e->arena, sizeof *s);
        s->parent = scope;
        s->name = l->params[i];
        s->len = l->plens[i];
        s->v = (int)i < argc ? argv[i] : nv_missing();
        scope = s;
    }
    NsScope *saved = e->scope;
    e->scope = scope;
    e->calls++;
    NsValue v = ns_eval_node(e, l->body);
    e->calls--;
    e->scope = saved;
    return v;
}

static NsValue eval_call(NsEval *e, NsNode *n)
{
    NsNode *callee_node = n->args[n->n];
    NsValue callee;
    if (callee_node->kind == NN_NAME) {
        NsValue *bound = scope_lookup(e, callee_node->u.str.s, callee_node->u.str.len);
        if (bound) callee = *bound;
        else {
            NsName *nm = ns_name_find(e->book, callee_node->u.str.s, callee_node->u.str.len, e->sheet->id);
            if (!nm) return nv_err(NE_NAME);
            callee = eval_defined_name(e, nm);
        }
    } else {
        callee = ns_eval_node(e, callee_node);
    }
    if (callee.t == NV_ERR) return callee;
    if (callee.t != NV_LAMBDA) return nv_err(NE_VALUE);
    NsValue *argv = ns_arena_alloc(e->arena, sizeof(NsValue) * (n->n ? n->n : 1));
    for (uint32_t i = 0; i < n->n; i++) argv[i] = ns_eval_node(e, n->args[i]);
    return ns_call_lambda(e, callee.l, (int)n->n, argv);
}

/* Applies fn elementwise when scalar parameters receive arrays. */
static NsValue lift(NsEval *e, const NsFunc *fn, int argc, NsValue *argv)
{
    uint32_t rows = 1, cols = 1;
    bool any = false;
    for (int i = 0; i < argc; i++) {
        if (!bit(fn->scalar, (uint32_t)i) || argv[i].t != NV_ARR) continue;
        any = true;
        if (argv[i].a->rows > rows) rows = argv[i].a->rows;
        if (argv[i].a->cols > cols) cols = argv[i].a->cols;
    }
    if (!any) return fn->fn(e, argc, argv);
    if ((uint64_t)rows * cols > 20000000u) return nv_err(NE_NUM);
    NsArray *out = ns_array_new(e->arena, rows, cols);
    NsValue *tmp = ns_arena_alloc(e->arena, sizeof(NsValue) * (size_t)argc);
    for (uint32_t r = 0; r < rows; r++) {
        for (uint32_t c = 0; c < cols; c++) {
            bool na = false;
            for (int i = 0; i < argc; i++) {
                if (bit(fn->scalar, (uint32_t)i) && argv[i].t == NV_ARR) {
                    NsArray *a = argv[i].a;
                    uint32_t rr = a->rows == 1 ? 0 : r, cc = a->cols == 1 ? 0 : c;
                    if (rr >= a->rows || cc >= a->cols) { na = true; break; }
                    tmp[i] = NS_AT(a, rr, cc);
                } else {
                    tmp[i] = argv[i];
                }
            }
            NsValue v;
            if (na) v = nv_err(NE_NA);
            else {
                bool err_arg = false;
                if (!(fn->flags & FN_ERRARGS)) {
                    for (int i = 0; i < argc; i++)
                        if (bit(fn->scalar, (uint32_t)i) && tmp[i].t == NV_ERR) { v = tmp[i]; err_arg = true; break; }
                }
                if (!err_arg) v = fn->fn(e, argc, tmp);
            }
            if (v.t == NV_ARR) v = v.a->rows && v.a->cols ? v.a->v[0] : nv_blank();
            if (v.t == NV_REF) v = ns_scalar(e, v);
            NS_AT(out, r, c) = v;
        }
    }
    return nv_array(out);
}

static NsValue eval_func(NsEval *e, NsNode *n)
{
    const NsFunc *fn = n->u.fn;
    if (fn->flags & FN_VOLATILE) e->volatile_hit = true;
    if (fn->lazy) return fn->lazy(e, (int)n->n, n->args);
    int argc = (int)n->n;
    NsValue *argv = ns_arena_alloc(e->arena, sizeof(NsValue) * (size_t)(argc ? argc : 1));
    for (int i = 0; i < argc; i++) {
        NsValue v = ns_eval_node(e, n->args[i]);
        if (v.t == NV_REF && !bit(fn->refs, (uint32_t)i)) v = ns_deref(e, v);
        argv[i] = v;
    }
    if (fn->scalar) {
        for (int i = 0; i < argc; i++)
            if (bit(fn->scalar, (uint32_t)i) && argv[i].t == NV_ARR) return lift(e, fn, argc, argv);
        if (!(fn->flags & FN_ERRARGS)) {
            for (int i = 0; i < argc; i++)
                if (bit(fn->scalar, (uint32_t)i) && argv[i].t == NV_ERR) return argv[i];
        }
    }
    return fn->fn(e, argc, argv);
}

static NsValue eval_spill(NsEval *e, NsNode *n)
{
    NsValue v = ns_eval_node(e, n->args[0]);
    if (v.t != NV_REF) return nv_err(NE_REF);
    NsSheet *s = ns_book_sheet_by_id(e->book, v.r->sheet_id);
    if (!s) return nv_err(NE_REF);
    NsCell *cell = ns_cell_get(s, v.r->r1, v.r->c1);
    if (!cell || !cell->f) return nv_err(NE_REF);
    NsFormula *f = cell->f;
    if (f->flags & NS_F_DIRTY) ns_cell_value_eval(e, s, f->row, f->col);
    if (f->flags & NS_F_BLOCKED) return nv_err(NE_SPILL);
    uint32_t h = (f->flags & NS_F_SPILLED) ? f->spill_r : 1, w = (f->flags & NS_F_SPILLED) ? f->spill_c : 1;
    return nv_ref(e->arena, s->id, f->row, f->col, f->row + h - 1, f->col + w - 1);
}

NsValue ns_eval_node(NsEval *e, NsNode *n)
{
    if (!n) return nv_err(NE_VALUE);
    if (++e->depth > MAX_EVAL_DEPTH) { e->depth--; return nv_err(NE_NUM); }
    NsValue v;
    switch (n->kind) {
    case NN_NUM: v = nv_num(n->u.num); break;
    case NN_STR: {
        v = nv_blank();
        v.t = NV_STR;
        v.s = ns_str_new(e->arena, n->u.str.s, n->u.str.len);
        break;
    }
    case NN_BOOL: v = nv_bool(n->u.b); break;
    case NN_ERR: v = nv_err((NsErr)n->u.err); break;
    case NN_MISSING: v = nv_missing(); break;
    case NN_REF: {
        uint8_t f = n->flags;
        if (!ns_book_sheet_by_id(e->book, n->u.ref.sheet_id)) { v = nv_err(NE_REF); break; }
        int64_t r1 = n->u.ref.r1, r2 = n->u.ref.r2, c1 = n->u.ref.c1, c2 = n->u.ref.c2;
        if (e->dr && !(f & NS_REF_COLS)) {
            if (!(f & NS_REF_ABS_R1)) r1 += e->dr;
            if (!((f & NS_REF_AREA) ? (f & NS_REF_ABS_R2) : (f & NS_REF_ABS_R1))) r2 += e->dr;
        }
        if (e->dc && !(f & NS_REF_ROWS)) {
            if (!(f & NS_REF_ABS_C1)) c1 += e->dc;
            if (!((f & NS_REF_AREA) ? (f & NS_REF_ABS_C2) : (f & NS_REF_ABS_C1))) c2 += e->dc;
        }
        if (r1 < 0 || c1 < 0 || r2 >= NS_MAX_ROWS || c2 >= NS_MAX_COLS) { v = nv_err(NE_REF); break; }
        v = nv_ref(e->arena, n->u.ref.sheet_id, (uint32_t)r1, (uint32_t)c1, (uint32_t)r2, (uint32_t)c2);
        break;
    }
    case NN_NAME: v = eval_name(e, n); break;
    case NN_FUNC: v = eval_func(e, n); break;
    case NN_CALL: v = eval_call(e, n); break;
    case NN_UNARY: {
        NsValue a = ns_eval_node(e, n->args[0]);
        if (n->op == '@') { v = implicit_intersection(e, a); break; }
        a = ns_deref(e, a);
        v = map1(e, a, n->op == '-' ? neg1 : pos1);
        break;
    }
    case NN_PERCENT: v = map1(e, ns_deref(e, ns_eval_node(e, n->args[0])), pct1); break;
    case NN_BINARY: v = eval_binary(e, n); break;
    case NN_PAREN: v = ns_eval_node(e, n->args[0]); break;
    case NN_ARRAY: {
        NsArray *a = ns_array_new(e->arena, n->rows, n->cols);
        for (uint32_t i = 0; i < n->n; i++) a->v[i] = ns_eval_node(e, n->args[i]);
        v = nv_array(a);
        break;
    }
    case NN_STRUCT: {
        NsArea a;
        uint32_t row = (uint32_t)((int64_t)e->row + e->dr), col = (uint32_t)((int64_t)e->col + e->dc);
        if (ns_table_area(e->book, e->sheet, row, col, n, &a)) v = nv_ref(e->arena, a.sheet_id, a.r1, a.c1, a.r2, a.c2);
        else v = nv_err(n->u.st.spec & NS_ST_THISROW ? NE_VALUE : NE_REF);
        break;
    }
    case NN_SPILL: v = eval_spill(e, n); break;
    default: v = nv_err(NE_VALUE); break;
    }
    e->depth--;
    return v;
}

NsValue ns_eval_text(NsBook *b, NsSheet *s, uint32_t row, uint32_t col, const char *text, NsArena *arena, bool *ok)
{
    NsParseError pe;
    const char *src = text[0] == '=' ? text + 1 : text;
    NsNode *n = ns_parse_formula(b, s, row, col, src, strlen(src), arena, &pe);
    if (ok) *ok = n != NULL;
    if (!n) return nv_err(NE_NAME);
    NsEval e;
    ns_eval_init(&e, b, s, row, col, arena);
    NsValue v = ns_deref(&e, ns_eval_node(&e, n));
    if (v.t == NV_MISSING) v = nv_num(0);
    return v;
}
