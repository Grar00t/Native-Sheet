/* Logical, information and LAMBDA-family functions. */
#include "ns_fn.h"

#include <ctype.h>

/* ---- conditionals (lazy) ---- */

static NsValue eval_arg(NsEval *e, NsNode *n) { return ns_deref(e, ns_eval_node(e, n)); }

static NsValue cond_pick(NsEval *e, NsValue c, NsValue t, NsValue f)
{
    if (c.t == NV_ERR) return c;
    bool b;
    NsErr err = NE_VALUE;
    if (c.t == NV_STR) return nv_err(NE_VALUE);
    if (!ns_to_bool(e, c, &b, &err)) return nv_err(err);
    return b ? t : f;
}

LAZYFN(f_if)
{
    NsValue c = eval_arg(e, args[0]);
    if (c.t == NV_ARR) {
        NsValue t = argc > 1 ? eval_arg(e, args[1]) : nv_bool(true);
        NsValue f = argc > 2 ? eval_arg(e, args[2]) : nv_bool(false);
        uint32_t rows = c.a->rows, cols = c.a->cols;
        if (t.t == NV_ARR) { rows = NS_MAX(rows, t.a->rows); cols = NS_MAX(cols, t.a->cols); }
        if (f.t == NV_ARR) { rows = NS_MAX(rows, f.a->rows); cols = NS_MAX(cols, f.a->cols); }
        NsArray *out = ns_array_new(e->arena, rows, cols);
        for (uint32_t r = 0; r < rows; r++)
            for (uint32_t k = 0; k < cols; k++)
                NS_AT(out, r, k) = cond_pick(e, ns_shape_at(c, r, k), ns_shape_at(t, r, k), ns_shape_at(f, r, k));
        return nv_array(out);
    }
    if (c.t == NV_ERR) return c;
    bool b;
    NsErr err = NE_VALUE;
    if (c.t == NV_STR || !ns_to_bool(e, c, &b, &err)) return nv_err(err);
    /* An omitted branch, IF(c,,x), yields 0. */
    if (b) return argc > 1 ? (args[1]->kind == NN_MISSING ? nv_num(0) : ns_eval_node(e, args[1])) : nv_bool(true);
    return argc > 2 ? (args[2]->kind == NN_MISSING ? nv_num(0) : ns_eval_node(e, args[2])) : nv_bool(false);
}

LAZYFN(f_ifs)
{
    if (argc % 2) return nv_err(NE_VALUE);
    for (int i = 0; i < argc; i += 2) {
        NsValue c = eval_arg(e, args[i]);
        if (c.t == NV_ERR) return c;
        bool b;
        NsErr err = NE_VALUE;
        if (c.t == NV_ARR) c = c.a->v[0];
        if (c.t == NV_STR || !ns_to_bool(e, c, &b, &err)) return nv_err(err);
        if (b) return ns_eval_node(e, args[i + 1]);
    }
    return nv_err(NE_NA);
}

static NsValue iferror_common(NsEval *e, int argc, NsNode **args, bool only_na)
{
    (void)argc;
    NsValue v = eval_arg(e, args[0]);
    bool (*is_bad)(NsValue) = NULL;
    (void)is_bad;
    if (v.t == NV_ARR) {
        bool any = false;
        for (size_t i = 0; i < (size_t)v.a->rows * v.a->cols; i++) {
            NsValue x = v.a->v[i];
            if (x.t == NV_ERR && (!only_na || x.err == NE_NA)) any = true;
        }
        if (!any) return v;
        NsValue alt = eval_arg(e, args[1]);
        NsArray *out = ns_array_new(e->arena, v.a->rows, v.a->cols);
        for (uint32_t r = 0; r < v.a->rows; r++)
            for (uint32_t c = 0; c < v.a->cols; c++) {
                NsValue x = NS_AT(v.a, r, c);
                NS_AT(out, r, c) = (x.t == NV_ERR && (!only_na || x.err == NE_NA)) ? ns_shape_at(alt, r, c) : x;
            }
        return nv_array(out);
    }
    if (v.t == NV_ERR && (!only_na || v.err == NE_NA)) return ns_eval_node(e, args[1]);
    return v;
}

