/* Engineering functions. */
#include "ns_fn.h"

#include <ctype.h>

/* ---- base conversion (10-digit two's complement like other spreadsheets) ---- */

static bool parse_base(const NsStr *s, int base, double *out)
{
    if (s->len > 10) return false;
    double v = 0;
    for (uint32_t i = 0; i < s->len; i++) {
        char c = (char)toupper((unsigned char)s->s[i]);
        int d = isdigit((unsigned char)c) ? c - '0' : (c >= 'A' && c <= 'Z') ? c - 'A' + 10 : 99;
        if (d >= base) return false;
        v = v * base + d;
    }
    double full = pow(base, 10);
    if (s->len == 10 && v >= full / 2) v -= full; /* negative in two's complement */
    *out = v;
    return true;
}

static NsValue to_base(NsEval *e, double v, int base, double places, bool have_places, double minv, double maxv)
{
    v = trunc(v);
    if (v < minv || v > maxv) return nv_err(NE_NUM);
    char buf[64];
    int k = 0;
    if (v < 0) {
        double full = pow(base, 10);
        v += full;
        have_places = false;
    }
    unsigned long long u = (unsigned long long)v;
    do {
        int d = (int)(u % (unsigned long long)base);
        buf[k++] = (char)(d < 10 ? '0' + d : 'A' + d - 10);
        u /= (unsigned long long)base;
    } while (u && k < 60);
    if (have_places) {
        places = trunc(places);
        if (places < k || places > 10) return nv_err(NE_NUM);
        while (k < (int)places) buf[k++] = '0';
    }
    for (int i = 0; i < k / 2; i++) { char t = buf[i]; buf[i] = buf[k - 1 - i]; buf[k - 1 - i] = t; }
    return nv_str(e->arena, buf, (size_t)k);
}

static NsStr *base_text(NsEval *e, NsValue v, NsErr *err)
{
    v = ns_scalar(e, v);
    if (v.t == NV_BOOL) { *err = NE_VALUE; return NULL; }
    return ns_to_str(e, v, err);
}

#define CONV(fname, from, to, minv, maxv)                                            \
    FN(fname)                                                                        \
    {                                                                                \
        NsErr err = NE_VALUE;                                                        \
        NsStr *s = base_text(e, argv[0], &err);                                      \
        if (!s) return nv_err(err);                                                  \
        double v;                                                                    \
        if (!parse_base(s, from, &v)) return nv_err(NE_NUM);                          \
        double places = 0;                                                           \
        if (HAS(1) && !ns_to_num(e, argv[1], &places, &err)) return nv_err(err);      \
        if (to == 10) return nv_num(v);                                              \
        return to_base(e, v, to, places, HAS(1), minv, maxv);                         \
    }

CONV(f_bin2dec, 2, 10, 0, 0)
CONV(f_bin2hex, 2, 16, -512, 511)
CONV(f_bin2oct, 2, 8, -512, 511)
CONV(f_hex2bin, 16, 2, -512, 511)
CONV(f_hex2dec, 16, 10, 0, 0)
CONV(f_hex2oct, 16, 8, -536870912, 536870911)
CONV(f_oct2bin, 8, 2, -512, 511)
CONV(f_oct2dec, 8, 10, 0, 0)
CONV(f_oct2hex, 8, 16, -549755813888.0, 549755813887.0)

#define DEC2(fname, to, minv, maxv)                                                  \
    FN(fname)                                                                        \
    {                                                                                \
        NUM(0, v);                                                                   \
        double places = 0;                                                           \
        NsErr err = NE_VALUE;                                                        \
        if (HAS(1) && !ns_to_num(e, argv[1], &places, &err)) return nv_err(err);      \
        return to_base(e, v, to, places, HAS(1), minv, maxv);                         \
    }

DEC2(f_dec2bin, 2, -512, 511)
DEC2(f_dec2oct, 8, -536870912, 536870911)
DEC2(f_dec2hex, 16, -549755813888.0, 549755813887.0)

/* ---- bits ---- */

static bool bit_arg(double x, unsigned long long *out)
{
    if (x < 0 || x != floor(x) || x >= 281474976710656.0) return false;
    *out = (unsigned long long)x;
    return true;
}

