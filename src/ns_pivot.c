/* PivotTables: aggregation of a source range into a cross tabulation that is
 * written to cells. The pivot definition lives in book meta "pivots"; see
 * docs/FEATURES.md for the schema. */
#include "ns_app.h"
#include "ns_fn.h"

#include <ctype.h>

/* ---- string -> index hash map ---------------------------------------- */

typedef struct {
    char    **keys;
    uint32_t *vals;
    size_t    cap, n;
} SMap;

static uint32_t smap_find(SMap *m, const char *k, size_t klen, uint32_t newval, bool *created)
{
    if (created) *created = false;
    if ((m->n + 1) * 2 > m->cap) {
        size_t nc = m->cap ? m->cap * 2 : 64;
        char **nk = ns_alloc(sizeof(char *) * nc);
        uint32_t *nv = ns_alloc(sizeof(uint32_t) * nc);
        for (size_t i = 0; i < m->cap; i++) {
            if (!m->keys[i]) continue;
            size_t h = (size_t)ns_hash_bytes(m->keys[i], strlen(m->keys[i])) & (nc - 1);
            while (nk[h]) h = (h + 1) & (nc - 1);
            nk[h] = m->keys[i];
            nv[h] = m->vals[i];
        }
        free(m->keys);
        free(m->vals);
        m->keys = nk;
        m->vals = nv;
        m->cap = nc;
    }
    size_t h = (size_t)ns_hash_bytes(k, klen) & (m->cap - 1);
    while (m->keys[h]) {
        if (strlen(m->keys[h]) == klen && memcmp(m->keys[h], k, klen) == 0) return m->vals[h];
        h = (h + 1) & (m->cap - 1);
    }
    if (newval == UINT32_MAX) return UINT32_MAX;
    m->keys[h] = ns_strndup(k, klen);
    m->vals[h] = newval;
    m->n++;
    if (created) *created = true;
    return newval;
}

static void smap_free(SMap *m)
{
    for (size_t i = 0; i < m->cap; i++) free(m->keys[i]);
    free(m->keys);
    free(m->vals);
    memset(m, 0, sizeof *m);
}

/* ---- items ------------------------------------------------------------ */

typedef struct {
    char  *text;
    double num;
    int    kind; /* 0 number, 1 text, 2 logical, 3 error, 4 blank */
    int    rank; /* position after sorting */
} Item;

typedef struct {
    const char *name;   /* source field name */
    int         src;    /* source column index */
    int         group;  /* 0 none, 1 year, 2 quarter, 3 month, 4 day, 5 numeric bins */
    double      bin;    /* bin width for group 5 */
    bool        desc;
    Item       *items;
    size_t      nitems, cap;
    SMap        map;
} Field;

static const char *const kMonth[12] = {"Jan", "Feb", "Mar", "Apr", "May", "Jun", "Jul", "Aug", "Sep", "Oct", "Nov", "Dec"};

/* Item for a source value of field f. */
static uint32_t field_item(NsBook *b, NsSheet *s, uint32_t r, uint32_t c, Field *f)
{
    NsValue v = ns_sheet_value(s, r, c);
    char buf[64];
    char *text = NULL;
    double num = 0;
    int kind;
    if (v.t == NV_BLANK || (v.t == NV_STR && !v.s->len)) {
        kind = 4;
        text = ns_strdup("(blank)");
    } else if (v.t == NV_NUM && f->group >= 1 && f->group <= 4) {
        int y, m, d;
        if (!ns_serial_to_ymd(v.n, &y, &m, &d)) {
            kind = 3;
            text = ns_strdup("#NUM!");
        } else {
            kind = 0;
            switch (f->group) {
            case 1: num = y; snprintf(buf, sizeof buf, "%d", y); break;
            case 2: num = (m - 1) / 3 + 1; snprintf(buf, sizeof buf, "Qtr%d", (int)num); break;
            case 3: num = m; snprintf(buf, sizeof buf, "%s", kMonth[m - 1]); break;
            default: num = floor(v.n); snprintf(buf, sizeof buf, "%d-%s", d, kMonth[m - 1]); break;
            }
            text = ns_strdup(buf);
        }
    } else if (v.t == NV_NUM && f->group == 5 && f->bin > 0) {
        double lo = floor(v.n / f->bin) * f->bin;
        kind = 0;
        num = lo;
        char a[32], z[32];
        ns_format_general(lo, 11, a, sizeof a);
        ns_format_general(lo + f->bin - (f->bin >= 1 && f->bin == floor(f->bin) ? 1 : 0), 11, z, sizeof z);
        snprintf(buf, sizeof buf, "%s-%s", a, z);
        text = ns_strdup(buf);
    } else {
        text = ns_cell_display(b, s, r, c, NULL);
        kind = v.t == NV_NUM ? 0 : v.t == NV_STR ? 1 : v.t == NV_BOOL ? 2 : 3;
        num = v.t == NV_NUM ? v.n : v.t == NV_BOOL ? v.b : 0;
    }
    /* Text items group case-insensitively; key on the folded text. */
    size_t kl;
    char *key = kind == 1 ? ns_str_lower(text, strlen(text), &kl) : ns_strdup(text);
    if (kind != 1) kl = strlen(key);
    bool created;
    uint32_t idx = smap_find(&f->map, key, kl, (uint32_t)f->nitems, &created);
    free(key);
    if (created) {
        Item it = {text, num, kind, 0};
        NS_PUSH(f->items, f->nitems, f->cap, it);
    } else {
        free(text);
    }
    return idx;
}

static int item_cmp(const Item *a, const Item *b)
{
    if (a->kind != b->kind) return a->kind < b->kind ? -1 : 1;
    if (a->kind == 0 || a->kind == 2) return (a->num > b->num) - (a->num < b->num);
    return ns_stricmp(a->text, b->text);
}

static Field *g_sort_field;
static int item_idx_cmp(const void *pa, const void *pb)
{
    const Item *a = &g_sort_field->items[*(const uint32_t *)pa], *b = &g_sort_field->items[*(const uint32_t *)pb];
    int c = item_cmp(a, b);
    /* Blank always last. */
    if (a->kind == 4 || b->kind == 4) return c;
    return g_sort_field->desc ? -c : c;
}