LAZYFN(f_iferror) { return iferror_common(e, argc, args, false); }
LAZYFN(f_ifna) { return iferror_common(e, argc, args, true); }

LAZYFN(f_switch)
{
    NsValue x = eval_arg(e, args[0]);
    if (x.t == NV_ERR) return x;
    if (x.t == NV_ARR) x = x.a->v[0];
    int pairs = (argc - 1) / 2;
    for (int i = 0; i < pairs; i++) {
        NsValue v = eval_arg(e, args[1 + 2 * i]);
        if (v.t == NV_ERR) return v;
        if (v.t == x.t && nv_compare(v, x) == 0) return ns_eval_node(e, args[2 + 2 * i]);
    }
    if ((argc - 1) % 2) return ns_eval_node(e, args[argc - 1]);
    return nv_err(NE_NA);
}

/* ---- boolean aggregation ---- */

typedef struct { int trues, count; NsErr err; } BoolCtx;

static bool bool_visit(void *ctx, NsValue v, bool fr, uint32_t r, uint32_t c)
{
    (void)fr; (void)r; (void)c;
    BoolCtx *b = ctx;
    if (v.t == NV_ERR) { b->err = (NsErr)v.err; return false; }
    if (v.t == NV_BOOL) { b->count++; b->trues += v.b; }
    else if (v.t == NV_NUM) { b->count++; b->trues += v.n != 0; }
    return true;
}

static NsValue bool_agg(NsEval *e, int argc, NsValue *argv, int kind)
{
    BoolCtx b = {0, 0, NE_NONE};
    for (int i = 0; i < argc; i++) {
        NsValue v = argv[i];
        if (v.t == NV_REF || v.t == NV_ARR) ns_foreach(e, v, false, bool_visit, &b);
        else if (v.t == NV_STR) {
            bool x;
            NsErr err = NE_VALUE;
            if (!ns_to_bool(e, v, &x, &err)) return nv_err(err);
            b.count++;
            b.trues += x;
        } else if (v.t != NV_MISSING && v.t != NV_BLANK) {
            bool_visit(&b, v, false, 0, 0);
        }
        if (b.err) return nv_err(b.err);
    }
    if (!b.count) return nv_err(NE_VALUE);
    if (kind == 0) return nv_bool(b.trues == b.count);
    if (kind == 1) return nv_bool(b.trues > 0);
    return nv_bool(b.trues % 2 == 1);
}

FN(f_and) { return bool_agg(e, argc, argv, 0); }
FN(f_or) { return bool_agg(e, argc, argv, 1); }
FN(f_xor) { return bool_agg(e, argc, argv, 2); }

FN(f_not)
{
    (void)argc;
    BOOLV(0, b);
    return nv_bool(!b);
}

FN(f_true) { (void)e; (void)argc; (void)argv; return nv_bool(true); }
FN(f_false) { (void)e; (void)argc; (void)argv; return nv_bool(false); }

/* ---- LET and LAMBDA ---- */

static bool param_name(NsNode *n, const char **name, uint32_t *len)
{
    /* [name] marks an optional LAMBDA parameter; it parses as a structured
     * reference without a table. */
    if (n->kind == NN_STRUCT && !n->u.st.table && n->u.st.col1 && !n->u.st.col2 && n->u.st.spec == NS_ST_DATA) {
        *name = n->u.st.col1;
        *len = (uint32_t)strlen(n->u.st.col1);
        return true;
    }
    if (n->kind != NN_NAME) return false;
    *name = n->u.str.s;
    *len = n->u.str.len;
    return true;
}