#define BITOP(fname, op)                                                     \
    FN(fname)                                                                \
    {                                                                        \
        (void)argc;                                                          \
        NUM(0, a);                                                           \
        NUM(1, b);                                                           \
        unsigned long long x, y;                                             \
        if (!bit_arg(a, &x) || !bit_arg(b, &y)) return nv_err(NE_NUM);      \
        return nv_num((double)(x op y));                                     \
    }

BITOP(f_bitand, &)
BITOP(f_bitor, |)
BITOP(f_bitxor, ^)

static NsValue shift(NsEval *e, NsValue *argv, bool left)
{
    NUM(0, a);
    NUM(1, s);
    unsigned long long x;
    if (!bit_arg(a, &x) || fabs(s) > 53) return nv_err(NE_NUM);
    int k = (int)trunc(s);
    if (!left) k = -k;
    double r = k >= 0 ? (double)x * pow(2, k) : floor((double)x / pow(2, -k));
    if (r >= 281474976710656.0) return nv_err(NE_NUM);
    return nv_num(r);
}

FN(f_bitlshift) { (void)argc; return shift(e, argv, true); }
FN(f_bitrshift) { (void)argc; return shift(e, argv, false); }

FN(f_delta)
{
    NUM(0, a);
    ONUM(1, b, 0);
    return nv_num(a == b ? 1 : 0);
}

FN(f_gestep)
{
    NUM(0, a);
    ONUM(1, b, 0);
    return nv_num(a >= b ? 1 : 0);
}

FN(f_erf)
{
    NUM(0, lo);
    if (HAS(1)) {
        NUM(1, hi);
        RET(erf(hi) - erf(lo));
    }
    RET(erf(lo));
}

FN(f_erfc) { (void)argc; NUM(0, x); RET(erfc(x)); }

/* Bessel J and I by power series (adequate for moderate arguments). */
static double bessel_series(double x, int n, bool modified)
{
    double sum = 0, term = pow(x / 2, n);
    for (int k = 1; k <= n; k++) term /= k;
    for (int k = 0; k < 500; k++) {
        sum += term;
        term *= (modified ? 1 : -1) * (x / 2) * (x / 2) / ((double)(k + 1) * (double)(k + 1 + n));
        if (fabs(term) < 1e-17 * fabs(sum)) break;
    }
    return sum;
}

FN(f_besselj)
{
    (void)argc;
    NUM(0, x);
    NUM(1, n);
    n = trunc(n);
    if (n < 0) return nv_err(NE_NUM);
    if (fabs(x) > 30) return nv_err(NE_NUM);
    RET(bessel_series(x, (int)n, false));
}

FN(f_besseli)
{
    (void)argc;
    NUM(0, x);
    NUM(1, n);
    n = trunc(n);
    if (n < 0) return nv_err(NE_NUM);
    if (fabs(x) > 300) return nv_err(NE_NUM);
    RET(bessel_series(x, (int)n, true));
}

/* ---- CONVERT ---- */

typedef struct {
    const char *name;
    int         cat;
    double      factor; /* to the category's base unit */
    bool        prefixable;
    bool        binary;
} Unit;

enum { U_MASS, U_DIST, U_TIME, U_PRES, U_FORCE, U_ENERGY, U_POWER, U_MAG, U_TEMP, U_VOL, U_AREA, U_INFO, U_SPEED };

