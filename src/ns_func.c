/* Function registry and helpers shared by the function files. */
#include "ns_fn.h"

#include <ctype.h>

/* ---- registry ---- */

static const NsFunc **g_index;
static size_t g_count;

static int cmp_func(const void *a, const void *b)
{
    const NsFunc *x = *(const NsFunc *const *)a, *y = *(const NsFunc *const *)b;
    return ns_stricmp(x->name, y->name);
}

static void build_index(void)
{
    if (g_index) return;
    const struct { const NsFunc *t; size_t n; } parts[] = {
        {ns_fn_math, 0}, {ns_fn_stat, 0}, {ns_fn_text, 0}, {ns_fn_date, 0},
        {ns_fn_lookup, 0}, {ns_fn_logic, 0}, {ns_fn_fin, 0}, {ns_fn_eng, 0}};
    size_t counts[] = {ns_fn_math_count, ns_fn_stat_count, ns_fn_text_count, ns_fn_date_count,
                       ns_fn_lookup_count, ns_fn_logic_count, ns_fn_fin_count, ns_fn_eng_count};
    size_t total = 0;
    for (size_t i = 0; i < NS_COUNT(counts); i++) total += counts[i];
    const NsFunc **idx = ns_alloc(sizeof(NsFunc *) * total);
    size_t k = 0;
    for (size_t i = 0; i < NS_COUNT(counts); i++)
        for (size_t j = 0; j < counts[i]; j++) idx[k++] = &parts[i].t[j];
    qsort(idx, total, sizeof *idx, cmp_func);
    g_count = total;
    g_index = idx;
}

const NsFunc *ns_func_find(const char *name, size_t len)
{
    build_index();
    size_t lo = 0, hi = g_count;
    while (lo < hi) {
        size_t mid = (lo + hi) / 2;
        const char *n = g_index[mid]->name;
        int c = ns_strcasecmp_n(n, strlen(n), name, len);
        if (c == 0) return g_index[mid];
        if (c < 0) lo = mid + 1;
        else hi = mid;
    }
    return NULL;
}

size_t ns_func_count(void)
{
    build_index();
    return g_count;
}

const NsFunc *ns_func_at(size_t i)
{
    build_index();
    return i < g_count ? g_index[i] : NULL;
}

const char *ns_category_name(int cat)
{
    static const char *const names[NS_CAT_COUNT] = {
        "Financial", "Logical", "Text", "Date & Time", "Lookup & Reference", "Math & Trig",
        "Statistical", "Engineering", "Information", "Compatibility", "Web", "Database"};
    return (cat >= 0 && cat < NS_CAT_COUNT) ? names[cat] : "Other";
}

/* ---- numeric collection ---- */

void nl_push(NumList *l, double x) { NS_PUSH(l->v, l->n, l->cap, x); }
void nl_free(NumList *l) { free(l->v); l->v = NULL; l->n = l->cap = 0; }

int ns_cmp_double(const void *a, const void *b)
{
    double x = *(const double *)a, y = *(const double *)b;
    return x < y ? -1 : (x > y ? 1 : 0);
}

typedef struct {
    NumList *out;
    int      mode;
    NsErr    err;
} CollectCtx;

static bool collect_visit(void *ctx, NsValue v, bool from_ref, uint32_t r, uint32_t c)
{
    (void)from_ref; (void)r; (void)c;
    CollectCtx *cc = ctx;
    switch (v.t) {
    case NV_NUM: nl_push(cc->out, v.n); break;
    case NV_ERR:
        if (cc->mode & NC_NOERR) break;
        cc->err = (NsErr)v.err;
        return false;
    case NV_BOOL: if (cc->mode & NC_A) nl_push(cc->out, v.b ? 1 : 0); break;
    case NV_STR: if (cc->mode & NC_A) nl_push(cc->out, 0); break;
    default: break;
    }
    return true;
}

NsErr ns_collect_numbers(NsEval *e, int argc, NsValue *argv, int mode, NumList *out)
{
    CollectCtx cc = {out, mode, NE_NONE};
    for (int i = 0; i < argc; i++) {
        NsValue v = argv[i];
        if (v.t == NV_REF || v.t == NV_ARR) {
            ns_foreach(e, v, false, collect_visit, &cc);
            if (cc.err) return cc.err;
            continue;
        }
        switch (v.t) {
        case NV_NUM: nl_push(out, v.n); break;
        case NV_BOOL: nl_push(out, v.b ? 1 : 0); break;
        case NV_STR: {
            double d;
            if (ns_parse_number_text(v.s->s, v.s->len, &d, NULL)) nl_push(out, d);
            else if (!(mode & NC_NOERR)) return NE_VALUE;
            break;
        }
        case NV_ERR: if (!(mode & NC_NOERR)) return (NsErr)v.err; break;
        case NV_LAMBDA: return NE_CALC;
        default: break;
        }
    }
    return NE_NONE;
}

/* ---- criteria ---- */

