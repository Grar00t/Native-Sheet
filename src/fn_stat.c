/* Statistical functions and probability distributions. */
#include "ns_fn.h"

#ifndef M_PI
#define M_PI 3.14159265358979323846
#endif

/* ===================================================================== */
/* Special functions                                                      */
/* ===================================================================== */

double ns_norm_s_cdf(double z) { return 0.5 * erfc(-z / sqrt(2.0)); }

/* Wichura, Algorithm AS 241 (PPND16), about 16 significant digits. */
double ns_norm_s_inv(double p)
{
    if (!(p > 0 && p < 1)) return NAN;
    double q = p - 0.5, r, val;
    if (fabs(q) <= 0.425) {
        r = 0.180625 - q * q;
        return q * (((((((r * 2509.0809287301226727 + 33430.575583588128105) * r + 67265.770927008700853) * r +
                         45921.953931549871457) * r + 13731.693765509461125) * r + 1971.5909503065514427) * r +
                      133.14166789178437745) * r + 3.387132872796366608) /
               (((((((r * 5226.495278852545925 + 28729.085735721942674) * r + 39307.89580009271061) * r +
                    21213.794301586595867) * r + 5394.1960214247511077) * r + 687.1870074920579083) * r +
                 42.313330701600911252) * r + 1.0);
    }
    r = q < 0 ? p : 1 - p;
    r = sqrt(-log(r));
    if (r <= 5) {
        r -= 1.6;
        val = (((((((r * 7.7454501427834140764e-4 + 0.0227238449892691845833) * r + 0.24178072517745061177) * r +
                   1.27045825245236838258) * r + 3.64784832476320460504) * r + 5.7694972214606914055) * r +
                4.6303378461565452959) * r + 1.42343711074968357734) /
              (((((((r * 1.05075007164441684324e-9 + 5.475938084995344946e-4) * r + 0.0151986665636164571966) * r +
                   0.14810397642748007459) * r + 0.68976733498510000455) * r + 1.6763848301838038494) * r +
                2.05319162663775882187) * r + 1.0);
    } else {
        r -= 5;
        val = (((((((r * 2.01033439929228813265e-7 + 2.71155556874348757815e-5) * r + 0.0012426609473880784386) * r +
                   0.026532189526576123093) * r + 0.29656057182850489123) * r + 1.7848265399172913358) * r +
                5.4637849111641143699) * r + 6.6579046435011037772) /
              (((((((r * 2.04426310338993978564e-15 + 1.4215117583164458887e-7) * r + 1.8463183175100546818e-5) * r +
                   7.868691311456132591e-4) * r + 0.0148753612908506148525) * r + 0.13692988092273580531) * r +
                0.59983220655588793769) * r + 1.0);
    }
    return q < 0 ? -val : val;
}

/* Regularised lower incomplete gamma P(a,x): series or continued fraction. */
double ns_gamma_p(double a, double x)
{
    if (x <= 0) return 0;
    if (x < a + 1) {
        double ap = a, sum = 1.0 / a, del = sum;
        for (int n = 0; n < 10000; n++) {
            ap += 1;
            del *= x / ap;
            sum += del;
            if (fabs(del) < fabs(sum) * 1e-16) break;
        }
        return sum * exp(-x + a * log(x) - lgamma(a));
    }
    double b = x + 1 - a, c = 1e300, d = 1 / b, h = d;
    for (int i = 1; i < 10000; i++) {
        double an = -i * (i - a);
        b += 2;
        d = an * d + b;
        if (fabs(d) < 1e-300) d = 1e-300;
        c = b + an / c;
        if (fabs(c) < 1e-300) c = 1e-300;
        d = 1 / d;
        double del = d * c;
        h *= del;
        if (fabs(del - 1) < 1e-16) break;
    }
    return 1 - exp(-x + a * log(x) - lgamma(a)) * h;
}

static double betacf(double a, double b, double x)
{
    double qab = a + b, qap = a + 1, qam = a - 1, c = 1, d = 1 - qab * x / qap;
    if (fabs(d) < 1e-300) d = 1e-300;
    d = 1 / d;
    double h = d;
    for (int m = 1; m <= 10000; m++) {
        int m2 = 2 * m;
        double aa = m * (b - m) * x / ((qam + m2) * (a + m2));
        d = 1 + aa * d;
        if (fabs(d) < 1e-300) d = 1e-300;
        c = 1 + aa / c;
        if (fabs(c) < 1e-300) c = 1e-300;
        d = 1 / d;
        h *= d * c;
        aa = -(a + m) * (qab + m) * x / ((a + m2) * (qap + m2));
        d = 1 + aa * d;
        if (fabs(d) < 1e-300) d = 1e-300;
        c = 1 + aa / c;
        if (fabs(c) < 1e-300) c = 1e-300;
        d = 1 / d;
        double del = d * c;
        h *= del;
        if (fabs(del - 1) < 1e-16) break;
    }
    return h;
}

double ns_beta_i(double a, double b, double x)
{
    if (x <= 0) return 0;
    if (x >= 1) return 1;
    double bt = exp(lgamma(a + b) - lgamma(a) - lgamma(b) + a * log(x) + b * log(1 - x));
    if (x < (a + 1) / (a + b + 2)) return bt * betacf(a, b, x) / a;
    return 1 - bt * betacf(b, a, 1 - x) / b;
}

double ns_t_cdf(double t, double df)
{
    double x = df / (df + t * t);
    double p = 0.5 * ns_beta_i(df / 2, 0.5, x);
    return t > 0 ? 1 - p : p;
}

double ns_f_cdf(double f, double d1, double d2)
{
    if (f <= 0) return 0;
    return ns_beta_i(d1 / 2, d2 / 2, d1 * f / (d1 * f + d2));
}

double ns_chisq_cdf(double x, double df) { return x <= 0 ? 0 : ns_gamma_p(df / 2, x / 2); }

typedef double (*Cdf)(double x, const double *prm);

/* Bisection on a monotone CDF. Accurate to roughly 1e-15 relative. */
static double invert(Cdf f, const double *prm, double p, double lo, double hi, bool grow)
{
    if (grow) {
        int k = 0;
        while (f(hi, prm) < p && hi < 1e300 && k++ < 2000) { lo = hi; hi *= 2; }
    }
    for (int i = 0; i < 400; i++) {
        double mid = 0.5 * (lo + hi);
        if (mid == lo || mid == hi) break;
        if (f(mid, prm) < p) lo = mid;
        else hi = mid;
    }
    return 0.5 * (lo + hi);
}

static double cdf_t(double x, const double *p) { return ns_t_cdf(x, p[0]); }
static double cdf_f(double x, const double *p) { return ns_f_cdf(x, p[0], p[1]); }
static double cdf_chi(double x, const double *p) { return ns_chisq_cdf(x, p[0]); }
static double cdf_gamma(double x, const double *p) { return ns_gamma_p(p[0], x / p[1]); }
static double cdf_beta(double x, const double *p) { return ns_beta_i(p[0], p[1], x); }

static double t_inv(double p, double df)
{
    if (p == 0.5) return 0;
    if (p < 0.5) return -t_inv(1 - p, df);
    double prm[1] = {df};
    return invert(cdf_t, prm, p, 0, 8, true);
}

/* ===================================================================== */
/* Shared collection                                                      */
/* ===================================================================== */

static NsErr nums(NsEval *e, int argc, NsValue *argv, int mode, NumList *l)
{
    return ns_collect_numbers(e, argc, argv, mode, l);
}

#define COLLECT(mode)                                                   \
    NumList l = {0};                                                    \
    do {                                                                \
        NsErr err_ = nums(e, argc, argv, mode, &l);                     \
        if (err_) { nl_free(&l); return nv_err(err_); }                 \
    } while (0)

static double mean_of(const NumList *l)
{
    double s = 0;
    for (size_t i = 0; i < l->n; i++) s += l->v[i];
    return s / (double)l->n;
}

static double devsq_of(const NumList *l)
{
    double m = mean_of(l), s = 0;
    for (size_t i = 0; i < l->n; i++) s += (l->v[i] - m) * (l->v[i] - m);
    return s;
}

/* Pairs of numbers at matching positions of two arguments. */
static NsErr pairs(NsEval *e, NsValue a, NsValue b, NumList *x, NumList *y, bool require_same)
{
    NsErr err = NE_VALUE;
    NsArray *A = ns_to_array(e, a, &err);
    if (!A) return err;
    NsArray *B = ns_to_array(e, b, &err);
    if (!B) return err;
    size_t na = (size_t)A->rows * A->cols, nb = (size_t)B->rows * B->cols;
    if (na != nb) {
        if (require_same) return NE_NA;
        if (na > nb) na = nb;
    }
    for (size_t i = 0; i < na; i++) {
        NsValue p = A->v[i], q = B->v[i];
        if (p.t == NV_ERR) return (NsErr)p.err;
        if (q.t == NV_ERR) return (NsErr)q.err;
        if (p.t == NV_NUM && q.t == NV_NUM) { nl_push(x, p.n); nl_push(y, q.n); }
    }
    return NE_NONE;
}

/* ===================================================================== */
/* Averages, counts and extremes                                          */
/* ===================================================================== */

FN(f_average)
{
    COLLECT(NC_DEFAULT);
    if (!l.n) { nl_free(&l); return nv_err(NE_DIV0); }
    double m = mean_of(&l);
    nl_free(&l);
    RET(m);
}

FN(f_averagea)
{
    COLLECT(NC_A);
    if (!l.n) { nl_free(&l); return nv_err(NE_DIV0); }
    double m = mean_of(&l);
    nl_free(&l);
    RET(m);
}

FN(f_averageif) { return ns_averageif(e, argc, argv); }

FN(f_averageifs)
{
    if (argc % 2 == 0) return nv_err(NE_VALUE);
    IfsAcc acc;
    NsValue r = ns_ifs_aggregate(e, argv[0], (argc - 1) / 2, argv + 1, &acc);
    if (r.t == NV_ERR) return r;
    if (acc.count == 0) return nv_err(NE_DIV0);
    RET(acc.sum / acc.count);
}

FN(f_maxifs)
{
    if (argc % 2 == 0) return nv_err(NE_VALUE);
    IfsAcc acc;
    NsValue r = ns_ifs_aggregate(e, argv[0], (argc - 1) / 2, argv + 1, &acc);
    if (r.t == NV_ERR) return r;
    return nv_num(acc.any ? acc.max : 0);
}

FN(f_minifs)
{
    if (argc % 2 == 0) return nv_err(NE_VALUE);
    IfsAcc acc;
    NsValue r = ns_ifs_aggregate(e, argv[0], (argc - 1) / 2, argv + 1, &acc);
    if (r.t == NV_ERR) return r;
    return nv_num(acc.any ? acc.min : 0);
}

FN(f_countifs)
{
    if (argc % 2) return nv_err(NE_VALUE);
    IfsAcc acc;
    NsValue r = ns_ifs_aggregate(e, nv_missing(), argc / 2, argv, &acc);
    if (r.t == NV_ERR) return r;
    return nv_num(acc.count);
}

typedef struct { double n; } CountCtx;

static bool count_num(void *ctx, NsValue v, bool fr, uint32_t r, uint32_t c)
{
    (void)fr; (void)r; (void)c;
    if (v.t == NV_NUM) ((CountCtx *)ctx)->n++;
    return true;
}

