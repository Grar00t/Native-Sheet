/* Financial functions. Cash paid out is negative, received is positive. */
#include "ns_fn.h"

static double fv_calc(double r, double n, double pmt, double pv, double type)
{
    if (r == 0) return -(pv + pmt * n);
    double g = pow(1 + r, n);
    return -(pv * g + pmt * (1 + r * type) * (g - 1) / r);
}

static double pmt_calc(double r, double n, double pv, double fv, double type)
{
    if (r == 0) return -(pv + fv) / n;
    double g = pow(1 + r, n);
    return -(r * (fv + pv * g)) / ((1 + r * type) * (g - 1));
}

static double ipmt_calc(double r, double per, double n, double pv, double fv, double type)
{
    double pmt = pmt_calc(r, n, pv, fv, type);
    if (type == 1 && per == 1) return 0;
    double ip = fv_calc(r, per - 1, pmt, pv, type) * r;
    if (type == 1) ip /= 1 + r;
    return ip;
}

FN(f_pmt)
{
    NUM(0, r);
    NUM(1, n);
    NUM(2, pv);
    ONUM(3, fv, 0);
    ONUM(4, type, 0);
    if (n == 0) return nv_err(NE_NUM);
    RET(pmt_calc(r, n, pv, fv, type != 0));
}

FN(f_fv)
{
    NUM(0, r);
    NUM(1, n);
    NUM(2, pmt);
    ONUM(3, pv, 0);
    ONUM(4, type, 0);
    RET(fv_calc(r, n, pmt, pv, type != 0));
}

FN(f_pv)
{
    NUM(0, r);
    NUM(1, n);
    NUM(2, pmt);
    ONUM(3, fv, 0);
    ONUM(4, type, 0);
    double t = type != 0;
    if (r == 0) RET(-(fv + pmt * n));
    double g = pow(1 + r, n);
    RET(-(fv + pmt * (1 + r * t) * (g - 1) / r) / g);
}

FN(f_nper)
{
    NUM(0, r);
    NUM(1, pmt);
    NUM(2, pv);
    ONUM(3, fv, 0);
    ONUM(4, type, 0);
    double t = type != 0;
    if (r == 0) {
        if (pmt == 0) return nv_err(NE_NUM);
        RET(-(pv + fv) / pmt);
    }
    double num = pmt * (1 + r * t) - fv * r, den = pmt * (1 + r * t) + pv * r;
    if (num / den <= 0) return nv_err(NE_NUM);
    RET(log(num / den) / log(1 + r));
}

FN(f_rate)
{
    NUM(0, n);
    NUM(1, pmt);
    NUM(2, pv);
    ONUM(3, fv, 0);
    ONUM(4, type, 0);
    ONUM(5, guess, 0.1);
    double t = type != 0, r = guess;
    for (int i = 0; i < 100; i++) {
        double f, df;
        if (fabs(r) < 1e-12) {
            f = pv + pmt * n + fv;
            df = pv * n + pmt * n * (n - 1) / 2 + pmt * t * n;
        } else {
            double g = pow(1 + r, n);
            f = pv * g + pmt * (1 + r * t) * (g - 1) / r + fv;
            double dg = n * pow(1 + r, n - 1);
            df = pv * dg + pmt * t * (g - 1) / r + pmt * (1 + r * t) * (dg * r - (g - 1)) / (r * r);
        }
        if (df == 0) break;
        double nr = r - f / df;
        if (!isfinite(nr) || nr <= -1) break;
        if (fabs(nr - r) < 1e-12) return nv_num(nr);
        r = nr;
    }
    return nv_err(NE_NUM);
}

FN(f_ipmt)
{
    NUM(0, r);
    NUM(1, per);
    NUM(2, n);
    NUM(3, pv);
    ONUM(4, fv, 0);
    ONUM(5, type, 0);
    if (per < 1 || per > n) return nv_err(NE_NUM);
    RET(ipmt_calc(r, per, n, pv, fv, type != 0));
}

FN(f_ppmt)
{
    NUM(0, r);
    NUM(1, per);
    NUM(2, n);
    NUM(3, pv);
    ONUM(4, fv, 0);
    ONUM(5, type, 0);
    if (per < 1 || per > n) return nv_err(NE_NUM);
    RET(pmt_calc(r, n, pv, fv, type != 0) - ipmt_calc(r, per, n, pv, fv, type != 0));
}

