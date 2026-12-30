/* Spreadsheet features built on the engine. */
#include "ns_app.h"
#include "ns_fn.h"

#include <ctype.h>

/* ===================================================================== */
/* Helpers                                                                */
/* ===================================================================== */

typedef struct {
    NsArea *v;
    size_t  n, cap;
} Areas;

/* Parses a space-separated reference list. */
static void parse_sqref(NsBook *b, NsSheet *s, const char *sq, Areas *out)
{
    memset(out, 0, sizeof *out);
    size_t i = 0, len = strlen(sq);
    while (i < len) {
        while (i < len && (sq[i] == ' ' || sq[i] == ',')) i++;
        size_t st = i;
        bool q = false;
        while (i < len && (q || (sq[i] != ' ' && sq[i] != ','))) { if (sq[i] == '\'') q = !q; i++; }
        if (i == st) break;
        NsArea a;
        if (ns_parse_area(b, s, sq + st, i - st, &a)) NS_PUSH(out->v, out->n, out->cap, a);
    }
}

static bool in_areas(const Areas *a, uint32_t sheet, uint32_t r, uint32_t c)
{
    for (size_t i = 0; i < a->n; i++)
        if (a->v[i].sheet_id == sheet && r >= a->v[i].r1 && r <= a->v[i].r2 && c >= a->v[i].c1 && c <= a->v[i].c2) return true;
    return false;
}

/* Clips an area to the used range so whole-column rules stay cheap. */
static NsArea clip_used(NsSheet *s, NsArea a)
{
    int64_t mr, mc;
    ns_sheet_used(s, &mr, &mc);
    if (mr < 0) mr = 0;
    if (mc < 0) mc = 0;
    if ((int64_t)a.r2 > mr) a.r2 = (uint32_t)NS_MAX((int64_t)a.r1, mr);
    if ((int64_t)a.c2 > mc) a.c2 = (uint32_t)NS_MAX((int64_t)a.c1, mc);
    return a;
}

/* Evaluates formula text as if entered at (row, col) where relative
 * references were written for the cell (home_r, home_c). */
static NsValue eval_relative(NsBook *b, NsSheet *s, const char *text, uint32_t home_r, uint32_t home_c, uint32_t row, uint32_t col,
                             NsArena *arena)
{
    if (!text || !*text) return nv_blank();
    const char *src = text[0] == '=' ? text + 1 : text;
    NsParseError pe;
    NsNode *n = ns_parse_formula(b, s, home_r, home_c, src, strlen(src), arena, &pe);
    if (!n) return nv_err(NE_NAME);
    NsEval e;
    ns_eval_init(&e, b, s, home_r, home_c, arena);
    e.dr = (int64_t)row - home_r;
    e.dc = (int64_t)col - home_c;
    NsValue v = ns_deref(&e, ns_eval_node(&e, n));
    if (v.t == NV_ARR && v.a->rows && v.a->cols) v = v.a->v[0];
    return v;
}

static bool truthy(NsValue v)
{
    if (v.t == NV_BOOL) return v.b;
    if (v.t == NV_NUM) return v.n != 0;
    return false;
}

static char *hex_color(uint32_t c)
{
    char *s = ns_alloc(8);
    snprintf(s, 8, "#%06X", c & 0xFFFFFF);
    return s;
}

static int cmp_dbl(const void *a, const void *b) { return ns_cmp_double(a, b); }

/* ===================================================================== */
/* Conditional formatting                                                 */
/* ===================================================================== */

typedef struct {
    NsJson *rule;
    Areas   areas;
    double  min, max, mean, sd;
    double *sorted;
    size_t  n;
    double  thresh[5];
    int     nthresh;
    uint32_t home_r, home_c;
} RuleCtx;

static double cfvo_value(RuleCtx *rc, NsJson *cfvo, NsBook *b, NsSheet *s, NsArena *a, bool is_max)
{
    const char *t = nj_get_str(cfvo, "type", is_max ? "max" : "min");
    const char *v = nj_get_str(cfvo, "val", "0");
    if (!strcmp(t, "min") || !strcmp(t, "autoMin")) return rc->min;
    if (!strcmp(t, "max") || !strcmp(t, "autoMax")) return rc->max;
    if (!strcmp(t, "num")) return strtod(v, NULL);
    if (!strcmp(t, "percent")) return rc->min + (rc->max - rc->min) * strtod(v, NULL) / 100;
    if (!strcmp(t, "percentile")) {
        if (!rc->n) return 0;
        double p = strtod(v, NULL) / 100, h = (double)(rc->n - 1) * p;
        size_t lo = (size_t)floor(h);
        if (lo + 1 >= rc->n) return rc->sorted[rc->n - 1];
        return rc->sorted[lo] + (h - (double)lo) * (rc->sorted[lo + 1] - rc->sorted[lo]);
    }
    if (!strcmp(t, "formula")) {
        NsValue x = eval_relative(b, s, v, rc->home_r, rc->home_c, rc->home_r, rc->home_c, a);
        return x.t == NV_NUM ? x.n : 0;
    }
    return 0;
}

static uint32_t mix(uint32_t a, uint32_t b, double t)
{
    if (t < 0) t = 0;
    if (t > 1) t = 1;
    uint32_t out = 0;
    for (int sh = 0; sh <= 16; sh += 8) {
        double x = (double)((a >> sh) & 255), y = (double)((b >> sh) & 255);
        out |= (uint32_t)lround(x + (y - x) * t) << sh;
    }
    return out;
}

static bool cell_matches_text(NsValue v, const char *needle, int mode)
{
    if (v.t != NV_STR) {
        if (mode == 1) return true; /* notContains: non-text never contains */
        return false;
    }
    size_t nl = strlen(needle);
    const char *s = v.s->s;
    size_t sl = v.s->len;
    bool found;
    switch (mode) {
    case 2: found = sl >= nl && ns_strcasecmp_n(s, nl, needle, nl) == 0; break;
    case 3: found = sl >= nl && ns_strcasecmp_n(s + sl - nl, nl, needle, nl) == 0; break;
    default: {
        found = false;
        for (size_t i = 0; i + nl <= sl && !found; i++)
            if (ns_strcasecmp_n(s + i, nl, needle, nl) == 0) found = true;
    }
    }
    return mode == 1 ? !found : found;
}

static bool time_period(double serial, const char *p)
{
    double today = floor(ns_now_serial()), d = floor(serial);
    int wd = ns_weekday(today);
    int y, m, dd, ty, tm, td;
    ns_serial_to_ymd(d, &y, &m, &dd);
    ns_serial_to_ymd(today, &ty, &tm, &td);
    long months = (long)(y - ty) * 12 + (m - tm);
    if (!strcmp(p, "today")) return d == today;
    if (!strcmp(p, "yesterday")) return d == today - 1;
    if (!strcmp(p, "tomorrow")) return d == today + 1;
    if (!strcmp(p, "last7Days")) return d <= today && d > today - 7;
    if (!strcmp(p, "thisWeek")) return d >= today - wd && d < today - wd + 7;
    if (!strcmp(p, "lastWeek")) return d >= today - wd - 7 && d < today - wd;
    if (!strcmp(p, "nextWeek")) return d >= today - wd + 7 && d < today - wd + 14;
    if (!strcmp(p, "thisMonth")) return months == 0;
    if (!strcmp(p, "lastMonth")) return months == -1;
    if (!strcmp(p, "nextMonth")) return months == 1;
    return false;
}

static void merge_style(NsJson *dst, const NsJson *patch)
{
    if (!patch || patch->type != NJ_OBJ) return;
    for (size_t i = 0; i < patch->count; i++)
        if (!nj_get(dst, patch->keys[i])) nj_set(dst, patch->keys[i], nj_clone(patch->items[i]));
}

static int rule_priority(NsJson *r) { return (int)nj_get_int(r, "priority", 1000); }

