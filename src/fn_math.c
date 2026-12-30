/* Math & Trig functions. */
#include "ns_fn.h"

#include <ctype.h>

#ifndef M_PI
#define M_PI 3.14159265358979323846
#endif

/* Values like 2.675 are stored as 2.67499999...; rounding at 15 significant
 * digits first gives the decimal answer users expect. */
static double sig15(double y)
{
    if (y == 0 || !isfinite(y)) return y;
    char buf[40];
    snprintf(buf, sizeof buf, "%.15g", y);
    return strtod(buf, NULL);
}

static double round_half_away(double y) { return y < 0 ? -floor(-y + 0.5) : floor(y + 0.5); }

double ns_round_digits(double x, double d)
{
    d = trunc(d);
    if (d > 15) d = 15;
    if (d < -308) return 0;
    double s = pow(10, d);
    return round_half_away(sig15(x * s)) / s;
}

#define UNARY(cname, expr)              \
    FN(cname)                           \
    {                                   \
        (void)argc;                     \
        NUM(0, x);                      \
        RET(expr);                      \
    }

UNARY(f_abs, fabs(x))
UNARY(f_exp, exp(x))
UNARY(f_sin, sin(x))
UNARY(f_cos, cos(x))
UNARY(f_tan, tan(x))
UNARY(f_sinh, sinh(x))
UNARY(f_cosh, cosh(x))
UNARY(f_tanh, tanh(x))
UNARY(f_atan, atan(x))
UNARY(f_asinh, asinh(x))
UNARY(f_degrees, x * 180.0 / M_PI)
UNARY(f_radians, x * M_PI / 180.0)
UNARY(f_int, floor(x))
UNARY(f_sign, (double)((x > 0) - (x < 0)))
UNARY(f_acot, M_PI / 2 - atan(x))

FN(f_acos) { (void)argc; NUM(0, x); if (x < -1 || x > 1) return nv_err(NE_NUM); RET(acos(x)); }
FN(f_asin) { (void)argc; NUM(0, x); if (x < -1 || x > 1) return nv_err(NE_NUM); RET(asin(x)); }
FN(f_acosh) { (void)argc; NUM(0, x); if (x < 1) return nv_err(NE_NUM); RET(acosh(x)); }
FN(f_atanh) { (void)argc; NUM(0, x); if (x <= -1 || x >= 1) return nv_err(NE_NUM); RET(atanh(x)); }
FN(f_acoth) { (void)argc; NUM(0, x); if (fabs(x) <= 1) return nv_err(NE_NUM); RET(0.5 * log((x + 1) / (x - 1))); }
FN(f_cot) { (void)argc; NUM(0, x); if (x == 0) return nv_err(NE_DIV0); RET(1.0 / tan(x)); }
FN(f_coth) { (void)argc; NUM(0, x); if (x == 0) return nv_err(NE_DIV0); RET(1.0 / tanh(x)); }
FN(f_csc) { (void)argc; NUM(0, x); if (x == 0) return nv_err(NE_DIV0); RET(1.0 / sin(x)); }
FN(f_csch) { (void)argc; NUM(0, x); if (x == 0) return nv_err(NE_DIV0); RET(1.0 / sinh(x)); }
FN(f_sec) { (void)argc; NUM(0, x); RET(1.0 / cos(x)); }
FN(f_sech) { (void)argc; NUM(0, x); RET(1.0 / cosh(x)); }

FN(f_atan2)
{
    (void)argc;
    NUM(0, x);
    NUM(1, y);
    if (x == 0 && y == 0) return nv_err(NE_DIV0);
    RET(atan2(y, x));
}

FN(f_ln) { (void)argc; NUM(0, x); if (x <= 0) return nv_err(NE_NUM); RET(log(x)); }
FN(f_log10) { (void)argc; NUM(0, x); if (x <= 0) return nv_err(NE_NUM); RET(log10(x)); }

FN(f_log)
{
    NUM(0, x);
    ONUM(1, base, 10);
    if (x <= 0 || base <= 0) return nv_err(NE_NUM);
    if (base == 1) return nv_err(NE_DIV0);
    RET(log(x) / log(base));
}

FN(f_sqrt) { (void)argc; NUM(0, x); if (x < 0) return nv_err(NE_NUM); RET(sqrt(x)); }
FN(f_sqrtpi) { (void)argc; NUM(0, x); if (x < 0) return nv_err(NE_NUM); RET(sqrt(x * M_PI)); }
FN(f_pi) { (void)e; (void)argc; (void)argv; return nv_num(M_PI); }

FN(f_power)
{
    (void)argc;
    NUM(0, x);
    NUM(1, y);
    if (x == 0 && y == 0) return nv_err(NE_NUM);
    if (x == 0 && y < 0) return nv_err(NE_DIV0);
    if (x < 0 && y != floor(y)) {
        double inv = 1.0 / y;
        if (fabs(inv - round(inv)) < 1e-9 && ((long long)round(inv)) % 2 != 0) RET(-pow(-x, y));
        return nv_err(NE_NUM);
    }
    RET(pow(x, y));
}

FN(f_trunc)
{
    NUM(0, x);
    ONUM(1, d, 0);
    d = trunc(d);
    double s = pow(10, d);
    RET(trunc(sig15(x * s)) / s);
}

FN(f_round)
{
    (void)argc;
    NUM(0, x);
    NUM(1, d);
    RET(ns_round_digits(x, d));
}

FN(f_roundup)
{
    (void)argc;
    NUM(0, x);
    NUM(1, d);
    double s = pow(10, trunc(d));
    double y = sig15(x * s);
    RET((y < 0 ? -ceil(-y) : ceil(y)) / s);
}

FN(f_rounddown)
{
    (void)argc;
    NUM(0, x);
    NUM(1, d);
    double s = pow(10, trunc(d));
    RET(trunc(sig15(x * s)) / s);
}

FN(f_mround)
{
    (void)argc;
    NUM(0, x);
    NUM(1, m);
    if (m == 0) return nv_num(0);
    if ((x > 0 && m < 0) || (x < 0 && m > 0)) return nv_err(NE_NUM);
    RET(round_half_away(sig15(x / m)) * m);
}

FN(f_ceiling)
{
    (void)argc;
    NUM(0, x);
    NUM(1, s);
    if (s == 0) return nv_num(0);
    if (x > 0 && s < 0) return nv_err(NE_NUM);
    RET(ceil(sig15(x / s)) * s);
}

FN(f_floor)
{
    (void)argc;
    NUM(0, x);
    NUM(1, s);
    if (s == 0) return x == 0 ? nv_num(0) : nv_err(NE_DIV0);
    if (x > 0 && s < 0) return nv_err(NE_NUM);
    RET(floor(sig15(x / s)) * s);
}