static const Unit units[] = {
    {"g", U_MASS, 1, true, false}, {"sg", U_MASS, 14593.902937206, false, false}, {"lbm", U_MASS, 453.59237, false, false},
    {"u", U_MASS, 1.66053906660e-24, true, false}, {"ozm", U_MASS, 28.349523125, false, false}, {"grain", U_MASS, 0.06479891, false, false},
    {"cwt", U_MASS, 45359.237, false, false}, {"shweight", U_MASS, 45359.237, false, false}, {"uk_cwt", U_MASS, 50802.34544, false, false},
    {"stone", U_MASS, 6350.29318, false, false}, {"ton", U_MASS, 907184.74, false, false}, {"uk_ton", U_MASS, 1016046.9088, false, false},
    {"m", U_DIST, 1, true, false}, {"mi", U_DIST, 1609.344, false, false}, {"Nmi", U_DIST, 1852, false, false},
    {"in", U_DIST, 0.0254, false, false}, {"ft", U_DIST, 0.3048, false, false}, {"yd", U_DIST, 0.9144, false, false},
    {"ang", U_DIST, 1e-10, true, false}, {"ell", U_DIST, 1.143, false, false}, {"ly", U_DIST, 9.4607304725808e15, true, false},
    {"parsec", U_DIST, 3.08567758149137e16, true, false}, {"pc", U_DIST, 3.08567758149137e16, true, false},
    {"Pica", U_DIST, 0.0254 / 72, false, false}, {"Picapt", U_DIST, 0.0254 / 72, false, false}, {"pica", U_DIST, 0.0254 / 6, false, false},
    {"survey_mi", U_DIST, 1609.3472186944, false, false},
    {"yr", U_TIME, 31557600, false, false}, {"day", U_TIME, 86400, false, false}, {"d", U_TIME, 86400, false, false},
    {"hr", U_TIME, 3600, false, false}, {"mn", U_TIME, 60, false, false}, {"min", U_TIME, 60, false, false},
    {"sec", U_TIME, 1, true, false}, {"s", U_TIME, 1, true, false},
    {"Pa", U_PRES, 1, true, false}, {"p", U_PRES, 1, true, false}, {"atm", U_PRES, 101325, true, false},
    {"at", U_PRES, 101325, true, false}, {"mmHg", U_PRES, 133.322368421053, true, false}, {"psi", U_PRES, 6894.75729316836, false, false},
    {"Torr", U_PRES, 133.322368421053, false, false},
    {"N", U_FORCE, 1, true, false}, {"dyn", U_FORCE, 1e-5, true, false}, {"dy", U_FORCE, 1e-5, true, false},
    {"lbf", U_FORCE, 4.4482216152605, false, false}, {"pond", U_FORCE, 9.80665e-3, true, false},
    {"J", U_ENERGY, 1, true, false}, {"e", U_ENERGY, 1e-7, true, false}, {"c", U_ENERGY, 4.184, true, false},
    {"cal", U_ENERGY, 4.1868, true, false}, {"eV", U_ENERGY, 1.602176634e-19, true, false}, {"ev", U_ENERGY, 1.602176634e-19, true, false},
    {"HPh", U_ENERGY, 2684519.53769617, false, false}, {"hh", U_ENERGY, 2684519.53769617, false, false},
    {"Wh", U_ENERGY, 3600, true, false}, {"wh", U_ENERGY, 3600, true, false}, {"flb", U_ENERGY, 1.3558179483314, false, false},
    {"BTU", U_ENERGY, 1055.05585262, false, false}, {"btu", U_ENERGY, 1055.05585262, false, false},
    {"HP", U_POWER, 745.69987158227, false, false}, {"h", U_POWER, 745.69987158227, false, false},
    {"PS", U_POWER, 735.49875, false, false}, {"W", U_POWER, 1, true, false}, {"w", U_POWER, 1, true, false},
    {"T", U_MAG, 1, true, false}, {"ga", U_MAG, 1e-4, true, false},
    {"C", U_TEMP, 0, false, false}, {"cel", U_TEMP, 0, false, false}, {"F", U_TEMP, 0, false, false},
    {"fah", U_TEMP, 0, false, false}, {"K", U_TEMP, 0, true, false}, {"kel", U_TEMP, 0, true, false},
    {"Rank", U_TEMP, 0, false, false}, {"Reau", U_TEMP, 0, false, false},
    {"tsp", U_VOL, 4.92892159375e-6, false, false}, {"tspm", U_VOL, 5e-6, false, false}, {"tbs", U_VOL, 1.478676478125e-5, false, false},
    {"oz", U_VOL, 2.95735295625e-5, false, false}, {"cup", U_VOL, 2.365882365e-4, false, false}, {"pt", U_VOL, 4.73176473e-4, false, false},
    {"us_pt", U_VOL, 4.73176473e-4, false, false}, {"uk_pt", U_VOL, 5.6826125e-4, false, false}, {"qt", U_VOL, 9.46352946e-4, false, false},
    {"uk_qt", U_VOL, 1.1365225e-3, false, false}, {"gal", U_VOL, 3.785411784e-3, false, false}, {"uk_gal", U_VOL, 4.54609e-3, false, false},
    {"l", U_VOL, 1e-3, true, false}, {"L", U_VOL, 1e-3, true, false}, {"lt", U_VOL, 1e-3, true, false},
    {"m3", U_VOL, 1, true, false}, {"mi3", U_VOL, 4168181825.44058, false, false}, {"yd3", U_VOL, 0.764554857984, false, false},
    {"ft3", U_VOL, 0.028316846592, false, false}, {"in3", U_VOL, 1.6387064e-5, false, false}, {"barrel", U_VOL, 0.158987294928, false, false},
    {"bushel", U_VOL, 0.03523907016688, false, false},
    {"m2", U_AREA, 1, true, false}, {"mi2", U_AREA, 2589988.110336, false, false}, {"Nmi2", U_AREA, 3429904, false, false},
    {"in2", U_AREA, 6.4516e-4, false, false}, {"ft2", U_AREA, 0.09290304, false, false}, {"yd2", U_AREA, 0.83612736, false, false},
    {"ha", U_AREA, 10000, false, false}, {"ar", U_AREA, 100, true, false}, {"uk_acre", U_AREA, 4046.8564224, false, false},
    {"us_acre", U_AREA, 4046.87260987425, false, false},
    {"bit", U_INFO, 1, true, true}, {"byte", U_INFO, 8, true, true},
    {"m/s", U_SPEED, 1, true, false}, {"m/sec", U_SPEED, 1, true, false}, {"m/h", U_SPEED, 1.0 / 3600, true, false},
    {"m/hr", U_SPEED, 1.0 / 3600, true, false}, {"mph", U_SPEED, 0.44704, false, false}, {"kn", U_SPEED, 0.514444444444444, false, false},
    {"admkn", U_SPEED, 0.514773333333333, false, false},
};