static bool count_nonblank(void *ctx, NsValue v, bool fr, uint32_t r, uint32_t c)
{
    (void)fr; (void)r; (void)c;
    if (v.t != NV_BLANK && v.t != NV_MISSING) ((CountCtx *)ctx)->n++;
    return true;
}

FN(f_count)
{
    CountCtx c = {0};
    for (int i = 0; i < argc; i++) {
        NsValue v = argv[i];
        if (v.t == NV_REF || v.t == NV_ARR) ns_foreach(e, v, false, count_num, &c);
        else if (v.t == NV_NUM || v.t == NV_BOOL) c.n++;
        else if (v.t == NV_STR) {
            double d;
            if (ns_parse_number_text(v.s->s, v.s->len, &d, NULL)) c.n++;
        }
    }
    return nv_num(c.n);
}

FN(f_counta)
{
    CountCtx c = {0};
    for (int i = 0; i < argc; i++) {
        NsValue v = argv[i];
        if (v.t == NV_REF || v.t == NV_ARR) ns_foreach(e, v, false, count_nonblank, &c);
        else if (v.t != NV_MISSING) c.n++;
    }
    return nv_num(c.n);
}

static bool count_blank(void *ctx, NsValue v, bool fr, uint32_t r, uint32_t c)
{
    (void)fr; (void)r; (void)c;
    if (v.t == NV_BLANK || (v.t == NV_STR && v.s->len == 0)) ((CountCtx *)ctx)->n++;
    return true;
}

FN(f_countblank)
{
    (void)argc;
    NsValue v = argv[0];
    if (v.t == NV_REF) {
        /* blank = area - nonblank + empty strings */
        CountCtx nb = {0}, empty = {0};
        ns_foreach(e, v, false, count_nonblank, &nb);
        ns_foreach(e, v, false, count_blank, &empty);
        double area = (double)(v.r->r2 - v.r->r1 + 1) * (double)(v.r->c2 - v.r->c1 + 1);
        return nv_num(area - nb.n + empty.n);
    }
    CountCtx c = {0};
    ns_foreach(e, v, true, count_blank, &c);
    return nv_num(c.n);
}

typedef struct { NsCriteria crit; double n, seen; } CountIfCtx;

static bool countif_visit(void *ctx, NsValue v, bool fr, uint32_t r, uint32_t c)
{
    (void)fr; (void)r; (void)c;
    CountIfCtx *ci = ctx;
    ci->seen++;
    if (ns_criteria_match(&ci->crit, v)) ci->n++;
    return true;
}

FN(f_countif)
{
    (void)argc;
    CountIfCtx c;
    memset(&c, 0, sizeof c);
    ns_criteria_parse(e, argv[1], &c.crit);
    NsValue v = argv[0];
    ns_foreach(e, v, false, countif_visit, &c);
    if (v.t == NV_REF && ns_criteria_match(&c.crit, nv_blank())) {
        double area = (double)(v.r->r2 - v.r->r1 + 1) * (double)(v.r->c2 - v.r->c1 + 1);
        c.n += area - c.seen;
    }
    return nv_num(c.n);
}

static NsValue extreme(NsEval *e, int argc, NsValue *argv, int mode, bool max)
{
    COLLECT(mode);
    double m = 0;
    for (size_t i = 0; i < l.n; i++)
        if (i == 0 || (max ? l.v[i] > m : l.v[i] < m)) m = l.v[i];
    nl_free(&l);
    return nv_num(m);
}

FN(f_max) { return extreme(e, argc, argv, NC_DEFAULT, true); }
FN(f_min) { return extreme(e, argc, argv, NC_DEFAULT, false); }
FN(f_maxa) { return extreme(e, argc, argv, NC_A, true); }
FN(f_mina) { return extreme(e, argc, argv, NC_A, false); }

FN(f_median)
{
    COLLECT(NC_DEFAULT);
    if (!l.n) { nl_free(&l); return nv_err(NE_NUM); }
    ns_sort(l.v, l.n, sizeof(double), ns_cmp_double);
    double m = l.n % 2 ? l.v[l.n / 2] : (l.v[l.n / 2 - 1] + l.v[l.n / 2]) / 2;
    nl_free(&l);
    return nv_num(m);
}

static NsValue modes(NsEval *e, int argc, NsValue *argv, bool multi)
{
    COLLECT(NC_DEFAULT);
    if (!l.n) { nl_free(&l); return nv_err(NE_NA); }
    /* Keep first-appearance order for ties, like other spreadsheet programs. */
    size_t best = 1;
    double *counts = ns_arena_alloc(e->arena, sizeof(double) * l.n);
    for (size_t i = 0; i < l.n; i++) {
        size_t c = 0;
        for (size_t j = 0; j < l.n; j++) if (l.v[j] == l.v[i]) c++;
        counts[i] = (double)c;
        if (c > best) best = c;
    }
    if (best < 2) { nl_free(&l); return nv_err(NE_NA); }
    if (!multi) {
        for (size_t i = 0; i < l.n; i++)
            if (counts[i] == (double)best) { double v = l.v[i]; nl_free(&l); return nv_num(v); }
    }
    NumList out = {0};
    for (size_t i = 0; i < l.n; i++) {
        if (counts[i] != (double)best) continue;
        bool dup = false;
        for (size_t k = 0; k < out.n; k++) if (out.v[k] == l.v[i]) dup = true;
        if (!dup) nl_push(&out, l.v[i]);
    }
    NsArray *a = ns_array_new(e->arena, (uint32_t)out.n, 1);
    for (size_t i = 0; i < out.n; i++) a->v[i] = nv_num(out.v[i]);
    nl_free(&out);
    nl_free(&l);
    return ns_array_or_scalar(a);
}

FN(f_mode_sngl) { return modes(e, argc, argv, false); }
FN(f_mode_mult) { return modes(e, argc, argv, true); }

FN(f_geomean)
{
    COLLECT(NC_DEFAULT);
    if (!l.n) { nl_free(&l); return nv_err(NE_NUM); }
    double s = 0;
    for (size_t i = 0; i < l.n; i++) {
        if (l.v[i] <= 0) { nl_free(&l); return nv_err(NE_NUM); }
        s += log(l.v[i]);
    }
    double r = exp(s / (double)l.n);
    nl_free(&l);
    RET(r);
}

FN(f_harmean)
{
    COLLECT(NC_DEFAULT);
    if (!l.n) { nl_free(&l); return nv_err(NE_NUM); }
    double s = 0;
    for (size_t i = 0; i < l.n; i++) {
        if (l.v[i] <= 0) { nl_free(&l); return nv_err(NE_NUM); }
        s += 1 / l.v[i];
    }
    double r = (double)l.n / s;
    nl_free(&l);
    RET(r);
}

FN(f_devsq)
{
    COLLECT(NC_DEFAULT);
    if (!l.n) { nl_free(&l); return nv_err(NE_NUM); }
    double r = devsq_of(&l);
    nl_free(&l);
    RET(r);
}

FN(f_avedev)
{
    COLLECT(NC_DEFAULT);
    if (!l.n) { nl_free(&l); return nv_err(NE_NUM); }
    double m = mean_of(&l), s = 0;
    for (size_t i = 0; i < l.n; i++) s += fabs(l.v[i] - m);
    double r = s / (double)l.n;
    nl_free(&l);
    RET(r);
}

static NsValue var_common(NsEval *e, int argc, NsValue *argv, int mode, bool sample, bool sd)
{
    COLLECT(mode);
    if (l.n < (sample ? 2u : 1u)) { nl_free(&l); return nv_err(NE_DIV0); }
    double v = devsq_of(&l) / (double)(l.n - (sample ? 1 : 0));
    nl_free(&l);
    RET(sd ? sqrt(v) : v);
}

FN(f_var_s) { return var_common(e, argc, argv, NC_DEFAULT, true, false); }
FN(f_var_p) { return var_common(e, argc, argv, NC_DEFAULT, false, false); }
FN(f_vara) { return var_common(e, argc, argv, NC_A, true, false); }
FN(f_varpa) { return var_common(e, argc, argv, NC_A, false, false); }
FN(f_stdev_s) { return var_common(e, argc, argv, NC_DEFAULT, true, true); }
FN(f_stdev_p) { return var_common(e, argc, argv, NC_DEFAULT, false, true); }
FN(f_stdeva) { return var_common(e, argc, argv, NC_A, true, true); }
FN(f_stdevpa) { return var_common(e, argc, argv, NC_A, false, true); }

FN(f_skew)
{
    COLLECT(NC_DEFAULT);
    double n = (double)l.n;
    if (n < 3) { nl_free(&l); return nv_err(NE_DIV0); }
    double m = mean_of(&l), sd = sqrt(devsq_of(&l) / (n - 1)), s = 0;
    if (sd == 0) { nl_free(&l); return nv_err(NE_DIV0); }
    for (size_t i = 0; i < l.n; i++) s += pow((l.v[i] - m) / sd, 3);
    nl_free(&l);
    RET(n / ((n - 1) * (n - 2)) * s);
}

FN(f_skew_p)
{
    COLLECT(NC_DEFAULT);
    double n = (double)l.n;
    if (n < 1) { nl_free(&l); return nv_err(NE_DIV0); }
    double m = mean_of(&l), sd = sqrt(devsq_of(&l) / n), s = 0;
    if (sd == 0) { nl_free(&l); return nv_err(NE_DIV0); }
    for (size_t i = 0; i < l.n; i++) s += pow((l.v[i] - m) / sd, 3);
    nl_free(&l);
    RET(s / n);
}

FN(f_kurt)
{
    COLLECT(NC_DEFAULT);
    double n = (double)l.n;
    if (n < 4) { nl_free(&l); return nv_err(NE_DIV0); }
    double m = mean_of(&l), sd = sqrt(devsq_of(&l) / (n - 1)), s = 0;
    if (sd == 0) { nl_free(&l); return nv_err(NE_DIV0); }
    for (size_t i = 0; i < l.n; i++) s += pow((l.v[i] - m) / sd, 4);
    nl_free(&l);
    RET(n * (n + 1) / ((n - 1) * (n - 2) * (n - 3)) * s - 3 * (n - 1) * (n - 1) / ((n - 2) * (n - 3)));
}

FN(f_trimmean)
{
    (void)argc;
    NUM(1, pct);
    if (pct < 0 || pct >= 1) return nv_err(NE_NUM);
    NumList l = {0};
    NsErr err = nums(e, 1, argv, NC_DEFAULT, &l);
    if (err) { nl_free(&l); return nv_err(err); }
    if (!l.n) { nl_free(&l); return nv_err(NE_NUM); }
    ns_sort(l.v, l.n, sizeof(double), ns_cmp_double);
    size_t k = (size_t)floor((double)l.n * pct / 2);
    double s = 0;
    for (size_t i = k; i < l.n - k; i++) s += l.v[i];
    double r = s / (double)(l.n - 2 * k);
    nl_free(&l);
    RET(r);
}

/* ---- order statistics ---- */