FN(f_ceiling_math)
{
    NUM(0, x);
    ONUM(1, s, 1);
    ONUM(2, mode, 0);
    s = fabs(s);
    if (s == 0) return nv_num(0);
    double q = sig15(x / s);
    if (x < 0 && mode != 0) RET(floor(q) * s);
    RET(ceil(q) * s);
}

FN(f_floor_math)
{
    NUM(0, x);
    ONUM(1, s, 1);
    ONUM(2, mode, 0);
    s = fabs(s);
    if (s == 0) return nv_num(0);
    double q = sig15(x / s);
    if (x < 0 && mode != 0) RET(ceil(q) * s);
    RET(floor(q) * s);
}

FN(f_ceiling_precise)
{
    NUM(0, x);
    ONUM(1, s, 1);
    s = fabs(s);
    if (s == 0) return nv_num(0);
    RET(ceil(sig15(x / s)) * s);
}

FN(f_floor_precise)
{
    NUM(0, x);
    ONUM(1, s, 1);
    s = fabs(s);
    if (s == 0) return nv_num(0);
    RET(floor(sig15(x / s)) * s);
}

FN(f_even)
{
    (void)argc;
    NUM(0, x);
    double a = ceil(fabs(x) - 1e-12);
    if (fmod(a, 2) != 0) a += 1;
    RET(x < 0 ? -a : a);
}

FN(f_odd)
{
    (void)argc;
    NUM(0, x);
    double a = ceil(fabs(x) - 1e-12);
    if (fmod(a, 2) == 0) a += 1;
    RET(x < 0 ? -a : a);
}

FN(f_mod)
{
    (void)argc;
    NUM(0, n);
    NUM(1, d);
    if (d == 0) return nv_err(NE_DIV0);
    double r = n - d * floor(n / d);
    if (fabs(r) < 1e-12 * fabs(d)) r = 0;
    RET(r);
}

FN(f_quotient)
{
    (void)argc;
    NUM(0, n);
    NUM(1, d);
    if (d == 0) return nv_err(NE_DIV0);
    RET(trunc(n / d));
}

static double gcd2(double a, double b)
{
    while (b > 0.5) {
        double t = fmod(a, b);
        a = b;
        b = t;
    }
    return a;
}

FN(f_gcd)
{
    NumList l = {0};
    NsErr err = ns_collect_numbers(e, argc, argv, NC_DEFAULT, &l);
    if (err) { nl_free(&l); return nv_err(err); }
    double g = 0;
    for (size_t i = 0; i < l.n; i++) {
        double x = trunc(l.v[i]);
        if (x < 0 || x > 9007199254740992.0) { nl_free(&l); return nv_err(NE_NUM); }
        g = gcd2(g > x ? g : x, g > x ? x : g);
    }
    nl_free(&l);
    return nv_num(g);
}

FN(f_lcm)
{
    NumList l = {0};
    NsErr err = ns_collect_numbers(e, argc, argv, NC_DEFAULT, &l);
    if (err) { nl_free(&l); return nv_err(err); }
    double r = 1;
    for (size_t i = 0; i < l.n; i++) {
        double x = trunc(l.v[i]);
        if (x < 0) { nl_free(&l); return nv_err(NE_NUM); }
        if (x == 0) { nl_free(&l); return nv_num(0); }
        r = r / gcd2(r > x ? r : x, r > x ? x : r) * x;
    }
    nl_free(&l);
    RET(r);
}

FN(f_fact)
{
    (void)argc;
    NUM(0, x);
    x = trunc(x);
    if (x < 0 || x > 170) return nv_err(NE_NUM);
    double r = 1;
    for (int i = 2; i <= (int)x; i++) r *= i;
    return nv_num(r);
}

FN(f_factdouble)
{
    (void)argc;
    NUM(0, x);
    x = trunc(x);
    if (x < -1 || x > 300) return nv_err(NE_NUM);
    double r = 1;
    for (int i = (int)x; i > 1; i -= 2) r *= i;
    RET(r);
}

static double combin(double n, double k)
{
    if (k > n - k) k = n - k;
    double r = 1;
    for (double i = 1; i <= k; i++) r = r * (n - k + i) / i;
    return round(r);
}

FN(f_combin)
{
    (void)argc;
    NUM(0, n);
    NUM(1, k);
    n = trunc(n);
    k = trunc(k);
    if (n < 0 || k < 0 || n < k) return nv_err(NE_NUM);
    RET(combin(n, k));
}

FN(f_combina)
{
    (void)argc;
    NUM(0, n);
    NUM(1, k);
    n = trunc(n);
    k = trunc(k);
    if (n < 0 || k < 0 || (n == 0 && k > 0)) return nv_err(NE_NUM);
    if (k == 0) return nv_num(1);
    RET(combin(n + k - 1, k));
}

FN(f_multinomial)
{
    NumList l = {0};
    NsErr err = ns_collect_numbers(e, argc, argv, NC_DEFAULT, &l);
    if (err) { nl_free(&l); return nv_err(err); }
    double sum = 0, r = 1;
    for (size_t i = 0; i < l.n; i++) {
        double x = trunc(l.v[i]);
        if (x < 0) { nl_free(&l); return nv_err(NE_NUM); }
        sum += x;
        r *= combin(sum, x);
    }
    nl_free(&l);
    RET(r);
}

/* ---- sums ---- */

typedef struct { double acc; NsErr err; } SumCtx;

static bool sum_visit(void *ctx, NsValue v, bool from_ref, uint32_t r, uint32_t c)
{
    (void)from_ref; (void)r; (void)c;
    SumCtx *s = ctx;
    if (v.t == NV_NUM) s->acc += v.n;
    else if (v.t == NV_ERR) { s->err = (NsErr)v.err; return false; }
    return true;
}

FN(f_sum)
{
    SumCtx s = {0, NE_NONE};
    for (int i = 0; i < argc; i++) {
        NsValue v = argv[i];
        if (v.t == NV_REF || v.t == NV_ARR) {
            ns_foreach(e, v, false, sum_visit, &s);
            if (s.err) return nv_err(s.err);
        } else if (v.t == NV_ERR) {
            return v;
        } else if (v.t != NV_BLANK && v.t != NV_MISSING) {
            double d;
            NsErr err = NE_VALUE;
            if (!ns_to_num(e, v, &d, &err)) return nv_err(err);
            s.acc += d;
        }
    }
    RET(s.acc);
}