NsJson *ns_cf_eval(NsBook *b, NsSheet *s, NsRect view)
{
    NsJson *out = nj_arr();
    NsJson *cf = nj_get(s->meta, "cf");
    if (!cf || !cf->count) return out;
    NsArena arena = {0};
    size_t nr = cf->count;
    RuleCtx *rules = ns_alloc(sizeof(RuleCtx) * nr);
    size_t used = 0;
    for (size_t i = 0; i < nr; i++) {
        RuleCtx *rc = &rules[used];
        rc->rule = cf->items[i];
        parse_sqref(b, s, nj_get_str(rc->rule, "sqref", ""), &rc->areas);
        if (!rc->areas.n) { free(rc->areas.v); continue; }
        bool hit = false;
        for (size_t k = 0; k < rc->areas.n; k++) {
            NsArea a = rc->areas.v[k];
            if (a.r1 <= view.r2 && a.r2 >= view.r1 && a.c1 <= view.c2 && a.c2 >= view.c1) hit = true;
        }
        if (!hit) { free(rc->areas.v); continue; }
        rc->home_r = rc->areas.v[0].r1;
        rc->home_c = rc->areas.v[0].c1;
        const char *type = nj_get_str(rc->rule, "type", "");
        bool stats = !strcmp(type, "colorScale") || !strcmp(type, "dataBar") || !strcmp(type, "iconSet") ||
                     !strcmp(type, "top10") || !strcmp(type, "aboveAverage");
        if (stats) {
            NumList l = {0};
            for (size_t k = 0; k < rc->areas.n; k++) {
                NsArea a = clip_used(s, rc->areas.v[k]);
                for (uint32_t r = a.r1; r <= a.r2; r++)
                    for (uint32_t c = a.c1; c <= a.c2; c++) {
                        NsValue v = ns_sheet_value(s, r, c);
                        if (v.t == NV_NUM) nl_push(&l, v.n);
                    }
            }
            ns_sort(l.v, l.n, sizeof(double), cmp_dbl);
            rc->sorted = l.v;
            rc->n = l.n;
            rc->min = l.n ? l.v[0] : 0;
            rc->max = l.n ? l.v[l.n - 1] : 0;
            double sum = 0, sq = 0;
            for (size_t k = 0; k < l.n; k++) sum += l.v[k];
            rc->mean = l.n ? sum / (double)l.n : 0;
            for (size_t k = 0; k < l.n; k++) sq += (l.v[k] - rc->mean) * (l.v[k] - rc->mean);
            rc->sd = l.n > 1 ? sqrt(sq / (double)(l.n - 1)) : 0;
            NsJson *cfvo = nj_get(rc->rule, "cfvo");
            if (!strcmp(type, "iconSet") && cfvo) {
                rc->nthresh = (int)NS_MIN(cfvo->count, 5);
                for (int k = 0; k < rc->nthresh; k++) {
                    NsJson *cv = cfvo->items[k];
                    const char *ct = nj_get_str(cv, "type", "percent");
                    double val = strtod(nj_get_str(cv, "val", "0"), NULL);
                    if (!strcmp(ct, "percent")) rc->thresh[k] = rc->min + (rc->max - rc->min) * val / 100;
                    else rc->thresh[k] = cfvo_value(rc, cv, b, s, &arena, false);
                }
            }
        }
        used++;
    }
    /* Priority order: lower number wins. */
    for (size_t i = 1; i < used; i++)
        for (size_t j = i; j > 0 && rule_priority(rules[j].rule) < rule_priority(rules[j - 1].rule); j--) {
            RuleCtx t = rules[j]; rules[j] = rules[j - 1]; rules[j - 1] = t;
        }
    NsArea vis = {s->id, view.r1, view.c1, view.r2, view.c2};
    vis = clip_used(s, vis);
    for (uint32_t r = vis.r1; r <= vis.r2 && used; r++) {
        for (uint32_t c = vis.c1; c <= vis.c2; c++) {
            NsJson *res = NULL;
            NsValue v = ns_sheet_value(s, r, c);
            for (size_t i = 0; i < used; i++) {
                RuleCtx *rc = &rules[i];
                if (!in_areas(&rc->areas, s->id, r, c)) continue;
                const char *type = nj_get_str(rc->rule, "type", "");
                bool match = false;
                NsJson *extra = NULL;
                if (!strcmp(type, "cellIs")) {
                    const char *op = nj_get_str(rc->rule, "operator", "equal");
                    NsValue a = eval_relative(b, s, nj_get_str(rc->rule, "formula1", ""), rc->home_r, rc->home_c, r, c, &arena);
                    NsValue z = eval_relative(b, s, nj_get_str(rc->rule, "formula2", ""), rc->home_r, rc->home_c, r, c, &arena);
                    if (v.t != NV_BLANK || !strcmp(op, "equal") || !strcmp(op, "notEqual")) {
                        int c1 = nv_compare(v, a), c2 = nv_compare(v, z);
                        if (!strcmp(op, "between")) match = (c1 >= 0 && c2 <= 0) || (nv_compare(v, z) >= 0 && c1 <= 0);
                        else if (!strcmp(op, "notBetween")) match = !((c1 >= 0 && c2 <= 0) || (c2 >= 0 && c1 <= 0));
                        else if (!strcmp(op, "equal")) match = c1 == 0;
                        else if (!strcmp(op, "notEqual")) match = c1 != 0;
                        else if (!strcmp(op, "greaterThan")) match = c1 > 0;
                        else if (!strcmp(op, "lessThan")) match = c1 < 0;
                        else if (!strcmp(op, "greaterThanOrEqual")) match = c1 >= 0;
                        else if (!strcmp(op, "lessThanOrEqual")) match = c1 <= 0;
                        if (v.t != a.t && a.t != NV_BLANK && !(v.t == NV_BLANK)) match = match && (v.t == a.t);
                    }
                } else if (!strcmp(type, "expression")) {
                    match = truthy(eval_relative(b, s, nj_get_str(rc->rule, "formula1", ""), rc->home_r, rc->home_c, r, c, &arena));
                } else if (!strcmp(type, "colorScale")) {
                    if (v.t == NV_NUM) {
                        NsJson *cols = nj_get(rc->rule, "colors"), *cfvo = nj_get(rc->rule, "cfvo");
                        size_t k = cols ? cols->count : 0;
                        if (k >= 2) {
                            uint32_t c0 = ns_color_parse(nj_as_str(cols->items[0], "#F8696B"));
                            uint32_t cN = ns_color_parse(nj_as_str(cols->items[k - 1], "#63BE7B"));
                            double lo = cfvo_value(rc, nj_at(cfvo, 0), b, s, &arena, false);
                            double hi = cfvo_value(rc, nj_at(cfvo, k - 1), b, s, &arena, true);
                            uint32_t col;
                            if (k == 3) {
                                uint32_t cm = ns_color_parse(nj_as_str(cols->items[1], "#FFEB84"));
                                double mid = cfvo_value(rc, nj_at(cfvo, 1), b, s, &arena, false);
                                if (v.n <= mid) col = mix(c0, cm, mid > lo ? (v.n - lo) / (mid - lo) : 0);
                                else col = mix(cm, cN, hi > mid ? (v.n - mid) / (hi - mid) : 1);
                            } else {
                                col = mix(c0, cN, hi > lo ? (v.n - lo) / (hi - lo) : 0);
                            }
                            extra = nj_obj();
                            char *h = hex_color(col);
                            nj_set(extra, "fill", nj_str(h));
                            free(h);
                            match = true;
                        }
                    }
                } else if (!strcmp(type, "dataBar")) {
                    if (v.t == NV_NUM) {
                        NsJson *cfvo = nj_get(rc->rule, "cfvo"), *cols = nj_get(rc->rule, "colors");
                        double lo = cfvo_value(rc, nj_at(cfvo, 0), b, s, &arena, false);
                        double hi = cfvo_value(rc, nj_at(cfvo, 1), b, s, &arena, true);
                        if (lo > 0) lo = 0; /* bars grow from zero like other spreadsheet programs */
                        double pct = hi > lo ? (v.n - lo) / (hi - lo) : 0;
                        extra = nj_obj();
                        NsJson *bar = nj_obj();
                        nj_set(bar, "pct", nj_num(fmax(0, fmin(1, pct))));
                        nj_set(bar, "color", nj_str(nj_as_str(nj_at(cols, 0), nj_get_str(rc->rule, "color", "#638EC6"))));
                        nj_set(bar, "neg", nj_bool(v.n < 0));
                        nj_set(extra, "bar", bar);
                        match = true;
                    }
                } else if (!strcmp(type, "iconSet")) {
                    if (v.t == NV_NUM && rc->nthresh > 0) {
                        int idx = 0;
                        for (int k = 1; k < rc->nthresh; k++) if (v.n >= rc->thresh[k]) idx = k;
                        if (nj_get_bool(rc->rule, "reverse", false)) idx = rc->nthresh - 1 - idx;
                        extra = nj_obj();
                        NsJson *ic = nj_obj();
                        nj_set(ic, "set", nj_str(nj_get_str(rc->rule, "iconSet", "3TrafficLights1")));
                        nj_set(ic, "i", nj_num(idx));
                        nj_set(ic, "n", nj_num(rc->nthresh));
                        nj_set(extra, "icon", ic);
                        if (!nj_get_bool(rc->rule, "showValue", true)) nj_set(extra, "hideValue", nj_bool(true));
                        match = true;
                    }
                } else if (!strcmp(type, "top10")) {
                    if (v.t == NV_NUM && rc->n) {
                        double rank = nj_get_num(rc->rule, "rank", 10);
                        size_t k = nj_get_bool(rc->rule, "percent", false) ? (size_t)floor((double)rc->n * rank / 100) : (size_t)rank;
                        if (k < 1) k = 1;
                        if (k > rc->n) k = rc->n;
                        bool bottom = nj_get_bool(rc->rule, "bottom", false);
                        double th = bottom ? rc->sorted[k - 1] : rc->sorted[rc->n - k];
                        match = bottom ? v.n <= th : v.n >= th;
                    }
                } else if (!strcmp(type, "aboveAverage")) {
                    if (v.t == NV_NUM) {
                        bool above = nj_get_bool(rc->rule, "above", true), eq = nj_get_bool(rc->rule, "equal", false);
                        double sdn = nj_get_num(rc->rule, "stdDev", 0), ref = rc->mean + (above ? 1 : -1) * sdn * rc->sd;
                        match = above ? (eq ? v.n >= ref : v.n > ref) : (eq ? v.n <= ref : v.n < ref);
                    }
                } else if (!strcmp(type, "duplicateValues") || !strcmp(type, "uniqueValues")) {
                    if (v.t != NV_BLANK) {
                        size_t count = 0;
                        for (size_t k = 0; k < rc->areas.n && count < 2; k++) {
                            NsArea a = clip_used(s, rc->areas.v[k]);
                            for (uint32_t rr = a.r1; rr <= a.r2 && count < 2; rr++)
                                for (uint32_t cc = a.c1; cc <= a.c2 && count < 2; cc++) {
                                    NsValue o = ns_sheet_value(s, rr, cc);
                                    if (o.t == v.t && nv_compare(o, v) == 0) count++;
                                }
                        }
                        match = !strcmp(type, "duplicateValues") ? count > 1 : count == 1;
                    }
                } else if (!strcmp(type, "containsText")) {
                    match = cell_matches_text(v, nj_get_str(rc->rule, "text", ""), 0);
                } else if (!strcmp(type, "notContainsText")) {
                    match = cell_matches_text(v, nj_get_str(rc->rule, "text", ""), 1);
                } else if (!strcmp(type, "beginsWith")) {
                    match = cell_matches_text(v, nj_get_str(rc->rule, "text", ""), 2);
                } else if (!strcmp(type, "endsWith")) {
                    match = cell_matches_text(v, nj_get_str(rc->rule, "text", ""), 3);
                } else if (!strcmp(type, "containsBlanks")) {
                    match = v.t == NV_BLANK || (v.t == NV_STR && !v.s->len);
                } else if (!strcmp(type, "notContainsBlanks")) {
                    match = !(v.t == NV_BLANK || (v.t == NV_STR && !v.s->len));
                } else if (!strcmp(type, "containsErrors")) {
                    match = v.t == NV_ERR;
                } else if (!strcmp(type, "notContainsErrors")) {
                    match = v.t != NV_ERR;
                } else if (!strcmp(type, "timePeriod")) {
                    match = v.t == NV_NUM && time_period(v.n, nj_get_str(rc->rule, "timePeriod", "today"));
                }
                if (!match) { nj_free(extra); continue; }
                if (!res) res = nj_obj();
                if (extra) { merge_style(res, extra); nj_free(extra); }
                merge_style(res, nj_get(rc->rule, "style"));
                if (nj_get_bool(rc->rule, "stopIfTrue", false)) break;
            }
            if (res) {
                NsJson *e = nj_arr();
                nj_push(e, nj_num(r));
                nj_push(e, nj_num(c));
                nj_push(e, res);
                nj_push(out, e);
            }
        }
    }
    for (size_t i = 0; i < used; i++) { free(rules[i].areas.v); free(rules[i].sorted); }
    free(rules);
    ns_arena_free(&arena);
    return out;
}

/* ===================================================================== */
/* Data validation                                                        */
/* ===================================================================== */

const NsJson *ns_validation_for(NsSheet *s, uint32_t r, uint32_t c)
{
    NsJson *dv = nj_get(s->meta, "validations");
    for (size_t i = 0; dv && i < dv->count; i++) {
        Areas a;
        parse_sqref(s->book, s, nj_get_str(dv->items[i], "sqref", ""), &a);
        bool hit = in_areas(&a, s->id, r, c);
        free(a.v);
        if (hit) return dv->items[i];
    }
    return NULL;
}

static uint32_t rule_home(NsSheet *s, const NsJson *rule, uint32_t *home_c)
{
    Areas a;
    parse_sqref(s->book, s, nj_get_str(rule, "sqref", "A1"), &a);
    uint32_t r = a.n ? a.v[0].r1 : 0;
    *home_c = a.n ? a.v[0].c1 : 0;
    free(a.v);
    return r;
}

NsJson *ns_validation_list(NsBook *b, NsSheet *s, const NsJson *rule, uint32_t r, uint32_t c)
{
    NsJson *out = nj_arr();
    const char *f = nj_get_str(rule, "formula1", "");
    if (!*f) return out;
    if (f[0] == '"') {
        /* Literal list: "a,b,c" */
        size_t len = strlen(f);
        const char *p = f + 1;
        const char *end = f + len - (len > 1 && f[len - 1] == '"' ? 1 : 0);
        while (p < end) {
            const char *q = p;
            while (q < end && *q != ',') q++;
            const char *a = p, *z = q;
            while (a < z && *a == ' ') a++;
            while (z > a && z[-1] == ' ') z--;
            nj_push(out, nj_strn(a, (size_t)(z - a)));
            p = q + 1;
        }
        return out;
    }
    NsArena arena = {0};
    uint32_t hc, hr = rule_home(s, rule, &hc);
    const char *src = f[0] == '=' ? f + 1 : f;
    NsParseError pe;
    NsNode *n = ns_parse_formula(b, s, hr, hc, src, strlen(src), &arena, &pe);
    if (n) {
        NsEval e;
        ns_eval_init(&e, b, s, hr, hc, &arena);
        e.dr = (int64_t)r - hr;
        e.dc = (int64_t)c - hc;
        NsValue v = ns_deref(&e, ns_eval_node(&e, n));
        NsErr err = NE_VALUE;
        NsArray *a = ns_to_array(&e, v, &err);
        for (size_t i = 0; a && i < (size_t)a->rows * a->cols && out->count < 10000; i++) {
            if (a->v[i].t == NV_BLANK) continue;
            char *d = ns_value_display(b, a->v[i], 0, NULL);
            nj_push(out, nj_str(d));
            free(d);
        }
    }
    ns_arena_free(&arena);
    return out;
}