static const struct { const char *p; double f; } prefixes[] = {
    {"Y", 1e24}, {"Z", 1e21}, {"E", 1e18}, {"P", 1e15}, {"T", 1e12}, {"G", 1e9}, {"M", 1e6}, {"k", 1e3},
    {"h", 1e2}, {"da", 1e1}, {"e", 1e1}, {"d", 1e-1}, {"c", 1e-2}, {"m", 1e-3}, {"u", 1e-6}, {"n", 1e-9},
    {"p", 1e-12}, {"f", 1e-15}, {"a", 1e-18}, {"z", 1e-21}, {"y", 1e-24}};

static const struct { const char *p; double f; } bprefixes[] = {
    {"Yi", 1208925819614629174706176.0}, {"Zi", 1180591620717411303424.0}, {"Ei", 1152921504606846976.0},
    {"Pi", 1125899906842624.0}, {"Ti", 1099511627776.0}, {"Gi", 1073741824.0}, {"Mi", 1048576.0}, {"ki", 1024.0}};

static const Unit *find_unit(const char *s, size_t len, double *scale)
{
    for (size_t i = 0; i < NS_COUNT(units); i++)
        if (strlen(units[i].name) == len && memcmp(units[i].name, s, len) == 0) { *scale = 1; return &units[i]; }
    for (size_t p = 0; p < NS_COUNT(bprefixes); p++) {
        size_t pl = strlen(bprefixes[p].p);
        if (len > pl && memcmp(s, bprefixes[p].p, pl) == 0)
            for (size_t i = 0; i < NS_COUNT(units); i++)
                if (units[i].binary && strlen(units[i].name) == len - pl && memcmp(units[i].name, s + pl, len - pl) == 0) {
                    *scale = bprefixes[p].f;
                    return &units[i];
                }
    }
    for (size_t p = 0; p < NS_COUNT(prefixes); p++) {
        size_t pl = strlen(prefixes[p].p);
        if (len <= pl || memcmp(s, prefixes[p].p, pl) != 0) continue;
        for (size_t i = 0; i < NS_COUNT(units); i++) {
            if (!units[i].prefixable || strlen(units[i].name) != len - pl || memcmp(units[i].name, s + pl, len - pl) != 0) continue;
            double f = prefixes[p].f;
            /* Area and volume prefixes apply per dimension. */
            if (units[i].cat == U_AREA && units[i].name[strlen(units[i].name) - 1] == '2') f *= f;
            if (units[i].cat == U_VOL && units[i].name[strlen(units[i].name) - 1] == '3') f = f * f * f;
            *scale = f;
            return &units[i];
        }
    }
    return NULL;
}