static NsValue kth(NsEval *e, NsValue arr, NsValue kv, bool large)
{
    NumList l = {0};
    NsErr err = nums(e, 1, &arr, NC_DEFAULT, &l);
    if (err) { nl_free(&l); return nv_err(err); }
    double k;
    if (!ns_to_num(e, kv, &k, &err)) { nl_free(&l); return nv_err(err); }
    k = ceil(k - 1e-12);
    if (k < 1 || k > (double)l.n) { nl_free(&l); return nv_err(NE_NUM); }
    ns_sort(l.v, l.n, sizeof(double), ns_cmp_double);
    double r = large ? l.v[l.n - (size_t)k] : l.v[(size_t)k - 1];
    nl_free(&l);
    return nv_num(r);
}

FN(f_large) { (void)argc; return kth(e, argv[0], argv[1], true); }
FN(f_small) { (void)argc; return kth(e, argv[0], argv[1], false); }

static NsValue percentile(NsEval *e, NsValue arr, double p, bool exc)
{
    NumList l = {0};
    NsErr err = nums(e, 1, &arr, NC_DEFAULT, &l);
    if (err) { nl_free(&l); return nv_err(err); }
    if (!l.n) { nl_free(&l); return nv_err(NE_NUM); }
    ns_sort(l.v, l.n, sizeof(double), ns_cmp_double);
    double r;
    if (!exc) {
        if (p < 0 || p > 1) { nl_free(&l); return nv_err(NE_NUM); }
        double h = (double)(l.n - 1) * p;
        size_t lo = (size_t)floor(h);
        r = lo + 1 >= l.n ? l.v[l.n - 1] : l.v[lo] + (h - (double)lo) * (l.v[lo + 1] - l.v[lo]);
    } else {
        double h = (double)(l.n + 1) * p;
        if (p <= 0 || p >= 1 || h < 1 || h > (double)l.n) { nl_free(&l); return nv_err(NE_NUM); }
        size_t lo = (size_t)floor(h);
        r = lo >= l.n ? l.v[l.n - 1] : l.v[lo - 1] + (h - (double)lo) * (l.v[lo] - l.v[lo - 1]);
    }
    nl_free(&l);
    RET(r);
}

FN(f_percentile_inc) { (void)argc; NUM(1, p); return percentile(e, argv[0], p, false); }
FN(f_percentile_exc) { (void)argc; NUM(1, p); return percentile(e, argv[0], p, true); }

FN(f_quartile_inc)
{
    (void)argc;
    NUM(1, q);
    q = trunc(q);
    if (q < 0 || q > 4) return nv_err(NE_NUM);
    return percentile(e, argv[0], q / 4, false);
}

FN(f_quartile_exc)
{
    (void)argc;
    NUM(1, q);
    q = trunc(q);
    if (q <= 0 || q >= 4) return nv_err(NE_NUM);
    return percentile(e, argv[0], q / 4, true);
}

static NsValue percentrank(NsEval *e, int argc, NsValue *argv, bool exc)
{
    NUM(1, x);
    ONUM(2, sig, 3);
    sig = trunc(sig);
    if (sig < 1) return nv_err(NE_NUM);
    NumList l = {0};
    NsErr err = nums(e, 1, argv, NC_DEFAULT, &l);
    if (err) { nl_free(&l); return nv_err(err); }
    if (!l.n) { nl_free(&l); return nv_err(NE_NA); }
    ns_sort(l.v, l.n, sizeof(double), ns_cmp_double);
    if (x < l.v[0] || x > l.v[l.n - 1]) { nl_free(&l); return nv_err(NE_NA); }
    double rank = 0;
    size_t i = 0;
    while (i < l.n && l.v[i] < x) i++;
    if (i < l.n && l.v[i] == x) rank = (double)i;
    else rank = (double)(i - 1) + (x - l.v[i - 1]) / (l.v[i] - l.v[i - 1]);
    double r = exc ? (rank + 1) / (double)(l.n + 1) : (l.n > 1 ? rank / (double)(l.n - 1) : 1);
    nl_free(&l);
    double s = pow(10, sig);
    RET(floor(r * s + 1e-9) / s);
}

FN(f_percentrank_inc) { return percentrank(e, argc, argv, false); }
FN(f_percentrank_exc) { return percentrank(e, argc, argv, true); }

static NsValue rank_common(NsEval *e, int argc, NsValue *argv, bool avg)
{
    NUM(0, x);
    ONUM(2, order, 0);
    NumList l = {0};
    NsErr err = nums(e, 1, &argv[1], NC_DEFAULT, &l);
    if (err) { nl_free(&l); return nv_err(err); }
    double before = 0, same = 0;
    for (size_t i = 0; i < l.n; i++) {
        if (l.v[i] == x) same++;
        else if (order == 0 ? l.v[i] > x : l.v[i] < x) before++;
    }
    nl_free(&l);
    if (same == 0) return nv_err(NE_NA);
    return nv_num(avg ? before + (same + 1) / 2 : before + 1);
}

FN(f_rank_eq) { return rank_common(e, argc, argv, false); }
FN(f_rank_avg) { return rank_common(e, argc, argv, true); }

FN(f_frequency)
{
    (void)argc;
    NumList d = {0}, b = {0};
    NsErr err = nums(e, 1, &argv[0], NC_DEFAULT, &d);
    if (!err) err = nums(e, 1, &argv[1], NC_DEFAULT, &b);
    if (err) { nl_free(&d); nl_free(&b); return nv_err(err); }
    double *sorted = ns_arena_alloc(e->arena, sizeof(double) * (b.n ? b.n : 1));
    memcpy(sorted, b.v, sizeof(double) * b.n);
    ns_sort(sorted, b.n, sizeof(double), ns_cmp_double);
    double *counts = ns_arena_alloc(e->arena, sizeof(double) * (b.n + 1));
    for (size_t i = 0; i < d.n; i++) {
        size_t k = 0;
        while (k < b.n && d.v[i] > sorted[k]) k++;
        counts[k]++;
    }
    /* Report in the original bin order. */
    NsArray *a = ns_array_new(e->arena, (uint32_t)b.n + 1, 1);
    for (size_t i = 0; i < b.n; i++) {
        size_t k = 0;
        while (k < b.n && sorted[k] != b.v[i]) k++;
        a->v[i] = nv_num(counts[k]);
        counts[k] = 0; /* duplicates get 0 after the first */
    }
    a->v[b.n] = nv_num(counts[b.n]);
    nl_free(&d);
    nl_free(&b);
    return nv_array(a);
}

/* ===================================================================== */
/* Two-variable statistics                                                */
/* ===================================================================== */

typedef struct { double n, mx, my, sxx, syy, sxy; } Pair;

static NsErr pair_stats(NsEval *e, NsValue ys, NsValue xs, Pair *p)
{
    NumList x = {0}, y = {0};
    NsErr err = pairs(e, ys, xs, &y, &x, true);
    if (err) { nl_free(&x); nl_free(&y); return err; }
    memset(p, 0, sizeof *p);
    p->n = (double)x.n;
    if (x.n) {
        for (size_t i = 0; i < x.n; i++) { p->mx += x.v[i]; p->my += y.v[i]; }
        p->mx /= p->n;
        p->my /= p->n;
        for (size_t i = 0; i < x.n; i++) {
            double dx = x.v[i] - p->mx, dy = y.v[i] - p->my;
            p->sxx += dx * dx;
            p->syy += dy * dy;
            p->sxy += dx * dy;
        }
    }
    nl_free(&x);
    nl_free(&y);
    return NE_NONE;
}

FN(f_correl)
{
    (void)argc;
    Pair p;
    NsErr err = pair_stats(e, argv[0], argv[1], &p);
    if (err) return nv_err(err);
    if (p.sxx == 0 || p.syy == 0) return nv_err(NE_DIV0);
    RET(p.sxy / sqrt(p.sxx * p.syy));
}

FN(f_rsq)
{
    (void)argc;
    Pair p;
    NsErr err = pair_stats(e, argv[0], argv[1], &p);
    if (err) return nv_err(err);
    if (p.sxx == 0 || p.syy == 0) return nv_err(NE_DIV0);
    double r = p.sxy / sqrt(p.sxx * p.syy);
    RET(r * r);
}

FN(f_slope)
{
    (void)argc;
    Pair p;
    NsErr err = pair_stats(e, argv[0], argv[1], &p);
    if (err) return nv_err(err);
    if (p.sxx == 0) return nv_err(NE_DIV0);
    RET(p.sxy / p.sxx);
}

FN(f_intercept)
{
    (void)argc;
    Pair p;
    NsErr err = pair_stats(e, argv[0], argv[1], &p);
    if (err) return nv_err(err);
    if (p.sxx == 0) return nv_err(NE_DIV0);
    RET(p.my - p.sxy / p.sxx * p.mx);
}

FN(f_steyx)
{
    (void)argc;
    Pair p;
    NsErr err = pair_stats(e, argv[0], argv[1], &p);
    if (err) return nv_err(err);
    if (p.n < 3 || p.sxx == 0) return nv_err(NE_DIV0);
    RET(sqrt((p.syy - p.sxy * p.sxy / p.sxx) / (p.n - 2)));
}

FN(f_forecast)
{
    (void)argc;
    NUM(0, x);
    Pair p;
    NsErr err = pair_stats(e, argv[1], argv[2], &p);
    if (err) return nv_err(err);
    if (p.sxx == 0) return nv_err(NE_DIV0);
    double b = p.sxy / p.sxx;
    RET(p.my - b * p.mx + b * x);
}

FN(f_covariance_p)
{
    (void)argc;
    Pair p;
    NsErr err = pair_stats(e, argv[0], argv[1], &p);
    if (err) return nv_err(err);
    if (p.n == 0) return nv_err(NE_DIV0);
    RET(p.sxy / p.n);
}

FN(f_covariance_s)
{
    (void)argc;
    Pair p;
    NsErr err = pair_stats(e, argv[0], argv[1], &p);
    if (err) return nv_err(err);
    if (p.n < 2) return nv_err(NE_DIV0);
    RET(p.sxy / (p.n - 1));
}

/* ---- least squares (LINEST family) ---- */

typedef struct {
    int      k;      /* number of x variables */
    int      n;      /* observations */
    double  *b;      /* coefficients b[0]=intercept, b[1..k] */
    double  *se;     /* standard errors */
    double   r2, sey, f, df, ssreg, ssresid;
    bool     ok;
} Fit;

/* Solves the normal equations with Gauss-Jordan elimination. */
static bool solve_normal(double *A, double *rhs, int m, double *inv)
{
    for (int i = 0; i < m; i++)
        for (int j = 0; j < m; j++) inv[i * m + j] = i == j;
    for (int c = 0; c < m; c++) {
        int p = c;
        for (int r = c + 1; r < m; r++) if (fabs(A[r * m + c]) > fabs(A[p * m + c])) p = r;
        if (fabs(A[p * m + c]) < 1e-12) return false;
        if (p != c) {
            for (int j = 0; j < m; j++) {
                double t = A[c * m + j]; A[c * m + j] = A[p * m + j]; A[p * m + j] = t;
                t = inv[c * m + j]; inv[c * m + j] = inv[p * m + j]; inv[p * m + j] = t;
            }
            double t = rhs[c]; rhs[c] = rhs[p]; rhs[p] = t;
        }
        double d = A[c * m + c];
        for (int j = 0; j < m; j++) { A[c * m + j] /= d; inv[c * m + j] /= d; }
        rhs[c] /= d;
        for (int r = 0; r < m; r++) {
            if (r == c) continue;
            double f = A[r * m + c];
            if (f == 0) continue;
            for (int j = 0; j < m; j++) { A[r * m + j] -= f * A[c * m + j]; inv[r * m + j] -= f * inv[c * m + j]; }
            rhs[r] -= f * rhs[c];
        }
    }
    return true;
}