LAZYFN(f_let)
{
    if (argc < 3 || argc % 2 == 0) return nv_err(NE_VALUE);
    NsScope *saved = e->scope;
    for (int i = 0; i + 1 < argc; i += 2) {
        const char *nm;
        uint32_t len;
        if (!param_name(args[i], &nm, &len)) { e->scope = saved; return nv_err(NE_VALUE); }
        NsValue v = ns_eval_node(e, args[i + 1]);
        NsScope *s = ns_arena_alloc(e->arena, sizeof *s);
        s->parent = e->scope;
        s->name = nm;
        s->len = len;
        s->v = v;
        e->scope = s;
    }
    NsValue r = ns_eval_node(e, args[argc - 1]);
    e->scope = saved;
    return r;
}

LAZYFN(f_lambda)
{
    NsLambda *l = ns_arena_alloc(e->arena, sizeof *l);
    l->nparams = (uint32_t)(argc - 1);
    l->params = ns_arena_alloc(e->arena, sizeof(char *) * (size_t)(argc ? argc : 1));
    l->plens = ns_arena_alloc(e->arena, sizeof(uint32_t) * (size_t)(argc ? argc : 1));
    for (int i = 0; i < argc - 1; i++)
        if (!param_name(args[i], &l->params[i], &l->plens[i])) return nv_err(NE_VALUE);
    l->body = args[argc - 1];
    l->closure = e->scope;
    NsValue v = nv_blank();
    v.t = NV_LAMBDA;
    v.l = l;
    return v;
}

static NsLambda *lambda_arg(NsValue v)
{
    return v.t == NV_LAMBDA ? v.l : NULL;
}

static NsValue scalar_result(NsEval *e, NsValue v)
{
    v = ns_deref(e, v);
    if (v.t == NV_ARR) return nv_err(NE_CALC);
    if (v.t == NV_LAMBDA) return nv_err(NE_CALC);
    return v;
}

FN(f_map)
{
    NsLambda *l = lambda_arg(argv[argc - 1]);
    if (!l) return nv_err(NE_VALUE);
    int n = argc - 1;
    NsArray **arrs = ns_arena_alloc(e->arena, sizeof(NsArray *) * (size_t)n);
    uint32_t rows = 1, cols = 1;
    for (int i = 0; i < n; i++) {
        NsErr err = NE_VALUE;
        arrs[i] = ns_to_array(e, argv[i], &err);
        if (!arrs[i]) return nv_err(err);
        rows = NS_MAX(rows, arrs[i]->rows);
        cols = NS_MAX(cols, arrs[i]->cols);
    }
    NsArray *out = ns_array_new(e->arena, rows, cols);
    NsValue *a = ns_arena_alloc(e->arena, sizeof(NsValue) * (size_t)n);
    for (uint32_t r = 0; r < rows; r++)
        for (uint32_t c = 0; c < cols; c++) {
            for (int i = 0; i < n; i++) a[i] = ns_shape_at(nv_array(arrs[i]), r, c);
            NS_AT(out, r, c) = scalar_result(e, ns_call_lambda(e, l, n, a));
        }
    return ns_array_or_scalar(out);
}

FN(f_reduce)
{
    NsLambda *l = lambda_arg(argv[argc - 1]);
    if (!l || argc != 3) return nv_err(NE_VALUE);
    NsValue acc = ns_deref(e, argv[0]);
    if (acc.t == NV_MISSING) acc = nv_num(0);
    NsErr err = NE_VALUE;
    NsArray *a = ns_to_array(e, argv[1], &err);
    if (!a) return nv_err(err);
    for (size_t i = 0; i < (size_t)a->rows * a->cols; i++) {
        NsValue args2[2] = {acc, a->v[i]};
        acc = ns_deref(e, ns_call_lambda(e, l, 2, args2));
    }
    return acc;
}

FN(f_scan)
{
    NsLambda *l = lambda_arg(argv[argc - 1]);
    if (!l || argc != 3) return nv_err(NE_VALUE);
    NsValue acc = ns_deref(e, argv[0]);
    if (acc.t == NV_MISSING) acc = nv_num(0);
    NsErr err = NE_VALUE;
    NsArray *a = ns_to_array(e, argv[1], &err);
    if (!a) return nv_err(err);
    NsArray *out = ns_array_new(e->arena, a->rows, a->cols);
    for (size_t i = 0; i < (size_t)a->rows * a->cols; i++) {
        NsValue args2[2] = {acc, a->v[i]};
        acc = scalar_result(e, ns_call_lambda(e, l, 2, args2));
        out->v[i] = acc;
    }
    return ns_array_or_scalar(out);
}