static void rank_items(Field *f)
{
    uint32_t *idx = ns_alloc(sizeof(uint32_t) * (f->nitems + 1));
    for (uint32_t i = 0; i < f->nitems; i++) idx[i] = i;
    Field *saved = g_sort_field;
    g_sort_field = f;
    ns_sort(idx, f->nitems, sizeof(uint32_t), item_idx_cmp);
    g_sort_field = saved;
    for (uint32_t i = 0; i < f->nitems; i++) f->items[idx[i]].rank = (int)i;
    free(idx);
}

/* ---- aggregation ------------------------------------------------------ */

enum { AG_SUM, AG_COUNT, AG_AVERAGE, AG_MAX, AG_MIN, AG_PRODUCT, AG_COUNTNUMS, AG_STDEV, AG_STDEVP, AG_VAR, AG_VARP };

typedef struct {
    double sum, count, nums, min, max, prod, sq;
} Agg;

typedef struct {
    char *name;
    int   src;   /* source column, -1 for calculated */
    int   fn;
    int   show;  /* 0 normal, 1 % grand, 2 % column, 3 % row, 4 running total */
    char *calc;  /* calculated field expression */
    char *numfmt;
} ValueField;

static int agg_fn(const char *s)
{
    static const char *const names[] = {"sum", "count", "average", "max", "min", "product", "countNums", "stdDev", "stdDevp", "var", "varp"};
    for (int i = 0; i < 11; i++)
        if (ns_stricmp(s, names[i]) == 0) return i;
    return AG_SUM;
}

static const char *agg_label(int fn)
{
    static const char *const labels[] = {"Sum", "Count", "Average", "Max", "Min", "Product", "Count", "StdDev", "StdDevp", "Var", "Varp"};
    return labels[fn];
}

static double agg_result(const Agg *a, int fn, bool *ok)
{
    *ok = true;
    switch (fn) {
    case AG_SUM: return a->sum;
    case AG_COUNT: return a->count;
    case AG_COUNTNUMS: return a->nums;
    case AG_AVERAGE: if (!a->nums) break; return a->sum / a->nums;
    case AG_MAX: if (!a->nums) return 0; return a->max;
    case AG_MIN: if (!a->nums) return 0; return a->min;
    case AG_PRODUCT: if (!a->nums) return 0; return a->prod;
    case AG_STDEV: case AG_VAR: {
        if (a->nums < 2) break;
        double v = (a->sq - a->sum * a->sum / a->nums) / (a->nums - 1);
        if (v < 0) v = 0;
        return fn == AG_VAR ? v : sqrt(v);
    }
    case AG_STDEVP: case AG_VARP: {
        if (a->nums < 1) break;
        double v = (a->sq - a->sum * a->sum / a->nums) / a->nums;
        if (v < 0) v = 0;
        return fn == AG_VARP ? v : sqrt(v);
    }
    }
    *ok = false;
    return 0;
}

static void agg_add(Agg *a, NsValue v)
{
    if (v.t == NV_BLANK || (v.t == NV_STR && !v.s->len)) return;
    a->count++;
    if (v.t != NV_NUM) return;
    if (!a->nums) { a->min = a->max = v.n; a->prod = 1; }
    a->nums++;
    a->sum += v.n;
    a->sq += v.n * v.n;
    a->prod *= v.n;
    if (v.n < a->min) a->min = v.n;
    if (v.n > a->max) a->max = v.n;
}

/* ---- pivot ------------------------------------------------------------ */

typedef struct {
    uint32_t *t; /* item indexes per level */
} Tuple;

typedef struct {
    NsBook     *b;
    NsSheet    *src;
    NsArea      area;
    char      **names; /* header names */
    int         nnames;
    Field       rows[8], cols[8];
    int         nr, nc;
    ValueField  vals[16];
    int         nv;
    int        *calc_src; /* source columns referenced by calculated fields */
    int         ncalc_src;
    /* Accumulators: key "R<depth>:i,j|C<depth>:k" -> index. */
    SMap        accmap;
    Agg        *acc;     /* nacc * nv */
    double     *csum;    /* nacc * ncalc_src sums for calculated fields */
    size_t      nacc, acccap;
    /* Distinct full tuples. */
    Tuple      *rt, *ct;
    size_t      nrt, nct, rtcap, ctcap;
    SMap        rtmap, ctmap;
} Pivot;

static int field_index(Pivot *p, const char *name)
{
    for (int i = 0; i < p->nnames; i++)
        if (ns_stricmp(p->names[i], name) == 0) return i;
    return -1;
}

static void key_of(char *buf, size_t cap, const uint32_t *rt, int rd, const uint32_t *ct, int cd)
{
    if (!cap) return;
    size_t n = 0;
    int w = snprintf(buf, cap, "R%d:", rd);
    if (w < 0) { buf[0] = 0; return; }
    n = (size_t)w < cap ? (size_t)w : cap - 1;
    for (int i = 0; rt && i < rd && n + 1 < cap; i++) {
        w = snprintf(buf + n, cap - n, "%u,", rt[i]);
        if (w < 0) break;
        n = n + (size_t)w < cap ? n + (size_t)w : cap - 1;
    }
    if (n + 1 < cap) {
        w = snprintf(buf + n, cap - n, "|C%d:", cd);
        if (w > 0) n = n + (size_t)w < cap ? n + (size_t)w : cap - 1;
    }
    for (int i = 0; ct && i < cd && n + 1 < cap; i++) {
        w = snprintf(buf + n, cap - n, "%u,", ct[i]);
        if (w < 0) break;
        n = n + (size_t)w < cap ? n + (size_t)w : cap - 1;
    }
}