bool ns_validation_check(NsBook *b, NsSheet *s, uint32_t r, uint32_t c, const NsJson *rule, NsValue v)
{
    const char *type = nj_get_str(rule, "type", "any");
    if (!strcmp(type, "any") || !strcmp(type, "none")) return true;
    bool blank = v.t == NV_BLANK || (v.t == NV_STR && !v.s->len);
    if (blank) return nj_get_bool(rule, "allowBlank", true);
    NsArena arena = {0};
    uint32_t hc, hr = rule_home(s, rule, &hc);
    bool ok = false;
    if (!strcmp(type, "list")) {
        NsJson *items = ns_validation_list(b, s, rule, r, c);
        char *d = ns_value_display(b, v, 0, NULL);
        for (size_t i = 0; i < items->count && !ok; i++) {
            const char *it = nj_as_str(items->items[i], "");
            if (ns_stricmp(it, d) == 0) ok = true;
            else if (v.t == NV_NUM) {
                double x;
                if (ns_parse_number_text(it, strlen(it), &x, NULL) && x == v.n) ok = true;
            }
        }
        free(d);
        nj_free(items);
    } else if (!strcmp(type, "custom")) {
        ok = truthy(eval_relative(b, s, nj_get_str(rule, "formula1", ""), hr, hc, r, c, &arena));
    } else {
        double x;
        if (!strcmp(type, "textLength")) {
            if (v.t == NV_STR) x = (double)ns_utf8_count(v.s->s, v.s->len);
            else {
                char *d = ns_value_display(b, v, 0, NULL);
                x = (double)ns_utf8_count(d, strlen(d));
                free(d);
            }
        } else {
            if (v.t != NV_NUM) { ns_arena_free(&arena); return false; }
            x = v.n;
            if (!strcmp(type, "whole") && x != floor(x)) { ns_arena_free(&arena); return false; }
            if (!strcmp(type, "time")) x = x - floor(x);
        }
        NsValue a = eval_relative(b, s, nj_get_str(rule, "formula1", ""), hr, hc, r, c, &arena);
        NsValue z = eval_relative(b, s, nj_get_str(rule, "formula2", ""), hr, hc, r, c, &arena);
        double p = a.t == NV_NUM ? a.n : 0, q = z.t == NV_NUM ? z.n : 0;
        if (!strcmp(type, "time")) { p -= floor(p); q -= floor(q); }
        const char *op = nj_get_str(rule, "operator", "between");
        if (!strcmp(op, "between")) ok = x >= fmin(p, q) && x <= fmax(p, q);
        else if (!strcmp(op, "notBetween")) ok = !(x >= fmin(p, q) && x <= fmax(p, q));
        else if (!strcmp(op, "equal")) ok = x == p;
        else if (!strcmp(op, "notEqual")) ok = x != p;
        else if (!strcmp(op, "greaterThan")) ok = x > p;
        else if (!strcmp(op, "lessThan")) ok = x < p;
        else if (!strcmp(op, "greaterThanOrEqual")) ok = x >= p;
        else if (!strcmp(op, "lessThanOrEqual")) ok = x <= p;
    }
    ns_arena_free(&arena);
    return ok;
}

NsJson *ns_validation_invalid_cells(NsBook *b, NsSheet *s)
{
    NsJson *out = nj_arr();
    NsJson *dv = nj_get(s->meta, "validations");
    for (size_t i = 0; dv && i < dv->count; i++) {
        Areas a;
        parse_sqref(b, s, nj_get_str(dv->items[i], "sqref", ""), &a);
        for (size_t k = 0; k < a.n; k++) {
            NsArea ar = clip_used(s, a.v[k]);
            for (uint32_t r = ar.r1; r <= ar.r2 && out->count < 5000; r++)
                for (uint32_t c = ar.c1; c <= ar.c2; c++) {
                    NsValue v = ns_sheet_value(s, r, c);
                    if (v.t == NV_BLANK) continue;
                    if (!ns_validation_check(b, s, r, c, dv->items[i], v)) {
                        NsJson *p = nj_arr();
                        nj_push(p, nj_num(r));
                        nj_push(p, nj_num(c));
                        nj_push(out, p);
                    }
                }
        }
        free(a.v);
    }
    return out;
}

/* ===================================================================== */
/* Moving blocks of cells (sort, remove duplicates)                       */
/* ===================================================================== */

typedef struct {
    bool     has;
    uint32_t style;
    NsValue  v;       /* arena copy */
    char    *formula; /* heap */
    uint32_t r, c;    /* original position */
} Slot;

static Slot *grab(NsBook *b, NsSheet *s, NsRect r, NsArena *arena)
{
    (void)b;
    size_t h = r.r2 - r.r1 + 1, w = r.c2 - r.c1 + 1;
    Slot *sl = ns_alloc(sizeof(Slot) * h * w);
    for (uint32_t i = 0; i < h; i++)
        for (uint32_t j = 0; j < w; j++) {
            Slot *x = &sl[i * w + j];
            NsCell *cell = ns_cell_get(s, r.r1 + i, r.c1 + j);
            x->r = r.r1 + i;
            x->c = r.c1 + j;
            if (!cell) continue;
            x->has = true;
            x->style = cell->style;
            if (cell->f) x->formula = ns_strdup(cell->f->text);
            else x->v = nv_copy_to(arena, cell->v);
        }
    return sl;
}

static void put_slot(NsBook *b, NsSheet *s, const Slot *x, uint32_t r, uint32_t c)
{
    ns_clear_contents(b, s, r, c);
    if (x->formula) {
        char *t = ns_formula_shift_text(b, s, x->r, x->c, x->formula, (int64_t)r - x->r, (int64_t)c - x->c);
        char err[100];
        if (!ns_set_formula(b, s, r, c, t, strlen(t), err, sizeof err)) ns_set_value(b, s, r, c, nv_err(NE_REF));
        free(t);
    } else if (x->v.t != NV_BLANK) {
        ns_set_value(b, s, r, c, x->v);
    }
    ns_set_cell_style(s, r, c, x->has ? x->style : 0);
}

/* ===================================================================== */
/* Sorting                                                                */
/* ===================================================================== */

typedef struct {
    NsBook          *b;
    NsSheet         *s;
    const NsSortKey *keys;
    size_t           nkeys;
    bool             ltr;
    bool             match_case;
    NsRect           r;
    Slot            *slots;
    size_t           w;
} SortJob;

static SortJob *g_job;

static NsValue slot_value(const SortJob *j, uint32_t line, uint32_t key)
{
    /* For formulas use the current computed value. */
    uint32_t rr, cc;
    if (j->ltr) { rr = key; cc = j->r.c1 + line; }
    else { rr = j->r.r1 + line; cc = key; }
    return ns_sheet_value(j->s, rr, cc);
}

static int custom_rank(const NsSortKey *k, NsValue v)
{
    if (v.t != NV_STR) return INT32_MAX;
    for (size_t i = 0; i < k->ncustom; i++)
        if (ns_strcasecmp_n(v.s->s, v.s->len, k->custom[i], strlen(k->custom[i])) == 0) return (int)i;
    return INT32_MAX - 1;
}

static int sort_lines(const void *pa, const void *pb)
{
    uint32_t a = *(const uint32_t *)pa, b = *(const uint32_t *)pb;
    const SortJob *j = g_job;
    for (size_t i = 0; i < j->nkeys; i++) {
        const NsSortKey *k = &j->keys[i];
        NsValue x = slot_value(j, a, k->col), y = slot_value(j, b, k->col);
        int c;
        if (k->by == 1 || k->by == 2) {
            uint32_t rx, cx, ry, cy;
            if (j->ltr) { rx = k->col; cx = j->r.c1 + a; ry = k->col; cy = j->r.c1 + b; }
            else { rx = j->r.r1 + a; cx = k->col; ry = j->r.r1 + b; cy = k->col; }
            const NsStyle *sx = ns_style_get(j->b, ns_cell_style(j->s, rx, cx)), *sy = ns_style_get(j->b, ns_cell_style(j->s, ry, cy));
            uint32_t colx = k->by == 1 ? sx->fill : sx->color, coly = k->by == 1 ? sy->fill : sy->color;
            int mx = colx == k->color ? 0 : 1, my = coly == k->color ? 0 : 1;
            c = mx - my;
            if (c) return c; /* chosen colour first */
            continue;
        }
        bool xb = x.t == NV_BLANK, yb = y.t == NV_BLANK;
        if (xb != yb) return xb ? 1 : -1;
        if (k->custom) {
            int rx = custom_rank(k, x), ry = custom_rank(k, y);
            c = rx < ry ? -1 : rx > ry;
            if (c == 0 && rx >= INT32_MAX - 1) c = nv_compare(x, y);
        } else if (j->match_case && x.t == NV_STR && y.t == NV_STR) {
            int ci = ns_strcasecmp_n(x.s->s, x.s->len, y.s->s, y.s->len);
            c = ci ? ci : -strcmp(x.s->s, y.s->s); /* lower case first among equals */
        } else {
            c = nv_compare(x, y);
        }
        if (c) return k->desc ? -c : c;
    }
    return a < b ? -1 : a > b;
}

bool ns_sort_range(NsBook *b, NsSheet *s, NsRect r, const NsSortKey *keys, size_t nkeys, bool header, bool ltr, bool match_case,
                   char *err, size_t errlen)
{
    if (!nkeys) { snprintf(err, errlen, "no sort key"); return false; }
    NsRect body = r;
    if (header) {
        if (ltr) body.c1++;
        else body.r1++;
    }
    if (body.r1 > body.r2 || body.c1 > body.c2) return true;
    for (size_t i = 0; i < s->nmerges; i++) {
        NsRect m = s->merges[i];
        if (m.r1 <= body.r2 && m.r2 >= body.r1 && m.c1 <= body.c2 && m.c2 >= body.c1) {
            snprintf(err, errlen, "cannot sort a range that contains merged cells");
            return false;
        }
    }
    ns_recalc(b, true);
    uint32_t n = ltr ? body.c2 - body.c1 + 1 : body.r2 - body.r1 + 1;
    uint32_t *order = ns_alloc(sizeof(uint32_t) * n);
    for (uint32_t i = 0; i < n; i++) order[i] = i;
    SortJob job = {b, s, keys, nkeys, ltr, match_case, body, NULL, body.c2 - body.c1 + 1};
    SortJob *saved = g_job;
    g_job = &job;
    ns_sort(order, n, sizeof(uint32_t), sort_lines);
    g_job = saved;
    NsArena arena = {0};
    Slot *slots = grab(b, s, body, &arena);
    size_t w = body.c2 - body.c1 + 1;
    for (uint32_t i = 0; i < n; i++) {
        uint32_t src = order[i];
        if (ltr) {
            for (uint32_t rr = 0; rr <= body.r2 - body.r1; rr++)
                put_slot(b, s, &slots[rr * w + src], body.r1 + rr, body.c1 + i);
        } else {
            for (uint32_t cc = 0; cc < w; cc++) put_slot(b, s, &slots[src * w + cc], body.r1 + i, body.c1 + cc);
        }
    }
    for (size_t i = 0; i < (size_t)(body.r2 - body.r1 + 1) * w; i++) free(slots[i].formula);
    free(slots);
    free(order);
    ns_arena_free(&arena);
    return true;
}

/* ===================================================================== */
/* AutoFilter                                                             */
/* ===================================================================== */

static bool custom_match(NsBook *b, NsValue v, const char *op, const char *val)
{
    double x;
    bool vnum = ns_parse_number_text(val, strlen(val), &x, NULL);
    char *d = ns_value_display(b, v, 0, NULL);
    bool res = false;
    bool wild = strchr(val, '*') || strchr(val, '?');
    if (!strcmp(op, "equal") || !strcmp(op, "notEqual")) {
        bool eq;
        if (vnum && v.t == NV_NUM) eq = v.n == x;
        else if (wild) eq = ns_wildcard_match(val, strlen(val), d, strlen(d));
        else eq = ns_stricmp(d, val) == 0;
        res = !strcmp(op, "equal") ? eq : !eq;
    } else if (vnum && v.t == NV_NUM) {
        if (!strcmp(op, "greaterThan")) res = v.n > x;
        else if (!strcmp(op, "greaterThanOrEqual")) res = v.n >= x;
        else if (!strcmp(op, "lessThan")) res = v.n < x;
        else if (!strcmp(op, "lessThanOrEqual")) res = v.n <= x;
    } else if (v.t == NV_STR) {
        int c = ns_stricmp(d, val);
        if (!strcmp(op, "greaterThan")) res = c > 0;
        else if (!strcmp(op, "greaterThanOrEqual")) res = c >= 0;
        else if (!strcmp(op, "lessThan")) res = c < 0;
        else if (!strcmp(op, "lessThanOrEqual")) res = c <= 0;
    }
    free(d);
    return res;
}