FN(f_sumsq)
{
    NumList l = {0};
    NsErr err = ns_collect_numbers(e, argc, argv, NC_DEFAULT, &l);
    if (err) { nl_free(&l); return nv_err(err); }
    double s = 0;
    for (size_t i = 0; i < l.n; i++) s += l.v[i] * l.v[i];
    nl_free(&l);
    RET(s);
}

FN(f_product)
{
    NumList l = {0};
    NsErr err = ns_collect_numbers(e, argc, argv, NC_DEFAULT, &l);
    if (err) { nl_free(&l); return nv_err(err); }
    double p = l.n ? 1 : 0;
    for (size_t i = 0; i < l.n; i++) p *= l.v[i];
    nl_free(&l);
    RET(p);
}

FN(f_sumproduct)
{
    if (argc <= 0 || argc > 255) return nv_err(NE_VALUE);
    NsArray *arrs[255];
    for (int i = 0; i < argc; i++) {
        NsErr err = NE_VALUE;
        arrs[i] = ns_to_array(e, argv[i], &err);
        if (!arrs[i]) return nv_err(err);
        if (i && (arrs[i]->rows != arrs[0]->rows || arrs[i]->cols != arrs[0]->cols)) return nv_err(NE_VALUE);
    }
    size_t n = (size_t)arrs[0]->rows * arrs[0]->cols;
    double sum = 0;
    for (size_t k = 0; k < n; k++) {
        double p = 1;
        for (int i = 0; i < argc; i++) {
            NsValue v = arrs[i]->v[k];
            if (v.t == NV_ERR) return v;
            p *= v.t == NV_NUM ? v.n : 0;
        }
        sum += p;
    }
    RET(sum);
}

static NsValue pair_sum(NsEval *e, NsValue a, NsValue b, int kind)
{
    NsErr err = NE_VALUE;
    NsArray *x = ns_to_array(e, a, &err), *y = x ? ns_to_array(e, b, &err) : NULL;
    if (!x || !y) return nv_err(err);
    if (x->rows * x->cols != y->rows * y->cols) return nv_err(NE_NA);
    double s = 0;
    for (size_t i = 0; i < (size_t)x->rows * x->cols; i++) {
        NsValue p = x->v[i], q = y->v[i];
        if (p.t == NV_ERR) return p;
        if (q.t == NV_ERR) return q;
        if (p.t != NV_NUM || q.t != NV_NUM) continue;
        switch (kind) {
        case 0: s += p.n * p.n - q.n * q.n; break;
        case 1: s += p.n * p.n + q.n * q.n; break;
        default: s += (p.n - q.n) * (p.n - q.n); break;
        }
    }
    RET(s);
}

FN(f_sumx2my2) { (void)argc; return pair_sum(e, argv[0], argv[1], 0); }
FN(f_sumx2py2) { (void)argc; return pair_sum(e, argv[0], argv[1], 1); }
FN(f_sumxmy2) { (void)argc; return pair_sum(e, argv[0], argv[1], 2); }

FN(f_seriessum)
{
    (void)argc;
    NUM(0, x);
    NUM(1, n);
    NUM(2, m);
    NumList l = {0};
    NsErr err = ns_collect_numbers(e, 1, &argv[3], NC_DEFAULT, &l);
    if (err) { nl_free(&l); return nv_err(err); }
    double s = 0;
    for (size_t i = 0; i < l.n; i++) s += l.v[i] * pow(x, n + (double)i * m);
    nl_free(&l);
    RET(s);
}

/* Shapes the range used for conditional sums: the cell at offset (r,c)
 * of the sum range anchored at its top-left. */
typedef struct {
    NsEval     *e;
    NsCriteria  crit;
    NsValue     sum_range;
    double      acc;
    double      count;
    NsErr       err;
    int         mode; /* 0 sum, 1 count, 2 average */
} SumIfCtx;

static bool sumif_visit(void *ctx, NsValue v, bool from_ref, uint32_t r, uint32_t c)
{
    (void)from_ref;
    SumIfCtx *s = ctx;
    if (!ns_criteria_match(&s->crit, v)) return true;
    NsValue x;
    if (s->sum_range.t == NV_REF) {
        NsSheet *sh = ns_book_sheet_by_id(s->e->book, s->sum_range.r->sheet_id);
        if (!sh) { s->err = NE_REF; return false; }
        x = ns_cell_value_eval(s->e, sh, s->sum_range.r->r1 + r, s->sum_range.r->c1 + c);
    } else if (s->sum_range.t == NV_ARR) {
        x = (r < s->sum_range.a->rows && c < s->sum_range.a->cols) ? NS_AT(s->sum_range.a, r, c) : nv_blank();
    } else {
        x = v;
    }
    if (x.t == NV_ERR) { s->err = (NsErr)x.err; return false; }
    if (x.t == NV_NUM) { s->acc += x.n; s->count += 1; }
    return true;
}

static NsValue sumif_common(NsEval *e, int argc, NsValue *argv, int mode)
{
    SumIfCtx s;
    memset(&s, 0, sizeof s);
    s.e = e;
    s.mode = mode;
    ns_criteria_parse(e, argv[1], &s.crit);
    s.sum_range = argc > 2 && argv[2].t != NV_MISSING ? argv[2] : argv[0];
    bool visit_blank = s.crit.match_blank && strcmp(s.crit.op, "<>") != 0;
    if (!visit_blank && s.crit.is_num && s.crit.num == 0) visit_blank = false;
    ns_foreach(e, argv[0], visit_blank, sumif_visit, &s);
    if (s.err) return nv_err(s.err);
    if (mode == 2) {
        if (s.count == 0) return nv_err(NE_DIV0);
        RET(s.acc / s.count);
    }
    RET(s.acc);
}

FN(f_sumif) { return sumif_common(e, argc, argv, 0); }
NsValue ns_averageif(NsEval *e, int argc, NsValue *argv) { return sumif_common(e, argc, argv, 2); }