static NsValue cumulative(NsEval *e, NsValue *argv, bool interest)
{
    NUM(0, r);
    NUM(1, n);
    NUM(2, pv);
    NUM(3, s);
    NUM(4, en);
    NUM(5, type);
    s = trunc(s);
    en = trunc(en);
    if (r <= 0 || n <= 0 || pv <= 0 || s < 1 || en < s || en > n || (type != 0 && type != 1)) return nv_err(NE_NUM);
    double total = 0;
    for (double p = s; p <= en; p++) {
        double ip = ipmt_calc(r, p, n, pv, 0, type);
        total += interest ? ip : pmt_calc(r, n, pv, 0, type) - ip;
    }
    RET(total);
}

FN(f_cumipmt) { (void)argc; return cumulative(e, argv, true); }
FN(f_cumprinc) { (void)argc; return cumulative(e, argv, false); }

FN(f_npv)
{
    NUM(0, r);
    NumList l = {0};
    NsErr err = ns_collect_numbers(e, argc - 1, argv + 1, NC_DEFAULT, &l);
    if (err) { nl_free(&l); return nv_err(err); }
    double s = 0;
    for (size_t i = 0; i < l.n; i++) s += l.v[i] / pow(1 + r, (double)i + 1);
    nl_free(&l);
    RET(s);
}

static double npv_at(const double *v, size_t n, double r)
{
    double s = 0;
    for (size_t i = 0; i < n; i++) s += v[i] / pow(1 + r, (double)i);
    return s;
}

static double dnpv_at(const double *v, size_t n, double r)
{
    double s = 0;
    for (size_t i = 1; i < n; i++) s -= (double)i * v[i] / pow(1 + r, (double)i + 1);
    return s;
}

static bool solve_rate(double (*f)(const double *, const double *, size_t, double),
                       double (*df)(const double *, const double *, size_t, double),
                       const double *v, const double *d, size_t n, double guess, double *out)
{
    double r = guess;
    for (int i = 0; i < 100; i++) {
        double y = f(v, d, n, r), dy = df(v, d, n, r);
        if (dy == 0 || !isfinite(y)) break;
        double nr = r - y / dy;
        if (nr <= -1) nr = (r - 1) / 2;
        if (fabs(nr - r) < 1e-12) { *out = nr; return true; }
        r = nr;
    }
    /* Bisection fallback over a wide bracket. */
    double lo = -0.999999, hi = 10;
    double flo = f(v, d, n, lo), fhi = f(v, d, n, hi);
    if (flo * fhi > 0) return false;
    for (int i = 0; i < 300; i++) {
        double mid = (lo + hi) / 2, fm = f(v, d, n, mid);
        if ((fm < 0) == (flo < 0)) { lo = mid; flo = fm; }
        else hi = mid;
    }
    *out = (lo + hi) / 2;
    return true;
}

static double irr_f(const double *v, const double *d, size_t n, double r) { (void)d; return npv_at(v, n, r); }
static double irr_df(const double *v, const double *d, size_t n, double r) { (void)d; return dnpv_at(v, n, r); }

FN(f_irr)
{
    ONUM(1, guess, 0.1);
    NumList l = {0};
    NsErr err = ns_collect_numbers(e, 1, argv, NC_DEFAULT, &l);
    if (err) { nl_free(&l); return nv_err(err); }
    bool pos = false, neg = false;
    for (size_t i = 0; i < l.n; i++) { pos |= l.v[i] > 0; neg |= l.v[i] < 0; }
    double r;
    bool ok = pos && neg && solve_rate(irr_f, irr_df, l.v, NULL, l.n, guess, &r);
    nl_free(&l);
    if (!ok) return nv_err(NE_NUM);
    RET(r);
}

static double xnpv_at(const double *v, const double *d, size_t n, double r)
{
    double s = 0;
    for (size_t i = 0; i < n; i++) s += v[i] / pow(1 + r, (d[i] - d[0]) / 365.0);
    return s;
}

static double dxnpv_at(const double *v, const double *d, size_t n, double r)
{
    double s = 0;
    for (size_t i = 0; i < n; i++) {
        double t = (d[i] - d[0]) / 365.0;
        s -= t * v[i] / pow(1 + r, t + 1);
    }
    return s;
}

static NsErr xvalues(NsEval *e, NsValue vals, NsValue dates, NumList *v, NumList *d)
{
    NsErr err = ns_collect_numbers(e, 1, &vals, NC_DEFAULT, v);
    if (err) return err;
    err = ns_collect_numbers(e, 1, &dates, NC_DEFAULT, d);
    if (err) return err;
    if (v->n != d->n || v->n < 2) return NE_NUM;
    for (size_t i = 0; i < d->n; i++) {
        d->v[i] = floor(d->v[i]);
        if (d->v[i] < d->v[0]) return NE_NUM;
    }
    return NE_NONE;
}