void ns_filter_apply(NsBook *b, NsSheet *s)
{
    NsJson *f = nj_get(s->meta, "filter");
    for (uint32_t r = 0; r < s->nrowdim; r++) s->rowdim[r].filtered = 0;
    const char *ref = nj_get_str(f, "ref", "");
    NsArea a;
    if (!f || !*ref || !ns_parse_area(b, s, ref, strlen(ref), &a)) { b->version++; return; }
    ns_recalc(b, true);
    NsJson *cols = nj_get(f, "columns");
    if (!cols || !cols->count) { b->version++; return; }
    a = clip_used(s, a);
    for (size_t k = 0; k < cols->count; k++) {
        NsJson *fc = cols->items[k];
        uint32_t col = a.c1 + (uint32_t)nj_get_int(fc, "col", 0);
        NsJson *top = nj_get(fc, "top");
        double threshold = 0;
        bool bottom = false;
        if (top) {
            NumList l = {0};
            for (uint32_t r = a.r1 + 1; r <= a.r2; r++) {
                NsValue v = ns_sheet_value(s, r, col);
                if (v.t == NV_NUM) nl_push(&l, v.n);
            }
            ns_sort(l.v, l.n, sizeof(double), cmp_dbl);
            double n = nj_get_num(top, "n", 10);
            bottom = nj_get_bool(top, "bottom", false);
            size_t cnt = nj_get_bool(top, "percent", false) ? (size_t)ceil((double)l.n * n / 100) : (size_t)n;
            if (cnt < 1) cnt = 1;
            if (cnt > l.n) cnt = l.n;
            threshold = l.n ? (bottom ? l.v[cnt - 1] : l.v[l.n - cnt]) : 0;
            nl_free(&l);
        }
        double avg = 0;
        const char *dyn = nj_get_str(fc, "dynamic", NULL);
        if (dyn) {
            double sum = 0, n = 0;
            for (uint32_t r = a.r1 + 1; r <= a.r2; r++) {
                NsValue v = ns_sheet_value(s, r, col);
                if (v.t == NV_NUM) { sum += v.n; n++; }
            }
            avg = n ? sum / n : 0;
        }
        NsJson *vals = nj_get(fc, "values"), *custom = nj_get(fc, "custom");
        uint32_t want_color = ns_color_parse(nj_get_str(fc, "fillColor", ""));
        for (uint32_t r = a.r1 + 1; r <= a.r2; r++) {
            NsValue v = ns_sheet_value(s, r, col);
            bool keep = true;
            if (vals) {
                bool blank = v.t == NV_BLANK || (v.t == NV_STR && !v.s->len);
                if (blank) keep = nj_get_bool(fc, "blanks", false);
                else {
                    char *d = ns_cell_display(b, s, r, col, NULL);
                    keep = false;
                    for (size_t i = 0; i < vals->count && !keep; i++)
                        if (ns_stricmp(nj_as_str(vals->items[i], ""), d) == 0) keep = true;
                    free(d);
                }
            } else if (custom && custom->count) {
                bool and_ = nj_get_bool(fc, "and", false);
                keep = and_;
                for (size_t i = 0; i < custom->count; i++) {
                    bool m = custom_match(b, v, nj_get_str(custom->items[i], "op", "equal"), nj_get_str(custom->items[i], "val", ""));
                    keep = and_ ? (keep && m) : (keep || m);
                }
            } else if (top) {
                keep = v.t == NV_NUM && (bottom ? v.n <= threshold : v.n >= threshold);
            } else if (dyn) {
                keep = v.t == NV_NUM && (!strcmp(dyn, "aboveAverage") ? v.n > avg : v.n < avg);
            } else if (want_color != NS_NOCOLOR) {
                keep = ns_style_get(b, ns_cell_style(s, r, col))->fill == want_color;
            }
            if (!keep) {
                NsDim *d = ns_row_dim(s, r, true);
                if (d) d->filtered = 1;
            }
        }
    }
    b->version++;
}

NsJson *ns_filter_values(NsBook *b, NsSheet *s, NsRect range, uint32_t col)
{
    NsJson *out = nj_arr();
    NsArea a = {s->id, range.r1, range.c1, range.r2, range.c2};
    a = clip_used(s, a);
    bool blanks = false;
    NsJson *seen = nj_obj();
    for (uint32_t r = a.r1 + 1; r <= a.r2; r++) {
        NsValue v = ns_sheet_value(s, r, col);
        if (v.t == NV_BLANK || (v.t == NV_STR && !v.s->len)) { blanks = true; continue; }
        char *d = ns_cell_display(b, s, r, col, NULL);
        NsJson *cnt = nj_get(seen, d);
        if (cnt) cnt->n += 1;
        else nj_set(seen, d, nj_num(1));
        free(d);
        if (seen->count > 10000) break;
    }
    for (size_t i = 0; i < seen->count; i++) {
        NsJson *e = nj_obj();
        nj_set(e, "text", nj_str(seen->keys[i]));
        nj_set(e, "count", nj_num(seen->items[i]->n));
        nj_push(out, e);
    }
    /* Sort entries: numbers numerically, then text. */
    for (size_t i = 1; i < out->count; i++)
        for (size_t j = i; j > 0; j--) {
            const char *x = nj_get_str(out->items[j - 1], "text", ""), *y = nj_get_str(out->items[j], "text", "");
            double dx, dy;
            bool nx = ns_parse_number_text(x, strlen(x), &dx, NULL), ny = ns_parse_number_text(y, strlen(y), &dy, NULL);
            int c = nx && ny ? (dx > dy) - (dx < dy) : (nx ? -1 : (ny ? 1 : ns_stricmp(x, y)));
            if (c <= 0) break;
            NsJson *t = out->items[j]; out->items[j] = out->items[j - 1]; out->items[j - 1] = t;
        }
    if (blanks) {
        NsJson *e = nj_obj();
        nj_set(e, "text", nj_str(""));
        nj_set(e, "blank", nj_bool(true));
        nj_push(out, e);
    }
    nj_free(seen);
    return out;
}

size_t ns_remove_duplicates(NsBook *b, NsSheet *s, NsRect r, const uint32_t *cols, size_t ncols, bool header)
{
    ns_recalc(b, true);
    NsRect body = r;
    if (header) body.r1++;
    if (body.r1 > body.r2) return 0;
    uint32_t h = body.r2 - body.r1 + 1, w = body.c2 - body.c1 + 1;
    bool *keep = ns_alloc(h);
    size_t removed = 0;
    for (uint32_t i = 0; i < h; i++) {
        keep[i] = true;
        for (uint32_t j = 0; j < i && keep[i]; j++) {
            if (!keep[j]) continue;
            bool same = true;
            for (size_t k = 0; k < (ncols ? ncols : w) && same; k++) {
                uint32_t c = ncols ? cols[k] : body.c1 + (uint32_t)k;
                NsValue x = ns_sheet_value(s, body.r1 + i, c), y = ns_sheet_value(s, body.r1 + j, c);
                if (x.t != y.t || nv_compare(x, y) != 0) same = false;
            }
            if (same) keep[i] = false;
        }
        if (!keep[i]) removed++;
    }
    if (removed) {
        NsArena arena = {0};
        Slot *slots = grab(b, s, body, &arena);
        uint32_t out = 0;
        for (uint32_t i = 0; i < h; i++) {
            if (!keep[i]) continue;
            for (uint32_t c = 0; c < w; c++) put_slot(b, s, &slots[i * w + c], body.r1 + out, body.c1 + c);
            out++;
        }
        for (; out < h; out++)
            for (uint32_t c = 0; c < w; c++) {
                ns_clear_contents(b, s, body.r1 + out, body.c1 + c);
                ns_set_cell_style(s, body.r1 + out, body.c1 + c, 0);
            }
        for (size_t i = 0; i < (size_t)h * w; i++) free(slots[i].formula);
        free(slots);
        ns_arena_free(&arena);
    }
    free(keep);
    return removed;
}

bool ns_text_to_columns(NsBook *b, NsSheet *s, NsRect r, const char *delims, bool consecutive, char qualifier, const int *widths,
                        size_t nwidths, char *err, size_t errlen)
{
    ns_recalc(b, true);
    for (uint32_t row = r.r1; row <= r.r2; row++) {
        NsValue v = ns_sheet_value(s, row, r.c1);
        if (v.t != NV_STR) continue;
        char *text = ns_strndup(v.s->s, v.s->len);
        size_t len = strlen(text);
        uint32_t col = r.c1;
        if (nwidths) {
            size_t pos = 0;
            for (size_t k = 0; k <= nwidths && pos < len; k++) {
                size_t w = k < nwidths ? (size_t)widths[k] : len - pos;
                size_t start = ns_utf8_offset(text, len, 0) + pos;
                size_t end = start + ns_utf8_offset(text + start, len - start, w);
                char *piece = ns_strndup(text + start, end - start);
                char e2[100];
                size_t pl = strlen(piece);
                while (pl && piece[pl - 1] == ' ') piece[--pl] = 0;
                const char *p = piece;
                while (*p == ' ') p++;
                if (!ns_set_input(b, s, row, col, p, strlen(p), true, e2, sizeof e2)) {
                    NsArena a = {0};
                    ns_set_value(b, s, row, col, nv_cstr(&a, p));
                    ns_arena_free(&a);
                }
                free(piece);
                pos = end;
                col++;
            }
        } else {
            NsBuf field = {0};
            size_t i = 0;
            bool inq = false;
            while (i <= len) {
                char ch = i < len ? text[i] : 0;
                if (qualifier && ch == qualifier) { inq = !inq; i++; continue; }
                bool is_delim = !inq && ch && strchr(delims, ch);
                if (i == len || is_delim) {
                    if (!(is_delim && consecutive && field.len == 0 && i > 0 && strchr(delims, text[i - 1]))) {
                        if (col >= NS_MAX_COLS) { free(text); nsb_free(&field); snprintf(err, errlen, "too many columns"); return false; }
                        char e2[100];
                        const char *p = nsb_cstr(&field);
                        if (!field.len) ns_clear_contents(b, s, row, col);
                        else if (!ns_set_input(b, s, row, col, p, field.len, true, e2, sizeof e2)) {
                            NsArena a = {0};
                            ns_set_value(b, s, row, col, nv_str(&a, p, field.len));
                            ns_arena_free(&a);
                        }
                        col++;
                    }
                    nsb_clear(&field);
                    i++;
                    continue;
                }
                nsb_putc(&field, ch);
                i++;
            }
            nsb_free(&field);
        }
        free(text);
    }
    return true;
}

/* ===================================================================== */
/* AutoFill                                                               */
/* ===================================================================== */

static const char *const months_full[12] = {"January", "February", "March", "April", "May", "June", "July", "August", "September", "October", "November", "December"};
static const char *const months_abbr[12] = {"Jan", "Feb", "Mar", "Apr", "May", "Jun", "Jul", "Aug", "Sep", "Oct", "Nov", "Dec"};
static const char *const days_full[7] = {"Sunday", "Monday", "Tuesday", "Wednesday", "Thursday", "Friday", "Saturday"};
static const char *const days_abbr[7] = {"Sun", "Mon", "Tue", "Wed", "Thu", "Fri", "Sat"};

static int list_index(NsValue v, const char *const *list, int n)
{
    if (v.t != NV_STR) return -1;
    for (int i = 0; i < n; i++)
        if (ns_strcasecmp_n(v.s->s, v.s->len, list[i], strlen(list[i])) == 0) return i;
    return -1;
}

/* Matches "<prefix><integer><suffix>" with a trailing or leading number. */
static bool split_number(NsValue v, char *prefix, size_t pcap, long *num, char *suffix, size_t scap, int *width)
{
    if (v.t != NV_STR || !v.s->len) return false;
    const char *s = v.s->s;
    size_t len = v.s->len;
    size_t e = len;
    while (e > 0 && !isdigit((unsigned char)s[e - 1])) e--;
    if (e == 0) return false;
    size_t st = e;
    while (st > 0 && isdigit((unsigned char)s[st - 1])) st--;
    if (e - st > 9) return false;
    snprintf(prefix, pcap, "%.*s", (int)st, s);
    snprintf(suffix, scap, "%.*s", (int)(len - e), s + e);
    *num = strtol(s + st, NULL, 10);
    *width = (s[st] == '0' && e - st > 1) ? (int)(e - st) : 0;
    return true;
}

typedef struct {
    NsValue  vals[64];
    char    *formula[64];
    uint32_t style[64];
    uint32_t r[64], c[64];
    int      n;
} Line;