/* Multi-criteria: ranges are materialised with the shape of the first. */
NsValue ns_ifs_aggregate(NsEval *e, NsValue target, int npairs, NsValue *pairs, IfsAcc *acc)
{
    NsErr err = NE_VALUE;
    memset(acc, 0, sizeof *acc);
    acc->min = INFINITY;
    acc->max = -INFINITY;
    NsArray *t = target.t == NV_MISSING ? NULL : ns_to_array(e, target, &err);
    if (target.t != NV_MISSING && !t) return nv_err(err);
    NsArray **ranges = ns_arena_alloc(e->arena, sizeof(NsArray *) * (size_t)(npairs ? npairs : 1));
    NsCriteria *crit = ns_arena_alloc(e->arena, sizeof(NsCriteria) * (size_t)(npairs ? npairs : 1));
    uint32_t rows = 0, cols = 0;
    for (int i = 0; i < npairs; i++) {
        ranges[i] = ns_to_array(e, pairs[2 * i], &err);
        if (!ranges[i]) return nv_err(err);
        ns_criteria_parse(e, pairs[2 * i + 1], &crit[i]);
        if (i == 0) { rows = ranges[i]->rows; cols = ranges[i]->cols; }
        else if (ranges[i]->rows != rows || ranges[i]->cols != cols) {
            /* Clipping to the used range may shorten whole-column refs differently. */
            if (pairs[2 * i].t == NV_REF && pairs[0].t == NV_REF &&
                (pairs[2 * i].r->r2 - pairs[2 * i].r->r1) == (pairs[0].r->r2 - pairs[0].r->r1) &&
                (pairs[2 * i].r->c2 - pairs[2 * i].r->c1) == (pairs[0].r->c2 - pairs[0].r->c1)) continue;
            return nv_err(NE_VALUE);
        }
    }
    if (t && (t->rows != rows || t->cols != cols)) {
        bool same = target.t == NV_REF && pairs[0].t == NV_REF &&
                    (target.r->r2 - target.r->r1) == (pairs[0].r->r2 - pairs[0].r->r1) &&
                    (target.r->c2 - target.r->c1) == (pairs[0].r->c2 - pairs[0].r->c1);
        if (!same) return nv_err(NE_VALUE);
    }
    for (uint32_t r = 0; r < rows; r++) {
        for (uint32_t c = 0; c < cols; c++) {
            bool ok = true;
            for (int i = 0; i < npairs && ok; i++) {
                NsArray *a = ranges[i];
                NsValue v = (r < a->rows && c < a->cols) ? NS_AT(a, r, c) : nv_blank();
                ok = ns_criteria_match(&crit[i], v);
            }
            if (!ok) continue;
            if (!t) { acc->count += 1; continue; }
            NsValue v = (r < t->rows && c < t->cols) ? NS_AT(t, r, c) : nv_blank();
            if (v.t == NV_ERR) return v;
            if (v.t != NV_NUM) continue;
            acc->sum += v.n;
            acc->count += 1;
            if (v.n < acc->min) acc->min = v.n;
            if (v.n > acc->max) acc->max = v.n;
            acc->any = true;
        }
    }
    return nv_blank();
}

FN(f_sumifs)
{
    if (argc % 2 == 0) return nv_err(NE_VALUE);
    IfsAcc acc;
    NsValue r = ns_ifs_aggregate(e, argv[0], (argc - 1) / 2, argv + 1, &acc);
    if (r.t == NV_ERR) return r;
    RET(acc.sum);
}

/* ---- random ---- */

FN(f_rand) { (void)e; (void)argc; (void)argv; return nv_num(ns_random_unit()); }

FN(f_randbetween)
{
    (void)argc;
    NUM(0, lo);
    NUM(1, hi);
    lo = ceil(lo);
    hi = floor(hi);
    if (lo > hi) return nv_err(NE_NUM);
    RET(lo + floor(ns_random_unit() * (hi - lo + 1)));
}

FN(f_randarray)
{
    ONUM(0, rows, 1);
    ONUM(1, cols, 1);
    ONUM(2, lo, 0);
    ONUM(3, hi, 1);
    OBOOL(4, integer, false);
    rows = trunc(rows);
    cols = trunc(cols);
    if (rows < 1 || cols < 1 || lo > hi) return nv_err(NE_VALUE);
    if (rows * cols > 1048576) return nv_err(NE_NUM);
    if (integer) { lo = ceil(lo); hi = floor(hi); if (lo > hi) return nv_err(NE_VALUE); }
    NsArray *a = ns_array_new(e->arena, (uint32_t)rows, (uint32_t)cols);
    for (size_t i = 0; i < (size_t)(rows * cols); i++) {
        double u = ns_random_unit();
        a->v[i] = nv_num(integer ? lo + floor(u * (hi - lo + 1)) : lo + u * (hi - lo));
    }
    return ns_array_or_scalar(a);
}

FN(f_sequence)
{
    NUM(0, rows);
    ONUM(1, cols, 1);
    ONUM(2, start, 1);
    ONUM(3, step, 1);
    rows = trunc(rows);
    cols = trunc(cols);
    if (rows < 1 || cols < 1) return nv_err(NE_CALC);
    if (rows * cols > 1048576) return nv_err(NE_NUM);
    NsArray *a = ns_array_new(e->arena, (uint32_t)rows, (uint32_t)cols);
    for (size_t i = 0; i < (size_t)(rows * cols); i++) a->v[i] = nv_num(start + step * (double)i);
    return ns_array_or_scalar(a);
}

/* ---- matrices ---- */

static bool numeric_matrix(NsEval *e, NsValue v, NsArray **out, NsErr *err)
{
    NsArray *a = ns_to_array(e, v, err);
    if (!a) return false;
    for (size_t i = 0; i < (size_t)a->rows * a->cols; i++) {
        if (a->v[i].t == NV_ERR) { *err = (NsErr)a->v[i].err; return false; }
        if (a->v[i].t != NV_NUM) { *err = NE_VALUE; return false; }
    }
    *out = a;
    return true;
}

FN(f_mmult)
{
    (void)argc;
    NsArray *a, *b;
    NsErr err = NE_VALUE;
    if (!numeric_matrix(e, argv[0], &a, &err) || !numeric_matrix(e, argv[1], &b, &err)) return nv_err(err);
    if (a->cols != b->rows) return nv_err(NE_VALUE);
    NsArray *r = ns_array_new(e->arena, a->rows, b->cols);
    for (uint32_t i = 0; i < a->rows; i++)
        for (uint32_t j = 0; j < b->cols; j++) {
            double s = 0;
            for (uint32_t k = 0; k < a->cols; k++) s += NS_AT(a, i, k).n * NS_AT(b, k, j).n;
            NS_AT(r, i, j) = nv_num(s);
        }
    return ns_array_or_scalar(r);
}

/* LU decomposition with partial pivoting on an n x n row-major matrix. */
static bool lu(double *m, int n, int *perm, int *sign)
{
    *sign = 1;
    for (int i = 0; i < n; i++) perm[i] = i;
    for (int k = 0; k < n; k++) {
        int p = k;
        double best = fabs(m[k * n + k]);
        for (int i = k + 1; i < n; i++)
            if (fabs(m[i * n + k]) > best) { best = fabs(m[i * n + k]); p = i; }
        if (best < 1e-300) return false;
        if (p != k) {
            for (int j = 0; j < n; j++) { double t = m[k * n + j]; m[k * n + j] = m[p * n + j]; m[p * n + j] = t; }
            int t = perm[k]; perm[k] = perm[p]; perm[p] = t;
            *sign = -*sign;
        }
        for (int i = k + 1; i < n; i++) {
            m[i * n + k] /= m[k * n + k];
            for (int j = k + 1; j < n; j++) m[i * n + j] -= m[i * n + k] * m[k * n + j];
        }
    }
    return true;
}