FN(f_xnpv)
{
    (void)argc;
    NUM(0, r);
    NumList v = {0}, d = {0};
    NsErr err = xvalues(e, argv[1], argv[2], &v, &d);
    double res = err ? 0 : xnpv_at(v.v, d.v, v.n, r);
    nl_free(&v);
    nl_free(&d);
    if (err) return nv_err(err);
    RET(res);
}

FN(f_xirr)
{
    ONUM(2, guess, 0.1);
    NumList v = {0}, d = {0};
    NsErr err = xvalues(e, argv[0], argv[1], &v, &d);
    double r = 0;
    bool ok = !err && solve_rate(xnpv_at, dxnpv_at, v.v, d.v, v.n, guess, &r);
    nl_free(&v);
    nl_free(&d);
    if (err) return nv_err(err);
    if (!ok) return nv_err(NE_NUM);
    RET(r);
}

FN(f_mirr)
{
    (void)argc;
    NUM(1, frate);
    NUM(2, rrate);
    NumList l = {0};
    NsErr err = ns_collect_numbers(e, 1, argv, NC_DEFAULT, &l);
    if (err) { nl_free(&l); return nv_err(err); }
    double n = (double)l.n, npos = 0, nneg = 0;
    for (size_t i = 0; i < l.n; i++) {
        if (l.v[i] > 0) npos += l.v[i] / pow(1 + rrate, (double)i);
        else nneg += l.v[i] / pow(1 + frate, (double)i);
    }
    nl_free(&l);
    if (npos == 0 || nneg == 0 || n < 2) return nv_err(NE_DIV0);
    RET(pow(-npos * pow(1 + rrate, n - 1) / nneg, 1 / (n - 1)) - 1);
}

FN(f_sln)
{
    (void)argc;
    NUM(0, cost);
    NUM(1, salvage);
    NUM(2, life);
    if (life == 0) return nv_err(NE_DIV0);
    RET((cost - salvage) / life);
}

FN(f_syd)
{
    (void)argc;
    NUM(0, cost);
    NUM(1, salvage);
    NUM(2, life);
    NUM(3, per);
    if (life <= 0 || per <= 0 || per > life) return nv_err(NE_NUM);
    RET((cost - salvage) * (life - per + 1) * 2 / (life * (life + 1)));
}

FN(f_db)
{
    NUM(0, cost);
    NUM(1, salvage);
    NUM(2, life);
    NUM(3, period);
    ONUM(4, month, 12);
    if (cost < 0 || salvage < 0 || life <= 0 || period <= 0 || month < 1 || month > 12 || period > life + 1) return nv_err(NE_NUM);
    if (cost == 0) return nv_num(0);
    double rate = round((1 - pow(salvage / cost, 1 / life)) * 1000) / 1000;
    double total = cost * rate * month / 12;
    if (trunc(period) == 1) RET(total);
    for (double p = 2; p < trunc(period); p++) total += (cost - total) * rate;
    if (trunc(period) == life + 1) RET((cost - total) * rate * (12 - month) / 12);
    RET((cost - total) * rate);
}

FN(f_ddb)
{
    NUM(0, cost);
    NUM(1, salvage);
    NUM(2, life);
    NUM(3, period);
    ONUM(4, factor, 2);
    if (cost < 0 || salvage < 0 || life <= 0 || period <= 0 || factor <= 0 || period > life) return nv_err(NE_NUM);
    double acc = 0, dep = 0;
    for (double p = 1; p <= ceil(period); p++) {
        dep = NS_MIN((cost - acc) * factor / life, cost - salvage - acc);
        if (dep < 0) dep = 0;
        acc += dep;
    }
    RET(dep);
}

FN(f_vdb)
{
    NUM(0, cost);
    NUM(1, salvage);
    NUM(2, life);
    NUM(3, start);
    NUM(4, end);
    ONUM(5, factor, 2);
    OBOOL(6, no_switch, false);
    if (cost < 0 || salvage < 0 || life <= 0 || start < 0 || end < start || end > life || factor <= 0) return nv_err(NE_NUM);
    double book = cost, total = 0;
    bool switched = false;
    for (double p = 1; p <= ceil(end); p++) {
        double ddb = book * factor / life;
        if (book - ddb < salvage) ddb = book - salvage;
        double remaining = life - (p - 1);
        double sl = remaining > 0 ? (book - salvage) / remaining : 0;
        double dep;
        if (!no_switch && (switched || sl > ddb)) { dep = sl; switched = true; }
        else dep = ddb;
        if (dep < 0) dep = 0;
        double lo = NS_MAX(p - 1, start), hi = NS_MIN(p, end);
        if (hi > lo) total += dep * (hi - lo);
        book -= dep;
    }
    RET(total);
}