static double to_kelvin(const char *u, double v)
{
    if (!strcmp(u, "C") || !strcmp(u, "cel")) return v + 273.15;
    if (!strcmp(u, "F") || !strcmp(u, "fah")) return (v - 32) * 5 / 9 + 273.15;
    if (!strcmp(u, "Rank")) return v * 5 / 9;
    if (!strcmp(u, "Reau")) return v * 1.25 + 273.15;
    return v;
}

static double from_kelvin(const char *u, double k)
{
    if (!strcmp(u, "C") || !strcmp(u, "cel")) return k - 273.15;
    if (!strcmp(u, "F") || !strcmp(u, "fah")) return (k - 273.15) * 9 / 5 + 32;
    if (!strcmp(u, "Rank")) return k * 9 / 5;
    if (!strcmp(u, "Reau")) return (k - 273.15) * 0.8;
    return k;
}

FN(f_convert)
{
    (void)argc;
    NUM(0, v);
    STR(1, from);
    STR(2, to);
    double sf, st;
    const Unit *uf = find_unit(from->s, from->len, &sf), *ut = find_unit(to->s, to->len, &st);
    if (!uf || !ut || uf->cat != ut->cat) return nv_err(NE_NA);
    if (uf->cat == U_TEMP) RET(from_kelvin(ut->name, to_kelvin(uf->name, v * sf)) / st);
    RET(v * uf->factor * sf / (ut->factor * st));
}

/* ---- complex numbers ---- */

typedef struct { double re, im; char suffix; } Cx;

static bool parse_cx(NsEval *e, NsValue v, Cx *out, NsErr *err)
{
    v = ns_scalar(e, v);
    out->suffix = 'i';
    if (v.t == NV_NUM) { out->re = v.n; out->im = 0; return true; }
    if (v.t == NV_BLANK) { out->re = 0; out->im = 0; return true; }
    if (v.t == NV_ERR) { *err = (NsErr)v.err; return false; }
    if (v.t != NV_STR) { *err = NE_VALUE; return false; }
    const char *s = v.s->s;
    size_t len = v.s->len;
    if (len == 0) { out->re = out->im = 0; return true; }
    char suffix = s[len - 1];
    if (suffix == 'i' || suffix == 'j') {
        out->suffix = suffix;
        /* find split between real and imaginary part */
        size_t split = 0;
        for (size_t k = len - 1; k > 0; k--) {
            if ((s[k] == '+' || s[k] == '-') && !(s[k - 1] == 'e' || s[k - 1] == 'E')) { split = k; break; }
        }
        char buf[128];
        double re = 0, im;
        if (split > 0) {
            if (split >= sizeof buf) { *err = NE_NUM; return false; }
            memcpy(buf, s, split);
            buf[split] = 0;
            char *end;
            re = strtod(buf, &end);
            if (*end) { *err = NE_NUM; return false; }
        }
        size_t il = len - 1 - split;
        if (il >= sizeof buf) { *err = NE_NUM; return false; }
        memcpy(buf, s + split, il);
        buf[il] = 0;
        if (!strcmp(buf, "") || !strcmp(buf, "+")) im = 1;
        else if (!strcmp(buf, "-")) im = -1;
        else {
            char *end;
            im = strtod(buf, &end);
            if (*end) { *err = NE_NUM; return false; }
        }
        out->re = re;
        out->im = im;
        return true;
    }
    char buf[128];
    if (len >= sizeof buf) { *err = NE_NUM; return false; }
    memcpy(buf, s, len);
    buf[len] = 0;
    char *end;
    out->re = strtod(buf, &end);
    out->im = 0;
    if (*end) { *err = NE_NUM; return false; }
    return true;
}