FN(f_mdeterm)
{
    (void)argc;
    NsArray *a;
    NsErr err = NE_VALUE;
    if (!numeric_matrix(e, argv[0], &a, &err)) return nv_err(err);
    if (a->rows != a->cols) return nv_err(NE_VALUE);
    int n = (int)a->rows;
    double *m = ns_arena_alloc(e->arena, sizeof(double) * (size_t)n * n);
    int *perm = ns_arena_alloc(e->arena, sizeof(int) * (size_t)n);
    for (int i = 0; i < n * n; i++) m[i] = a->v[i].n;
    int sign;
    if (!lu(m, n, perm, &sign)) return nv_num(0);
    double d = sign;
    for (int i = 0; i < n; i++) d *= m[i * n + i];
    RET(d);
}

FN(f_minverse)
{
    (void)argc;
    NsArray *a;
    NsErr err = NE_VALUE;
    if (!numeric_matrix(e, argv[0], &a, &err)) return nv_err(err);
    if (a->rows != a->cols) return nv_err(NE_VALUE);
    int n = (int)a->rows;
    double *m = ns_arena_alloc(e->arena, sizeof(double) * (size_t)n * n * 2);
    for (int i = 0; i < n; i++)
        for (int j = 0; j < n; j++) {
            m[i * 2 * n + j] = NS_AT(a, i, j).n;
            m[i * 2 * n + n + j] = i == j ? 1 : 0;
        }
    for (int k = 0; k < n; k++) {
        int p = k;
        for (int i = k + 1; i < n; i++) if (fabs(m[i * 2 * n + k]) > fabs(m[p * 2 * n + k])) p = i;
        if (fabs(m[p * 2 * n + k]) < 1e-300) return nv_err(NE_NUM);
        if (p != k)
            for (int j = 0; j < 2 * n; j++) { double t = m[k * 2 * n + j]; m[k * 2 * n + j] = m[p * 2 * n + j]; m[p * 2 * n + j] = t; }
        double piv = m[k * 2 * n + k];
        for (int j = 0; j < 2 * n; j++) m[k * 2 * n + j] /= piv;
        for (int i = 0; i < n; i++) {
            if (i == k) continue;
            double f = m[i * 2 * n + k];
            if (f == 0) continue;
            for (int j = 0; j < 2 * n; j++) m[i * 2 * n + j] -= f * m[k * 2 * n + j];
        }
    }
    NsArray *r = ns_array_new(e->arena, (uint32_t)n, (uint32_t)n);
    for (int i = 0; i < n; i++)
        for (int j = 0; j < n; j++) NS_AT(r, i, j) = nv_num(m[i * 2 * n + n + j]);
    return ns_array_or_scalar(r);
}

FN(f_munit)
{
    (void)argc;
    NUM(0, n);
    n = trunc(n);
    if (n < 1 || n > 1024) return nv_err(NE_VALUE);
    NsArray *r = ns_array_new(e->arena, (uint32_t)n, (uint32_t)n);
    for (uint32_t i = 0; i < (uint32_t)n; i++)
        for (uint32_t j = 0; j < (uint32_t)n; j++) NS_AT(r, i, j) = nv_num(i == j ? 1 : 0);
    return ns_array_or_scalar(r);
}

/* ---- numerals and bases ---- */

FN(f_roman)
{
    NUM(0, x);
    ONUM(1, form, 0);
    if (form != 0) return nv_err(NE_VALUE);
    long n = (long)trunc(x);
    if (n < 0 || n > 3999) return nv_err(NE_VALUE);
    static const struct { int v; const char *s; } t[] = {
        {1000, "M"}, {900, "CM"}, {500, "D"}, {400, "CD"}, {100, "C"}, {90, "XC"},
        {50, "L"}, {40, "XL"}, {10, "X"}, {9, "IX"}, {5, "V"}, {4, "IV"}, {1, "I"}};
    char buf[32] = "";
    size_t k = 0;
    for (size_t i = 0; i < NS_COUNT(t); i++)
        while (n >= t[i].v) { size_t l = strlen(t[i].s); memcpy(buf + k, t[i].s, l); k += l; n -= t[i].v; }
    return nv_str(e->arena, buf, k);
}

FN(f_arabic)
{
    (void)argc;
    STR(0, s);
    double total = 0;
    int prev = 0;
    bool neg = false;
    size_t i = 0;
    while (i < s->len && s->s[i] == ' ') i++;
    if (i < s->len && s->s[i] == '-') { neg = true; i++; }
    for (size_t k = s->len; k > i; k--) {
        char c = (char)toupper((unsigned char)s->s[k - 1]);
        if (c == ' ') continue;
        int v;
        switch (c) {
        case 'I': v = 1; break; case 'V': v = 5; break; case 'X': v = 10; break; case 'L': v = 50; break;
        case 'C': v = 100; break; case 'D': v = 500; break; case 'M': v = 1000; break;
        default: return nv_err(NE_VALUE);
        }
        if (v < prev) total -= v;
        else { total += v; prev = v; }
    }
    return nv_num(neg ? -total : total);
}

FN(f_base)
{
    NUM(0, x);
    NUM(1, radix);
    ONUM(2, minlen, 0);
    x = trunc(x);
    radix = trunc(radix);
    if (x < 0 || x >= 9007199254740992.0 || radix < 2 || radix > 36 || minlen < 0 || minlen > 255) return nv_err(NE_NUM);
    char buf[300];
    int k = 0;
    unsigned long long v = (unsigned long long)x;
    do {
        int d = (int)(v % (unsigned long long)radix);
        buf[k++] = (char)(d < 10 ? '0' + d : 'A' + d - 10);
        v /= (unsigned long long)radix;
    } while (v);
    while (k < (int)minlen) buf[k++] = '0';
    for (int i = 0; i < k / 2; i++) { char t = buf[i]; buf[i] = buf[k - 1 - i]; buf[k - 1 - i] = t; }
    return nv_str(e->arena, buf, (size_t)k);
}

FN(f_decimal)
{
    (void)argc;
    STR(0, s);
    NUM(1, radix);
    radix = trunc(radix);
    if (radix < 2 || radix > 36) return nv_err(NE_NUM);
    double v = 0;
    for (uint32_t i = 0; i < s->len; i++) {
        char c = (char)toupper((unsigned char)s->s[i]);
        int d = isdigit((unsigned char)c) ? c - '0' : (c >= 'A' && c <= 'Z') ? c - 'A' + 10 : 99;
        if (d >= radix) return nv_err(NE_NUM);
        v = v * radix + d;
    }
    RET(v);
}