FN(f_effect)
{
    (void)argc;
    NUM(0, nominal);
    NUM(1, n);
    n = trunc(n);
    if (nominal <= 0 || n < 1) return nv_err(NE_NUM);
    RET(pow(1 + nominal / n, n) - 1);
}

FN(f_nominal)
{
    (void)argc;
    NUM(0, eff);
    NUM(1, n);
    n = trunc(n);
    if (eff <= 0 || n < 1) return nv_err(NE_NUM);
    RET(n * (pow(1 + eff, 1 / n) - 1));
}

FN(f_fvschedule)
{
    (void)argc;
    NUM(0, p);
    NumList l = {0};
    NsErr err = ns_collect_numbers(e, 1, &argv[1], NC_DEFAULT, &l);
    if (err) { nl_free(&l); return nv_err(err); }
    for (size_t i = 0; i < l.n; i++) p *= 1 + l.v[i];
    nl_free(&l);
    RET(p);
}

FN(f_pduration)
{
    (void)argc;
    NUM(0, r);
    NUM(1, pv);
    NUM(2, fv);
    if (r <= 0 || pv <= 0 || fv <= 0) return nv_err(NE_NUM);
    RET((log(fv) - log(pv)) / log(1 + r));
}

FN(f_rri)
{
    (void)argc;
    NUM(0, n);
    NUM(1, pv);
    NUM(2, fv);
    if (n <= 0 || pv == 0) return nv_err(NE_NUM);
    RET(pow(fv / pv, 1 / n) - 1);
}

FN(f_ispmt)
{
    (void)argc;
    NUM(0, r);
    NUM(1, per);
    NUM(2, n);
    NUM(3, pv);
    if (n == 0) return nv_err(NE_DIV0);
    RET(pv * r * (per / n - 1));
}

FN(f_dollarde)
{
    (void)argc;
    NUM(0, x);
    NUM(1, frac);
    frac = trunc(frac);
    if (frac < 0) return nv_err(NE_NUM);
    if (frac == 0) return nv_err(NE_DIV0);
    double ip = trunc(x), fp = x - ip;
    RET(ip + fp * pow(10, ceil(log10(frac))) / frac);
}

FN(f_dollarfr)
{
    (void)argc;
    NUM(0, x);
    NUM(1, frac);
    frac = trunc(frac);
    if (frac < 0) return nv_err(NE_NUM);
    if (frac == 0) return nv_err(NE_DIV0);
    double ip = trunc(x), fp = x - ip;
    RET(ip + fp * frac / pow(10, ceil(log10(frac))));
}

/* ---- discount securities ---- */

static bool dates2(NsEval *e, NsValue a, NsValue b, double *s, double *m, NsErr *err)
{
    if (!ns_to_num(e, a, s, err) || !ns_to_num(e, b, m, err)) return false;
    *s = floor(*s);
    *m = floor(*m);
    if (*s >= *m) { *err = NE_NUM; return false; }
    return true;
}

#define DATES(i, s, m)                                                       \
    double s, m;                                                             \
    do {                                                                     \
        NsErr e_ = NE_VALUE;                                                 \
        if (!dates2(e, argv[i], argv[(i) + 1], &s, &m, &e_)) return nv_err(e_); \
    } while (0)

static bool yf(double s, double m, double basis, double *out)
{
    bool ok;
    *out = ns_yearfrac(s, m, (int)basis, &ok);
    return ok && *out > 0;
}

FN(f_disc)
{
    DATES(0, s, m);
    NUM(2, pr);
    NUM(3, red);
    ONUM(4, basis, 0);
    double t;
    if (pr <= 0 || red <= 0 || !yf(s, m, basis, &t)) return nv_err(NE_NUM);
    RET((red - pr) / red / t);
}

FN(f_intrate)
{
    DATES(0, s, m);
    NUM(2, inv);
    NUM(3, red);
    ONUM(4, basis, 0);
    double t;
    if (inv <= 0 || red <= 0 || !yf(s, m, basis, &t)) return nv_err(NE_NUM);
    RET((red - inv) / inv / t);
}