static NsValue fmt_cx(NsEval *e, Cx c)
{
    if (!isfinite(c.re) || !isfinite(c.im)) return nv_err(NE_NUM);
    char re[64], im[64], buf[160];
    if (fabs(c.re) < 1e-15 * fabs(c.im)) c.re = 0;
    if (fabs(c.im) < 1e-15 * fabs(c.re)) c.im = 0;
    ns_format_general(c.re, 15, re, sizeof re);
    ns_format_general(fabs(c.im), 15, im, sizeof im);
    if (c.im == 0) snprintf(buf, sizeof buf, "%s", re);
    else if (c.re == 0) snprintf(buf, sizeof buf, "%s%s%c", c.im < 0 ? "-" : "", fabs(c.im) == 1 ? "" : im, c.suffix);
    else snprintf(buf, sizeof buf, "%s%c%s%c", re, c.im < 0 ? '-' : '+', fabs(c.im) == 1 ? "" : im, c.suffix);
    return nv_cstr(e->arena, buf);
}

#define CX(i, name)                                                     \
    Cx name;                                                            \
    do {                                                                \
        NsErr e_ = NE_NUM;                                              \
        if (!parse_cx(e, argv[i], &name, &e_)) return nv_err(e_);       \
    } while (0)

FN(f_complex)
{
    NUM(0, re);
    NUM(1, im);
    Cx c = {re, im, 'i'};
    if (HAS(2)) {
        STR(2, sfx);
        if (sfx->len == 1 && (sfx->s[0] == 'i' || sfx->s[0] == 'j')) c.suffix = sfx->s[0];
        else if (sfx->len) return nv_err(NE_VALUE);
    }
    return fmt_cx(e, c);
}

FN(f_imreal) { (void)argc; CX(0, c); return nv_num(c.re); }
FN(f_imaginary) { (void)argc; CX(0, c); return nv_num(c.im); }
FN(f_imabs) { (void)argc; CX(0, c); RET(hypot(c.re, c.im)); }
FN(f_imargument) { (void)argc; CX(0, c); if (c.re == 0 && c.im == 0) return nv_err(NE_DIV0); RET(atan2(c.im, c.re)); }
FN(f_imconjugate) { (void)argc; CX(0, c); c.im = -c.im; return fmt_cx(e, c); }

FN(f_imsum)
{
    Cx acc = {0, 0, 'i'};
    for (int i = 0; i < argc; i++) {
        NsErr err = NE_VALUE;
        NsArray *a = ns_to_array(e, argv[i], &err);
        if (!a) return nv_err(err);
        for (size_t k = 0; k < (size_t)a->rows * a->cols; k++) {
            Cx c;
            if (!parse_cx(e, a->v[k], &c, &err)) return nv_err(err);
            acc.re += c.re;
            acc.im += c.im;
            acc.suffix = c.suffix;
        }
    }
    return fmt_cx(e, acc);
}

FN(f_improduct)
{
    Cx acc = {1, 0, 'i'};
    for (int i = 0; i < argc; i++) {
        NsErr err = NE_VALUE;
        NsArray *a = ns_to_array(e, argv[i], &err);
        if (!a) return nv_err(err);
        for (size_t k = 0; k < (size_t)a->rows * a->cols; k++) {
            Cx c;
            if (!parse_cx(e, a->v[k], &c, &err)) return nv_err(err);
            double re = acc.re * c.re - acc.im * c.im, im = acc.re * c.im + acc.im * c.re;
            acc.re = re;
            acc.im = im;
            acc.suffix = c.suffix;
        }
    }
    return fmt_cx(e, acc);
}

FN(f_imsub)
{
    (void)argc;
    CX(0, a);
    CX(1, b);
    return fmt_cx(e, (Cx){a.re - b.re, a.im - b.im, a.suffix});
}

FN(f_imdiv)
{
    (void)argc;
    CX(0, a);
    CX(1, b);
    double d = b.re * b.re + b.im * b.im;
    if (d == 0) return nv_err(NE_NUM);
    return fmt_cx(e, (Cx){(a.re * b.re + a.im * b.im) / d, (a.im * b.re - a.re * b.im) / d, a.suffix});
}

FN(f_imexp)
{
    (void)argc;
    CX(0, c);
    double m = exp(c.re);
    return fmt_cx(e, (Cx){m * cos(c.im), m * sin(c.im), c.suffix});
}

FN(f_imln)
{
    (void)argc;
    CX(0, c);
    if (c.re == 0 && c.im == 0) return nv_err(NE_NUM);
    return fmt_cx(e, (Cx){log(hypot(c.re, c.im)), atan2(c.im, c.re), c.suffix});
}