static void fill_line(NsBook *b, NsSheet *s, Line *ln, const uint32_t *tr, const uint32_t *tc, int count, bool copy_only, bool backward)
{
    NsArena arena = {0};
    int n = ln->n;
    if (n <= 0) return;
    bool all_num = true, any_formula = false;
    for (int i = 0; i < n; i++) {
        if (ln->vals[i].t != NV_NUM) all_num = false;
        if (ln->formula[i]) any_formula = true;
    }
    double slope = 0, icpt = 0;
    if (all_num && !any_formula) {
        if (n == 1) { slope = copy_only ? 0 : 0; icpt = ln->vals[0].n; }
        else {
            double sx = 0, sy = 0, sxx = 0, sxy = 0;
            for (int i = 0; i < n; i++) { sx += i; sy += ln->vals[i].n; sxx += (double)i * i; sxy += i * ln->vals[i].n; }
            slope = (n * sxy - sx * sy) / (n * sxx - sx * sx);
            icpt = (sy - slope * sx) / n;
        }
        if (copy_only) slope = 0;
    }
    /* Date cells with one source step by a day. */
    bool date_single = false;
    if (all_num && n == 1 && !copy_only) {
        const char *code = ns_numfmt_code(b, ns_style_get(b, ln->style[0])->numfmt);
        if (ns_numfmt_is_date(code)) { date_single = true; slope = 1; }
    }
    for (int k = 0; k < count; k++) {
        int src = k % n;
        int step = k / n + 1; /* how many cycles past the source */
        uint32_t r = tr[k], c = tc[k];
        if (ln->formula[src]) {
            char *t = ns_formula_shift_text(b, s, ln->r[src], ln->c[src], ln->formula[src], (int64_t)r - ln->r[src], (int64_t)c - ln->c[src]);
            char err[100];
            if (!ns_set_formula(b, s, r, c, t, strlen(t), err, sizeof err)) ns_set_value(b, s, r, c, nv_err(NE_REF));
            free(t);
        } else if (all_num && (n > 1 || date_single) && !copy_only) {
            double idx = backward ? -(k + 1) : n + k;
            ns_set_value(b, s, r, c, nv_num(icpt + slope * idx));
        } else {
            NsValue v = ln->vals[src];
            int mi;
            char prefix[256], suffix[256];
            long num;
            int width;
            if (!copy_only && (mi = list_index(v, months_full, 12)) >= 0) {
                int idx = ((mi + (backward ? -step * 1 : step * 1) * (n == 1 ? 1 : n)) % 12 + 12) % 12;
                if (n > 1) idx = ((list_index(ln->vals[src], months_full, 12) + (backward ? -1 : 1) * step * n) % 12 + 12) % 12;
                ns_set_value(b, s, r, c, nv_cstr(&arena, months_full[idx]));
            } else if (!copy_only && (mi = list_index(v, months_abbr, 12)) >= 0) {
                int idx = ((mi + (backward ? -1 : 1) * step * n) % 12 + 12) % 12;
                ns_set_value(b, s, r, c, nv_cstr(&arena, months_abbr[idx]));
            } else if (!copy_only && (mi = list_index(v, days_full, 7)) >= 0) {
                int idx = ((mi + (backward ? -1 : 1) * step * n) % 7 + 7) % 7;
                ns_set_value(b, s, r, c, nv_cstr(&arena, days_full[idx]));
            } else if (!copy_only && (mi = list_index(v, days_abbr, 7)) >= 0) {
                int idx = ((mi + (backward ? -1 : 1) * step * n) % 7 + 7) % 7;
                ns_set_value(b, s, r, c, nv_cstr(&arena, days_abbr[idx]));
            } else if (!copy_only && split_number(v, prefix, sizeof prefix, &num, suffix, sizeof suffix, &width)) {
                long next = num + (backward ? -1 : 1) * step * (n == 1 ? 1 : n);
                if (next < 0) next = -next;
                char buf[600];
                snprintf(buf, sizeof buf, "%s%0*ld%s", prefix, width, next, suffix);
                ns_set_value(b, s, r, c, nv_cstr(&arena, buf));
            } else if (v.t == NV_BLANK) {
                ns_clear_contents(b, s, r, c);
            } else {
                ns_set_value(b, s, r, c, v);
            }
        }
        ns_set_cell_style(s, r, c, ln->style[src]);
    }
    ns_arena_free(&arena);
}

void ns_autofill(NsBook *b, NsSheet *s, NsRect src, NsRect dst, bool copy_only)
{
    ns_recalc(b, true);
    bool vertical = dst.c1 == src.c1 && dst.c2 == src.c2;
    bool backward = vertical ? dst.r1 < src.r1 : dst.c1 < src.c1;
    NsArena arena = {0};
    uint32_t lines = vertical ? src.c2 - src.c1 + 1 : src.r2 - src.r1 + 1;
    for (uint32_t L = 0; L < lines; L++) {
        Line ln;
        memset(&ln, 0, sizeof ln);
        uint32_t len = vertical ? src.r2 - src.r1 + 1 : src.c2 - src.c1 + 1;
        if (len > 64) len = 64;
        for (uint32_t i = 0; i < len; i++) {
            uint32_t idx = backward ? len - 1 - i : i;
            uint32_t r = vertical ? src.r1 + idx : src.r1 + L, c = vertical ? src.c1 + L : src.c1 + idx;
            NsCell *cell = ns_cell_get(s, r, c);
            ln.r[i] = r;
            ln.c[i] = c;
            ln.style[i] = ns_cell_style(s, r, c);
            if (cell && cell->f) ln.formula[i] = ns_strdup(cell->f->text);
            else ln.vals[i] = nv_copy_to(&arena, cell ? cell->v : nv_blank());
        }
        ln.n = (int)len;
        if (backward) {
            /* Values were gathered nearest-first; the series runs away from them. */
            for (int i = 0; i < ln.n / 2; i++) {
                Line t = ln;
                (void)t;
            }
        }
        uint32_t total;
        uint32_t *tr, *tc;
        if (vertical) {
            total = backward ? src.r1 - dst.r1 : dst.r2 - src.r2;
            tr = ns_alloc(sizeof(uint32_t) * (total ? total : 1));
            tc = ns_alloc(sizeof(uint32_t) * (total ? total : 1));
            for (uint32_t k = 0; k < total; k++) {
                tr[k] = backward ? src.r1 - 1 - k : src.r2 + 1 + k;
                tc[k] = src.c1 + L;
            }
        } else {
            total = backward ? src.c1 - dst.c1 : dst.c2 - src.c2;
            tr = ns_alloc(sizeof(uint32_t) * (total ? total : 1));
            tc = ns_alloc(sizeof(uint32_t) * (total ? total : 1));
            for (uint32_t k = 0; k < total; k++) {
                tr[k] = src.r1 + L;
                tc[k] = backward ? src.c1 - 1 - k : src.c2 + 1 + k;
            }
        }
        if (backward && ln.n > 1 && !ln.formula[0]) {
            /* Gathered nearest-first; restore natural order for the trend. */
            for (int i = 0; i < ln.n / 2; i++) {
                NsValue tv = ln.vals[i]; ln.vals[i] = ln.vals[ln.n - 1 - i]; ln.vals[ln.n - 1 - i] = tv;
            }
        }
        fill_line(b, s, &ln, tr, tc, (int)total, copy_only, backward);
        for (int i = 0; i < ln.n; i++) free(ln.formula[i]);
        free(tr);
        free(tc);
    }
    ns_arena_free(&arena);
}

void ns_fill_series(NsBook *b, NsSheet *s, NsRect r, bool rows, int type, double step, double stop, bool has_stop, int date_unit)
{
    uint32_t lines = rows ? r.r2 - r.r1 + 1 : r.c2 - r.c1 + 1;
    uint32_t len = rows ? r.c2 - r.c1 + 1 : r.r2 - r.r1 + 1;
    for (uint32_t L = 0; L < lines; L++) {
        uint32_t r0 = rows ? r.r1 + L : r.r1, c0 = rows ? r.c1 : r.c1 + L;
        NsValue start = ns_sheet_value(s, r0, c0);
        if (start.t != NV_NUM) continue;
        double v = start.n;
        for (uint32_t k = 1; k < len; k++) {
            if (type == 0) v += step;
            else if (type == 1) v *= step;
            else {
                int y, m, d;
                ns_serial_to_ymd(v, &y, &m, &d);
                if (date_unit == 0) v += step;
                else if (date_unit == 1) {
                    double left = step;
                    while (left > 0) { v += 1; if (ns_weekday(v) != 0 && ns_weekday(v) != 6) left--; }
                } else if (date_unit == 2) v = ns_date_serial(y, m + (long)step, d);
                else v = ns_date_serial(y + (long)step, m, d);
            }
            if (has_stop && ((step >= 0 && v > stop) || (step < 0 && v < stop))) break;
            uint32_t rr = rows ? r0 : r0 + k, cc = rows ? c0 + k : c0;
            ns_set_value(b, s, rr, cc, nv_num(v));
            ns_set_cell_style(s, rr, cc, ns_cell_style(s, r0, c0));
        }
    }
}

/* ===================================================================== */
/* Flash fill                                                             */
/* ===================================================================== */

/* A program is a list of parts. Each part is a literal or a token taken
 * from one source column: tokens are maximal runs of letters/digits, picked
 * by index from the start or the end, with a case transform and optionally
 * only the first character. */
typedef struct {
    int  kind;      /* 0 literal, 1 token, 2 whole column */
    char lit[64];
    int  col;       /* source column offset */
    int  index;     /* token index; negative counts from the end */
    int  casing;    /* 0 as is, 1 upper, 2 lower, 3 proper */
    bool first;     /* first character only */
} Part;

typedef struct {
    Part   parts[16];
    int    n;
} Prog;

typedef struct {
    char  *s[16];
    size_t start[16][32], len[16][32];
    int    ntok[16];
    int    ncols;
} Inputs;

static void tokenize(const char *s, size_t *start, size_t *len, int *n)
{
    *n = 0;
    size_t L = strlen(s), i = 0;
    while (i < L && *n < 32) {
        while (i < L && !(isalnum((unsigned char)s[i]) || (unsigned char)s[i] >= 0x80)) i++;
        if (i >= L) break;
        size_t st = i;
        while (i < L && (isalnum((unsigned char)s[i]) || (unsigned char)s[i] >= 0x80)) i++;
        start[*n] = st;
        len[*n] = i - st;
        (*n)++;
    }
}

static void apply_case(const char *s, size_t n, int casing, NsBuf *out)
{
    size_t i = 0;
    bool first = true;
    while (i < n) {
        uint32_t cp = ns_utf8_next(s, n, &i);
        if (casing == 1) cp = ns_cp_upper(cp);
        else if (casing == 2) cp = ns_cp_lower(cp);
        else if (casing == 3) cp = first ? ns_cp_upper(cp) : ns_cp_lower(cp);
        first = false;
        nsb_put_utf8(out, cp);
    }
}

static bool part_text(const Inputs *in, const Part *p, NsBuf *out)
{
    if (p->kind == 0) { nsb_puts(out, p->lit); return true; }
    if (p->col >= in->ncols) return false;
    const char *s = in->s[p->col];
    if (p->kind == 2) { apply_case(s, strlen(s), p->casing, out); return true; }
    int nt = in->ntok[p->col];
    int idx = p->index >= 0 ? p->index : nt + p->index;
    if (idx < 0 || idx >= nt) return false;
    size_t st = in->start[p->col][idx], ln = in->len[p->col][idx];
    if (p->first) {
        size_t k = 0;
        ns_utf8_next(s + st, ln, &k);
        ln = k;
    }
    apply_case(s + st, ln, p->casing, out);
    return true;
}

static bool run_prog(const Inputs *in, const Prog *pg, NsBuf *out)
{
    nsb_clear(out);
    for (int i = 0; i < pg->n; i++)
        if (!part_text(in, &pg->parts[i], out)) return false;
    return true;
}

/* Greedy decomposition of target into parts; from_end selects how token
 * indexes are recorded. */
static bool learn(const Inputs *in, const char *target, bool from_end, Prog *pg)
{
    pg->n = 0;
    size_t tl = strlen(target), p = 0;
    NsBuf tmp = {0};
    while (p < tl && pg->n < 16) {
        Part best = {0};
        size_t best_len = 0;
        for (int c = 0; c < in->ncols; c++) {
            for (int t = 0; t < in->ntok[c]; t++) {
                for (int casing = 0; casing < 4; casing++) {
                    for (int first = 0; first < 2; first++) {
                        Part cand = {1, "", c, from_end ? t - in->ntok[c] : t, casing, first == 1};
                        nsb_clear(&tmp);
                        part_text(in, &cand, &tmp);
                        if (tmp.len > best_len && p + tmp.len <= tl && memcmp(target + p, tmp.data, tmp.len) == 0) {
                            best = cand;
                            best_len = tmp.len;
                        }
                    }
                }
            }
        }
        if (best_len) {
            pg->parts[pg->n++] = best;
            p += best_len;
            continue;
        }
        /* Literal character, merged with a preceding literal. */
        size_t k = p;
        uint32_t cp = ns_utf8_next(target, tl, &k);
        (void)cp;
        if (pg->n && pg->parts[pg->n - 1].kind == 0 && strlen(pg->parts[pg->n - 1].lit) + (k - p) < 63) {
            strncat(pg->parts[pg->n - 1].lit, target + p, k - p);
        } else {
            Part lit = {0};
            memcpy(lit.lit, target + p, NS_MIN(k - p, sizeof lit.lit - 1));
            pg->parts[pg->n++] = lit;
        }
        p = k;
    }
    nsb_free(&tmp);
    return p >= tl;
}