FN(f_makearray)
{
    (void)argc;
    NUM(0, rows);
    NUM(1, cols);
    NsLambda *l = lambda_arg(argv[2]);
    if (!l) return nv_err(NE_VALUE);
    rows = trunc(rows);
    cols = trunc(cols);
    if (rows < 1 || cols < 1) return nv_err(NE_VALUE);
    if (rows * cols > 1048576) return nv_err(NE_NUM);
    NsArray *out = ns_array_new(e->arena, (uint32_t)rows, (uint32_t)cols);
    for (uint32_t r = 0; r < out->rows; r++)
        for (uint32_t c = 0; c < out->cols; c++) {
            NsValue a2[2] = {nv_num(r + 1), nv_num(c + 1)};
            NS_AT(out, r, c) = scalar_result(e, ns_call_lambda(e, l, 2, a2));
        }
    return ns_array_or_scalar(out);
}

static NsValue by_line(NsEval *e, int argc, NsValue *argv, bool rows)
{
    (void)argc;
    NsErr err = NE_VALUE;
    NsArray *a = ns_to_array(e, argv[0], &err);
    if (!a) return nv_err(err);
    NsLambda *l = lambda_arg(argv[1]);
    if (!l) return nv_err(NE_VALUE);
    uint32_t n = rows ? a->rows : a->cols;
    NsArray *out = rows ? ns_array_new(e->arena, n, 1) : ns_array_new(e->arena, 1, n);
    for (uint32_t i = 0; i < n; i++) {
        NsArray *line = rows ? ns_array_new(e->arena, 1, a->cols) : ns_array_new(e->arena, a->rows, 1);
        if (rows) for (uint32_t c = 0; c < a->cols; c++) line->v[c] = NS_AT(a, i, c);
        else for (uint32_t r = 0; r < a->rows; r++) line->v[r] = NS_AT(a, r, i);
        NsValue arg = nv_array(line);
        out->v[i] = scalar_result(e, ns_call_lambda(e, l, 1, &arg));
    }
    return ns_array_or_scalar(out);
}

FN(f_byrow) { return by_line(e, argc, argv, true); }
FN(f_bycol) { return by_line(e, argc, argv, false); }

FN(f_isomitted) { (void)e; (void)argc; return nv_bool(argv[0].t == NV_MISSING); }

/* ---- information ---- */

FN(f_isblank) { (void)argc; return nv_bool(ns_scalar(e, argv[0]).t == NV_BLANK); }
FN(f_iserror) { (void)argc; return nv_bool(ns_scalar(e, argv[0]).t == NV_ERR); }
FN(f_iserr) { (void)argc; NsValue v = ns_scalar(e, argv[0]); return nv_bool(v.t == NV_ERR && v.err != NE_NA); }
FN(f_isna) { (void)argc; NsValue v = ns_scalar(e, argv[0]); return nv_bool(v.t == NV_ERR && v.err == NE_NA); }
FN(f_isnumber) { (void)argc; return nv_bool(ns_scalar(e, argv[0]).t == NV_NUM); }
FN(f_istext) { (void)argc; return nv_bool(ns_scalar(e, argv[0]).t == NV_STR); }
FN(f_isnontext) { (void)argc; return nv_bool(ns_scalar(e, argv[0]).t != NV_STR); }
FN(f_islogical) { (void)argc; return nv_bool(ns_scalar(e, argv[0]).t == NV_BOOL); }
FN(f_isref) { (void)e; (void)argc; return nv_bool(argv[0].t == NV_REF); }