static size_t acc_slot(Pivot *p, const uint32_t *rt, int rd, const uint32_t *ct, int cd, bool create)
{
    char key[256];
    key_of(key, sizeof key, rt, rd, ct, cd);
    bool created;
    uint32_t idx = smap_find(&p->accmap, key, strlen(key), create ? (uint32_t)p->nacc : UINT32_MAX, &created);
    if (idx == UINT32_MAX) return SIZE_MAX;
    if (created) {
        if (p->nacc == p->acccap) {
            size_t nc = p->acccap ? p->acccap * 2 : 256;
            p->acc = ns_realloc(p->acc, sizeof(Agg) * nc * (size_t)(p->nv ? p->nv : 1));
            p->csum = ns_realloc(p->csum, sizeof(double) * nc * (size_t)(p->ncalc_src ? p->ncalc_src : 1));
            p->acccap = nc;
        }
        memset(&p->acc[p->nacc * (size_t)p->nv], 0, sizeof(Agg) * (size_t)p->nv);
        if (p->ncalc_src) memset(&p->csum[p->nacc * (size_t)p->ncalc_src], 0, sizeof(double) * (size_t)p->ncalc_src);
        p->nacc++;
    }
    return idx;
}

static bool tuple_add(SMap *m, Tuple **arr, size_t *n, size_t *cap, const uint32_t *t, int depth)
{
    char key[256];
    key_of(key, sizeof key, t, depth, NULL, 0);
    bool created;
    smap_find(m, key, strlen(key), (uint32_t)*n, &created);
    if (created) {
        Tuple tp;
        tp.t = ns_alloc(sizeof(uint32_t) * (size_t)(depth ? depth : 1));
        memcpy(tp.t, t, sizeof(uint32_t) * (size_t)depth);
        NS_PUSH(*arr, *n, *cap, tp);
    }
    return created;
}

static Pivot *g_pv;
static int g_depth;
static bool g_cols;
static int tuple_cmp(const void *pa, const void *pb)
{
    const Tuple *a = pa, *b = pb;
    Field *f = g_cols ? g_pv->cols : g_pv->rows;
    for (int i = 0; i < g_depth; i++) {
        int ra = f[i].items[a->t[i]].rank, rb = f[i].items[b->t[i]].rank;
        if (ra != rb) return ra < rb ? -1 : 1;
    }
    return 0;
}

/* Replaces field names in a calculated-field expression with LET variables
 * bound to the sums. Field names may be written bare (when they are valid
 * identifiers) or in single quotes. */
static char *calc_formula(Pivot *p, const char *expr, const double *sums, bool *ok)
{
    NsBuf body = {0};
    size_t len = strlen(expr), i = 0;
    *ok = true;
    if (len && expr[0] == '=') i = 1;
    while (i < len) {
        char ch = expr[i];
        if (ch == '"') {
            size_t st = i++;
            while (i < len && !(expr[i] == '"' && (i + 1 >= len || expr[i + 1] != '"'))) i += expr[i] == '"' ? 2 : 1;
            i++;
            nsb_put(&body, expr + st, NS_MIN(i, len) - st);
            continue;
        }
        if (ch == '\'') {
            size_t st = ++i;
            while (i < len && expr[i] != '\'') i++;
            char *nm = ns_strndup(expr + st, i - st);
            i++;
            int k;
            for (k = 0; k < p->ncalc_src; k++)
                if (ns_stricmp(p->names[p->calc_src[k]], nm) == 0) break;
            free(nm);
            if (k == p->ncalc_src) { *ok = false; break; }
            nsb_printf(&body, "_f%d", k);
            continue;
        }
        if (isalpha((unsigned char)ch) || ch == '_' || (unsigned char)ch >= 0x80) {
            size_t st = i;
            while (i < len && (isalnum((unsigned char)expr[i]) || expr[i] == '_' || expr[i] == '.' || (unsigned char)expr[i] >= 0x80)) i++;
            if (i < len && expr[i] == '(') { nsb_put(&body, expr + st, i - st); continue; }
            int k;
            for (k = 0; k < p->ncalc_src; k++)
                if (ns_strcasecmp_n(p->names[p->calc_src[k]], strlen(p->names[p->calc_src[k]]), expr + st, i - st) == 0) break;
            if (k < p->ncalc_src) nsb_printf(&body, "_f%d", k);
            else nsb_put(&body, expr + st, i - st);
            continue;
        }
        nsb_putc(&body, ch);
        i++;
    }
    NsBuf out = {0};
    nsb_puts(&out, "LET(");
    for (int k = 0; k < p->ncalc_src; k++) nsb_printf(&out, "_f%d,%.17g,", k, sums[k]);
    nsb_put(&out, body.data, body.len);
    nsb_putc(&out, ')');
    nsb_free(&body);
    if (!p->ncalc_src) {
        /* LET needs at least one binding. */
        nsb_free(&out);
        nsb_puts(&out, "(");
        size_t st = len && expr[0] == '=' ? 1 : 0;
        nsb_puts(&out, expr + st);
        nsb_puts(&out, ")");
    }
    return nsb_detach(&out);
}

static NsValue cell_value(Pivot *p, size_t slot, int v)
{
    if (slot == SIZE_MAX) return nv_blank();
    ValueField *vf = &p->vals[v];
    if (vf->calc) {
        bool ok;
        char *f = calc_formula(p, vf->calc, &p->csum[slot * (size_t)p->ncalc_src], &ok);
        NsValue out = nv_err(NE_NAME);
        if (ok) {
            NsArena a = {0};
            bool pok;
            NsValue r = ns_eval_text(p->b, p->src, 0, 0, f, &a, &pok);
            out = r.t == NV_NUM || r.t == NV_ERR ? r : nv_err(NE_VALUE);
            ns_arena_free(&a);
        }
        free(f);
        return out;
    }
    bool ok;
    double x = agg_result(&p->acc[slot * (size_t)p->nv + (size_t)v], vf->fn, &ok);
    return ok ? nv_num(x) : nv_err(NE_DIV0);
}

static void pivot_free(Pivot *p)
{
    for (int i = 0; i < p->nnames; i++) free(p->names[i]);
    free(p->names);
    for (int k = 0; k < 2; k++) {
        Field *fs = k ? p->cols : p->rows;
        int n = k ? p->nc : p->nr;
        for (int i = 0; i < n; i++) {
            for (size_t j = 0; j < fs[i].nitems; j++) free(fs[i].items[j].text);
            free(fs[i].items);
            smap_free(&fs[i].map);
        }
    }
    for (int i = 0; i < p->nv; i++) { free(p->vals[i].name); free(p->vals[i].calc); free(p->vals[i].numfmt); }
    for (size_t i = 0; i < p->nrt; i++) free(p->rt[i].t);
    for (size_t i = 0; i < p->nct; i++) free(p->ct[i].t);
    free(p->rt);
    free(p->ct);
    free(p->acc);
    free(p->csum);
    free(p->calc_src);
    smap_free(&p->accmap);
    smap_free(&p->rtmap);
    smap_free(&p->ctmap);
}