/* ---- SUBTOTAL / AGGREGATE ---- */

static bool is_subtotal_formula(NsCell *cell)
{
    if (!cell || !cell->f) return false;
    const char *t = cell->f->text;
    return strncmp(t, "SUBTOTAL(", 9) == 0 || strncmp(t, "AGGREGATE(", 10) == 0;
}

typedef struct {
    NsEval  *e;
    NumList *nums;
    double   counta;
    bool     skip_hidden;
    bool     skip_nested;
    bool     skip_errors;
    NsErr    err;
    NsRef   *ref;
    NsSheet *sheet;
} SubCtx;

static bool sub_visit(void *ctx, NsValue v, bool from_ref, uint32_t r, uint32_t c)
{
    SubCtx *s = ctx;
    if (from_ref && s->sheet) {
        uint32_t row = s->ref->r1 + r, col = s->ref->c1 + c;
        if (row < s->sheet->nrowdim) {
            NsDim *d = &s->sheet->rowdim[row];
            if (d->filtered || (s->skip_hidden && d->hidden)) return true;
        }
        if (s->skip_nested && is_subtotal_formula(ns_cell_get(s->sheet, row, col))) return true;
    }
    if (v.t == NV_ERR) {
        if (s->skip_errors) return true;
        s->err = (NsErr)v.err;
        return false;
    }
    if (v.t != NV_BLANK) s->counta += 1;
    if (v.t == NV_NUM) nl_push(s->nums, v.n);
    return true;
}

static NsValue stat_from_list(int fn, NumList *l, double counta, double k, bool has_k);

static NsValue collect_sub(NsEval *e, int argc, NsValue *argv, bool skip_hidden, bool skip_nested, bool skip_errors,
                           NumList *nums, double *counta)
{
    SubCtx s = {e, nums, 0, skip_hidden, skip_nested, skip_errors, NE_NONE, NULL, NULL};
    for (int i = 0; i < argc; i++) {
        NsValue v = argv[i];
        if (v.t == NV_REF) {
            s.ref = v.r;
            s.sheet = ns_book_sheet_by_id(e->book, v.r->sheet_id);
            if (!s.sheet) return nv_err(NE_REF);
        } else {
            s.ref = NULL;
            s.sheet = NULL;
        }
        ns_foreach(e, v, false, sub_visit, &s);
        if (s.err) return nv_err(s.err);
    }
    *counta = s.counta;
    return nv_blank();
}

static double list_mean(NumList *l)
{
    double s = 0;
    for (size_t i = 0; i < l->n; i++) s += l->v[i];
    return s / (double)l->n;
}

static double list_var(NumList *l, bool sample)
{
    double m = list_mean(l), s = 0;
    for (size_t i = 0; i < l->n; i++) s += (l->v[i] - m) * (l->v[i] - m);
    return s / (double)(l->n - (sample ? 1 : 0));
}

static double percentile_inc(double *v, size_t n, double p)
{
    double h = (double)(n - 1) * p;
    size_t lo = (size_t)floor(h);
    if (lo + 1 >= n) return v[n - 1];
    return v[lo] + (h - (double)lo) * (v[lo + 1] - v[lo]);
}

static NsValue stat_from_list(int fn, NumList *l, double counta, double k, bool has_k)
{
    switch (fn) {
    case 1: if (!l->n) return nv_err(NE_DIV0); RET(list_mean(l));
    case 2: return nv_num((double)l->n);
    case 3: return nv_num(counta);
    case 4: { if (!l->n) return nv_num(0); double m = -INFINITY; for (size_t i = 0; i < l->n; i++) if (l->v[i] > m) m = l->v[i]; return nv_num(m); }
    case 5: { if (!l->n) return nv_num(0); double m = INFINITY; for (size_t i = 0; i < l->n; i++) if (l->v[i] < m) m = l->v[i]; return nv_num(m); }
    case 6: { double p = l->n ? 1 : 0; for (size_t i = 0; i < l->n; i++) p *= l->v[i]; RET(p); }
    case 7: if (l->n < 2) return nv_err(NE_DIV0); RET(sqrt(list_var(l, true)));
    case 8: if (!l->n) return nv_err(NE_DIV0); RET(sqrt(list_var(l, false)));
    case 9: { double s = 0; for (size_t i = 0; i < l->n; i++) s += l->v[i]; RET(s); }
    case 10: if (l->n < 2) return nv_err(NE_DIV0); RET(list_var(l, true));
    case 11: if (!l->n) return nv_err(NE_DIV0); RET(list_var(l, false));
    case 12: {
        if (!l->n) return nv_err(NE_NUM);
        ns_sort(l->v, l->n, sizeof(double), ns_cmp_double);
        RET(percentile_inc(l->v, l->n, 0.5));
    }
    case 13: {
        if (!l->n) return nv_err(NE_NA);
        ns_sort(l->v, l->n, sizeof(double), ns_cmp_double);
        double best = l->v[0];
        size_t bestc = 0;
        for (size_t i = 0; i < l->n;) {
            size_t j = i;
            while (j < l->n && l->v[j] == l->v[i]) j++;
            if (j - i > bestc) { bestc = j - i; best = l->v[i]; }
            i = j;
        }
        if (bestc < 2) return nv_err(NE_NA);
        return nv_num(best);
    }
    case 14: case 15: {
        if (!has_k) return nv_err(NE_VALUE);
        size_t kk = (size_t)k;
        if (k < 1 || kk > l->n) return nv_err(NE_NUM);
        ns_sort(l->v, l->n, sizeof(double), ns_cmp_double);
        return nv_num(fn == 14 ? l->v[l->n - kk] : l->v[kk - 1]);
    }
    case 16: case 17: case 18: case 19: {
        if (!has_k || !l->n) return nv_err(NE_NUM);
        double p = fn == 17 || fn == 19 ? k / 4 : k;
        if (fn == 17 || fn == 19) { if (k != trunc(k) || k < 0 || k > 4) return nv_err(NE_NUM); }
        ns_sort(l->v, l->n, sizeof(double), ns_cmp_double);
        if (fn == 16 || fn == 17) {
            if (p < 0 || p > 1) return nv_err(NE_NUM);
            RET(percentile_inc(l->v, l->n, p));
        }
        double h = (double)(l->n + 1) * p;
        if (h < 1 || h > (double)l->n) return nv_err(NE_NUM);
        size_t lo = (size_t)floor(h);
        if (lo >= l->n) return nv_num(l->v[l->n - 1]);
        RET(l->v[lo - 1] + (h - (double)lo) * (l->v[lo] - l->v[lo - 1]));
    }
    default: return nv_err(NE_VALUE);
    }
}