void ns_criteria_parse(NsEval *e, NsValue v, NsCriteria *c)
{
    memset(c, 0, sizeof *c);
    memcpy(c->op, "=", 2);
    v = ns_scalar(e, v);
    if (v.t == NV_NUM) { c->is_num = true; c->num = v.n; return; }
    if (v.t == NV_BOOL) { c->is_bool = true; c->bval = v.b; return; }
    if (v.t == NV_ERR) { c->is_err = true; c->err = v.err; return; }
    if (v.t == NV_BLANK || v.t == NV_MISSING) { c->is_num = true; c->num = 0; return; }
    const char *s = v.s->s;
    size_t len = v.s->len;
    if (len >= 2 && (memcmp(s, "<=", 2) == 0 || memcmp(s, ">=", 2) == 0 || memcmp(s, "<>", 2) == 0)) {
        memcpy(c->op, s, 2);
        c->op[2] = 0;
        s += 2;
        len -= 2;
    } else if (len >= 1 && (s[0] == '<' || s[0] == '>' || s[0] == '=')) {
        c->op[0] = s[0];
        c->op[1] = 0;
        s += 1;
        len -= 1;
    }
    if (len == 0) {
        c->match_blank = true;
        c->text = ns_str_new(e->arena, "", 0);
        return;
    }
    double d;
    if (ns_parse_number_text(s, len, &d, NULL)) { c->is_num = true; c->num = d; return; }
    if (len == 4 && ns_strcasecmp_n(s, 4, "TRUE", 4) == 0) { c->is_bool = true; c->bval = true; return; }
    if (len == 5 && ns_strcasecmp_n(s, 5, "FALSE", 5) == 0) { c->is_bool = true; c->bval = false; return; }
    NsErr er;
    if (s[0] == '#' && ns_err_parse(s, len, &er)) { c->is_err = true; c->err = (uint8_t)er; return; }
    c->text = ns_str_new(e->arena, s, len);
    if ((c->op[0] == '=' && !c->op[1]) || !strcmp(c->op, "<>"))
        c->wildcard = memchr(s, '*', len) || memchr(s, '?', len) || memchr(s, '~', len);
}

static bool cmp_op(const char *op, int cmp)
{
    if (!strcmp(op, "=")) return cmp == 0;
    if (!strcmp(op, "<>")) return cmp != 0;
    if (!strcmp(op, "<")) return cmp < 0;
    if (!strcmp(op, "<=")) return cmp <= 0;
    if (!strcmp(op, ">")) return cmp > 0;
    return cmp >= 0;
}

bool ns_criteria_match(const NsCriteria *c, NsValue v)
{
    bool ne = !strcmp(c->op, "<>");
    if (c->match_blank) {
        bool blank = v.t == NV_BLANK || (v.t == NV_STR && v.s->len == 0);
        if (!strcmp(c->op, "=")) return blank;
        if (ne) return !blank;
        return false;
    }
    if (c->is_num) {
        if (v.t != NV_NUM) {
            if (v.t == NV_STR) {
                double d;
                if (!ne && ns_parse_number_text(v.s->s, v.s->len, &d, NULL) && !strcmp(c->op, "=")) return d == c->num;
            }
            return ne;
        }
        return cmp_op(c->op, v.n < c->num ? -1 : (v.n > c->num ? 1 : 0));
    }
    if (c->is_bool) {
        if (v.t != NV_BOOL) return ne;
        return cmp_op(c->op, (int)v.b - (int)c->bval);
    }
    if (c->is_err) {
        if (v.t != NV_ERR) return ne;
        return cmp_op(c->op, v.err == c->err ? 0 : 1);
    }
    /* text */
    if (v.t != NV_STR) {
        if (v.t == NV_BLANK) return ne;
        return ne;
    }
    if (c->wildcard) {
        bool m = ns_wildcard_match(c->text->s, c->text->len, v.s->s, v.s->len);
        return ne ? !m : m;
    }
    int cmp = ns_strcasecmp_n(v.s->s, v.s->len, c->text->s, c->text->len);
    return cmp_op(c->op, cmp);
}

/* ---- arrays ---- */

NsArray *ns_arg_array(NsEval *e, NsValue v, NsErr *err) { return ns_to_array(e, v, err); }

NsValue ns_array_or_scalar(NsArray *a)
{
    if (a->rows == 1 && a->cols == 1) return a->v[0];
    return nv_array(a);
}

NsValue ns_shape_at(NsValue v, uint32_t r, uint32_t c)
{
    if (v.t != NV_ARR) return v;
    NsArray *a = v.a;
    uint32_t rr = a->rows == 1 ? 0 : r, cc = a->cols == 1 ? 0 : c;
    if (rr >= a->rows || cc >= a->cols) return nv_err(NE_NA);
    return NS_AT(a, rr, cc);
}

bool ns_is_vector(NsArray *a) { return a->rows == 1 || a->cols == 1; }

NsArray *ns_flatten(NsEval *e, NsValue v, NsErr *err)
{
    NsArray *a = ns_to_array(e, v, err);
    if (!a) return NULL;
    NsArray *f = ns_array_new(e->arena, 1, a->rows * a->cols);
    memcpy(f->v, a->v, sizeof(NsValue) * a->rows * a->cols);
    return f;
}