/* y: n values; X: n x k row-major. */
static void least_squares(NsArena *ar, const double *y, const double *X, int n, int k, bool constant, Fit *fit)
{
    memset(fit, 0, sizeof *fit);
    fit->k = k;
    fit->n = n;
    int m = k + (constant ? 1 : 0);
    double *A = ns_arena_alloc(ar, sizeof(double) * (size_t)(m * m)), *rhs = ns_arena_alloc(ar, sizeof(double) * (size_t)m);
    double *inv = ns_arena_alloc(ar, sizeof(double) * (size_t)(m * m));
    for (int i = 0; i < n; i++) {
        double row[256];
        int c = 0;
        if (constant) row[c++] = 1;
        for (int j = 0; j < k; j++) row[c++] = X[i * k + j];
        for (int a = 0; a < m; a++) {
            rhs[a] += row[a] * y[i];
            for (int b2 = 0; b2 < m; b2++) A[a * m + b2] += row[a] * row[b2];
        }
    }
    if (!solve_normal(A, rhs, m, inv)) return;
    fit->b = ns_arena_alloc(ar, sizeof(double) * (size_t)(k + 1));
    fit->se = ns_arena_alloc(ar, sizeof(double) * (size_t)(k + 1));
    if (constant) { fit->b[0] = rhs[0]; for (int j = 0; j < k; j++) fit->b[j + 1] = rhs[j + 1]; }
    else { fit->b[0] = 0; for (int j = 0; j < k; j++) fit->b[j + 1] = rhs[j]; }
    double ymean = 0;
    for (int i = 0; i < n; i++) ymean += y[i];
    ymean /= n;
    double ssres = 0, sstot = 0;
    for (int i = 0; i < n; i++) {
        double pred = fit->b[0];
        for (int j = 0; j < k; j++) pred += fit->b[j + 1] * X[i * k + j];
        ssres += (y[i] - pred) * (y[i] - pred);
        sstot += constant ? (y[i] - ymean) * (y[i] - ymean) : y[i] * y[i];
    }
    fit->df = n - m;
    fit->ssresid = ssres;
    fit->ssreg = sstot - ssres;
    fit->r2 = sstot > 0 ? fit->ssreg / sstot : 1;
    fit->sey = fit->df > 0 ? sqrt(ssres / fit->df) : 0;
    double s2 = fit->df > 0 ? ssres / fit->df : 0;
    if (constant) {
        fit->se[0] = sqrt(s2 * inv[0]);
        for (int j = 0; j < k; j++) fit->se[j + 1] = sqrt(s2 * inv[(j + 1) * m + j + 1]);
    } else {
        for (int j = 0; j < k; j++) fit->se[j + 1] = sqrt(s2 * inv[j * m + j]);
    }
    double dfreg = k;
    fit->f = (fit->df > 0 && ssres > 0) ? (fit->ssreg / dfreg) / (ssres / fit->df) : 0;
    fit->ok = true;
}

/* Gathers y and X for LINEST/TREND. Columns of X become variables when x
 * has the same number of rows as y (or rows when y is a row). */
static NsErr regression_data(NsEval *e, NsValue yv, NsValue xv, bool have_x, bool logy, double **Y, double **X, int *n, int *k,
                             bool *y_is_row)
{
    NsErr err = NE_VALUE;
    NsArray *ya = ns_to_array(e, yv, &err);
    if (!ya) return err;
    int ny = (int)(ya->rows * ya->cols);
    *y_is_row = ya->rows == 1 && ya->cols > 1;
    double *y = ns_arena_alloc(e->arena, sizeof(double) * (size_t)ny);
    for (int i = 0; i < ny; i++) {
        if (ya->v[i].t != NV_NUM) return NE_VALUE;
        y[i] = ya->v[i].n;
        if (logy) {
            if (y[i] <= 0) return NE_NUM;
            y[i] = log(y[i]);
        }
    }
    double *x;
    int kk;
    if (have_x) {
        NsArray *xa = ns_to_array(e, xv, &err);
        if (!xa) return err;
        if ((int)(xa->rows * xa->cols) == ny) {
            kk = 1;
            x = ns_arena_alloc(e->arena, sizeof(double) * (size_t)ny);
            for (int i = 0; i < ny; i++) { if (xa->v[i].t != NV_NUM) return NE_VALUE; x[i] = xa->v[i].n; }
        } else if (!*y_is_row && (int)xa->rows == ny) {
            kk = (int)xa->cols;
            x = ns_arena_alloc(e->arena, sizeof(double) * (size_t)(ny * kk));
            for (int i = 0; i < ny; i++)
                for (int j = 0; j < kk; j++) {
                    NsValue v = NS_AT(xa, i, j);
                    if (v.t != NV_NUM) return NE_VALUE;
                    x[i * kk + j] = v.n;
                }
        } else if (*y_is_row && (int)xa->cols == ny) {
            kk = (int)xa->rows;
            x = ns_arena_alloc(e->arena, sizeof(double) * (size_t)(ny * kk));
            for (int i = 0; i < ny; i++)
                for (int j = 0; j < kk; j++) {
                    NsValue v = NS_AT(xa, j, i);
                    if (v.t != NV_NUM) return NE_VALUE;
                    x[i * kk + j] = v.n;
                }
        } else {
            return NE_REF;
        }
    } else {
        kk = 1;
        x = ns_arena_alloc(e->arena, sizeof(double) * (size_t)ny);
        for (int i = 0; i < ny; i++) x[i] = i + 1;
    }
    if (kk > 250) return NE_VALUE;
    *Y = y;
    *X = x;
    *n = ny;
    *k = kk;
    return NE_NONE;
}

static NsValue linest_common(NsEval *e, int argc, NsValue *argv, bool logy)
{
    OBOOL(2, constant, true);
    OBOOL(3, stats, false);
    double *y = NULL, *x = NULL;
    int n = 0, k = 0;
    bool row = false;
    NsErr err = regression_data(e, argv[0], HAS(1) ? argv[1] : nv_missing(), HAS(1), logy, &y, &x, &n, &k, &row);
    if (err) return nv_err(err);
    Fit fit;
    least_squares(e->arena, y, x, n, k, constant, &fit);
    if (!fit.ok) return nv_err(NE_NUM);
    uint32_t rows = stats ? 5 : 1, cols = (uint32_t)k + 1;
    NsArray *a = ns_array_new(e->arena, rows, cols);
    for (uint32_t i = 0; i < rows * cols; i++) a->v[i] = nv_err(NE_NA);
    for (int j = 0; j < k; j++) {
        double b = fit.b[k - j];
        NS_AT(a, 0, j) = nv_num(logy ? exp(b) : b);
        if (stats) NS_AT(a, 1, j) = nv_num(fit.se[k - j]);
    }
    NS_AT(a, 0, k) = nv_num(logy ? exp(fit.b[0]) : fit.b[0]);
    if (stats) {
        NS_AT(a, 1, k) = constant ? nv_num(fit.se[0]) : nv_err(NE_NA);
        NS_AT(a, 2, 0) = nv_num(fit.r2);
        NS_AT(a, 2, 1) = nv_num(fit.sey);
        NS_AT(a, 3, 0) = nv_num(fit.f);
        NS_AT(a, 3, 1) = nv_num(fit.df);
        NS_AT(a, 4, 0) = nv_num(fit.ssreg);
        NS_AT(a, 4, 1) = nv_num(fit.ssresid);
    }
    return ns_array_or_scalar(a);
}

FN(f_linest) { return linest_common(e, argc, argv, false); }
FN(f_logest) { return linest_common(e, argc, argv, true); }

static NsValue trend_common(NsEval *e, int argc, NsValue *argv, bool logy)
{
    OBOOL(3, constant, true);
    double *y = NULL, *x = NULL;
    int n = 0, k = 0;
    bool row = false;
    NsErr err = regression_data(e, argv[0], HAS(1) ? argv[1] : nv_missing(), HAS(1), logy, &y, &x, &n, &k, &row);
    if (err) return nv_err(err);
    Fit fit;
    least_squares(e->arena, y, x, n, k, constant, &fit);
    if (!fit.ok) return nv_err(NE_NUM);
    NsArray *nx;
    if (HAS(2)) {
        nx = ns_to_array(e, argv[2], &err);
        if (!nx) return nv_err(err);
    } else if (HAS(1)) {
        nx = ns_to_array(e, argv[1], &err);
        if (!nx) return nv_err(err);
    } else {
        nx = ns_array_new(e->arena, row ? 1 : (uint32_t)n, row ? (uint32_t)n : 1);
        for (int i = 0; i < n; i++) nx->v[i] = nv_num(i + 1);
    }
    uint32_t outn;
    NsArray *out;
    if (k == 1) {
        out = ns_array_new(e->arena, nx->rows, nx->cols);
        outn = nx->rows * nx->cols;
        for (uint32_t i = 0; i < outn; i++) {
            if (nx->v[i].t != NV_NUM) return nv_err(NE_VALUE);
            double p = fit.b[0] + fit.b[1] * nx->v[i].n;
            out->v[i] = nv_num(logy ? exp(p) : p);
        }
    } else {
        uint32_t m = row ? nx->cols : nx->rows;
        out = ns_array_new(e->arena, row ? 1 : m, row ? m : 1);
        for (uint32_t i = 0; i < m; i++) {
            double p = fit.b[0];
            for (int j = 0; j < k; j++) {
                NsValue v = row ? NS_AT(nx, j, i) : NS_AT(nx, i, j);
                if (v.t != NV_NUM) return nv_err(NE_VALUE);
                p += fit.b[j + 1] * v.n;
            }
            out->v[i] = nv_num(logy ? exp(p) : p);
        }
    }
    return ns_array_or_scalar(out);
}

FN(f_trend) { return trend_common(e, argc, argv, false); }
FN(f_growth) { return trend_common(e, argc, argv, true); }

/* ===================================================================== */
/* Distributions                                                          */
/* ===================================================================== */

FN(f_norm_dist)
{
    (void)argc;
    NUM(0, x);
    NUM(1, m);
    NUM(2, s);
    BOOLV(3, cum);
    if (s <= 0) return nv_err(NE_NUM);
    double z = (x - m) / s;
    RET(cum ? ns_norm_s_cdf(z) : exp(-z * z / 2) / (s * sqrt(2 * M_PI)));
}

FN(f_norm_inv)
{
    (void)argc;
    NUM(0, p);
    NUM(1, m);
    NUM(2, s);
    if (p <= 0 || p >= 1 || s <= 0) return nv_err(NE_NUM);
    RET(m + s * ns_norm_s_inv(p));
}

FN(f_norm_s_dist)
{
    NUM(0, z);
    OBOOL(1, cum, true);
    RET(cum ? ns_norm_s_cdf(z) : exp(-z * z / 2) / sqrt(2 * M_PI));
}