FN(f_subtotal)
{
    NUM(0, fn);
    int f = (int)trunc(fn);
    bool skip_hidden = f > 100;
    if (skip_hidden) f -= 100;
    if (f < 1 || f > 11) return nv_err(NE_VALUE);
    NumList l = {0};
    double counta = 0;
    NsValue r = collect_sub(e, argc - 1, argv + 1, skip_hidden, true, false, &l, &counta);
    if (r.t == NV_ERR) { nl_free(&l); return r; }
    NsValue out = stat_from_list(f, &l, counta, 0, false);
    nl_free(&l);
    return out;
}

FN(f_aggregate)
{
    NUM(0, fn);
    NUM(1, opt);
    int f = (int)trunc(fn), o = (int)trunc(opt);
    if (f < 1 || f > 19 || o < 0 || o > 7) return nv_err(NE_VALUE);
    bool skip_nested = o == 0 || o == 1 || o == 2 || o == 3;
    bool skip_hidden = o == 1 || o == 3 || o == 5 || o == 7;
    bool skip_errors = o == 2 || o == 3 || o == 6 || o == 7;
    NumList l = {0};
    double counta = 0;
    int nrefs = argc - 2;
    double k = 0;
    bool has_k = false;
    if (f >= 14) {
        if (argc < 4) return nv_err(NE_VALUE);
        NsErr err = NE_VALUE;
        if (!ns_to_num(e, argv[argc - 1], &k, &err)) return nv_err(err);
        has_k = true;
        nrefs = argc - 3;
    }
    NsValue r = collect_sub(e, nrefs, argv + 2, skip_hidden, skip_nested, skip_errors, &l, &counta);
    if (r.t == NV_ERR) { nl_free(&l); return r; }
    NsValue out = stat_from_list(f, &l, counta, k, has_k);
    nl_free(&l);
    return out;
}

#define M_(name, mn, mx, sc, rf, fl, fn, args, desc) {name, mn, mx, NS_CAT_MATH, fl, sc, rf, fn, NULL, args, desc}