bool ns_flash_fill(NsBook *b, NsSheet *s, uint32_t row, uint32_t col, size_t *filled, char *err, size_t errlen)
{
    *filled = 0;
    if (col == 0) { snprintf(err, errlen, "Flash Fill needs data in the columns to the left"); return false; }
    ns_recalc(b, true);
    /* Source columns: contiguous non-empty columns immediately to the left. */
    int ncols = 0;
    while (ncols < 16 && (int)col - 1 - ncols >= 0) {
        uint32_t c = col - 1 - (uint32_t)ncols;
        if (ns_sheet_value(s, row, c).t == NV_BLANK) break;
        ncols++;
    }
    if (!ncols) { snprintf(err, errlen, "Flash Fill needs data next to the selected cell"); return false; }
    uint32_t c0 = col - (uint32_t)ncols;
    /* Data rows: contiguous block around row with data in the first source column. */
    uint32_t top = row, bot = row;
    while (top > 0 && ns_sheet_value(s, top - 1, c0).t != NV_BLANK) top--;
    while (bot + 1 < NS_MAX_ROWS && ns_sheet_value(s, bot + 1, c0).t != NV_BLANK) bot++;
    /* Skip a header row whose target cell is text unlike the examples? Use
     * the rows that have examples. */
    Prog progs[2];
    bool ok[2] = {true, true};
    int nexamples = 0;
    NsBuf out = {0};
    for (uint32_t r = top; r <= bot; r++) {
        NsValue t = ns_sheet_value(s, r, col);
        if (t.t == NV_BLANK) continue;
        char *target = ns_cell_display(b, s, r, col, NULL);
        Inputs in;
        memset(&in, 0, sizeof in);
        in.ncols = ncols;
        for (int k = 0; k < ncols; k++) {
            in.s[k] = ns_cell_display(b, s, r, c0 + (uint32_t)k, NULL);
            tokenize(in.s[k], in.start[k], in.len[k], &in.ntok[k]);
        }
        for (int h = 0; h < 2; h++) {
            if (!ok[h]) continue;
            if (nexamples == 0) {
                ok[h] = learn(&in, target, h == 1, &progs[h]);
            } else {
                ok[h] = run_prog(&in, &progs[h], &out) && strcmp(nsb_cstr(&out), target) == 0;
            }
        }
        nexamples++;
        for (int k = 0; k < ncols; k++) free(in.s[k]);
        free(target);
    }
    if (!nexamples) { nsb_free(&out); snprintf(err, errlen, "type an example of the result first"); return false; }
    int pick = ok[0] ? 0 : (ok[1] ? 1 : -1);
    if (pick < 0) { nsb_free(&out); snprintf(err, errlen, "the examples do not follow one pattern; add another example"); return false; }
    for (uint32_t r = top; r <= bot; r++) {
        if (ns_sheet_value(s, r, col).t != NV_BLANK) continue;
        Inputs in;
        memset(&in, 0, sizeof in);
        in.ncols = ncols;
        for (int k = 0; k < ncols; k++) {
            in.s[k] = ns_cell_display(b, s, r, c0 + (uint32_t)k, NULL);
            tokenize(in.s[k], in.start[k], in.len[k], &in.ntok[k]);
        }
        if (run_prog(&in, &progs[pick], &out) && out.len) {
            NsArena a = {0};
            ns_set_value(b, s, r, col, nv_str(&a, out.data, out.len));
            ns_arena_free(&a);
            (*filled)++;
        }
        for (int k = 0; k < ncols; k++) free(in.s[k]);
    }
    nsb_free(&out);
    return true;
}

/* ===================================================================== */
/* Find and replace                                                       */
/* ===================================================================== */

static bool text_matches(const NsFind *f, const char *s, size_t len, size_t *pos)
{
    size_t ql = strlen(f->query);
    bool wild = strpbrk(f->query, "*?~") != NULL;
    if (f->entire) {
        if (wild) return ns_wildcard_match(f->query, ql, s, len);
        if (f->match_case) return len == ql && memcmp(s, f->query, ql) == 0;
        return ns_strcasecmp_n(s, len, f->query, ql) == 0;
    }
    if (wild && !f->match_case) {
        long p = ns_wildcard_find(f->query, ql, s, len, 0);
        if (pos) *pos = p < 0 ? 0 : (size_t)p;
        return p >= 0;
    }
    for (size_t i = 0; i + ql <= len; i++) {
        bool m = f->match_case ? memcmp(s + i, f->query, ql) == 0 : ns_strcasecmp_n(s + i, ql, f->query, ql) == 0;
        if (m) { if (pos) *pos = i; return true; }
    }
    return false;
}

static void find_in_sheet(NsBook *b, NsSheet *s, const NsFind *f, NsJson *out, size_t limit)
{
    ns_recalc(b, true);
    int64_t mr, mc;
    ns_sheet_used(s, &mr, &mc);
    for (int64_t outer = 0; outer <= (f->by_cols ? mc : mr) && out->count < limit; outer++)
        for (int64_t inner = 0; inner <= (f->by_cols ? mr : mc) && out->count < limit; inner++) {
            uint32_t r = (uint32_t)(f->by_cols ? inner : outer), c = (uint32_t)(f->by_cols ? outer : inner);
            char *text = f->in_formulas ? ns_cell_input(b, s, r, c) : ns_cell_display(b, s, r, c, NULL);
            if (text[0] && text_matches(f, text, strlen(text), NULL)) {
                NsJson *m = nj_obj();
                nj_set(m, "sheet", nj_num(s->id));
                nj_set(m, "sheetName", nj_str(s->name));
                nj_set(m, "r", nj_num(r));
                nj_set(m, "c", nj_num(c));
                nj_set(m, "text", nj_str(text));
                nj_push(out, m);
            }
            free(text);
        }
}

NsJson *ns_find_all(NsBook *b, NsSheet *s, const NsFind *f, size_t limit)
{
    NsJson *out = nj_arr();
    if (!f->query || !*f->query) return out;
    if (f->scope == 1) {
        for (size_t i = 0; i < b->nsheets; i++) find_in_sheet(b, b->sheets[i], f, out, limit);
    } else {
        find_in_sheet(b, s, f, out, limit);
    }
    return out;
}

size_t ns_replace_all(NsBook *b, NsSheet *s, const NsFind *f, const char *replacement)
{
    size_t count = 0;
    size_t ql = strlen(f->query);
    if (!ql) return 0;
    for (size_t si = 0; si < b->nsheets; si++) {
        NsSheet *sh = b->sheets[si];
        if (f->scope == 0 && sh != s) continue;
        int64_t mr, mc;
        ns_sheet_used(sh, &mr, &mc);
        for (int64_t r = 0; r <= mr; r++)
            for (int64_t c = 0; c <= mc; c++) {
                char *in = ns_cell_input(b, sh, (uint32_t)r, (uint32_t)c);
                if (!in[0]) { free(in); continue; }
                NsBuf out = {0};
                size_t len = strlen(in), i = 0;
                bool changed = false;
                if (f->entire) {
                    if (text_matches(f, in, len, NULL)) { nsb_puts(&out, replacement); changed = true; }
                } else {
                    while (i < len) {
                        bool m = i + ql <= len && (f->match_case ? memcmp(in + i, f->query, ql) == 0 : ns_strcasecmp_n(in + i, ql, f->query, ql) == 0);
                        if (m) { nsb_puts(&out, replacement); i += ql; changed = true; count++; }
                        else nsb_putc(&out, in[i++]);
                    }
                }
                if (changed) {
                    if (f->entire) count++;
                    char err[200];
                    const char *t = nsb_cstr(&out);
                    if (!ns_set_input(b, sh, (uint32_t)r, (uint32_t)c, t, out.len, false, err, sizeof err)) {
                        NsArena a = {0};
                        ns_set_value(b, sh, (uint32_t)r, (uint32_t)c, nv_str(&a, t, out.len));
                        ns_arena_free(&a);
                    }
                }
                nsb_free(&out);
                free(in);
            }
    }
    return count;
}

/* ===================================================================== */
/* Subtotals, outline and consolidation                                   */
/* ===================================================================== */

static const char *subtotal_label(int fn)
{
    switch (fn) {
    case 1: return "Average";
    case 2: return "Count";
    case 3: return "Count";
    case 4: return "Max";
    case 5: return "Min";
    case 6: return "Product";
    case 7: return "StdDev";
    case 8: return "StdDevp";
    case 10: return "Var";
    case 11: return "Varp";
    default: return "Total";
    }
}

static bool row_is_subtotal(NsSheet *s, uint32_t r, NsRect range)
{
    for (uint32_t c = range.c1; c <= range.c2; c++) {
        NsCell *cell = ns_cell_get(s, r, c);
        if (cell && cell->f && !strncmp(cell->f->text, "SUBTOTAL(", 9)) return true;
    }
    return false;
}

bool ns_subtotal(NsBook *b, NsSheet *s, NsRect r, uint32_t group_col, int fn, const uint32_t *cols, size_t ncols, bool replace,
                 bool below, char *err, size_t errlen)
{
    (void)below;
    if (r.r2 <= r.r1) { snprintf(err, errlen, "select a list with a header row and data"); return false; }
    if (replace) {
        for (uint32_t row = r.r2; row > r.r1; row--) {
            if (row_is_subtotal(s, row, r)) {
                ns_delete_rows(b, s, row, 1);
                r.r2--;
            }
        }
        for (uint32_t row = r.r1; row <= r.r2 + 1 && row < s->nrowdim; row++) s->rowdim[row].level = 0;
    }
    ns_recalc(b, true);
    char label_fmt[32];
    snprintf(label_fmt, sizeof label_fmt, "%s", subtotal_label(fn));
    /* Walk from the bottom so inserted rows do not move unprocessed data. */
    uint32_t group_end = r.r2;
    uint32_t data_top = r.r1 + 1;
    uint32_t grand_end = r.r2;
    NsArena arena = {0};
    typedef struct { uint32_t a, z; } Grp;
    Grp *groups = NULL;
    size_t ng = 0, cg = 0;
    for (uint32_t row = r.r2; row >= data_top; row--) {
        NsValue v = ns_sheet_value(s, row, group_col);
        NsValue prev = row > data_top ? ns_sheet_value(s, row - 1, group_col) : nv_err(NE_NA);
        bool boundary = row == data_top || prev.t != v.t || nv_compare(prev, v) != 0;
        if (boundary) {
            Grp g = {row, group_end};
            NS_PUSH(groups, ng, cg, g);
            group_end = row - 1;
        }
        if (row == 0) break;
    }
    /* groups are bottom-up */
    uint32_t inserted = 0;
    for (size_t gi = 0; gi < ng; gi++) {
        Grp g = groups[gi];
        ns_insert_rows(b, s, g.z + 1, 1);
        inserted++;
        NsValue key = ns_sheet_value(s, g.a, group_col);
        char *kd = ns_value_display(b, key, ns_cell_style(s, g.a, group_col), NULL);
        NsBuf label = {0};
        nsb_printf(&label, "%s %s", kd, label_fmt);
        free(kd);
        ns_set_value(b, s, g.z + 1, group_col, nv_str(&arena, label.data, label.len));
        nsb_free(&label);
        for (size_t k = 0; k < ncols; k++) {
            NsArea area = {s->id, g.a, cols[k], g.z, cols[k]};
            char *ref = ns_area_to_text(b, &area, false, false);
            char f[128];
            snprintf(f, sizeof f, "SUBTOTAL(%d,%s)", fn, ref);
            free(ref);
            char e2[100];
            ns_set_formula(b, s, g.z + 1, cols[k], f, strlen(f), e2, sizeof e2);
        }
        NsStyle st = *ns_style_get(b, ns_cell_style(s, g.z + 1, group_col));
        st.bold = 1;
        uint32_t bold = ns_style_intern(b, &st);
        ns_set_cell_style(s, g.z + 1, group_col, bold);
        for (uint32_t row = g.a; row <= g.z; row++) {
            NsDim *d = ns_row_dim(s, row, true);
            if (d) d->level = 2;
        }
        NsDim *d = ns_row_dim(s, g.z + 1, true);
        if (d) d->level = 1;
    }
    grand_end += inserted;
    ns_insert_rows(b, s, grand_end + 1, 1);
    ns_set_value(b, s, grand_end + 1, group_col, nv_cstr(&arena, fn == 9 ? "Grand Total" : "Grand Total"));
    for (size_t k = 0; k < ncols; k++) {
        NsArea area = {s->id, data_top, cols[k], grand_end, cols[k]};
        char *ref = ns_area_to_text(b, &area, false, false);
        char f[128];
        snprintf(f, sizeof f, "SUBTOTAL(%d,%s)", fn, ref);
        free(ref);
        char e2[100];
        ns_set_formula(b, s, grand_end + 1, cols[k], f, strlen(f), e2, sizeof e2);
    }
    NsStyle st = *ns_style_get(b, ns_cell_style(s, grand_end + 1, group_col));
    st.bold = 1;
    ns_set_cell_style(s, grand_end + 1, group_col, ns_style_intern(b, &st));
    free(groups);
    ns_arena_free(&arena);
    return true;
}