FN(f_isformula)
{
    (void)argc;
    if (argv[0].t != NV_REF) return nv_err(NE_VALUE);
    NsSheet *s = ns_book_sheet_by_id(e->book, argv[0].r->sheet_id);
    if (!s) return nv_err(NE_REF);
    NsCell *c = ns_cell_get(s, argv[0].r->r1, argv[0].r->c1);
    return nv_bool(c && c->f);
}

FN(f_iseven)
{
    (void)argc;
    NUM(0, x);
    return nv_bool(fmod(fabs(trunc(x)), 2) == 0);
}

FN(f_isodd)
{
    (void)argc;
    NUM(0, x);
    return nv_bool(fmod(fabs(trunc(x)), 2) == 1);
}

FN(f_n)
{
    (void)argc;
    NsValue v = ns_scalar(e, argv[0]);
    if (v.t == NV_NUM) return v;
    if (v.t == NV_BOOL) return nv_num(v.b);
    if (v.t == NV_ERR) return v;
    return nv_num(0);
}

FN(f_na) { (void)e; (void)argc; (void)argv; return nv_err(NE_NA); }

FN(f_error_type)
{
    (void)argc;
    NsValue v = ns_scalar(e, argv[0]);
    if (v.t != NV_ERR) return nv_err(NE_NA);
    switch (v.err) {
    case NE_NULL: return nv_num(1);
    case NE_DIV0: return nv_num(2);
    case NE_VALUE: return nv_num(3);
    case NE_REF: return nv_num(4);
    case NE_NAME: return nv_num(5);
    case NE_NUM: return nv_num(6);
    case NE_NA: return nv_num(7);
    case NE_SPILL: return nv_num(9);
    case NE_CALC: return nv_num(14);
    default: return nv_err(NE_NA);
    }
}

FN(f_type)
{
    (void)argc;
    NsValue v = argv[0];
    if (v.t == NV_REF) v = ns_deref(e, v);
    switch (v.t) {
    case NV_NUM: case NV_BLANK: case NV_MISSING: return nv_num(1);
    case NV_STR: return nv_num(2);
    case NV_BOOL: return nv_num(4);
    case NV_ERR: return nv_num(16);
    case NV_ARR: return nv_num(64);
    default: return nv_num(128);
    }
}

FN(f_sheet)
{
    if (argc == 0 || argv[0].t == NV_MISSING) return nv_num(ns_book_sheet_index(e->book, e->sheet->id) + 1);
    if (argv[0].t == NV_REF) {
        int i = ns_book_sheet_index(e->book, argv[0].r->sheet_id);
        return i < 0 ? nv_err(NE_REF) : nv_num(i + 1);
    }
    NsValue v = ns_scalar(e, argv[0]);
    if (v.t == NV_STR) {
        NsSheet *s = ns_book_sheet_by_name(e->book, v.s->s, v.s->len);
        if (!s) return nv_err(NE_NA);
        return nv_num(ns_book_sheet_index(e->book, s->id) + 1);
    }
    return nv_err(NE_NA);
}

FN(f_sheets)
{
    if (argc == 0 || argv[0].t == NV_MISSING) return nv_num((double)e->book->nsheets);
    if (argv[0].t == NV_REF) return nv_num(1);
    return nv_err(NE_NA);
}