FN(f_norm_s_inv)
{
    (void)argc;
    NUM(0, p);
    if (p <= 0 || p >= 1) return nv_err(NE_NUM);
    RET(ns_norm_s_inv(p));
}

FN(f_phi) { (void)argc; NUM(0, x); RET(exp(-x * x / 2) / sqrt(2 * M_PI)); }
FN(f_gauss) { (void)argc; NUM(0, z); RET(ns_norm_s_cdf(z) - 0.5); }

FN(f_standardize)
{
    (void)argc;
    NUM(0, x);
    NUM(1, m);
    NUM(2, s);
    if (s <= 0) return nv_err(NE_NUM);
    RET((x - m) / s);
}

FN(f_lognorm_dist)
{
    NUM(0, x);
    NUM(1, m);
    NUM(2, s);
    OBOOL(3, cum, true);
    if (x <= 0 || s <= 0) return nv_err(NE_NUM);
    double z = (log(x) - m) / s;
    RET(cum ? ns_norm_s_cdf(z) : exp(-z * z / 2) / (x * s * sqrt(2 * M_PI)));
}

FN(f_lognorm_inv)
{
    (void)argc;
    NUM(0, p);
    NUM(1, m);
    NUM(2, s);
    if (p <= 0 || p >= 1 || s <= 0) return nv_err(NE_NUM);
    RET(exp(m + s * ns_norm_s_inv(p)));
}

FN(f_expon_dist)
{
    NUM(0, x);
    NUM(1, l);
    OBOOL(2, cum, true);
    if (x < 0 || l <= 0) return nv_err(NE_NUM);
    RET(cum ? 1 - exp(-l * x) : l * exp(-l * x));
}

FN(f_weibull_dist)
{
    (void)argc;
    NUM(0, x);
    NUM(1, a);
    NUM(2, b);
    BOOLV(3, cum);
    if (x < 0 || a <= 0 || b <= 0) return nv_err(NE_NUM);
    double t = pow(x / b, a);
    RET(cum ? 1 - exp(-t) : a / pow(b, a) * pow(x, a - 1) * exp(-t));
}

FN(f_gamma_dist)
{
    (void)argc;
    NUM(0, x);
    NUM(1, a);
    NUM(2, b);
    BOOLV(3, cum);
    if (x < 0 || a <= 0 || b <= 0) return nv_err(NE_NUM);
    if (cum) RET(ns_gamma_p(a, x / b));
    if (x == 0) return nv_num(a == 1 ? 1 / b : 0);
    RET(exp((a - 1) * log(x) - x / b - a * log(b) - lgamma(a)));
}

FN(f_gamma_inv)
{
    (void)argc;
    NUM(0, p);
    NUM(1, a);
    NUM(2, b);
    if (p < 0 || p >= 1 || a <= 0 || b <= 0) return nv_err(NE_NUM);
    if (p == 0) return nv_num(0);
    double prm[2] = {a, b};
    RET(invert(cdf_gamma, prm, p, 0, a * b + 10 * b, true));
}

FN(f_gamma)
{
    (void)argc;
    NUM(0, x);
    if (x <= 0 && x == floor(x)) return nv_err(NE_NUM);
    RET(tgamma(x));
}

FN(f_gammaln) { (void)argc; NUM(0, x); if (x <= 0) return nv_err(NE_NUM); RET(lgamma(x)); }

FN(f_beta_dist)
{
    NUM(0, x);
    NUM(1, a);
    NUM(2, b);
    BOOLV(3, cum);
    ONUM(4, lo, 0);
    ONUM(5, hi, 1);
    if (a <= 0 || b <= 0 || x < lo || x > hi || lo == hi) return nv_err(NE_NUM);
    double t = (x - lo) / (hi - lo);
    if (cum) RET(ns_beta_i(a, b, t));
    if (t == 0 || t == 1) {
        if ((t == 0 && a < 1) || (t == 1 && b < 1)) return nv_err(NE_NUM);
    }
    RET(exp((a - 1) * log(t) + (b - 1) * log(1 - t) - (lgamma(a) + lgamma(b) - lgamma(a + b))) / (hi - lo));
}

FN(f_betadist)
{
    NUM(0, x);
    NUM(1, a);
    NUM(2, b);
    ONUM(3, lo, 0);
    ONUM(4, hi, 1);
    if (a <= 0 || b <= 0 || x < lo || x > hi || lo == hi) return nv_err(NE_NUM);
    RET(ns_beta_i(a, b, (x - lo) / (hi - lo)));
}

FN(f_beta_inv)
{
    NUM(0, p);
    NUM(1, a);
    NUM(2, b);
    ONUM(3, lo, 0);
    ONUM(4, hi, 1);
    if (p <= 0 || p >= 1 || a <= 0 || b <= 0 || lo >= hi) return nv_err(NE_NUM);
    double prm[2] = {a, b};
    RET(lo + (hi - lo) * invert(cdf_beta, prm, p, 0, 1, false));
}

static double binom_pmf(double k, double n, double p)
{
    if (p == 0) return k == 0 ? 1 : 0;
    if (p == 1) return k == n ? 1 : 0;
    return exp(lgamma(n + 1) - lgamma(k + 1) - lgamma(n - k + 1) + k * log(p) + (n - k) * log(1 - p));
}

FN(f_binom_dist)
{
    (void)argc;
    NUM(0, k);
    NUM(1, n);
    NUM(2, p);
    BOOLV(3, cum);
    k = trunc(k);
    n = trunc(n);
    if (k < 0 || k > n || p < 0 || p > 1) return nv_err(NE_NUM);
    if (!cum) RET(binom_pmf(k, n, p));
    double s = 0;
    for (double i = 0; i <= k; i++) s += binom_pmf(i, n, p);
    RET(s > 1 ? 1 : s);
}

FN(f_binom_dist_range)
{
    NUM(0, n);
    NUM(1, p);
    NUM(2, s1);
    ONUM(3, s2, s1);
    n = trunc(n);
    s1 = trunc(s1);
    s2 = trunc(s2);
    if (p < 0 || p > 1 || s1 < 0 || s1 > n || s2 < s1 || s2 > n) return nv_err(NE_NUM);
    double s = 0;
    for (double i = s1; i <= s2; i++) s += binom_pmf(i, n, p);
    RET(s);
}

FN(f_binom_inv)
{
    (void)argc;
    NUM(0, n);
    NUM(1, p);
    NUM(2, alpha);
    n = trunc(n);
    if (n < 0 || p < 0 || p > 1 || alpha <= 0 || alpha >= 1) return nv_err(NE_NUM);
    double s = 0;
    for (double k = 0; k <= n; k++) {
        s += binom_pmf(k, n, p);
        if (s >= alpha - 1e-15) return nv_num(k);
    }
    return nv_num(n);
}

FN(f_negbinom_dist)
{
    NUM(0, f);
    NUM(1, s);
    NUM(2, p);
    OBOOL(3, cum, false);
    f = trunc(f);
    s = trunc(s);
    if (f < 0 || s < 1 || p < 0 || p > 1) return nv_err(NE_NUM);
    double total = 0;
    double from = cum ? 0 : f;
    for (double i = from; i <= f; i++)
        total += exp(lgamma(i + s) - lgamma(s) - lgamma(i + 1) + s * log(p) + i * log1p(-p));
    RET(total);
}

FN(f_poisson_dist)
{
    (void)argc;
    NUM(0, x);
    NUM(1, m);
    BOOLV(2, cum);
    x = trunc(x);
    if (x < 0 || m < 0) return nv_err(NE_NUM);
    if (cum) RET(m == 0 ? 1 : 1 - ns_gamma_p(x + 1, m));
    RET(exp(x * log(m) - m - lgamma(x + 1)));
}

FN(f_hypgeom_dist)
{
    NUM(0, s);
    NUM(1, ns);
    NUM(2, ps);
    NUM(3, np);
    OBOOL(4, cum, false);
    s = trunc(s);
    ns = trunc(ns);
    ps = trunc(ps);
    np = trunc(np);
    if (s < 0 || s > ns || s > ps || ns > np || ps > np || ns < 0 || ps < 0 || np <= 0) return nv_err(NE_NUM);
    double total = 0;
    double from = cum ? NS_MAX(0, ns - (np - ps)) : s;
    for (double i = from; i <= s; i++) {
        if (ns - i > np - ps) continue;
        total += exp(lgamma(ps + 1) - lgamma(i + 1) - lgamma(ps - i + 1) + lgamma(np - ps + 1) - lgamma(ns - i + 1) -
                     lgamma(np - ps - ns + i + 1) - (lgamma(np + 1) - lgamma(ns + 1) - lgamma(np - ns + 1)));
    }
    RET(total);
}

FN(f_chisq_dist)
{
    (void)argc;
    NUM(0, x);
    NUM(1, df);
    BOOLV(2, cum);
    df = trunc(df);
    if (x < 0 || df < 1) return nv_err(NE_NUM);
    if (cum) RET(ns_chisq_cdf(x, df));
    if (x == 0) return nv_num(df == 2 ? 0.5 : 0);
    double k = df / 2;
    RET(exp((k - 1) * log(x) - x / 2 - k * log(2) - lgamma(k)));
}

FN(f_chisq_dist_rt)
{
    (void)argc;
    NUM(0, x);
    NUM(1, df);
    df = trunc(df);
    if (x < 0 || df < 1) return nv_err(NE_NUM);
    RET(1 - ns_chisq_cdf(x, df));
}

FN(f_chisq_inv)
{
    (void)argc;
    NUM(0, p);
    NUM(1, df);
    df = trunc(df);
    if (p < 0 || p >= 1 || df < 1) return nv_err(NE_NUM);
    if (p == 0) return nv_num(0);
    double prm[1] = {df};
    RET(invert(cdf_chi, prm, p, 0, df + 10, true));
}

FN(f_chisq_inv_rt)
{
    (void)argc;
    NUM(0, p);
    NUM(1, df);
    df = trunc(df);
    if (p <= 0 || p > 1 || df < 1) return nv_err(NE_NUM);
    if (p == 1) return nv_num(0);
    double prm[1] = {df};
    RET(invert(cdf_chi, prm, 1 - p, 0, df + 10, true));
}

FN(f_chisq_test)
{
    (void)argc;
    NsErr err = NE_VALUE;
    NsArray *a = ns_to_array(e, argv[0], &err);
    if (!a) return nv_err(err);
    NsArray *x = ns_to_array(e, argv[1], &err);
    if (!x) return nv_err(err);
    if (a->rows != x->rows || a->cols != x->cols) return nv_err(NE_NA);
    double chi = 0;
    for (size_t i = 0; i < (size_t)a->rows * a->cols; i++) {
        if (a->v[i].t != NV_NUM || x->v[i].t != NV_NUM) continue;
        if (x->v[i].n == 0) return nv_err(NE_DIV0);
        chi += (a->v[i].n - x->v[i].n) * (a->v[i].n - x->v[i].n) / x->v[i].n;
    }
    double df = (a->rows > 1 && a->cols > 1) ? (double)(a->rows - 1) * (a->cols - 1) : (double)(a->rows * a->cols - 1);
    if (df < 1) return nv_err(NE_NA);
    RET(1 - ns_chisq_cdf(chi, df));
}