FN(f_received)
{
    DATES(0, s, m);
    NUM(2, inv);
    NUM(3, disc);
    ONUM(4, basis, 0);
    double t;
    if (inv <= 0 || disc <= 0 || !yf(s, m, basis, &t)) return nv_err(NE_NUM);
    RET(inv / (1 - disc * t));
}

FN(f_pricedisc)
{
    DATES(0, s, m);
    NUM(2, disc);
    NUM(3, red);
    ONUM(4, basis, 0);
    double t;
    if (disc <= 0 || red <= 0 || !yf(s, m, basis, &t)) return nv_err(NE_NUM);
    RET(red - disc * red * t);
}

FN(f_yielddisc)
{
    DATES(0, s, m);
    NUM(2, pr);
    NUM(3, red);
    ONUM(4, basis, 0);
    double t;
    if (pr <= 0 || red <= 0 || !yf(s, m, basis, &t)) return nv_err(NE_NUM);
    RET((red - pr) / pr / t);
}

FN(f_accrintm)
{
    DATES(0, iss, s);
    NUM(2, rate);
    ONUM(3, par, 1000);
    ONUM(4, basis, 0);
    double t;
    if (rate <= 0 || par <= 0 || !yf(iss, s, basis, &t)) return nv_err(NE_NUM);
    RET(par * rate * t);
}

FN(f_tbillprice)
{
    (void)argc;
    DATES(0, s, m);
    NUM(2, disc);
    double dsm = m - s;
    if (disc <= 0 || dsm > 366) return nv_err(NE_NUM);
    RET(100 * (1 - disc * dsm / 360));
}

FN(f_tbillyield)
{
    (void)argc;
    DATES(0, s, m);
    NUM(2, pr);
    double dsm = m - s;
    if (pr <= 0 || dsm > 366) return nv_err(NE_NUM);
    RET((100 - pr) / pr * 360 / dsm);
}

FN(f_tbilleq)
{
    (void)argc;
    DATES(0, s, m);
    NUM(2, disc);
    double dsm = m - s;
    if (disc <= 0 || dsm > 366) return nv_err(NE_NUM);
    if (dsm <= 182) RET(365 * disc / (360 - disc * dsm));
    double price = 100 * (1 - disc * dsm / 360);
    double a = dsm / 730 - 0.5, b = dsm / 365, c = (price - 100) / price;
    double disc2 = b * b - 4 * a * c;
    if (disc2 < 0) return nv_err(NE_NUM);
    RET((-b + sqrt(disc2)) / (2 * a));
}

/* ---- coupon bonds ---- */

static double add_months(double serial, int months)
{
    int y, m, d;
    ns_serial_to_ymd(serial, &y, &m, &d);
    long mm = m + months;
    long yy = y + (mm - 1 >= 0 ? (mm - 1) / 12 : -((12 - mm) / 12));
    mm = ((mm - 1) % 12 + 12) % 12 + 1;
    int dim = ns_days_in_month((int)yy, (int)mm);
    /* Coupon dates stick to month ends when maturity is a month end. */
    int md;
    ns_serial_to_ymd(serial, &y, &m, &md);
    bool eom = md == ns_days_in_month(y, m);
    return ns_date_serial(yy, mm, eom ? dim : (d > dim ? dim : d));
}

typedef struct { double pcd, ncd; int n; } Coupons;

static bool coupons(double settle, double maturity, int freq, Coupons *c)
{
    if (settle >= maturity || (freq != 1 && freq != 2 && freq != 4)) return false;
    int step = 12 / freq;
    double ncd = maturity, pcd = maturity;
    int n = 0;
    int k = 0;
    while (1) {
        pcd = add_months(maturity, -step * (k + 1));
        n++;
        if (pcd <= settle) break;
        ncd = pcd;
        k++;
        if (k > 2000) return false;
    }
    c->pcd = pcd;
    c->ncd = k == 0 ? maturity : ncd;
    c->n = n;
    return true;
}

static double days_basis(double a, double b, int basis)
{
    if (basis == 0 || basis == 4) {
        int y1, m1, d1, y2, m2, d2;
        ns_serial_to_ymd(a, &y1, &m1, &d1);
        ns_serial_to_ymd(b, &y2, &m2, &d2);
        if (basis == 0) {
            if (d1 == 31 || (m1 == 2 && d1 == ns_days_in_month(y1, 2))) d1 = 30;
            if (d2 == 31 && d1 >= 30) d2 = 30;
        } else {
            if (d1 == 31) d1 = 30;
            if (d2 == 31) d2 = 30;
        }
        return (double)(y2 - y1) * 360 + (m2 - m1) * 30 + (d2 - d1);
    }
    return b - a;
}