void ns_group(NsSheet *s, bool rows, uint32_t a, uint32_t z, int delta)
{
    for (uint32_t i = a; i <= z; i++) {
        NsDim *d = rows ? ns_row_dim(s, i, true) : ns_col_dim(s, i, true);
        if (!d) break;
        int lv = (int)d->level + delta;
        if (lv < 0) lv = 0;
        if (lv > 7) lv = 7;
        d->level = (uint8_t)lv;
        if (lv == 0) d->hidden = 0;
    }
    s->book->version++;
}

void ns_outline_show_level(NsSheet *s, bool rows, int level)
{
    uint32_t n = rows ? s->nrowdim : s->ncoldim;
    NsDim *arr = rows ? s->rowdim : s->coldim;
    for (uint32_t i = 0; i < n; i++)
        if (arr[i].level) arr[i].hidden = arr[i].level >= level;
    s->book->version++;
}

bool ns_consolidate(NsBook *b, NsSheet *dst, uint32_t r0, uint32_t c0, char **refs, size_t nrefs, int fn, bool top, bool left,
                    char *err, size_t errlen)
{
    ns_recalc(b, true);
    /* Labels collected in first-seen order. */
    NsJson *rowlab = nj_arr(), *collab = nj_arr();
    typedef struct { size_t r, c; double sum, prod, count, min, max, sq; } Acc;
    Acc *acc = NULL;
    size_t nacc = 0, cacc = 0;
    size_t maxr = 0, maxc = 0;
    for (size_t i = 0; i < nrefs; i++) {
        NsArea a;
        NsSheet *home = dst;
        if (!ns_parse_area(b, home, refs[i], strlen(refs[i]), &a)) {
            snprintf(err, errlen, "\"%s\" is not a reference", refs[i]);
            nj_free(rowlab);
            nj_free(collab);
            free(acc);
            return false;
        }
        NsSheet *s = ns_book_sheet_by_id(b, a.sheet_id);
        a = clip_used(s, a);
        uint32_t dr0 = a.r1 + (top ? 1 : 0), dc0 = a.c1 + (left ? 1 : 0);
        for (uint32_t r = dr0; r <= a.r2; r++) {
            for (uint32_t c = dc0; c <= a.c2; c++) {
                NsValue v = ns_sheet_value(s, r, c);
                if (v.t != NV_NUM && fn != 2) continue;
                size_t ri = r - dr0, ci = c - dc0;
                if (left) {
                    char *lab = ns_cell_display(b, s, r, a.c1, NULL);
                    size_t k;
                    for (k = 0; k < rowlab->count; k++) if (!ns_stricmp(nj_as_str(rowlab->items[k], ""), lab)) break;
                    if (k == rowlab->count) nj_push(rowlab, nj_str(lab));
                    free(lab);
                    ri = k;
                }
                if (top) {
                    char *lab = ns_cell_display(b, s, a.r1, c, NULL);
                    size_t k;
                    for (k = 0; k < collab->count; k++) if (!ns_stricmp(nj_as_str(collab->items[k], ""), lab)) break;
                    if (k == collab->count) nj_push(collab, nj_str(lab));
                    free(lab);
                    ci = k;
                }
                size_t k;
                for (k = 0; k < nacc; k++) if (acc[k].r == ri && acc[k].c == ci) break;
                if (k == nacc) {
                    Acc z = {ri, ci, 0, 1, 0, INFINITY, -INFINITY, 0};
                    NS_PUSH(acc, nacc, cacc, z);
                }
                if (v.t == NV_NUM) {
                    acc[k].sum += v.n;
                    acc[k].prod *= v.n;
                    acc[k].sq += v.n * v.n;
                    if (v.n < acc[k].min) acc[k].min = v.n;
                    if (v.n > acc[k].max) acc[k].max = v.n;
                }
                if (v.t != NV_BLANK) acc[k].count++;
                if (ri + 1 > maxr) maxr = ri + 1;
                if (ci + 1 > maxc) maxc = ci + 1;
            }
        }
    }
    NsArena arena = {0};
    uint32_t ro = r0 + (top ? 1 : 0), co = c0 + (left ? 1 : 0);
    for (size_t k = 0; top && k < collab->count; k++) ns_set_value(b, dst, r0, co + (uint32_t)k, nv_cstr(&arena, nj_as_str(collab->items[k], "")));
    for (size_t k = 0; left && k < rowlab->count; k++) ns_set_value(b, dst, ro + (uint32_t)k, c0, nv_cstr(&arena, nj_as_str(rowlab->items[k], "")));
    for (size_t k = 0; k < nacc; k++) {
        Acc *x = &acc[k];
        double v;
        switch (fn) {
        case 1: v = x->count ? x->sum / x->count : 0; break;
        case 2: v = x->count; break;
        case 4: v = x->max; break;
        case 5: v = x->min; break;
        case 6: v = x->prod; break;
        case 7: v = x->count > 1 ? sqrt((x->sq - x->sum * x->sum / x->count) / (x->count - 1)) : 0; break;
        case 10: v = x->count > 1 ? (x->sq - x->sum * x->sum / x->count) / (x->count - 1) : 0; break;
        default: v = x->sum; break;
        }
        ns_set_value(b, dst, ro + (uint32_t)x->r, co + (uint32_t)x->c, isfinite(v) ? nv_num(v) : nv_err(NE_DIV0));
    }
    (void)maxr;
    (void)maxc;
    ns_arena_free(&arena);
    nj_free(rowlab);
    nj_free(collab);
    free(acc);
    return true;
}

/* ===================================================================== */
/* What-if: Goal Seek and data tables                                     */
/* ===================================================================== */

static bool sample(NsBook *b, NsSheet *bs, uint32_t br, uint32_t bc, double x, NsSheet *ss, uint32_t sr, uint32_t sc, double *y)
{
    ns_set_value(b, bs, br, bc, nv_num(x));
    ns_recalc(b, true);
    NsValue v = ns_sheet_value(ss, sr, sc);
    if (v.t != NV_NUM) return false;
    *y = v.n;
    return true;
}

bool ns_goal_seek(NsBook *b, NsSheet *ss, uint32_t sr, uint32_t sc, double target, NsSheet *bs, uint32_t br, uint32_t bc,
                  double *found, char *err, size_t errlen)
{
    NsCell *set = ns_cell_get(ss, sr, sc);
    if (!set || !set->f) { snprintf(err, errlen, "the cell to set must contain a formula"); return false; }
    NsCell *by = ns_cell_get(bs, br, bc);
    if (by && by->f) { snprintf(err, errlen, "the changing cell must contain a value, not a formula"); return false; }
    NsValue orig = ns_sheet_value(bs, br, bc);
    double x0 = orig.t == NV_NUM ? orig.n : 0, y0;
    if (!sample(b, bs, br, bc, x0, ss, sr, sc, &y0)) { snprintf(err, errlen, "the formula does not return a number"); return false; }
    double x1 = x0 == 0 ? 1 : x0 * 1.01, y1;
    double tol = 1e-9 * fmax(1, fabs(target));
    for (int it = 0; it < 200; it++) {
        if (!sample(b, bs, br, bc, x1, ss, sr, sc, &y1)) break;
        if (fabs(y1 - target) <= tol) { *found = x1; return true; }
        if (y1 == y0) {
            x1 = x1 * 2 + 1;
            continue;
        }
        double x2 = x1 - (y1 - target) * (x1 - x0) / (y1 - y0);
        if (!isfinite(x2)) break;
        x0 = x1;
        y0 = y1;
        x1 = x2;
    }
    /* Leave the best value found; report failure. */
    ns_set_value(b, bs, br, bc, orig.t == NV_NUM ? orig : nv_blank());
    ns_recalc(b, true);
    snprintf(err, errlen, "Goal Seek did not find a solution");
    return false;
}

bool ns_data_table(NsBook *b, NsSheet *s, NsRect r, const char *row_input, const char *col_input, char *err, size_t errlen)
{
    NsArea ri = {0}, ci = {0};
    bool has_row = row_input && *row_input, has_col = col_input && *col_input;
    if (!has_row && !has_col) { snprintf(err, errlen, "enter a row or column input cell"); return false; }
    if (has_row && !ns_parse_area(b, s, row_input, strlen(row_input), &ri)) { snprintf(err, errlen, "row input cell is not a reference"); return false; }
    if (has_col && !ns_parse_area(b, s, col_input, strlen(col_input), &ci)) { snprintf(err, errlen, "column input cell is not a reference"); return false; }
    NsSheet *rs = has_row ? ns_book_sheet_by_id(b, ri.sheet_id) : NULL, *cs = has_col ? ns_book_sheet_by_id(b, ci.sheet_id) : NULL;
    NsValue rsave = has_row ? ns_sheet_value(rs, ri.r1, ri.c1) : nv_blank(), csave = has_col ? ns_sheet_value(cs, ci.r1, ci.c1) : nv_blank();
    NsArena arena = {0};
    rsave = nv_copy_to(&arena, rsave);
    csave = nv_copy_to(&arena, csave);
    ns_recalc(b, true);
    if (has_row && has_col) {
        for (uint32_t row = r.r1 + 1; row <= r.r2; row++)
            for (uint32_t col = r.c1 + 1; col <= r.c2; col++) {
                ns_set_value(b, rs, ri.r1, ri.c1, ns_sheet_value(s, r.r1, col));
                ns_set_value(b, cs, ci.r1, ci.c1, ns_sheet_value(s, row, r.c1));
                ns_recalc(b, true);
                NsValue v = nv_copy_to(&arena, ns_sheet_value(s, r.r1, r.c1));
                ns_set_value(b, s, row, col, v);
            }
    } else if (has_col) {
        /* Inputs down the first column, formulas across the top row. */
        for (uint32_t row = r.r1 + 1; row <= r.r2; row++) {
            ns_set_value(b, cs, ci.r1, ci.c1, ns_sheet_value(s, row, r.c1));
            ns_recalc(b, true);
            for (uint32_t col = r.c1 + 1; col <= r.c2; col++) {
                NsValue v = nv_copy_to(&arena, ns_sheet_value(s, r.r1, col));
                ns_set_value(b, s, row, col, v);
            }
        }
    } else {
        for (uint32_t col = r.c1 + 1; col <= r.c2; col++) {
            ns_set_value(b, rs, ri.r1, ri.c1, ns_sheet_value(s, r.r1, col));
            ns_recalc(b, true);
            for (uint32_t row = r.r1 + 1; row <= r.r2; row++) {
                NsValue v = nv_copy_to(&arena, ns_sheet_value(s, row, r.c1));
                ns_set_value(b, s, row, col, v);
            }
        }
    }
    if (has_row) ns_set_value(b, rs, ri.r1, ri.c1, rsave);
    if (has_col) ns_set_value(b, cs, ci.r1, ci.c1, csave);
    ns_recalc(b, true);
    ns_arena_free(&arena);
    return true;
}

/* ===================================================================== */
/* Auditing                                                               */
/* ===================================================================== */

static NsJson *area_json(const NsBook *b, const NsArea *a)
{
    NsJson *o = nj_obj();
    nj_set(o, "sheet", nj_num(a->sheet_id));
    NsJson *rng = nj_arr();
    nj_push(rng, nj_num(a->r1));
    nj_push(rng, nj_num(a->c1));
    nj_push(rng, nj_num(a->r2));
    nj_push(rng, nj_num(a->c2));
    nj_set(o, "range", rng);
    char *t = ns_area_to_text(b, a, true, false);
    nj_set(o, "text", nj_str(t));
    free(t);
    return o;
}