FN(f_t_dist)
{
    (void)argc;
    NUM(0, t);
    NUM(1, df);
    BOOLV(2, cum);
    df = trunc(df);
    if (df < 1) return nv_err(NE_NUM);
    if (cum) RET(ns_t_cdf(t, df));
    RET(exp(lgamma((df + 1) / 2) - lgamma(df / 2)) / sqrt(df * M_PI) * pow(1 + t * t / df, -(df + 1) / 2));
}

FN(f_t_dist_rt)
{
    (void)argc;
    NUM(0, t);
    NUM(1, df);
    df = trunc(df);
    if (df < 1) return nv_err(NE_NUM);
    RET(1 - ns_t_cdf(t, df));
}

FN(f_t_dist_2t)
{
    (void)argc;
    NUM(0, t);
    NUM(1, df);
    df = trunc(df);
    if (t < 0 || df < 1) return nv_err(NE_NUM);
    RET(2 * (1 - ns_t_cdf(t, df)));
}

FN(f_tdist)
{
    (void)argc;
    NUM(0, t);
    NUM(1, df);
    NUM(2, tails);
    df = trunc(df);
    tails = trunc(tails);
    if (t < 0 || df < 1 || (tails != 1 && tails != 2)) return nv_err(NE_NUM);
    RET(tails * (1 - ns_t_cdf(t, df)));
}

FN(f_t_inv)
{
    (void)argc;
    NUM(0, p);
    NUM(1, df);
    df = trunc(df);
    if (p <= 0 || p >= 1 || df < 1) return nv_err(NE_NUM);
    RET(t_inv(p, df));
}

FN(f_t_inv_2t)
{
    (void)argc;
    NUM(0, p);
    NUM(1, df);
    df = trunc(df);
    if (p <= 0 || p > 1 || df < 1) return nv_err(NE_NUM);
    RET(t_inv(1 - p / 2, df));
}

FN(f_t_test)
{
    (void)argc;
    NUM(2, tails);
    NUM(3, type);
    tails = trunc(tails);
    type = trunc(type);
    if ((tails != 1 && tails != 2) || type < 1 || type > 3) return nv_err(NE_NUM);
    double t, df;
    if (type == 1) {
        NumList x = {0}, y = {0};
        NsErr err = pairs(e, argv[0], argv[1], &x, &y, true);
        if (err) { nl_free(&x); nl_free(&y); return nv_err(err); }
        double n = (double)x.n, md = 0, sd = 0;
        if (n < 2) { nl_free(&x); nl_free(&y); return nv_err(NE_DIV0); }
        for (size_t i = 0; i < x.n; i++) md += x.v[i] - y.v[i];
        md /= n;
        for (size_t i = 0; i < x.n; i++) sd += (x.v[i] - y.v[i] - md) * (x.v[i] - y.v[i] - md);
        sd = sqrt(sd / (n - 1));
        nl_free(&x);
        nl_free(&y);
        if (sd == 0) return nv_err(NE_DIV0);
        t = md / (sd / sqrt(n));
        df = n - 1;
    } else {
        NumList a = {0}, b = {0};
        NsErr err = nums(e, 1, &argv[0], NC_DEFAULT, &a);
        if (!err) err = nums(e, 1, &argv[1], NC_DEFAULT, &b);
        if (err || a.n < 2 || b.n < 2) { nl_free(&a); nl_free(&b); return nv_err(err ? err : NE_DIV0); }
        double n1 = (double)a.n, n2 = (double)b.n, m1 = mean_of(&a), m2 = mean_of(&b);
        double v1 = devsq_of(&a) / (n1 - 1), v2 = devsq_of(&b) / (n2 - 1);
        nl_free(&a);
        nl_free(&b);
        if (type == 2) {
            double sp = ((n1 - 1) * v1 + (n2 - 1) * v2) / (n1 + n2 - 2);
            t = (m1 - m2) / sqrt(sp * (1 / n1 + 1 / n2));
            df = n1 + n2 - 2;
        } else {
            double s1 = v1 / n1, s2 = v2 / n2;
            t = (m1 - m2) / sqrt(s1 + s2);
            df = (s1 + s2) * (s1 + s2) / (s1 * s1 / (n1 - 1) + s2 * s2 / (n2 - 1));
        }
    }
    double p = 1 - ns_t_cdf(fabs(t), df);
    RET(tails * p);
}

FN(f_f_dist)
{
    (void)argc;
    NUM(0, x);
    NUM(1, d1);
    NUM(2, d2);
    BOOLV(3, cum);
    d1 = trunc(d1);
    d2 = trunc(d2);
    if (x < 0 || d1 < 1 || d2 < 1) return nv_err(NE_NUM);
    if (cum) RET(ns_f_cdf(x, d1, d2));
    if (x == 0) return nv_num(0);
    RET(exp(0.5 * (d1 * log(d1 * x) + d2 * log(d2) - (d1 + d2) * log(d1 * x + d2)) - log(x) -
            (lgamma(d1 / 2) + lgamma(d2 / 2) - lgamma((d1 + d2) / 2))));
}

FN(f_f_dist_rt)
{
    (void)argc;
    NUM(0, x);
    NUM(1, d1);
    NUM(2, d2);
    d1 = trunc(d1);
    d2 = trunc(d2);
    if (x < 0 || d1 < 1 || d2 < 1) return nv_err(NE_NUM);
    RET(1 - ns_f_cdf(x, d1, d2));
}

FN(f_f_inv)
{
    (void)argc;
    NUM(0, p);
    NUM(1, d1);
    NUM(2, d2);
    d1 = trunc(d1);
    d2 = trunc(d2);
    if (p < 0 || p >= 1 || d1 < 1 || d2 < 1) return nv_err(NE_NUM);
    if (p == 0) return nv_num(0);
    double prm[2] = {d1, d2};
    RET(invert(cdf_f, prm, p, 0, 10, true));
}

FN(f_f_inv_rt)
{
    (void)argc;
    NUM(0, p);
    NUM(1, d1);
    NUM(2, d2);
    d1 = trunc(d1);
    d2 = trunc(d2);
    if (p <= 0 || p > 1 || d1 < 1 || d2 < 1) return nv_err(NE_NUM);
    if (p == 1) return nv_num(0);
    double prm[2] = {d1, d2};
    RET(invert(cdf_f, prm, 1 - p, 0, 10, true));
}

FN(f_f_test)
{
    (void)argc;
    NumList a = {0}, b = {0};
    NsErr err = nums(e, 1, &argv[0], NC_DEFAULT, &a);
    if (!err) err = nums(e, 1, &argv[1], NC_DEFAULT, &b);
    if (err || a.n < 2 || b.n < 2) { nl_free(&a); nl_free(&b); return nv_err(err ? err : NE_DIV0); }
    double v1 = devsq_of(&a) / (double)(a.n - 1), v2 = devsq_of(&b) / (double)(b.n - 1);
    double d1 = (double)a.n - 1, d2 = (double)b.n - 1;
    nl_free(&a);
    nl_free(&b);
    if (v1 == 0 || v2 == 0) return nv_err(NE_DIV0);
    double f = v1 / v2;
    double p = ns_f_cdf(f, d1, d2);
    RET(2 * NS_MIN(p, 1 - p));
}

FN(f_z_test)
{
    NUM(1, x);
    NumList l = {0};
    NsErr err = nums(e, 1, &argv[0], NC_DEFAULT, &l);
    if (err) { nl_free(&l); return nv_err(err); }
    if (l.n < 1) { nl_free(&l); return nv_err(NE_NA); }
    double m = mean_of(&l);
    double sigma;
    if (HAS(2)) {
        if (!ns_to_num(e, argv[2], &sigma, &err)) { nl_free(&l); return nv_err(err); }
    } else {
        if (l.n < 2) { nl_free(&l); return nv_err(NE_DIV0); }
        sigma = sqrt(devsq_of(&l) / (double)(l.n - 1));
    }
    double n = (double)l.n;
    nl_free(&l);
    if (sigma == 0) return nv_err(NE_DIV0);
    RET(1 - ns_norm_s_cdf((m - x) / (sigma / sqrt(n))));
}

FN(f_confidence_norm)
{
    (void)argc;
    NUM(0, alpha);
    NUM(1, sd);
    NUM(2, n);
    n = trunc(n);
    if (alpha <= 0 || alpha >= 1 || sd <= 0 || n < 1) return nv_err(NE_NUM);
    RET(ns_norm_s_inv(1 - alpha / 2) * sd / sqrt(n));
}

FN(f_confidence_t)
{
    (void)argc;
    NUM(0, alpha);
    NUM(1, sd);
    NUM(2, n);
    n = trunc(n);
    if (alpha <= 0 || alpha >= 1 || sd <= 0 || n < 1) return nv_err(NE_NUM);
    if (n == 1) return nv_err(NE_DIV0);
    RET(t_inv(1 - alpha / 2, n - 1) * sd / sqrt(n));
}

FN(f_fisher) { (void)argc; NUM(0, x); if (x <= -1 || x >= 1) return nv_err(NE_NUM); RET(atanh(x)); }
FN(f_fisherinv) { (void)argc; NUM(0, y); RET(tanh(y)); }

FN(f_permut)
{
    (void)argc;
    NUM(0, n);
    NUM(1, k);
    n = trunc(n);
    k = trunc(k);
    if (n < 0 || k < 0 || n < k) return nv_err(NE_NUM);
    double r = 1;
    for (double i = 0; i < k; i++) r *= n - i;
    RET(r);
}

FN(f_permutationa)
{
    (void)argc;
    NUM(0, n);
    NUM(1, k);
    n = trunc(n);
    k = trunc(k);
    if (n < 0 || k < 0) return nv_err(NE_NUM);
    RET(pow(n, k));
}

FN(f_prob)
{
    NUM(2, lo);
    ONUM(3, hi, lo);
    NumList x = {0}, p = {0};
    NsErr err = pairs(e, argv[0], argv[1], &x, &p, true);
    if (err) { nl_free(&x); nl_free(&p); return nv_err(err); }
    double total = 0, s = 0;
    for (size_t i = 0; i < p.n; i++) {
        if (p.v[i] < 0 || p.v[i] > 1) { nl_free(&x); nl_free(&p); return nv_err(NE_NUM); }
        total += p.v[i];
        if (x.v[i] >= lo && x.v[i] <= hi) s += p.v[i];
    }
    nl_free(&x);
    nl_free(&p);
    if (fabs(total - 1) > 1e-6) return nv_err(NE_NUM);
    RET(s);
}

#define ST(name, mn, mx, sc, rf, fl, fn, args, desc) {name, mn, mx, NS_CAT_STAT, fl, sc, rf, fn, NULL, args, desc}
#define CP(name, mn, mx, sc, rf, fl, fn, args, desc) {name, mn, mx, NS_CAT_COMPAT, fl, sc, rf, fn, NULL, args, desc}