FN(f_cell)
{
    STR(0, info);
    NsRef here = {e->sheet->id, e->row, e->col, e->row, e->col};
    NsRef *r = &here;
    if (HAS(1)) {
        if (argv[1].t != NV_REF) return nv_err(NE_VALUE);
        r = argv[1].r;
    }
    NsSheet *s = ns_book_sheet_by_id(e->book, r->sheet_id);
    if (!s) return nv_err(NE_REF);
    char key[16] = {0};
    for (uint32_t i = 0; i < info->len && i < 15; i++) key[i] = (char)tolower((unsigned char)info->s[i]);
    if (!strcmp(key, "row")) return nv_num(r->r1 + 1);
    if (!strcmp(key, "col")) return nv_num(r->c1 + 1);
    if (!strcmp(key, "address")) {
        char cn[8];
        ns_col_name(r->c1, cn);
        char buf[32];
        snprintf(buf, sizeof buf, "$%s$%u", cn, r->r1 + 1);
        return nv_cstr(e->arena, buf);
    }
    if (!strcmp(key, "contents")) return ns_cell_value_eval(e, s, r->r1, r->c1);
    if (!strcmp(key, "type")) {
        NsValue v = ns_cell_value_eval(e, s, r->r1, r->c1);
        return nv_cstr(e->arena, v.t == NV_BLANK ? "b" : (v.t == NV_STR ? "l" : "v"));
    }
    if (!strcmp(key, "width")) return nv_num(round(ns_col_width(s, r->c1) / 7.0));
    if (!strcmp(key, "protect")) return nv_num(ns_style_get(e->book, ns_cell_style(s, r->r1, r->c1))->locked ? 1 : 0);
    if (!strcmp(key, "prefix")) {
        NsValue v = ns_sheet_value(s, r->r1, r->c1);
        return nv_cstr(e->arena, v.t == NV_STR ? "'" : "");
    }
    if (!strcmp(key, "format")) {
        const char *code = ns_numfmt_code(e->book, ns_style_get(e->book, ns_cell_style(s, r->r1, r->c1))->numfmt);
        if (!strcmp(code, "General")) return nv_cstr(e->arena, "G");
        if (ns_numfmt_is_percent(code)) return nv_cstr(e->arena, strchr(code, '.') ? "P2" : "P0");
        if (ns_numfmt_is_date(code)) return nv_cstr(e->arena, "D1");
        if (strchr(code, '$')) return nv_cstr(e->arena, strchr(code, '.') ? "C2" : "C0");
        if (strchr(code, ',')) return nv_cstr(e->arena, strchr(code, '.') ? ",2" : ",0");
        return nv_cstr(e->arena, strchr(code, '.') ? "F2" : "F0");
    }
    return nv_err(NE_VALUE);
}

#define LG(name, mn, mx, sc, rf, fl, fn, args, desc) {name, mn, mx, NS_CAT_LOGIC, fl, sc, rf, fn, NULL, args, desc}
#define LZ(name, mn, mx, fl, fn, args, desc) {name, mn, mx, NS_CAT_LOGIC, fl, 0, 0, NULL, fn, args, desc}
#define IN(name, mn, mx, sc, rf, fl, fn, args, desc) {name, mn, mx, NS_CAT_INFO, fl, sc, rf, fn, NULL, args, desc}