NsJson *ns_precedents(NsBook *b, NsSheet *s, uint32_t r, uint32_t c)
{
    NsJson *out = nj_arr();
    NsCell *cell = ns_cell_get(s, r, c);
    if (!cell || !cell->f) return out;
    for (uint32_t i = 0; i < cell->f->ndeps; i++) {
        NsArea a = cell->f->deps[i];
        if (a.r2 - a.r1 > 100000) a = clip_used(ns_book_sheet_by_id(b, a.sheet_id), a);
        nj_push(out, area_json(b, &a));
    }
    return out;
}

NsJson *ns_dependents(NsBook *b, NsSheet *s, uint32_t r, uint32_t c)
{
    NsJson *out = nj_arr();
    for (size_t i = 0; i < b->nformulas && out->count < 1000; i++) {
        NsFormula *f = b->formulas[i];
        for (uint32_t k = 0; k < f->ndeps; k++) {
            NsArea a = f->deps[k];
            if (a.sheet_id == s->id && r >= a.r1 && r <= a.r2 && c >= a.c1 && c <= a.c2) {
                NsArea at = {f->sheet->id, f->row, f->col, f->row, f->col};
                nj_push(out, area_json(b, &at));
                break;
            }
        }
    }
    return out;
}

NsJson *ns_error_cells(NsBook *b, NsSheet *s, size_t limit)
{
    ns_recalc(b, true);
    NsJson *out = nj_arr();
    for (size_t i = 0; i < b->nformulas && out->count < limit; i++) {
        NsFormula *f = b->formulas[i];
        if (s && f->sheet != s) continue;
        NsValue v = ns_sheet_value(f->sheet, f->row, f->col);
        if (v.t != NV_ERR) continue;
        NsJson *o = nj_obj();
        nj_set(o, "sheet", nj_num(f->sheet->id));
        nj_set(o, "sheetName", nj_str(f->sheet->name));
        nj_set(o, "r", nj_num(f->row));
        nj_set(o, "c", nj_num(f->col));
        nj_set(o, "error", nj_str(ns_err_name((NsErr)v.err)));
        NsBuf t = {0};
        nsb_putc(&t, '=');
        nsb_puts(&t, f->text);
        nj_set(o, "formula", nj_str(nsb_cstr(&t)));
        nsb_free(&t);
        const char *why = "";
        switch (v.err) {
        case NE_DIV0: why = "A number is divided by zero or by an empty cell."; break;
        case NE_NAME: why = "The formula uses a name or function that does not exist."; break;
        case NE_REF: why = "The formula refers to cells that were deleted or are outside the sheet."; break;
        case NE_VALUE: why = "An argument has the wrong type, for example text where a number is needed."; break;
        case NE_NUM: why = "A number is out of range or a calculation did not converge."; break;
        case NE_NA: why = "A lookup did not find a match, or a value is not available."; break;
        case NE_SPILL: why = "The result needs more cells, and some of them are not empty."; break;
        case NE_CALC: why = "The calculation produced an empty array or an unsupported value."; break;
        case NE_NULL: why = "The ranges do not intersect."; break;
        }
        nj_set(o, "reason", nj_str(why));
        nj_push(out, o);
    }
    return out;
}

/* Evaluate Formula: repeatedly replaces the innermost evaluable node with its
 * value, recording the text after each step. */
static NsNode *literal_node(NsArena *a, NsValue v)
{
    NsNode *n = ns_arena_alloc(a, sizeof *n);
    switch (v.t) {
    case NV_NUM: n->kind = NN_NUM; n->u.num = v.n; break;
    case NV_STR: n->kind = NN_STR; n->u.str.s = ns_arena_strndup(a, v.s->s, v.s->len); n->u.str.len = v.s->len; break;
    case NV_BOOL: n->kind = NN_BOOL; n->u.b = v.b; break;
    case NV_ERR: n->kind = NN_ERR; n->u.err = v.err; break;
    case NV_ARR: {
        n->kind = NN_ARRAY;
        n->rows = v.a->rows;
        n->cols = v.a->cols;
        n->n = v.a->rows * v.a->cols;
        if (n->n > 100) { n->kind = NN_ERR; n->u.err = NE_VALUE; break; }
        n->args = ns_arena_alloc(a, sizeof(NsNode *) * n->n);
        for (uint32_t i = 0; i < n->n; i++) n->args[i] = literal_node(a, v.a->v[i].t == NV_ARR ? nv_err(NE_VALUE) : v.a->v[i]);
        break;
    }
    case NV_BLANK: n->kind = NN_NUM; n->u.num = 0; break;
    default: n->kind = NN_ERR; n->u.err = NE_VALUE; break;
    }
    return n;
}

static bool is_literal(const NsNode *n) { return n->kind == NN_NUM || n->kind == NN_STR || n->kind == NN_BOOL || n->kind == NN_ERR || n->kind == NN_ARRAY || n->kind == NN_MISSING; }

/* Finds the first node (post-order, left to right) whose children are all
 * literals but which is not itself a literal. References count as
 * evaluable leaves. */
static NsNode **find_step(NsNode **slot)
{
    NsNode *n = *slot;
    if (is_literal(n)) return NULL;
    if (n->kind == NN_REF || n->kind == NN_NAME || n->kind == NN_STRUCT) return slot;
    bool lazy = n->kind == NN_FUNC && n->u.fn->lazy;
    uint32_t count = n->kind == NN_CALL ? n->n + 1 : n->n;
    if (!lazy) {
        for (uint32_t i = 0; i < count; i++) {
            NsNode **s = find_step(&n->args[i]);
            if (s) return s;
        }
    } else if (n->n > 0) {
        NsNode **s = find_step(&n->args[0]);
        if (s) return s;
    }
    return slot;
}

NsJson *ns_evaluate_steps(NsBook *b, NsSheet *s, uint32_t r, uint32_t c)
{
    NsJson *out = nj_arr();
    NsCell *cell = ns_cell_get(s, r, c);
    if (!cell || !cell->f) return out;
    NsArena arena = {0};
    NsParseError pe;
    NsNode *root = ns_parse_formula(b, s, r, c, cell->f->text, strlen(cell->f->text), &arena, &pe);
    if (!root) { ns_arena_free(&arena); return out; }
    char *t = ns_formula_to_text(b, s, root, 0, 0);
    NsBuf line = {0};
    nsb_printf(&line, "=%s", t);
    nj_push(out, nj_str(line.data));
    free(t);
    for (int step = 0; step < 200 && !is_literal(root); step++) {
        NsNode **slot = find_step(&root);
        if (!slot) break;
        NsEval e;
        ns_eval_init(&e, b, s, r, c, &arena);
        NsValue v = ns_eval_node(&e, *slot);
        if (v.t == NV_REF && (*slot)->kind != NN_REF) v = ns_deref(&e, v);
        if (v.t == NV_REF) v = ns_deref(&e, v);
        if (v.t == NV_LAMBDA) v = nv_err(NE_CALC);
        *slot = literal_node(&arena, v);
        t = ns_formula_to_text(b, s, root, 0, 0);
        nsb_clear(&line);
        nsb_printf(&line, "=%s", t);
        nj_push(out, nj_str(line.data));
        free(t);
    }
    nsb_free(&line);
    ns_arena_free(&arena);
    return out;
}

/* ===================================================================== */
/* Accessibility checker                                                  */
/* ===================================================================== */

static double luminance(uint32_t c)
{
    double ch[3];
    for (int i = 0; i < 3; i++) {
        double v = ((c >> (16 - 8 * i)) & 255) / 255.0;
        ch[i] = v <= 0.03928 ? v / 12.92 : pow((v + 0.055) / 1.055, 2.4);
    }
    return 0.2126 * ch[0] + 0.7152 * ch[1] + 0.0722 * ch[2];
}

static void issue(NsJson *out, const char *kind, const char *sev, NsSheet *s, int64_t r, int64_t c, const char *msg, const char *fix)
{
    NsJson *o = nj_obj();
    nj_set(o, "kind", nj_str(kind));
    nj_set(o, "severity", nj_str(sev));
    if (s) { nj_set(o, "sheet", nj_num(s->id)); nj_set(o, "sheetName", nj_str(s->name)); }
    if (r >= 0) { nj_set(o, "r", nj_num((double)r)); nj_set(o, "c", nj_num((double)c)); }
    nj_set(o, "message", nj_str(msg));
    nj_set(o, "fix", nj_str(fix));
    nj_push(out, o);
}

NsJson *ns_accessibility_check(NsBook *b)
{
    NsJson *out = nj_arr();
    ns_recalc(b, true);
    for (size_t i = 0; i < b->nsheets; i++) {
        NsSheet *s = b->sheets[i];
        if (!strncmp(s->name, "Sheet", 5) && strlen(s->name) <= 7) {
            char msg[128];
            snprintf(msg, sizeof msg, "Sheet \"%s\" has a default name.", s->name);
            issue(out, "sheetName", "tip", s, -1, -1, msg, "Rename the sheet to describe its contents.");
        }
        if (s->visibility != NS_VIS_VISIBLE) issue(out, "hiddenSheet", "tip", s, -1, -1, "The sheet is hidden.", "Make sure readers do not need its content.");
        for (size_t k = 0; k < s->nmerges; k++)
            issue(out, "merged", "warning", s, s->merges[k].r1, s->merges[k].c1, "Merged cells make tables hard to navigate with assistive technology.", "Unmerge the cells or use Center Across Selection.");
        NsJson *objs = nj_get(s->meta, "objects");
        for (size_t k = 0; objs && k < objs->count; k++) {
            const char *alt = nj_get_str(objs->items[k], "alt", "");
            const char *type = nj_get_str(objs->items[k], "type", "object");
            if (!strcmp(type, "ink")) continue;
            if (!*alt) {
                char msg[128];
                snprintf(msg, sizeof msg, "A %s has no alternative text.", type);
                issue(out, "altText", "error", s, -1, -1, msg, "Add a description in the object's format pane.");
            }
        }
        NsJson *tables = nj_get(s->meta, "tables");
        for (size_t k = 0; tables && k < tables->count; k++)
            if (!nj_get_bool(tables->items[k], "header", true))
                issue(out, "tableHeader", "error", s, -1, -1, "A table has no header row.", "Turn on the header row in Table Design.");
        int64_t mr, mc;
        ns_sheet_used(s, &mr, &mc);
        size_t contrast_reported = 0;
        for (int64_t r = 0; r <= mr && contrast_reported < 50; r++) {
            if ((uint32_t)r >= s->nrows) break;
            NsRow *row = &s->rows[r];
            for (uint32_t k = 0; k < row->n && contrast_reported < 50; k++) {
                NsCell *cell = &row->cells[k];
                if (!ns_cell_has_content(cell)) continue;
                const NsStyle *st = ns_style_get(b, cell->style);
                if (st->fill == NS_NOCOLOR && st->color == NS_NOCOLOR) continue;
                uint32_t fg = st->color == NS_NOCOLOR ? 0x000000 : st->color, bg = st->fill == NS_NOCOLOR ? 0xFFFFFF : st->fill;
                double l1 = luminance(fg), l2 = luminance(bg);
                double ratio = (fmax(l1, l2) + 0.05) / (fmin(l1, l2) + 0.05);
                double need = (st->size >= 14 && st->bold) || st->size >= 18 ? 3.0 : 4.5;
                if (ratio < need) {
                    char msg[160];
                    snprintf(msg, sizeof msg, "Text contrast is %.1f:1; at least %.1f:1 is needed to be easy to read.", ratio, need);
                    issue(out, "contrast", "warning", s, r, cell->col, msg, "Use a darker text colour or a lighter fill.");
                    contrast_reported++;
                }
            }
        }
        NsJson *links = nj_get(s->meta, "links");
        for (size_t k = 0; links && k < links->count; k++) {
            const char *ref = nj_get_str(links->items[k], "ref", "A1");
            uint32_t r, c;
            if (!ns_parse_cell_ref(ref, strlen(ref), &r, &c)) continue;
            char *d = ns_cell_display(b, s, r, c, NULL);
            const char *url = nj_get_str(links->items[k], "url", "");
            if (*url && !strcmp(d, url))
                issue(out, "linkText", "tip", s, r, c, "The link text is the bare address.", "Use text that describes where the link goes.");
            free(d);
        }
    }
    return out;
}