static bool source_area(NsBook *b, const char *src, NsArea *out)
{
    /* A table name refers to the whole table. */
    for (size_t i = 0; i < b->nsheets; i++) {
        NsJson *tables = nj_get(b->sheets[i]->meta, "tables");
        for (size_t k = 0; tables && k < tables->count; k++)
            if (ns_stricmp(nj_get_str(tables->items[k], "name", ""), src) == 0) {
                const char *ref = nj_get_str(tables->items[k], "ref", "");
                return ns_parse_area(b, b->sheets[i], ref, strlen(ref), out);
            }
    }
    NsSheet *home = b->sheets[b->active < b->nsheets ? b->active : 0];
    return ns_parse_area(b, home, src, strlen(src), out);
}

static bool setup_field(Pivot *p, Field *f, NsJson *spec, char *err, size_t errlen)
{
    const char *name = spec && spec->type == NJ_STR ? spec->s : nj_get_str(spec, "field", "");
    int src = field_index(p, name);
    if (src < 0) { snprintf(err, errlen, "field \"%s\" is not in the source data", name); return false; }
    memset(f, 0, sizeof *f);
    f->name = p->names[src];
    f->src = src;
    if (spec && spec->type == NJ_OBJ) {
        const char *g = nj_get_str(spec, "group", "");
        if (!strcmp(g, "years")) f->group = 1;
        else if (!strcmp(g, "quarters")) f->group = 2;
        else if (!strcmp(g, "months")) f->group = 3;
        else if (!strcmp(g, "days")) f->group = 4;
        else if (!strcmp(g, "bins")) { f->group = 5; f->bin = nj_get_num(spec, "by", 10); }
        f->desc = !strcmp(nj_get_str(spec, "sort", "asc"), "desc");
    }
    return true;
}

/* Checks the report filters and slicer selections for a source row. */
static bool row_passes(Pivot *p, NsJson *filters, uint32_t r)
{
    for (size_t i = 0; filters && i < filters->count; i++) {
        NsJson *flt = filters->items[i];
        int src = field_index(p, nj_get_str(flt, "field", ""));
        if (src < 0) continue;
        uint32_t c = p->area.c1 + (uint32_t)src;
        NsJson *vals = nj_get(flt, "values");
        if (vals) {
            char *d = ns_cell_display(p->b, p->src, r, c, NULL);
            if (!*d) { free(d); d = ns_strdup("(blank)"); }
            bool in = false;
            for (size_t k = 0; k < vals->count && !in; k++)
                if (ns_stricmp(nj_as_str(vals->items[k], ""), d) == 0) in = true;
            free(d);
            if (nj_get_bool(flt, "exclude", false) ? in : !in) return false;
        }
        NsJson *from = nj_get(flt, "from"), *to = nj_get(flt, "to");
        if (from || to) {
            NsValue v = ns_sheet_value(p->src, r, c);
            if (v.t != NV_NUM) return false;
            if (from && v.n < nj_as_num(from, -INFINITY)) return false;
            if (to && v.n > nj_as_num(to, INFINITY)) return false;
        }
    }
    return true;
}

typedef struct {
    uint32_t r, c, style;
    NsValue  v;
} OutCell;

/* Output is collected first so the destination can be checked for
 * existing data before anything is written. */
typedef struct {
    NsBook  *b;
    NsSheet *s;
    uint32_t r0, c0;
    uint32_t maxr, maxc;
    uint32_t st_header, st_total, st_label, st_bold;
    NsArena  arena;
    OutCell *cells;
    size_t   n, cap;
} Out;

static void put(Out *o, uint32_t r, uint32_t c, NsValue v, uint32_t style)
{
    uint32_t rr = o->r0 + r, cc = o->c0 + c;
    if (rr >= NS_MAX_ROWS || cc >= NS_MAX_COLS) return;
    OutCell oc = {rr, cc, style, nv_copy_to(&o->arena, v)};
    NS_PUSH(o->cells, o->n, o->cap, oc);
    if (rr > o->maxr) o->maxr = rr;
    if (cc > o->maxc) o->maxc = cc;
}

static void put_text(Out *o, uint32_t r, uint32_t c, const char *t, uint32_t style)
{
    put(o, r, c, nv_cstr(&o->arena, t), style);
}

static uint32_t style_with(NsBook *b, uint32_t base, bool bold, uint32_t fill, bool top_border, const char *numfmt, int indent)
{
    NsStyle st = *ns_style_get(b, base);
    if (bold) st.bold = 1;
    if (fill != NS_NOCOLOR) st.fill = fill;
    if (top_border) { st.border[NS_BD_TOP].style = 1; st.border[NS_BD_TOP].color = 0x8EA9DB; }
    if (numfmt) st.numfmt = ns_numfmt_intern(b, numfmt);
    if (indent) { st.indent = (uint8_t)indent; st.halign = NS_HA_LEFT; }
    return ns_style_intern(b, &st);
}

/* Value after "show values as". */
static NsValue shown(Pivot *p, NsValue v, int vi, const uint32_t *rt, int rd, const uint32_t *ct, int cd, double *running)
{
    int show = p->vals[vi].show;
    if (!show || v.t != NV_NUM) return v;
    if (show == 4) { *running += v.n; return nv_num(*running); }
    size_t den_slot;
    if (show == 1) den_slot = acc_slot(p, rt, 0, ct, 0, false);
    else if (show == 2) den_slot = acc_slot(p, rt, 0, ct, cd, false);
    else den_slot = acc_slot(p, rt, rd, ct, 0, false);
    NsValue d = cell_value(p, den_slot, vi);
    if (d.t != NV_NUM || d.n == 0) return nv_err(NE_DIV0);
    return nv_num(v.n / d.n);
}