const NsFunc ns_fn_stat[] = {
    ST("AVEDEV", 1, 255, 0, SALL, 0, f_avedev, "number1, [number2], ...", "Mean absolute deviation"),
    ST("AVERAGE", 1, 255, 0, SALL, 0, f_average, "number1, [number2], ...", "Arithmetic mean"),
    ST("AVERAGEA", 1, 255, 0, SALL, 0, f_averagea, "value1, [value2], ...", "Mean counting text as 0 and logicals"),
    ST("AVERAGEIF", 2, 3, 0, R_(0) | R_(2), 0, f_averageif, "range, criteria, [average_range]", "Mean of cells meeting a criterion"),
    ST("AVERAGEIFS", 3, 255, 0, SALL, 0, f_averageifs, "average_range, criteria_range1, criteria1, ...", "Mean of cells meeting several criteria"),
    ST("BETA.DIST", 4, 6, S_(6), 0, FN_XLFN, f_beta_dist, "x, alpha, beta, cumulative, [A], [B]", "Beta distribution"),
    ST("BETA.INV", 3, 5, S_(5), 0, FN_XLFN, f_beta_inv, "probability, alpha, beta, [A], [B]", "Inverse beta distribution"),
    ST("BINOM.DIST", 4, 4, S_(4), 0, FN_XLFN, f_binom_dist, "number_s, trials, probability_s, cumulative", "Binomial distribution"),
    ST("BINOM.DIST.RANGE", 3, 4, S_(4), 0, FN_XLFN, f_binom_dist_range, "trials, probability_s, number_s, [number_s2]", "Probability of a range of binomial outcomes"),
    ST("BINOM.INV", 3, 3, S_(3), 0, FN_XLFN, f_binom_inv, "trials, probability_s, alpha", "Smallest value whose cumulative binomial reaches alpha"),
    ST("CHISQ.DIST", 3, 3, S_(3), 0, FN_XLFN, f_chisq_dist, "x, deg_freedom, cumulative", "Chi-squared distribution"),
    ST("CHISQ.DIST.RT", 2, 2, S_(2), 0, FN_XLFN, f_chisq_dist_rt, "x, deg_freedom", "Right-tailed chi-squared probability"),
    ST("CHISQ.INV", 2, 2, S_(2), 0, FN_XLFN, f_chisq_inv, "probability, deg_freedom", "Inverse left-tailed chi-squared"),
    ST("CHISQ.INV.RT", 2, 2, S_(2), 0, FN_XLFN, f_chisq_inv_rt, "probability, deg_freedom", "Inverse right-tailed chi-squared"),
    ST("CHISQ.TEST", 2, 2, 0, 0, FN_XLFN, f_chisq_test, "actual_range, expected_range", "Chi-squared test of independence"),
    ST("CONFIDENCE.NORM", 3, 3, S_(3), 0, FN_XLFN, f_confidence_norm, "alpha, standard_dev, size", "Confidence interval half-width (normal)"),
    ST("CONFIDENCE.T", 3, 3, S_(3), 0, FN_XLFN, f_confidence_t, "alpha, standard_dev, size", "Confidence interval half-width (Student t)"),
    ST("CORREL", 2, 2, 0, 0, 0, f_correl, "array1, array2", "Correlation coefficient"),
    ST("COUNT", 1, 255, 0, SALL, 0, f_count, "value1, [value2], ...", "Count of numbers"),
    ST("COUNTA", 1, 255, 0, SALL, 0, f_counta, "value1, [value2], ...", "Count of non-empty values"),
    ST("COUNTBLANK", 1, 1, 0, R_(0), 0, f_countblank, "range", "Count of empty cells"),
    ST("COUNTIF", 2, 2, 0, R_(0), 0, f_countif, "range, criteria", "Count of cells meeting a criterion"),
    ST("COUNTIFS", 2, 254, 0, SALL, 0, f_countifs, "criteria_range1, criteria1, ...", "Count of cells meeting several criteria"),
    ST("COVARIANCE.P", 2, 2, 0, 0, FN_XLFN, f_covariance_p, "array1, array2", "Population covariance"),
    ST("COVARIANCE.S", 2, 2, 0, 0, FN_XLFN, f_covariance_s, "array1, array2", "Sample covariance"),
    ST("DEVSQ", 1, 255, 0, SALL, 0, f_devsq, "number1, [number2], ...", "Sum of squared deviations"),
    ST("EXPON.DIST", 3, 3, S_(3), 0, FN_XLFN, f_expon_dist, "x, lambda, cumulative", "Exponential distribution"),
    ST("F.DIST", 4, 4, S_(4), 0, FN_XLFN, f_f_dist, "x, deg_freedom1, deg_freedom2, cumulative", "F distribution"),
    ST("F.DIST.RT", 3, 3, S_(3), 0, FN_XLFN, f_f_dist_rt, "x, deg_freedom1, deg_freedom2", "Right-tailed F probability"),
    ST("F.INV", 3, 3, S_(3), 0, FN_XLFN, f_f_inv, "probability, deg_freedom1, deg_freedom2", "Inverse F distribution"),
    ST("F.INV.RT", 3, 3, S_(3), 0, FN_XLFN, f_f_inv_rt, "probability, deg_freedom1, deg_freedom2", "Inverse right-tailed F"),
    ST("F.TEST", 2, 2, 0, 0, FN_XLFN, f_f_test, "array1, array2", "Two-tailed F test of variances"),
    ST("FISHER", 1, 1, S_(1), 0, 0, f_fisher, "x", "Fisher transformation"),
    ST("FISHERINV", 1, 1, S_(1), 0, 0, f_fisherinv, "y", "Inverse Fisher transformation"),
    ST("FORECAST.LINEAR", 3, 3, S_(1), 0, FN_XLFN, f_forecast, "x, known_ys, known_xs", "Linear-trend forecast"),
    ST("FREQUENCY", 2, 2, 0, 0, 0, f_frequency, "data_array, bins_array", "Counts of values per bin"),
    ST("GAMMA", 1, 1, S_(1), 0, FN_XLFN, f_gamma, "number", "Gamma function"),
    ST("GAMMA.DIST", 4, 4, S_(4), 0, FN_XLFN, f_gamma_dist, "x, alpha, beta, cumulative", "Gamma distribution"),
    ST("GAMMA.INV", 3, 3, S_(3), 0, FN_XLFN, f_gamma_inv, "probability, alpha, beta", "Inverse gamma distribution"),
    ST("GAMMALN", 1, 1, S_(1), 0, 0, f_gammaln, "x", "Natural log of the gamma function"),
    ST("GAMMALN.PRECISE", 1, 1, S_(1), 0, FN_XLFN, f_gammaln, "x", "Natural log of the gamma function"),
    ST("GAUSS", 1, 1, S_(1), 0, FN_XLFN, f_gauss, "z", "Probability between the mean and z standard deviations"),
    ST("GEOMEAN", 1, 255, 0, SALL, 0, f_geomean, "number1, [number2], ...", "Geometric mean"),
    ST("GROWTH", 1, 4, 0, 0, 0, f_growth, "known_ys, [known_xs], [new_xs], [const]", "Exponential-trend predictions"),
    ST("HARMEAN", 1, 255, 0, SALL, 0, f_harmean, "number1, [number2], ...", "Harmonic mean"),
    ST("HYPGEOM.DIST", 5, 5, S_(5), 0, FN_XLFN, f_hypgeom_dist, "sample_s, number_sample, population_s, number_pop, cumulative", "Hypergeometric distribution"),
    ST("INTERCEPT", 2, 2, 0, 0, 0, f_intercept, "known_ys, known_xs", "Intercept of the regression line"),
    ST("KURT", 1, 255, 0, SALL, 0, f_kurt, "number1, [number2], ...", "Sample excess kurtosis"),
    ST("LARGE", 2, 2, S_(2) & ~1u, R_(0), 0, f_large, "array, k", "k-th largest value"),
    ST("LINEST", 1, 4, 0, 0, 0, f_linest, "known_ys, [known_xs], [const], [stats]", "Least-squares regression statistics"),
    ST("LOGEST", 1, 4, 0, 0, 0, f_logest, "known_ys, [known_xs], [const], [stats]", "Exponential regression statistics"),
    ST("LOGNORM.DIST", 4, 4, S_(4), 0, FN_XLFN, f_lognorm_dist, "x, mean, standard_dev, cumulative", "Lognormal distribution"),
    ST("LOGNORM.INV", 3, 3, S_(3), 0, FN_XLFN, f_lognorm_inv, "probability, mean, standard_dev", "Inverse lognormal"),
    ST("MAX", 1, 255, 0, SALL, 0, f_max, "number1, [number2], ...", "Largest number"),
    ST("MAXA", 1, 255, 0, SALL, 0, f_maxa, "value1, [value2], ...", "Largest value counting logicals and text"),
    ST("MAXIFS", 3, 255, 0, SALL, FN_XLFN, f_maxifs, "max_range, criteria_range1, criteria1, ...", "Largest value meeting criteria"),
    ST("MEDIAN", 1, 255, 0, SALL, 0, f_median, "number1, [number2], ...", "Median"),
    ST("MIN", 1, 255, 0, SALL, 0, f_min, "number1, [number2], ...", "Smallest number"),
    ST("MINA", 1, 255, 0, SALL, 0, f_mina, "value1, [value2], ...", "Smallest value counting logicals and text"),
    ST("MINIFS", 3, 255, 0, SALL, FN_XLFN, f_minifs, "min_range, criteria_range1, criteria1, ...", "Smallest value meeting criteria"),
    ST("MODE.MULT", 1, 255, 0, SALL, FN_XLFN, f_mode_mult, "number1, [number2], ...", "All most frequent values"),
    ST("MODE.SNGL", 1, 255, 0, SALL, FN_XLFN, f_mode_sngl, "number1, [number2], ...", "Most frequent value"),
    ST("NEGBINOM.DIST", 4, 4, S_(4), 0, FN_XLFN, f_negbinom_dist, "number_f, number_s, probability_s, cumulative", "Negative binomial distribution"),
    ST("NORM.DIST", 4, 4, S_(4), 0, FN_XLFN, f_norm_dist, "x, mean, standard_dev, cumulative", "Normal distribution"),
    ST("NORM.INV", 3, 3, S_(3), 0, FN_XLFN, f_norm_inv, "probability, mean, standard_dev", "Inverse normal distribution"),
    ST("NORM.S.DIST", 2, 2, S_(2), 0, FN_XLFN, f_norm_s_dist, "z, cumulative", "Standard normal distribution"),
    ST("NORM.S.INV", 1, 1, S_(1), 0, FN_XLFN, f_norm_s_inv, "probability", "Inverse standard normal"),
    ST("PEARSON", 2, 2, 0, 0, 0, f_correl, "array1, array2", "Pearson correlation coefficient"),
    ST("PERCENTILE.EXC", 2, 2, S_(2) & ~1u, R_(0), FN_XLFN, f_percentile_exc, "array, k", "Percentile, exclusive of 0 and 1"),
    ST("PERCENTILE.INC", 2, 2, S_(2) & ~1u, R_(0), FN_XLFN, f_percentile_inc, "array, k", "Percentile, inclusive"),
    ST("PERCENTRANK.EXC", 2, 3, S_(3) & ~1u, R_(0), FN_XLFN, f_percentrank_exc, "array, x, [significance]", "Rank as a percentage, exclusive"),
    ST("PERCENTRANK.INC", 2, 3, S_(3) & ~1u, R_(0), FN_XLFN, f_percentrank_inc, "array, x, [significance]", "Rank as a percentage, inclusive"),
    ST("PERMUT", 2, 2, S_(2), 0, 0, f_permut, "number, number_chosen", "Number of permutations"),
    ST("PERMUTATIONA", 2, 2, S_(2), 0, FN_XLFN, f_permutationa, "number, number_chosen", "Permutations with repetition"),
    ST("PHI", 1, 1, S_(1), 0, FN_XLFN, f_phi, "x", "Standard normal density"),
    ST("POISSON.DIST", 3, 3, S_(3), 0, FN_XLFN, f_poisson_dist, "x, mean, cumulative", "Poisson distribution"),
    ST("PROB", 3, 4, S_(4) & ~3u, 0, 0, f_prob, "x_range, prob_range, lower_limit, [upper_limit]", "Probability of values in a range"),
    ST("QUARTILE.EXC", 2, 2, S_(2) & ~1u, R_(0), FN_XLFN, f_quartile_exc, "array, quart", "Quartile, exclusive"),
    ST("QUARTILE.INC", 2, 2, S_(2) & ~1u, R_(0), FN_XLFN, f_quartile_inc, "array, quart", "Quartile, inclusive"),
    ST("RANK.AVG", 2, 3, S_(3) & ~2u, R_(1), FN_XLFN, f_rank_avg, "number, ref, [order]", "Rank, averaging ties"),
    ST("RANK.EQ", 2, 3, S_(3) & ~2u, R_(1), FN_XLFN, f_rank_eq, "number, ref, [order]", "Rank, ties share the top rank"),
    ST("RSQ", 2, 2, 0, 0, 0, f_rsq, "known_ys, known_xs", "Square of the correlation coefficient"),
    ST("SKEW", 1, 255, 0, SALL, 0, f_skew, "number1, [number2], ...", "Sample skewness"),
    ST("SKEW.P", 1, 255, 0, SALL, FN_XLFN, f_skew_p, "number1, [number2], ...", "Population skewness"),
    ST("SLOPE", 2, 2, 0, 0, 0, f_slope, "known_ys, known_xs", "Slope of the regression line"),
    ST("SMALL", 2, 2, S_(2) & ~1u, R_(0), 0, f_small, "array, k", "k-th smallest value"),
    ST("STANDARDIZE", 3, 3, S_(3), 0, 0, f_standardize, "x, mean, standard_dev", "Normalised value"),
    ST("STDEV.P", 1, 255, 0, SALL, FN_XLFN, f_stdev_p, "number1, [number2], ...", "Population standard deviation"),
    ST("STDEV.S", 1, 255, 0, SALL, FN_XLFN, f_stdev_s, "number1, [number2], ...", "Sample standard deviation"),
    ST("STDEVA", 1, 255, 0, SALL, 0, f_stdeva, "value1, [value2], ...", "Sample standard deviation counting text and logicals"),
    ST("STDEVPA", 1, 255, 0, SALL, 0, f_stdevpa, "value1, [value2], ...", "Population standard deviation counting text and logicals"),
    ST("STEYX", 2, 2, 0, 0, 0, f_steyx, "known_ys, known_xs", "Standard error of the regression estimate"),
    ST("T.DIST", 3, 3, S_(3), 0, FN_XLFN, f_t_dist, "x, deg_freedom, cumulative", "Student t distribution (left tail)"),
    ST("T.DIST.2T", 2, 2, S_(2), 0, FN_XLFN, f_t_dist_2t, "x, deg_freedom", "Two-tailed Student t probability"),
    ST("T.DIST.RT", 2, 2, S_(2), 0, FN_XLFN, f_t_dist_rt, "x, deg_freedom", "Right-tailed Student t probability"),
    ST("T.INV", 2, 2, S_(2), 0, FN_XLFN, f_t_inv, "probability, deg_freedom", "Inverse left-tailed Student t"),
    ST("T.INV.2T", 2, 2, S_(2), 0, FN_XLFN, f_t_inv_2t, "probability, deg_freedom", "Inverse two-tailed Student t"),
    ST("T.TEST", 4, 4, S_(4) & ~3u, 0, FN_XLFN, f_t_test, "array1, array2, tails, type", "Student t-test probability"),
    ST("TREND", 1, 4, 0, 0, 0, f_trend, "known_ys, [known_xs], [new_xs], [const]", "Linear-trend predictions"),
    ST("TRIMMEAN", 2, 2, 0, R_(0), 0, f_trimmean, "array, percent", "Mean excluding a share of extreme values"),
    ST("VAR.P", 1, 255, 0, SALL, FN_XLFN, f_var_p, "number1, [number2], ...", "Population variance"),
    ST("VAR.S", 1, 255, 0, SALL, FN_XLFN, f_var_s, "number1, [number2], ...", "Sample variance"),
    ST("VARA", 1, 255, 0, SALL, 0, f_vara, "value1, [value2], ...", "Sample variance counting text and logicals"),
    ST("VARPA", 1, 255, 0, SALL, 0, f_varpa, "value1, [value2], ...", "Population variance counting text and logicals"),
    ST("WEIBULL.DIST", 4, 4, S_(4), 0, FN_XLFN, f_weibull_dist, "x, alpha, beta, cumulative", "Weibull distribution"),
    ST("Z.TEST", 2, 3, S_(3) & ~1u, 0, FN_XLFN, f_z_test, "array, x, [sigma]", "One-tailed z-test probability"),

    CP("BETADIST", 3, 5, S_(5), 0, 0, f_betadist, "x, alpha, beta, [A], [B]", "Cumulative beta distribution"),
    CP("BETAINV", 3, 5, S_(5), 0, 0, f_beta_inv, "probability, alpha, beta, [A], [B]", "Inverse beta distribution"),
    CP("BINOMDIST", 4, 4, S_(4), 0, 0, f_binom_dist, "number_s, trials, probability_s, cumulative", "Binomial distribution"),
    CP("CHIDIST", 2, 2, S_(2), 0, 0, f_chisq_dist_rt, "x, deg_freedom", "Right-tailed chi-squared probability"),
    CP("CHIINV", 2, 2, S_(2), 0, 0, f_chisq_inv_rt, "probability, deg_freedom", "Inverse right-tailed chi-squared"),
    CP("CHITEST", 2, 2, 0, 0, 0, f_chisq_test, "actual_range, expected_range", "Chi-squared test"),
    CP("CONFIDENCE", 3, 3, S_(3), 0, 0, f_confidence_norm, "alpha, standard_dev, size", "Confidence interval (normal)"),
    CP("COVAR", 2, 2, 0, 0, 0, f_covariance_p, "array1, array2", "Population covariance"),
    CP("CRITBINOM", 3, 3, S_(3), 0, 0, f_binom_inv, "trials, probability_s, alpha", "Inverse cumulative binomial"),
    CP("EXPONDIST", 3, 3, S_(3), 0, 0, f_expon_dist, "x, lambda, cumulative", "Exponential distribution"),
    CP("FDIST", 3, 3, S_(3), 0, 0, f_f_dist_rt, "x, deg_freedom1, deg_freedom2", "Right-tailed F probability"),
    CP("FINV", 3, 3, S_(3), 0, 0, f_f_inv_rt, "probability, deg_freedom1, deg_freedom2", "Inverse right-tailed F"),
    CP("FORECAST", 3, 3, S_(1), 0, 0, f_forecast, "x, known_ys, known_xs", "Linear-trend forecast"),
    CP("FTEST", 2, 2, 0, 0, 0, f_f_test, "array1, array2", "F test"),
    CP("GAMMADIST", 4, 4, S_(4), 0, 0, f_gamma_dist, "x, alpha, beta, cumulative", "Gamma distribution"),
    CP("GAMMAINV", 3, 3, S_(3), 0, 0, f_gamma_inv, "probability, alpha, beta", "Inverse gamma distribution"),
    CP("HYPGEOMDIST", 4, 4, S_(4), 0, 0, f_hypgeom_dist, "sample_s, number_sample, population_s, number_pop", "Hypergeometric probability"),
    CP("LOGINV", 3, 3, S_(3), 0, 0, f_lognorm_inv, "probability, mean, standard_dev", "Inverse lognormal"),
    CP("LOGNORMDIST", 3, 3, S_(3), 0, 0, f_lognorm_dist, "x, mean, standard_dev", "Cumulative lognormal"),
    CP("MODE", 1, 255, 0, SALL, 0, f_mode_sngl, "number1, [number2], ...", "Most frequent value"),
    CP("NEGBINOMDIST", 3, 3, S_(3), 0, 0, f_negbinom_dist, "number_f, number_s, probability_s", "Negative binomial probability"),
    CP("NORMDIST", 4, 4, S_(4), 0, 0, f_norm_dist, "x, mean, standard_dev, cumulative", "Normal distribution"),
    CP("NORMINV", 3, 3, S_(3), 0, 0, f_norm_inv, "probability, mean, standard_dev", "Inverse normal"),
    CP("NORMSDIST", 1, 1, S_(1), 0, 0, f_norm_s_dist, "z", "Cumulative standard normal"),
    CP("NORMSINV", 1, 1, S_(1), 0, 0, f_norm_s_inv, "probability", "Inverse standard normal"),
    CP("PERCENTILE", 2, 2, S_(2) & ~1u, R_(0), 0, f_percentile_inc, "array, k", "Percentile, inclusive"),
    CP("PERCENTRANK", 2, 3, S_(3) & ~1u, R_(0), 0, f_percentrank_inc, "array, x, [significance]", "Percentage rank"),
    CP("POISSON", 3, 3, S_(3), 0, 0, f_poisson_dist, "x, mean, cumulative", "Poisson distribution"),
    CP("QUARTILE", 2, 2, S_(2) & ~1u, R_(0), 0, f_quartile_inc, "array, quart", "Quartile"),
    CP("RANK", 2, 3, S_(3) & ~2u, R_(1), 0, f_rank_eq, "number, ref, [order]", "Rank"),
    CP("STDEV", 1, 255, 0, SALL, 0, f_stdev_s, "number1, [number2], ...", "Sample standard deviation"),
    CP("STDEVP", 1, 255, 0, SALL, 0, f_stdev_p, "number1, [number2], ...", "Population standard deviation"),
    CP("TDIST", 3, 3, S_(3), 0, 0, f_tdist, "x, deg_freedom, tails", "Student t probability"),
    CP("TINV", 2, 2, S_(2), 0, 0, f_t_inv_2t, "probability, deg_freedom", "Inverse two-tailed Student t"),
    CP("TTEST", 4, 4, S_(4) & ~3u, 0, 0, f_t_test, "array1, array2, tails, type", "Student t-test"),
    CP("VAR", 1, 255, 0, SALL, 0, f_var_s, "number1, [number2], ...", "Sample variance"),
    CP("VARP", 1, 255, 0, SALL, 0, f_var_p, "number1, [number2], ...", "Population variance"),
    CP("WEIBULL", 4, 4, S_(4), 0, 0, f_weibull_dist, "x, alpha, beta, cumulative", "Weibull distribution"),
    CP("ZTEST", 2, 3, S_(3) & ~1u, 0, 0, f_z_test, "array, x, [sigma]", "z-test"),
};
const size_t ns_fn_stat_count = NS_COUNT(ns_fn_stat);