FN(f_imlog10)
{
    (void)argc;
    CX(0, c);
    if (c.re == 0 && c.im == 0) return nv_err(NE_NUM);
    return fmt_cx(e, (Cx){log10(hypot(c.re, c.im)), atan2(c.im, c.re) / log(10), c.suffix});
}

FN(f_imlog2)
{
    (void)argc;
    CX(0, c);
    if (c.re == 0 && c.im == 0) return nv_err(NE_NUM);
    return fmt_cx(e, (Cx){log2(hypot(c.re, c.im)), atan2(c.im, c.re) / log(2), c.suffix});
}

FN(f_impower)
{
    (void)argc;
    CX(0, c);
    NUM(1, p);
    double r = hypot(c.re, c.im), t = atan2(c.im, c.re);
    if (r == 0) return p > 0 ? fmt_cx(e, (Cx){0, 0, c.suffix}) : nv_err(NE_NUM);
    double rp = pow(r, p);
    return fmt_cx(e, (Cx){rp * cos(t * p), rp * sin(t * p), c.suffix});
}

FN(f_imsqrt)
{
    (void)argc;
    CX(0, c);
    double r = sqrt(hypot(c.re, c.im)), t = atan2(c.im, c.re) / 2;
    return fmt_cx(e, (Cx){r * cos(t), r * sin(t), c.suffix});
}

FN(f_imsin)
{
    (void)argc;
    CX(0, c);
    return fmt_cx(e, (Cx){sin(c.re) * cosh(c.im), cos(c.re) * sinh(c.im), c.suffix});
}

FN(f_imcos)
{
    (void)argc;
    CX(0, c);
    return fmt_cx(e, (Cx){cos(c.re) * cosh(c.im), -sin(c.re) * sinh(c.im), c.suffix});
}

FN(f_imtan)
{
    (void)argc;
    CX(0, c);
    double d = cos(2 * c.re) + cosh(2 * c.im);
    if (d == 0) return nv_err(NE_NUM);
    return fmt_cx(e, (Cx){sin(2 * c.re) / d, sinh(2 * c.im) / d, c.suffix});
}

#define EN(name, mn, mx, sc, rf, fl, fn, args, desc) {name, mn, mx, NS_CAT_ENG, fl, sc, rf, fn, NULL, args, desc}