const NsFunc ns_fn_logic[] = {
    LG("AND", 1, 255, 0, SALL, 0, f_and, "logical1, [logical2], ...", "TRUE when all arguments are TRUE"),
    LG("BYCOL", 2, 2, 0, 0, FN_XLFN, f_bycol, "array, lambda", "Apply a LAMBDA to each column"),
    LG("BYROW", 2, 2, 0, 0, FN_XLFN, f_byrow, "array, lambda", "Apply a LAMBDA to each row"),
    LG("FALSE", 0, 0, 0, 0, 0, f_false, "", "The logical value FALSE"),
    LZ("IF", 1, 3, 0, f_if, "logical_test, [value_if_true], [value_if_false]", "Choose a value by condition"),
    LZ("IFERROR", 2, 2, 0, f_iferror, "value, value_if_error", "Replace errors"),
    LZ("IFNA", 2, 2, FN_XLFN, f_ifna, "value, value_if_na", "Replace #N/A"),
    LZ("IFS", 2, 254, FN_XLFN, f_ifs, "logical_test1, value_if_true1, ...", "First value whose condition is TRUE"),
    LG("ISOMITTED", 1, 1, 0, 0, FN_XLFN | FN_ERRARGS, f_isomitted, "argument", "TRUE when a LAMBDA argument was omitted"),
    LZ("LAMBDA", 1, 254, FN_XLFN, f_lambda, "[parameter1, ...], calculation", "Create a reusable function"),
    LZ("LET", 3, 253, FN_XLFN, f_let, "name1, value1, [name2, value2, ...], calculation", "Name intermediate results"),
    LG("MAKEARRAY", 3, 3, 0, 0, FN_XLFN, f_makearray, "rows, columns, lambda", "Array computed by a LAMBDA of row and column"),
    LG("MAP", 2, 254, 0, 0, FN_XLFN, f_map, "array1, [array2, ...], lambda", "Apply a LAMBDA to each element"),
    LG("NOT", 1, 1, S_(1), 0, 0, f_not, "logical", "Logical negation"),
    LG("OR", 1, 255, 0, SALL, 0, f_or, "logical1, [logical2], ...", "TRUE when any argument is TRUE"),
    LG("REDUCE", 3, 3, 0, 0, FN_XLFN, f_reduce, "initial_value, array, lambda", "Accumulate an array into one value"),
    LG("SCAN", 3, 3, 0, 0, FN_XLFN, f_scan, "initial_value, array, lambda", "Running accumulation"),
    LZ("SWITCH", 3, 254, FN_XLFN, f_switch, "expression, value1, result1, [default_or_value2, ...]", "Match an expression against values"),
    LG("TRUE", 0, 0, 0, 0, 0, f_true, "", "The logical value TRUE"),
    LG("XOR", 1, 255, 0, SALL, FN_XLFN, f_xor, "logical1, [logical2], ...", "TRUE when an odd number of arguments are TRUE"),

    IN("CELL", 1, 2, S_(1), R_(1), 0, f_cell, "info_type, [reference]", "Information about a cell"),
    IN("ERROR.TYPE", 1, 1, S_(1), 0, FN_ERRARGS, f_error_type, "error_val", "Number of an error type"),
    IN("ISBLANK", 1, 1, S_(1), 0, FN_ERRARGS, f_isblank, "value", "TRUE for an empty cell"),
    IN("ISERR", 1, 1, S_(1), 0, FN_ERRARGS, f_iserr, "value", "TRUE for errors other than #N/A"),
    IN("ISERROR", 1, 1, S_(1), 0, FN_ERRARGS, f_iserror, "value", "TRUE for any error"),
    IN("ISEVEN", 1, 1, S_(1), 0, 0, f_iseven, "number", "TRUE for even numbers"),
    IN("ISFORMULA", 1, 1, 0, R_(0), FN_XLFN, f_isformula, "reference", "TRUE when the cell holds a formula"),
    IN("ISLOGICAL", 1, 1, S_(1), 0, FN_ERRARGS, f_islogical, "value", "TRUE for logical values"),
    IN("ISNA", 1, 1, S_(1), 0, FN_ERRARGS, f_isna, "value", "TRUE for #N/A"),
    IN("ISNONTEXT", 1, 1, S_(1), 0, FN_ERRARGS, f_isnontext, "value", "TRUE for anything but text"),
    IN("ISNUMBER", 1, 1, S_(1), 0, FN_ERRARGS, f_isnumber, "value", "TRUE for numbers"),
    IN("ISODD", 1, 1, S_(1), 0, 0, f_isodd, "number", "TRUE for odd numbers"),
    IN("ISREF", 1, 1, 0, R_(0), FN_ERRARGS, f_isref, "value", "TRUE for references"),
    IN("ISTEXT", 1, 1, S_(1), 0, FN_ERRARGS, f_istext, "value", "TRUE for text"),
    IN("N", 1, 1, S_(1), 0, FN_ERRARGS, f_n, "value", "Value as a number"),
    IN("NA", 0, 0, 0, 0, 0, f_na, "", "The #N/A error"),
    IN("SHEET", 0, 1, 0, R_(0), FN_XLFN, f_sheet, "[value]", "Sheet number"),
    IN("SHEETS", 0, 1, 0, R_(0), FN_XLFN, f_sheets, "[reference]", "Number of sheets"),
    IN("TYPE", 1, 1, 0, R_(0), FN_ERRARGS, f_type, "value", "Type code of a value"),
};
const size_t ns_fn_logic_count = NS_COUNT(ns_fn_logic);