static double coup_days(const Coupons *c, int freq, int basis)
{
    if (basis == 1) return c->ncd - c->pcd;
    if (basis == 3) return 365.0 / freq;
    return 360.0 / freq;
}

typedef struct { double s, m; int freq, basis; Coupons c; double E, A, DSC; } Bond;

static NsErr bond_setup(NsEval *e, NsValue *argv, int si, int fi, int bi, int argc, Bond *b)
{
    NsErr err = NE_VALUE;
    double s, m, f, basis = 0;
    if (!ns_to_num(e, argv[si], &s, &err) || !ns_to_num(e, argv[si + 1], &m, &err) || !ns_to_num(e, argv[fi], &f, &err)) return err;
    if (argc > bi && argv[bi].t != NV_MISSING && !ns_to_num(e, argv[bi], &basis, &err)) return err;
    b->s = floor(s);
    b->m = floor(m);
    b->freq = (int)trunc(f);
    b->basis = (int)trunc(basis);
    if (b->basis < 0 || b->basis > 4) return NE_NUM;
    if (!coupons(b->s, b->m, b->freq, &b->c)) return NE_NUM;
    b->E = coup_days(&b->c, b->freq, b->basis);
    b->A = days_basis(b->c.pcd, b->s, b->basis);
    if (b->basis == 0) b->DSC = b->E - b->A;
    else if (b->basis == 4) b->DSC = days_basis(b->s, b->c.ncd, 4);
    else b->DSC = b->c.ncd - b->s;
    return NE_NONE;
}

FN(f_couppcd) { Bond b = {0}; NsErr err = bond_setup(e, argv, 0, 2, 3, argc, &b); if (err) return nv_err(err); return nv_num(b.c.pcd); }
FN(f_coupncd) { Bond b = {0}; NsErr err = bond_setup(e, argv, 0, 2, 3, argc, &b); if (err) return nv_err(err); return nv_num(b.c.ncd); }
FN(f_coupnum) { Bond b = {0}; NsErr err = bond_setup(e, argv, 0, 2, 3, argc, &b); if (err) return nv_err(err); return nv_num(b.c.n); }
FN(f_coupdays) { Bond b = {0}; NsErr err = bond_setup(e, argv, 0, 2, 3, argc, &b); if (err) return nv_err(err); return nv_num(b.E); }
FN(f_coupdaybs) { Bond b = {0}; NsErr err = bond_setup(e, argv, 0, 2, 3, argc, &b); if (err) return nv_err(err); return nv_num(b.A); }
FN(f_coupdaysnc) { Bond b = {0}; NsErr err = bond_setup(e, argv, 0, 2, 3, argc, &b); if (err) return nv_err(err); return nv_num(b.DSC); }

static double bond_price(const Bond *b, double rate, double yld, double red)
{
    double f = b->freq, N = b->c.n, E = b->E, A = b->A, DSC = b->DSC;
    double cpn = 100 * rate / f;
    if (N == 1) return (red + cpn) / (1 + DSC / E * yld / f) - A / E * cpn;
    double p = red / pow(1 + yld / f, N - 1 + DSC / E);
    for (double k = 1; k <= N; k++) p += cpn / pow(1 + yld / f, k - 1 + DSC / E);
    return p - cpn * A / E;
}

FN(f_price)
{
    Bond b = {0};
    NsErr err = bond_setup(e, argv, 0, 5, 6, argc, &b);
    if (err) return nv_err(err);
    NUM(2, rate);
    NUM(3, yld);
    NUM(4, red);
    if (rate < 0 || yld < 0 || red <= 0) return nv_err(NE_NUM);
    RET(bond_price(&b, rate, yld, red));
}

FN(f_yield)
{
    Bond b = {0};
    NsErr err = bond_setup(e, argv, 0, 5, 6, argc, &b);
    if (err) return nv_err(err);
    NUM(2, rate);
    NUM(3, pr);
    NUM(4, red);
    if (rate < 0 || pr <= 0 || red <= 0) return nv_err(NE_NUM);
    double lo = -0.99, hi = 10;
    for (int i = 0; i < 300; i++) {
        double mid = (lo + hi) / 2;
        if (bond_price(&b, rate, mid, red) > pr) lo = mid;
        else hi = mid;
    }
    RET((lo + hi) / 2);
}