const NsFunc ns_fn_eng[] = {
    EN("BESSELI", 2, 2, S_(2), 0, 0, f_besseli, "x, n", "Modified Bessel function In(x)"),
    EN("BESSELJ", 2, 2, S_(2), 0, 0, f_besselj, "x, n", "Bessel function Jn(x)"),
    EN("BIN2DEC", 1, 1, S_(1), 0, 0, f_bin2dec, "number", "Binary to decimal"),
    EN("BIN2HEX", 1, 2, S_(2), 0, 0, f_bin2hex, "number, [places]", "Binary to hexadecimal"),
    EN("BIN2OCT", 1, 2, S_(2), 0, 0, f_bin2oct, "number, [places]", "Binary to octal"),
    EN("BITAND", 2, 2, S_(2), 0, FN_XLFN, f_bitand, "number1, number2", "Bitwise AND"),
    EN("BITLSHIFT", 2, 2, S_(2), 0, FN_XLFN, f_bitlshift, "number, shift_amount", "Shift bits left"),
    EN("BITOR", 2, 2, S_(2), 0, FN_XLFN, f_bitor, "number1, number2", "Bitwise OR"),
    EN("BITRSHIFT", 2, 2, S_(2), 0, FN_XLFN, f_bitrshift, "number, shift_amount", "Shift bits right"),
    EN("BITXOR", 2, 2, S_(2), 0, FN_XLFN, f_bitxor, "number1, number2", "Bitwise exclusive OR"),
    EN("COMPLEX", 2, 3, S_(3), 0, 0, f_complex, "real_num, i_num, [suffix]", "Build a complex number"),
    EN("CONVERT", 3, 3, S_(3), 0, 0, f_convert, "number, from_unit, to_unit", "Convert between measurement units"),
    EN("DEC2BIN", 1, 2, S_(2), 0, 0, f_dec2bin, "number, [places]", "Decimal to binary"),
    EN("DEC2HEX", 1, 2, S_(2), 0, 0, f_dec2hex, "number, [places]", "Decimal to hexadecimal"),
    EN("DEC2OCT", 1, 2, S_(2), 0, 0, f_dec2oct, "number, [places]", "Decimal to octal"),
    EN("DELTA", 1, 2, S_(2), 0, 0, f_delta, "number1, [number2]", "1 when two numbers are equal"),
    EN("ERF", 1, 2, S_(2), 0, 0, f_erf, "lower_limit, [upper_limit]", "Error function"),
    EN("ERF.PRECISE", 1, 1, S_(1), 0, FN_XLFN, f_erf, "x", "Error function"),
    EN("ERFC", 1, 1, S_(1), 0, 0, f_erfc, "x", "Complementary error function"),
    EN("ERFC.PRECISE", 1, 1, S_(1), 0, FN_XLFN, f_erfc, "x", "Complementary error function"),
    EN("GESTEP", 1, 2, S_(2), 0, 0, f_gestep, "number, [step]", "1 when number >= step"),
    EN("HEX2BIN", 1, 2, S_(2), 0, 0, f_hex2bin, "number, [places]", "Hexadecimal to binary"),
    EN("HEX2DEC", 1, 1, S_(1), 0, 0, f_hex2dec, "number", "Hexadecimal to decimal"),
    EN("HEX2OCT", 1, 2, S_(2), 0, 0, f_hex2oct, "number, [places]", "Hexadecimal to octal"),
    EN("IMABS", 1, 1, S_(1), 0, 0, f_imabs, "inumber", "Modulus of a complex number"),
    EN("IMAGINARY", 1, 1, S_(1), 0, 0, f_imaginary, "inumber", "Imaginary coefficient"),
    EN("IMARGUMENT", 1, 1, S_(1), 0, 0, f_imargument, "inumber", "Argument (angle) in radians"),
    EN("IMCONJUGATE", 1, 1, S_(1), 0, 0, f_imconjugate, "inumber", "Complex conjugate"),
    EN("IMCOS", 1, 1, S_(1), 0, 0, f_imcos, "inumber", "Complex cosine"),
    EN("IMDIV", 2, 2, S_(2), 0, 0, f_imdiv, "inumber1, inumber2", "Complex quotient"),
    EN("IMEXP", 1, 1, S_(1), 0, 0, f_imexp, "inumber", "Complex exponential"),
    EN("IMLN", 1, 1, S_(1), 0, 0, f_imln, "inumber", "Complex natural logarithm"),
    EN("IMLOG10", 1, 1, S_(1), 0, 0, f_imlog10, "inumber", "Complex base-10 logarithm"),
    EN("IMLOG2", 1, 1, S_(1), 0, 0, f_imlog2, "inumber", "Complex base-2 logarithm"),
    EN("IMPOWER", 2, 2, S_(2), 0, 0, f_impower, "inumber, number", "Complex power"),
    EN("IMPRODUCT", 1, 255, 0, 0, 0, f_improduct, "inumber1, [inumber2], ...", "Complex product"),
    EN("IMREAL", 1, 1, S_(1), 0, 0, f_imreal, "inumber", "Real coefficient"),
    EN("IMSIN", 1, 1, S_(1), 0, 0, f_imsin, "inumber", "Complex sine"),
    EN("IMSQRT", 1, 1, S_(1), 0, 0, f_imsqrt, "inumber", "Complex square root"),
    EN("IMSUB", 2, 2, S_(2), 0, 0, f_imsub, "inumber1, inumber2", "Complex difference"),
    EN("IMSUM", 1, 255, 0, 0, 0, f_imsum, "inumber1, [inumber2], ...", "Complex sum"),
    EN("IMTAN", 1, 1, S_(1), 0, FN_XLFN, f_imtan, "inumber", "Complex tangent"),
    EN("OCT2BIN", 1, 2, S_(2), 0, 0, f_oct2bin, "number, [places]", "Octal to binary"),
    EN("OCT2DEC", 1, 1, S_(1), 0, 0, f_oct2dec, "number", "Octal to decimal"),
    EN("OCT2HEX", 1, 2, S_(2), 0, 0, f_oct2hex, "number, [places]", "Octal to hexadecimal"),
};
const size_t ns_fn_eng_count = NS_COUNT(ns_fn_eng);