bool ns_pivot_refresh(NsBook *b, NsJson *spec, char *err, size_t errlen)
{
    Pivot pv;
    memset(&pv, 0, sizeof pv);
    Pivot *p = &pv;
    p->b = b;
    const char *src = nj_get_str(spec, "source", "");
    if (!source_area(b, src, &p->area)) { snprintf(err, errlen, "the source \"%s\" is not a valid range", src); return false; }
    p->src = ns_book_sheet_by_id(b, p->area.sheet_id);
    NsSheet *dst = ns_book_sheet_by_id(b, (uint32_t)nj_get_int(spec, "sheet", 0));
    if (!dst) { snprintf(err, errlen, "the destination sheet does not exist"); return false; }
    ns_recalc(b, true);
    /* Clip whole-column sources to the used range. */
    int64_t mr, mc;
    ns_sheet_used(p->src, &mr, &mc);
    if ((int64_t)p->area.r2 > mr) p->area.r2 = (uint32_t)NS_MAX(mr, (int64_t)p->area.r1);
    if ((int64_t)p->area.c2 > mc) p->area.c2 = (uint32_t)NS_MAX(mc, (int64_t)p->area.c1);
    p->nnames = (int)(p->area.c2 - p->area.c1 + 1);
    if (p->nnames > 512) { snprintf(err, errlen, "the source has too many columns"); return false; }
    p->names = ns_alloc(sizeof(char *) * (size_t)p->nnames);
    for (int i = 0; i < p->nnames; i++) {
        p->names[i] = ns_cell_display(b, p->src, p->area.r1, p->area.c1 + (uint32_t)i, NULL);
        if (!p->names[i][0]) {
            free(p->names[i]);
            snprintf(err, errlen, "every column of the source needs a heading (column %d is empty)", i + 1);
            for (int k = 0; k < i; k++) free(p->names[k]);
            free(p->names);
            return false;
        }
    }
    /* Field cache for the field list: names and items. */
    NsJson *cache = nj_obj();
    NsJson *fnames = nj_arr();
    for (int i = 0; i < p->nnames; i++) nj_push(fnames, nj_str(p->names[i]));
    nj_set(cache, "fields", fnames);
    /* Which fields hold numbers (the field list puts those in Values). */
    NsJson *numeric = nj_obj();
    for (int i = 0; i < p->nnames; i++) {
        int nums = 0, texts = 0;
        for (uint32_t r = p->area.r1 + 1; r <= p->area.r2 && r <= p->area.r1 + 50; r++) {
            NsValue v = ns_sheet_value(p->src, r, p->area.c1 + (uint32_t)i);
            if (v.t == NV_NUM) nums++;
            else if (v.t == NV_STR) texts++;
        }
        bool date = false;
        if (p->area.r2 > p->area.r1) {
            const char *code = ns_numfmt_code(b, ns_style_get(b, ns_cell_style(p->src, p->area.r1 + 1, p->area.c1 + (uint32_t)i))->numfmt);
            date = code && ns_numfmt_is_date(code);
        }
        nj_set(numeric, p->names[i], nj_bool(nums > texts && !date));
    }
    nj_set(cache, "numeric", numeric);
    bool ok = true;
    NsJson *rows = nj_get(spec, "rows"), *cols = nj_get(spec, "cols"), *vals = nj_get(spec, "values");
    for (size_t i = 0; ok && rows && i < rows->count && p->nr < 8; i++) ok = setup_field(p, &p->rows[p->nr++], rows->items[i], err, errlen);
    for (size_t i = 0; ok && cols && i < cols->count && p->nc < 8; i++) ok = setup_field(p, &p->cols[p->nc++], cols->items[i], err, errlen);
    for (size_t i = 0; ok && vals && i < vals->count && p->nv < 16; i++) {
        NsJson *v = vals->items[i];
        ValueField *vf = &p->vals[p->nv];
        memset(vf, 0, sizeof *vf);
        const char *calc = nj_get_str(v, "calc", NULL);
        const char *fname = nj_get_str(v, "field", "");
        vf->fn = agg_fn(nj_get_str(v, "fn", "sum"));
        if (calc) {
            vf->src = -1;
            vf->calc = ns_strdup(calc);
        } else {
            vf->src = field_index(p, fname);
            if (vf->src < 0) { snprintf(err, errlen, "field \"%s\" is not in the source data", fname); ok = false; break; }
        }
        const char *show = nj_get_str(v, "show", "normal");
        vf->show = !strcmp(show, "pctGrand") ? 1 : !strcmp(show, "pctCol") ? 2 : !strcmp(show, "pctRow") ? 3 : !strcmp(show, "running") ? 4 : 0;
        const char *nm = nj_get_str(v, "name", NULL);
        if (nm && *nm) vf->name = ns_strdup(nm);
        else {
            NsBuf t = {0};
            if (calc) nsb_puts(&t, "Calculated");
            else nsb_printf(&t, "%s of %s", agg_label(vf->fn), fname);
            vf->name = nsb_detach(&t);
        }
        const char *nf = nj_get_str(v, "numFmt", NULL);
        if (nf) vf->numfmt = ns_strdup(nf);
        else if (vf->show >= 1 && vf->show <= 3) vf->numfmt = ns_strdup("0.00%");
        else if (vf->src >= 0 && vf->fn != AG_COUNT && vf->fn != AG_COUNTNUMS && p->area.r2 > p->area.r1) {
            const char *code = ns_numfmt_code(b, ns_style_get(b, ns_cell_style(p->src, p->area.r1 + 1, p->area.c1 + (uint32_t)vf->src))->numfmt);
            if (code && strcmp(code, "General")) vf->numfmt = ns_strdup(code);
        }
        p->nv++;
    }
    if (ok) {
        /* Fields used by calculated fields. */
        for (int i = 0; i < p->nv; i++) {
            if (!p->vals[i].calc) continue;
            for (int k = 0; k < p->nnames; k++) {
                const char *nm = p->names[k];
                const char *hit = NULL, *ex = p->vals[i].calc;
                size_t nl = strlen(nm);
                for (const char *q = ex; *q && !hit; q++)
                    if (ns_strcasecmp_n(q, NS_MIN(nl, strlen(q)), nm, nl) == 0) hit = q;
                if (!hit) continue;
                int j;
                for (j = 0; j < p->ncalc_src; j++) if (p->calc_src[j] == k) break;
                if (j == p->ncalc_src) {
                    p->calc_src = ns_realloc(p->calc_src, sizeof(int) * (size_t)(p->ncalc_src + 1));
                    p->calc_src[p->ncalc_src++] = k;
                }
            }
        }
    }
    if (!ok) { nj_free(cache); pivot_free(p); return false; }

    /* Aggregate. */
    NsJson *filters = nj_get(spec, "filters");
    uint32_t rt[8] = {0}, ct[8] = {0};
    size_t records = 0;
    for (uint32_t r = p->area.r1 + 1; r <= p->area.r2; r++) {
        bool any = false;
        for (uint32_t c = p->area.c1; c <= p->area.c2 && !any; c++) if (ns_sheet_value(p->src, r, c).t != NV_BLANK) any = true;
        if (!any) continue;
        if (!row_passes(p, filters, r)) continue;
        records++;
        for (int i = 0; i < p->nr; i++) rt[i] = field_item(b, p->src, r, p->area.c1 + (uint32_t)p->rows[i].src, &p->rows[i]);
        for (int i = 0; i < p->nc; i++) ct[i] = field_item(b, p->src, r, p->area.c1 + (uint32_t)p->cols[i].src, &p->cols[i]);
        tuple_add(&p->rtmap, &p->rt, &p->nrt, &p->rtcap, rt, p->nr);
        tuple_add(&p->ctmap, &p->ct, &p->nct, &p->ctcap, ct, p->nc);
        NsValue vv[16];
        for (int v = 0; v < p->nv; v++)
            vv[v] = p->vals[v].src >= 0 ? ns_sheet_value(p->src, r, p->area.c1 + (uint32_t)p->vals[v].src) : nv_blank();
        double cs[64];
        int ncs = NS_MIN(p->ncalc_src, 64);
        for (int k = 0; k < ncs; k++) {
            NsValue x = ns_sheet_value(p->src, r, p->area.c1 + (uint32_t)p->calc_src[k]);
            cs[k] = x.t == NV_NUM ? x.n : 0;
        }
        for (int rd = 0; rd <= p->nr; rd++)
            for (int cd = 0; cd <= p->nc; cd++) {
                if (cd != 0 && cd != p->nc) continue; /* column subtotals are not shown */
                size_t slot = acc_slot(p, rt, rd, ct, cd, true);
                for (int v = 0; v < p->nv; v++) agg_add(&p->acc[slot * (size_t)p->nv + (size_t)v], vv[v]);
                for (int k = 0; k < ncs; k++) p->csum[slot * (size_t)p->ncalc_src + (size_t)k] += cs[k];
            }
        if (records > 2000000) break;
    }
    for (int i = 0; i < p->nr; i++) rank_items(&p->rows[i]);
    for (int i = 0; i < p->nc; i++) rank_items(&p->cols[i]);
    g_pv = p;
    g_depth = p->nr;
    g_cols = false;
    ns_sort(p->rt, p->nrt, sizeof(Tuple), tuple_cmp);
    g_depth = p->nc;
    g_cols = true;
    ns_sort(p->ct, p->nct, sizeof(Tuple), tuple_cmp);
    g_pv = NULL;
    if (p->nr == 0 && p->nrt == 0) { Tuple t = {ns_alloc(4)}; NS_PUSH(p->rt, p->nrt, p->rtcap, t); }
    if (p->nc == 0 && p->nct == 0) { Tuple t = {ns_alloc(4)}; NS_PUSH(p->ct, p->nct, p->ctcap, t); }

    /* Item lists for slicers and filter drop-downs: every source column. */
    NsJson *items = nj_obj();
    NsJson *want = nj_get(spec, "cacheFields");
    for (size_t k = 0; want && k < want->count; k++) {
        int src_i = field_index(p, nj_as_str(want->items[k], ""));
        if (src_i < 0) continue;
        Field f;
        memset(&f, 0, sizeof f);
        f.src = src_i;
        for (uint32_t r = p->area.r1 + 1; r <= p->area.r2 && f.nitems < 2000; r++)
            field_item(b, p->src, r, p->area.c1 + (uint32_t)src_i, &f);
        rank_items(&f);
        NsJson *arr = nj_arr();
        uint32_t *ord = ns_alloc(sizeof(uint32_t) * (f.nitems + 1));
        for (uint32_t i = 0; i < f.nitems; i++) ord[f.items[i].rank] = i;
        for (uint32_t i = 0; i < f.nitems; i++) nj_push(arr, nj_str(f.items[ord[i]].text));
        free(ord);
        nj_set(items, p->names[src_i], arr);
        for (size_t j = 0; j < f.nitems; j++) free(f.items[j].text);
        free(f.items);
        smap_free(&f.map);
    }
    nj_set(cache, "items", items);
    nj_set(cache, "records", nj_num((double)records));

    bool compact = strcmp(nj_get_str(spec, "layout", "compact"), "tabular") != 0;
    bool grand_rows = nj_get_bool(spec, "grandRows", true), grand_cols = nj_get_bool(spec, "grandCols", true);
    bool subtotals = nj_get_bool(spec, "subtotals", true);
    NsJson *page = nj_get(spec, "pageFields");
    uint32_t pc0 = (uint32_t)nj_get_int(spec, "c", 0);
    uint32_t npage = page ? (uint32_t)page->count : 0;
    uint32_t pr0 = (uint32_t)nj_get_int(spec, "r", 0) + (npage ? npage + 1 : 0);
    uint32_t label_cols = compact ? 1 : (uint32_t)NS_MAX(p->nr, 1);

    Out o;
    memset(&o, 0, sizeof o);
    o.b = b;
    o.s = dst;
    o.r0 = (uint32_t)nj_get_int(spec, "r", 0);
    o.c0 = pc0;
    o.st_header = style_with(b, 0, true, 0xDDEBF7, false, NULL, 0);
    o.st_total = style_with(b, 0, true, 0xDDEBF7, true, NULL, 0);
    o.st_bold = style_with(b, 0, true, NS_NOCOLOR, false, NULL, 0);

    /* Report filters above the table. */
    for (uint32_t i = 0; i < npage; i++) {
        const char *fname = nj_as_str(page->items[i], "");
        put_text(&o, i, 0, fname, o.st_bold);
        const char *sel = "(All)";
        for (size_t k = 0; filters && k < filters->count; k++) {
            if (ns_stricmp(nj_get_str(filters->items[k], "field", ""), fname)) continue;
            NsJson *v = nj_get(filters->items[k], "values");
            if (v && v->count == 1 && !nj_get_bool(filters->items[k], "exclude", false)) sel = nj_as_str(v->items[0], "");
            else if (v) sel = "(Multiple Items)";
        }
        put_text(&o, i, 1, sel, 0);
    }
    o.r0 = pr0;

    uint32_t *vstyle = ns_alloc(sizeof(uint32_t) * (size_t)(p->nv + 1));
    uint32_t *vstyle_total = ns_alloc(sizeof(uint32_t) * (size_t)(p->nv + 1));
    for (int v = 0; v < p->nv; v++) {
        vstyle[v] = p->vals[v].numfmt ? style_with(b, 0, false, NS_NOCOLOR, false, p->vals[v].numfmt, 0) : 0;
        vstyle_total[v] = style_with(b, 0, true, 0xDDEBF7, true, p->vals[v].numfmt, 0);
    }

    /* Header rows. */
    uint32_t hr = 0;
    size_t nvc = (size_t)NS_MAX(p->nv, 1);
    if (p->nc) {
        put_text(&o, 0, 0, p->nv == 1 ? p->vals[0].name : (p->nv ? "Values" : ""), o.st_header);
        put_text(&o, 0, label_cols, "Column Labels", o.st_header);
        for (uint32_t c = 1; c < label_cols; c++) put(&o, 0, c, nv_blank(), o.st_header);
        hr = 1;
        for (int lv = 0; lv < p->nc; lv++, hr++) {
            for (uint32_t c = 0; c < label_cols; c++) put(&o, hr, c, nv_blank(), o.st_header);
            for (size_t ci = 0; ci < p->nct; ci++) {
                bool changed = ci == 0;
                for (int k = 0; k <= lv && !changed; k++) if (p->ct[ci].t[k] != p->ct[ci - 1].t[k]) changed = true;
                for (size_t v = 0; v < nvc; v++) {
                    uint32_t c = label_cols + (uint32_t)(ci * nvc + v);
                    if (changed && v == 0) put_text(&o, hr, c, p->cols[lv].items[p->ct[ci].t[lv]].text, o.st_header);
                    else put(&o, hr, c, nv_blank(), o.st_header);
                }
            }
            if (grand_cols) {
                for (size_t v = 0; v < nvc; v++) {
                    uint32_t c = label_cols + (uint32_t)(p->nct * nvc + v);
                    if (lv == 0) {
                        NsBuf t = {0};
                        if (p->nv > 1) nsb_printf(&t, "Total %s", p->vals[v].name);
                        else nsb_puts(&t, "Grand Total");
                        put_text(&o, hr, c, nsb_cstr(&t), o.st_header);
                        nsb_free(&t);
                    } else put(&o, hr, c, nv_blank(), o.st_header);
                }
            }
        }
        hr--; /* the last column-level row also carries the row labels */
    }
    if (p->nv > 1 || !p->nc) {
        if (p->nc) hr++;
        for (size_t ci = 0; ci < p->nct; ci++)
            for (int v = 0; v < p->nv; v++)
                put_text(&o, hr, label_cols + (uint32_t)(ci * nvc + (size_t)v), p->vals[v].name, o.st_header);
        if (p->nc && grand_cols)
            for (int v = 0; v < p->nv; v++) put(&o, hr, label_cols + (uint32_t)(p->nct * nvc + (size_t)v), nv_blank(), o.st_header);
    }
    if (compact) put_text(&o, hr, 0, p->nr ? "Row Labels" : "", o.st_header);
    else
        for (int i = 0; i < p->nr; i++) put_text(&o, hr, (uint32_t)i, p->rows[i].name, o.st_header);
    uint32_t r = hr + 1;

    /* Body. */
    double *running = ns_alloc(sizeof(double) * (p->nct * nvc + nvc + 1) * 9);
    uint32_t grp_end_tuple[8];
    (void)grp_end_tuple;
    for (size_t ri = 0; ri < p->nrt; ri++) {
        const uint32_t *t = p->rt[ri].t;
        int first = 0;
        if (ri > 0) while (first < p->nr - 1 && t[first] == p->rt[ri - 1].t[first]) first++;
        if (first < p->nr && ri > 0) {
            /* Reset running totals of the levels that changed. */
            for (int d = first + 1; d <= p->nr; d++)
                memset(&running[(size_t)d * (p->nct * nvc + nvc)], 0, sizeof(double) * (p->nct * nvc + nvc));
        }
        int levels_from = p->nr ? first : 0;
        for (int d = levels_from; d < NS_MAX(p->nr, 1); d++) {
            int depth = p->nr ? d + 1 : 0;
            bool leaf = depth == p->nr;
            if (!compact && !leaf) continue; /* tabular prints labels on the leaf row */
            uint32_t label_style = leaf ? 0 : o.st_bold;
            if (compact) {
                if (p->nr) {
                    uint32_t st = style_with(b, label_style, !leaf, NS_NOCOLOR, false, NULL, d);
                    put_text(&o, r, 0, p->rows[d].items[t[d]].text, st);
                }
            } else {
                for (int k = 0; k < p->nr; k++)
                    if (k >= first || ri == 0) put_text(&o, r, (uint32_t)k, p->rows[k].items[t[k]].text, 0);
            }
            if (leaf || subtotals) {
                for (size_t ci = 0; ci < p->nct + (grand_cols && p->nc ? 1 : 0); ci++) {
                    bool gc = ci == p->nct;
                    const uint32_t *cdt = gc ? NULL : p->ct[ci].t;
                    int cd = gc ? 0 : p->nc;
                    size_t slot = acc_slot(p, t, depth, cdt ? cdt : t, cd, false);
                    for (int v = 0; v < p->nv; v++) {
                        double *run = &running[(size_t)depth * (p->nct * nvc + nvc) + ci * nvc + (size_t)v];
                        NsValue x = shown(p, cell_value(p, slot, v), v, t, depth, cdt ? cdt : t, cd, run);
                        uint32_t st = vstyle[v];
                        if (!leaf) st = style_with(b, vstyle[v], true, NS_NOCOLOR, false, NULL, 0);
                        put(&o, r, label_cols + (uint32_t)(ci * nvc + (size_t)v), x, st);
                    }
                }
            }
            r++;
        }
        /* Tabular subtotals after the last item of each group. */
        if (!compact && subtotals && p->nr > 1) {
            int nf = 0;
            bool last = ri + 1 == p->nrt;
            if (!last) while (nf < p->nr - 1 && t[nf] == p->rt[ri + 1].t[nf]) nf++;
            for (int d = p->nr - 2; d >= (last ? 0 : nf); d--) {
                NsBuf lbl = {0};
                nsb_printf(&lbl, "%s Total", p->rows[d].items[t[d]].text);
                put_text(&o, r, (uint32_t)d, nsb_cstr(&lbl), o.st_bold);
                nsb_free(&lbl);
                for (size_t ci = 0; ci < p->nct + (grand_cols && p->nc ? 1 : 0); ci++) {
                    bool gc = ci == p->nct;
                    const uint32_t *cdt = gc ? t : p->ct[ci].t;
                    size_t slot = acc_slot(p, t, d + 1, cdt, gc ? 0 : p->nc, false);
                    for (int v = 0; v < p->nv; v++) {
                        double dummy = 0;
                        NsValue x = shown(p, cell_value(p, slot, v), v, t, d + 1, cdt, gc ? 0 : p->nc, &dummy);
                        put(&o, r, label_cols + (uint32_t)(ci * nvc + (size_t)v), x, style_with(b, vstyle[v], true, NS_NOCOLOR, false, NULL, 0));
                    }
                }
                r++;
            }
        }
    }
    free(running);
    if (grand_rows && p->nr) {
        put_text(&o, r, 0, "Grand Total", o.st_total);
        for (uint32_t c = 1; c < label_cols; c++) put(&o, r, c, nv_blank(), o.st_total);
        for (size_t ci = 0; ci < p->nct + (grand_cols && p->nc ? 1 : 0); ci++) {
            bool gc = ci == p->nct;
            const uint32_t *cdt = gc ? NULL : p->ct[ci].t;
            size_t slot = acc_slot(p, NULL, 0, cdt, gc ? 0 : p->nc, false);
            for (int v = 0; v < p->nv; v++) {
                double dummy = 0;
                NsValue x = shown(p, cell_value(p, slot, v), v, NULL, 0, cdt, gc ? 0 : p->nc, &dummy);
                put(&o, r, label_cols + (uint32_t)(ci * nvc + (size_t)v), x, vstyle_total[v]);
            }
        }
        r++;
    }
    free(vstyle);
    free(vstyle_total);

    /* Previous output, cleared before writing. */
    NsJson *ext = nj_get(spec, "extent");
    NsRect old = {1, 1, 0, 0};
    if (ext && ext->count == 4) {
        old.r1 = (uint32_t)nj_as_num(ext->items[0], 0);
        old.c1 = (uint32_t)nj_as_num(ext->items[1], 0);
        old.r2 = (uint32_t)nj_as_num(ext->items[2], 0);
        old.c2 = (uint32_t)nj_as_num(ext->items[3], 0);
    }
    uint32_t top = (uint32_t)nj_get_int(spec, "r", 0);
    if (!o.n) { o.maxr = top; o.maxc = pc0; }
    for (uint32_t rr = top; rr <= o.maxr; rr++)
        for (uint32_t cc = pc0; cc <= o.maxc; cc++) {
            if (rr >= old.r1 && rr <= old.r2 && cc >= old.c1 && cc <= old.c2) continue;
            NsCell *cell = ns_cell_get(dst, rr, cc);
            if (cell && ns_cell_has_content(cell)) {
                char col[8];
                ns_col_name(cc, col);
                snprintf(err, errlen, "the PivotTable would overwrite data in %s%u; move it or clear those cells first", col, rr + 1);
                nj_free(cache);
                free(o.cells);
                ns_arena_free(&o.arena);
                pivot_free(p);
                return false;
            }
        }
    for (uint32_t rr = old.r1; rr <= old.r2; rr++)
        for (uint32_t cc = old.c1; cc <= old.c2; cc++) {
            ns_clear_contents(b, dst, rr, cc);
            ns_set_cell_style(dst, rr, cc, 0);
        }
    for (size_t i = 0; i < o.n; i++) {
        OutCell *oc = &o.cells[i];
        if (oc->v.t != NV_BLANK) ns_set_value(b, dst, oc->r, oc->c, oc->v);
        if (oc->style) ns_set_cell_style(dst, oc->r, oc->c, oc->style);
    }
    /* Autofit the output columns (wider only), like other programs do on refresh. */
    if (o.n && nj_get_bool(spec, "autofit", true)) {
        for (uint32_t cc = pc0; cc <= o.maxc && cc - pc0 < 256; cc++) {
            size_t longest = 0;
            for (uint32_t rr = top; rr <= o.maxr; rr++) {
                char *d = ns_cell_display(b, dst, rr, cc, NULL);
                size_t n = ns_utf8_count(d, strlen(d));
                free(d);
                if (n > longest) longest = n;
            }
            float fit_w = (float)NS_MIN(400.0, (double)longest * 7.5 + 14);
            NsDim *d = ns_col_dim(dst, cc, true);
            float cur = d && d->size > 0 ? d->size : dst->def_col_w;
            if (d && fit_w > cur) d->size = fit_w;
        }
    }
    free(o.cells);
    NsJson *ne = nj_arr();
    nj_push(ne, nj_num(top));
    nj_push(ne, nj_num(pc0));
    nj_push(ne, nj_num(o.maxr));
    nj_push(ne, nj_num(o.maxc));
    nj_set(spec, "extent", ne);
    nj_set(spec, "cache", cache);
    char ts[32];
    ns_iso_timestamp(ts);
    nj_set(spec, "refreshed", nj_str(ts));
    ns_arena_free(&o.arena);
    pivot_free(p);
    ns_recalc(b, true);
    return true;
}