static double macaulay(const Bond *b, double cpn_rate, double yld)
{
    double f = b->freq, N = b->c.n, DSC = b->DSC, E = b->E;
    double cpn = 100 * cpn_rate / f, num = 0, den = 0;
    for (double k = 1; k <= N; k++) {
        double t = k - 1 + DSC / E;
        double cf = cpn + (k == N ? 100 : 0);
        double pv = cf / pow(1 + yld / f, t);
        num += t * pv;
        den += pv;
    }
    return den == 0 ? NAN : num / den / f;
}

FN(f_duration)
{
    Bond b = {0};
    NsErr err = bond_setup(e, argv, 0, 4, 5, argc, &b);
    if (err) return nv_err(err);
    NUM(2, cpn);
    NUM(3, yld);
    if (cpn < 0 || yld < 0) return nv_err(NE_NUM);
    RET(macaulay(&b, cpn, yld));
}

FN(f_mduration)
{
    Bond b = {0};
    NsErr err = bond_setup(e, argv, 0, 4, 5, argc, &b);
    if (err) return nv_err(err);
    NUM(2, cpn);
    NUM(3, yld);
    if (cpn < 0 || yld < 0) return nv_err(NE_NUM);
    RET(macaulay(&b, cpn, yld) / (1 + yld / b.freq));
}

#define FI(name, mn, mx, sc, rf, fl, fn, args, desc) {name, mn, mx, NS_CAT_FIN, fl, sc, rf, fn, NULL, args, desc}