const NsFunc ns_fn_math[] = {
    M_("ABS", 1, 1, S_(1), 0, 0, f_abs, "number", "Absolute value"),
    M_("ACOS", 1, 1, S_(1), 0, 0, f_acos, "number", "Arccosine in radians"),
    M_("ACOSH", 1, 1, S_(1), 0, 0, f_acosh, "number", "Inverse hyperbolic cosine"),
    M_("ACOT", 1, 1, S_(1), 0, FN_XLFN, f_acot, "number", "Arccotangent in radians"),
    M_("ACOTH", 1, 1, S_(1), 0, FN_XLFN, f_acoth, "number", "Inverse hyperbolic cotangent"),
    M_("AGGREGATE", 3, 255, S_(2), SALL, 0, f_aggregate, "function_num, options, ref1, [ref2|k]", "Aggregate with options to ignore hidden rows, errors and nested subtotals"),
    M_("ARABIC", 1, 1, S_(1), 0, FN_XLFN, f_arabic, "text", "Roman numeral to number"),
    M_("ASIN", 1, 1, S_(1), 0, 0, f_asin, "number", "Arcsine in radians"),
    M_("ASINH", 1, 1, S_(1), 0, 0, f_asinh, "number", "Inverse hyperbolic sine"),
    M_("ATAN", 1, 1, S_(1), 0, 0, f_atan, "number", "Arctangent in radians"),
    M_("ATAN2", 2, 2, S_(2), 0, 0, f_atan2, "x_num, y_num", "Arctangent of y/x in the correct quadrant"),
    M_("ATANH", 1, 1, S_(1), 0, 0, f_atanh, "number", "Inverse hyperbolic tangent"),
    M_("BASE", 2, 3, S_(3), 0, FN_XLFN, f_base, "number, radix, [min_length]", "Number to text in another base"),
    M_("CEILING", 2, 2, S_(2), 0, 0, f_ceiling, "number, significance", "Round up to a multiple of significance"),
    M_("CEILING.MATH", 1, 3, S_(3), 0, FN_XLFN, f_ceiling_math, "number, [significance], [mode]", "Round up to a multiple"),
    M_("CEILING.PRECISE", 1, 2, S_(2), 0, FN_XLFN, f_ceiling_precise, "number, [significance]", "Round up to a multiple regardless of sign"),
    M_("COMBIN", 2, 2, S_(2), 0, 0, f_combin, "number, number_chosen", "Number of combinations"),
    M_("COMBINA", 2, 2, S_(2), 0, FN_XLFN, f_combina, "number, number_chosen", "Combinations with repetition"),
    M_("COS", 1, 1, S_(1), 0, 0, f_cos, "number", "Cosine"),
    M_("COSH", 1, 1, S_(1), 0, 0, f_cosh, "number", "Hyperbolic cosine"),
    M_("COT", 1, 1, S_(1), 0, FN_XLFN, f_cot, "number", "Cotangent"),
    M_("COTH", 1, 1, S_(1), 0, FN_XLFN, f_coth, "number", "Hyperbolic cotangent"),
    M_("CSC", 1, 1, S_(1), 0, FN_XLFN, f_csc, "number", "Cosecant"),
    M_("CSCH", 1, 1, S_(1), 0, FN_XLFN, f_csch, "number", "Hyperbolic cosecant"),
    M_("DECIMAL", 2, 2, S_(2), 0, FN_XLFN, f_decimal, "text, radix", "Text in a base to a number"),
    M_("DEGREES", 1, 1, S_(1), 0, 0, f_degrees, "angle", "Radians to degrees"),
    M_("EVEN", 1, 1, S_(1), 0, 0, f_even, "number", "Round away from zero to an even integer"),
    M_("EXP", 1, 1, S_(1), 0, 0, f_exp, "number", "e raised to a power"),
    M_("FACT", 1, 1, S_(1), 0, 0, f_fact, "number", "Factorial"),
    M_("FACTDOUBLE", 1, 1, S_(1), 0, 0, f_factdouble, "number", "Double factorial"),
    M_("FLOOR", 2, 2, S_(2), 0, 0, f_floor, "number, significance", "Round down to a multiple of significance"),
    M_("FLOOR.MATH", 1, 3, S_(3), 0, FN_XLFN, f_floor_math, "number, [significance], [mode]", "Round down to a multiple"),
    M_("FLOOR.PRECISE", 1, 2, S_(2), 0, FN_XLFN, f_floor_precise, "number, [significance]", "Round down to a multiple regardless of sign"),
    M_("GCD", 1, 255, 0, SALL, 0, f_gcd, "number1, [number2], ...", "Greatest common divisor"),
    M_("INT", 1, 1, S_(1), 0, 0, f_int, "number", "Round down to an integer"),
    M_("ISO.CEILING", 1, 2, S_(2), 0, 0, f_ceiling_precise, "number, [significance]", "Round up to a multiple regardless of sign"),
    M_("LCM", 1, 255, 0, SALL, 0, f_lcm, "number1, [number2], ...", "Least common multiple"),
    M_("LN", 1, 1, S_(1), 0, 0, f_ln, "number", "Natural logarithm"),
    M_("LOG", 1, 2, S_(2), 0, 0, f_log, "number, [base]", "Logarithm to a base (default 10)"),
    M_("LOG10", 1, 1, S_(1), 0, 0, f_log10, "number", "Base-10 logarithm"),
    M_("MDETERM", 1, 1, 0, 0, 0, f_mdeterm, "array", "Matrix determinant"),
    M_("MINVERSE", 1, 1, 0, 0, 0, f_minverse, "array", "Matrix inverse"),
    M_("MMULT", 2, 2, 0, 0, 0, f_mmult, "array1, array2", "Matrix product"),
    M_("MOD", 2, 2, S_(2), 0, 0, f_mod, "number, divisor", "Remainder with the sign of the divisor"),
    M_("MROUND", 2, 2, S_(2), 0, 0, f_mround, "number, multiple", "Round to the nearest multiple"),
    M_("MULTINOMIAL", 1, 255, 0, SALL, 0, f_multinomial, "number1, [number2], ...", "Multinomial coefficient"),
    M_("MUNIT", 1, 1, S_(1), 0, FN_XLFN, f_munit, "dimension", "Identity matrix"),
    M_("ODD", 1, 1, S_(1), 0, 0, f_odd, "number", "Round away from zero to an odd integer"),
    M_("PI", 0, 0, 0, 0, 0, f_pi, "", "The constant pi"),
    M_("POWER", 2, 2, S_(2), 0, 0, f_power, "number, power", "Number raised to a power"),
    M_("PRODUCT", 1, 255, 0, SALL, 0, f_product, "number1, [number2], ...", "Product of numbers"),
    M_("QUOTIENT", 2, 2, S_(2), 0, 0, f_quotient, "numerator, denominator", "Integer part of a division"),
    M_("RADIANS", 1, 1, S_(1), 0, 0, f_radians, "angle", "Degrees to radians"),
    M_("RAND", 0, 0, 0, 0, FN_VOLATILE, f_rand, "", "Random number in [0,1)"),
    M_("RANDARRAY", 0, 5, 0, 0, FN_VOLATILE | FN_XLFN, f_randarray, "[rows], [columns], [min], [max], [integer]", "Array of random numbers"),
    M_("RANDBETWEEN", 2, 2, S_(2), 0, FN_VOLATILE, f_randbetween, "bottom, top", "Random integer in a range"),
    M_("ROMAN", 1, 2, S_(2), 0, 0, f_roman, "number, [form]", "Number to Roman numerals (classic form)"),
    M_("ROUND", 2, 2, S_(2), 0, 0, f_round, "number, num_digits", "Round half away from zero"),
    M_("ROUNDDOWN", 2, 2, S_(2), 0, 0, f_rounddown, "number, num_digits", "Round toward zero"),
    M_("ROUNDUP", 2, 2, S_(2), 0, 0, f_roundup, "number, num_digits", "Round away from zero"),
    M_("SEC", 1, 1, S_(1), 0, FN_XLFN, f_sec, "number", "Secant"),
    M_("SECH", 1, 1, S_(1), 0, FN_XLFN, f_sech, "number", "Hyperbolic secant"),
    M_("SEQUENCE", 1, 4, 0, 0, FN_XLFN, f_sequence, "rows, [columns], [start], [step]", "Array of sequential numbers"),
    M_("SERIESSUM", 4, 4, S_(3), 0, 0, f_seriessum, "x, n, m, coefficients", "Sum of a power series"),
    M_("SIGN", 1, 1, S_(1), 0, 0, f_sign, "number", "Sign of a number"),
    M_("SIN", 1, 1, S_(1), 0, 0, f_sin, "number", "Sine"),
    M_("SINH", 1, 1, S_(1), 0, 0, f_sinh, "number", "Hyperbolic sine"),
    M_("SQRT", 1, 1, S_(1), 0, 0, f_sqrt, "number", "Square root"),
    M_("SQRTPI", 1, 1, S_(1), 0, 0, f_sqrtpi, "number", "Square root of number times pi"),
    M_("SUBTOTAL", 2, 255, S_(1), SALL & ~1u, 0, f_subtotal, "function_num, ref1, [ref2], ...", "Subtotal that skips filtered rows and nested subtotals"),
    M_("SUM", 1, 255, 0, SALL, 0, f_sum, "number1, [number2], ...", "Sum of numbers"),
    M_("SUMIF", 2, 3, 0, R_(0) | R_(2), 0, f_sumif, "range, criteria, [sum_range]", "Sum of cells meeting a criterion"),
    M_("SUMIFS", 3, 255, 0, SALL, 0, f_sumifs, "sum_range, criteria_range1, criteria1, ...", "Sum of cells meeting several criteria"),
    M_("SUMPRODUCT", 1, 255, 0, 0, 0, f_sumproduct, "array1, [array2], ...", "Sum of products of corresponding elements"),
    M_("SUMSQ", 1, 255, 0, SALL, 0, f_sumsq, "number1, [number2], ...", "Sum of squares"),
    M_("SUMX2MY2", 2, 2, 0, 0, 0, f_sumx2my2, "array_x, array_y", "Sum of differences of squares"),
    M_("SUMX2PY2", 2, 2, 0, 0, 0, f_sumx2py2, "array_x, array_y", "Sum of sums of squares"),
    M_("SUMXMY2", 2, 2, 0, 0, 0, f_sumxmy2, "array_x, array_y", "Sum of squared differences"),
    M_("TAN", 1, 1, S_(1), 0, 0, f_tan, "number", "Tangent"),
    M_("TANH", 1, 1, S_(1), 0, 0, f_tanh, "number", "Hyperbolic tangent"),
    M_("TRUNC", 1, 2, S_(2), 0, 0, f_trunc, "number, [num_digits]", "Truncate to a number of digits"),
};
const size_t ns_fn_math_count = NS_COUNT(ns_fn_math);