const NsFunc ns_fn_fin[] = {
    FI("ACCRINTM", 3, 5, S_(5), 0, 0, f_accrintm, "issue, settlement, rate, [par], [basis]", "Accrued interest of a security paying at maturity"),
    FI("COUPDAYBS", 3, 4, S_(4), 0, 0, f_coupdaybs, "settlement, maturity, frequency, [basis]", "Days from the coupon period start to settlement"),
    FI("COUPDAYS", 3, 4, S_(4), 0, 0, f_coupdays, "settlement, maturity, frequency, [basis]", "Days in the coupon period containing settlement"),
    FI("COUPDAYSNC", 3, 4, S_(4), 0, 0, f_coupdaysnc, "settlement, maturity, frequency, [basis]", "Days from settlement to the next coupon"),
    FI("COUPNCD", 3, 4, S_(4), 0, 0, f_coupncd, "settlement, maturity, frequency, [basis]", "Next coupon date"),
    FI("COUPNUM", 3, 4, S_(4), 0, 0, f_coupnum, "settlement, maturity, frequency, [basis]", "Coupons payable between settlement and maturity"),
    FI("COUPPCD", 3, 4, S_(4), 0, 0, f_couppcd, "settlement, maturity, frequency, [basis]", "Previous coupon date"),
    FI("CUMIPMT", 6, 6, S_(6), 0, 0, f_cumipmt, "rate, nper, pv, start_period, end_period, type", "Cumulative interest paid"),
    FI("CUMPRINC", 6, 6, S_(6), 0, 0, f_cumprinc, "rate, nper, pv, start_period, end_period, type", "Cumulative principal paid"),
    FI("DB", 4, 5, S_(5), 0, 0, f_db, "cost, salvage, life, period, [month]", "Fixed-declining-balance depreciation"),
    FI("DDB", 4, 5, S_(5), 0, 0, f_ddb, "cost, salvage, life, period, [factor]", "Double-declining-balance depreciation"),
    FI("DISC", 4, 5, S_(5), 0, 0, f_disc, "settlement, maturity, pr, redemption, [basis]", "Discount rate of a security"),
    FI("DOLLARDE", 2, 2, S_(2), 0, 0, f_dollarde, "fractional_dollar, fraction", "Fractional price to decimal"),
    FI("DOLLARFR", 2, 2, S_(2), 0, 0, f_dollarfr, "decimal_dollar, fraction", "Decimal price to fractional"),
    FI("DURATION", 5, 6, S_(6), 0, 0, f_duration, "settlement, maturity, coupon, yld, frequency, [basis]", "Macaulay duration"),
    FI("EFFECT", 2, 2, S_(2), 0, 0, f_effect, "nominal_rate, npery", "Effective annual interest rate"),
    FI("FV", 3, 5, S_(5), 0, 0, f_fv, "rate, nper, pmt, [pv], [type]", "Future value"),
    FI("FVSCHEDULE", 2, 2, S_(1), R_(1), 0, f_fvschedule, "principal, schedule", "Future value under a schedule of rates"),
    FI("INTRATE", 4, 5, S_(5), 0, 0, f_intrate, "settlement, maturity, investment, redemption, [basis]", "Interest rate of a fully invested security"),
    FI("IPMT", 4, 6, S_(6), 0, 0, f_ipmt, "rate, per, nper, pv, [fv], [type]", "Interest part of a payment"),
    FI("IRR", 1, 2, S_(2) & ~1u, R_(0), 0, f_irr, "values, [guess]", "Internal rate of return"),
    FI("ISPMT", 4, 4, S_(4), 0, 0, f_ispmt, "rate, per, nper, pv", "Interest in a period of an even-principal loan"),
    FI("MDURATION", 5, 6, S_(6), 0, 0, f_mduration, "settlement, maturity, coupon, yld, frequency, [basis]", "Modified duration"),
    FI("MIRR", 3, 3, S_(3) & ~1u, R_(0), 0, f_mirr, "values, finance_rate, reinvest_rate", "Modified internal rate of return"),
    FI("NOMINAL", 2, 2, S_(2), 0, 0, f_nominal, "effect_rate, npery", "Nominal annual interest rate"),
    FI("NPER", 3, 5, S_(5), 0, 0, f_nper, "rate, pmt, pv, [fv], [type]", "Number of periods"),
    FI("NPV", 2, 255, S_(1), SALL & ~1u, 0, f_npv, "rate, value1, [value2], ...", "Net present value"),
    FI("PDURATION", 3, 3, S_(3), 0, FN_XLFN, f_pduration, "rate, pv, fv", "Periods needed to reach a value"),
    FI("PMT", 3, 5, S_(5), 0, 0, f_pmt, "rate, nper, pv, [fv], [type]", "Payment of an annuity"),
    FI("PPMT", 4, 6, S_(6), 0, 0, f_ppmt, "rate, per, nper, pv, [fv], [type]", "Principal part of a payment"),
    FI("PRICE", 6, 7, S_(7), 0, 0, f_price, "settlement, maturity, rate, yld, redemption, frequency, [basis]", "Price per 100 face of a coupon bond"),
    FI("PRICEDISC", 4, 5, S_(5), 0, 0, f_pricedisc, "settlement, maturity, discount, redemption, [basis]", "Price of a discounted security"),
    FI("PV", 3, 5, S_(5), 0, 0, f_pv, "rate, nper, pmt, [fv], [type]", "Present value"),
    FI("RATE", 3, 6, S_(6), 0, 0, f_rate, "nper, pmt, pv, [fv], [type], [guess]", "Interest rate per period"),
    FI("RECEIVED", 4, 5, S_(5), 0, 0, f_received, "settlement, maturity, investment, discount, [basis]", "Amount received at maturity"),
    FI("RRI", 3, 3, S_(3), 0, FN_XLFN, f_rri, "nper, pv, fv", "Equivalent rate of growth"),
    FI("SLN", 3, 3, S_(3), 0, 0, f_sln, "cost, salvage, life", "Straight-line depreciation"),
    FI("SYD", 4, 4, S_(4), 0, 0, f_syd, "cost, salvage, life, per", "Sum-of-years'-digits depreciation"),
    FI("TBILLEQ", 3, 3, S_(3), 0, 0, f_tbilleq, "settlement, maturity, discount", "Bond-equivalent yield of a Treasury bill"),
    FI("TBILLPRICE", 3, 3, S_(3), 0, 0, f_tbillprice, "settlement, maturity, discount", "Price of a Treasury bill"),
    FI("TBILLYIELD", 3, 3, S_(3), 0, 0, f_tbillyield, "settlement, maturity, pr", "Yield of a Treasury bill"),
    FI("VDB", 5, 7, S_(7), 0, 0, f_vdb, "cost, salvage, life, start_period, end_period, [factor], [no_switch]", "Declining-balance depreciation over periods"),
    FI("XIRR", 2, 3, S_(3) & ~3u, 0, 0, f_xirr, "values, dates, [guess]", "Internal rate of return for dated cash flows"),
    FI("XNPV", 3, 3, S_(1), 0, 0, f_xnpv, "rate, values, dates", "Net present value of dated cash flows"),
    FI("YIELD", 6, 7, S_(7), 0, 0, f_yield, "settlement, maturity, rate, pr, redemption, frequency, [basis]", "Yield of a coupon bond"),
    FI("YIELDDISC", 4, 5, S_(5), 0, 0, f_yielddisc, "settlement, maturity, pr, redemption, [basis]", "Annual yield of a discounted security"),
};
const size_t ns_fn_fin_count = NS_COUNT(ns_fn_fin);
