#include "ns_core.h"

#include <ctype.h>

/* ---- construction ---- */

NsStr *ns_str_new(NsArena *a, const char *s, size_t len)
{
    if (len > 0x7FFFFFFFu) len = 0x7FFFFFFFu;
    NsStr *r = ns_arena_alloc(a, sizeof(NsStr) + len + 1);
    r->len = (uint32_t)len;
    if (len) memcpy(r->s, s, len);
    r->s[len] = 0;
    return r;
}

NsValue nv_str(NsArena *a, const char *s, size_t len)
{
    NsValue v = nv_blank();
    v.t = NV_STR;
    v.s = ns_str_new(a, s, len);
    return v;
}

NsValue nv_cstr(NsArena *a, const char *s) { return nv_str(a, s, strlen(s)); }

NsArray *ns_array_new(NsArena *a, uint32_t rows, uint32_t cols)
{
    size_t n = (size_t)rows * cols;
    NsArray *arr = ns_arena_alloc(a, sizeof(NsArray) + n * sizeof(NsValue));
    arr->rows = rows;
    arr->cols = cols;
    return arr;
}

NsValue nv_array(NsArray *arr)
{
    NsValue v = nv_blank();
    v.t = NV_ARR;
    v.a = arr;
    return v;
}

NsValue nv_ref(NsArena *a, uint32_t sheet_id, uint32_t r1, uint32_t c1, uint32_t r2, uint32_t c2)
{
    NsValue v = nv_blank();
    v.t = NV_REF;
    v.r = ns_arena_alloc(a, sizeof(NsRef));
    v.r->sheet_id = sheet_id;
    v.r->r1 = NS_MIN(r1, r2);
    v.r->r2 = NS_MAX(r1, r2);
    v.r->c1 = NS_MIN(c1, c2);
    v.r->c2 = NS_MAX(c1, c2);
    return v;
}

/* ---- ownership ---- */

static NsStr *heap_str(const NsStr *s)
{
    NsStr *r = ns_alloc(sizeof(NsStr) + s->len + 1);
    r->len = s->len;
    memcpy(r->s, s->s, s->len + 1);
    return r;
}

NsValue nv_persist(NsValue v)
{
    switch (v.t) {
    case NV_STR: v.s = heap_str(v.s); return v;
    case NV_ARR: {
        size_t n = (size_t)v.a->rows * v.a->cols;
        NsArray *arr = ns_alloc(sizeof(NsArray) + n * sizeof(NsValue));
        arr->rows = v.a->rows;
        arr->cols = v.a->cols;
        for (size_t i = 0; i < n; i++) {
            NsValue e = v.a->v[i];
            if (e.t == NV_ARR || e.t == NV_REF) e = nv_err(NE_VALUE);
            else if (e.t == NV_LAMBDA) e = nv_err(NE_CALC);
            else if (e.t == NV_MISSING) e = nv_blank();
            arr->v[i] = nv_persist(e);
        }
        v.a = arr;
        return v;
    }
    case NV_REF: return nv_err(NE_VALUE);
    case NV_LAMBDA: return nv_err(NE_CALC);
    case NV_MISSING: return nv_blank();
    default: return v;
    }
}

void nv_release(NsValue *v)
{
    if (v->t == NV_STR) free(v->s);
    else if (v->t == NV_ARR) {
        size_t n = (size_t)v->a->rows * v->a->cols;
        for (size_t i = 0; i < n; i++) nv_release(&v->a->v[i]);
        free(v->a);
    }
    *v = nv_blank();
}

NsValue nv_copy_to(NsArena *a, NsValue v)
{
    if (v.t == NV_STR) return nv_str(a, v.s->s, v.s->len);
    if (v.t == NV_ARR) {
        NsArray *arr = ns_array_new(a, v.a->rows, v.a->cols);
        size_t n = (size_t)v.a->rows * v.a->cols;
        for (size_t i = 0; i < n; i++) arr->v[i] = nv_copy_to(a, v.a->v[i]);
        return nv_array(arr);
    }
    if (v.t == NV_REF) return nv_ref(a, v.r->sheet_id, v.r->r1, v.r->c1, v.r->r2, v.r->c2);
    return v;
}

/* ---- errors ---- */

static const char *const err_names[NE_COUNT_] = {
    "", "#NULL!", "#DIV/0!", "#VALUE!", "#REF!", "#NAME?", "#NUM!", "#N/A", "#SPILL!", "#CALC!"};

const char *ns_err_name(NsErr e) { return (e > 0 && e < NE_COUNT_) ? err_names[e] : "#VALUE!"; }

bool ns_err_parse(const char *s, size_t len, NsErr *e)
{
    for (int i = 1; i < NE_COUNT_; i++) {
        size_t n = strlen(err_names[i]);
        if (n == len && ns_strcasecmp_n(s, len, err_names[i], n) == 0) {
            *e = (NsErr)i;
            return true;
        }
    }
    return false;
}

bool nv_equal(NsValue a, NsValue b)
{
    if (a.t != b.t) return false;
    switch (a.t) {
    case NV_BLANK: case NV_MISSING: return true;
    case NV_NUM: return a.n == b.n;
    case NV_BOOL: return a.b == b.b;
    case NV_ERR: return a.err == b.err;
    case NV_STR: return a.s->len == b.s->len && memcmp(a.s->s, b.s->s, a.s->len) == 0;
    case NV_ARR: {
        if (a.a->rows != b.a->rows || a.a->cols != b.a->cols) return false;
        size_t n = (size_t)a.a->rows * a.a->cols;
        for (size_t i = 0; i < n; i++) if (!nv_equal(a.a->v[i], b.a->v[i])) return false;
        return true;
    }
    default: return false;
    }
}

static int type_rank(NsValue v)
{
    switch (v.t) {
    case NV_NUM: return 0;
    case NV_STR: return 1;
    case NV_BOOL: return 2;
    case NV_ERR: return 3;
    default: return 4;
    }
}

int nv_compare(NsValue a, NsValue b)
{
    if (a.t == NV_BLANK || a.t == NV_MISSING) {
        if (b.t == NV_STR) return b.s->len ? -1 : 0;
        if (b.t == NV_BOOL) return b.b ? -1 : 0;
        if (b.t == NV_NUM) return 0 < b.n ? -1 : (0 > b.n ? 1 : 0);
        if (b.t == NV_BLANK || b.t == NV_MISSING) return 0;
        a = nv_num(0);
    }
    if (b.t == NV_BLANK || b.t == NV_MISSING) return -nv_compare(b, a);
    int ra = type_rank(a), rb = type_rank(b);
    if (ra != rb) return ra < rb ? -1 : 1;
    switch (a.t) {
    case NV_NUM: return a.n < b.n ? -1 : (a.n > b.n ? 1 : 0);
    case NV_STR: return ns_strcasecmp_n(a.s->s, a.s->len, b.s->s, b.s->len);
    case NV_BOOL: return (int)a.b - (int)b.b;
    case NV_ERR: return (int)a.err - (int)b.err;
    default: return 0;
    }
}

/* ---- General number format ---- */

static void strip_zeros(char *s)
{
    char *dot = strchr(s, '.');
    if (!dot) return;
    char *e = s + strlen(s) - 1;
    while (e > dot && *e == '0') *e-- = 0;
    if (e == dot) *e = 0;
}

static void sci(double n, int mant_digits, char *out, size_t cap)
{
    char tmp[64];
    snprintf(tmp, sizeof tmp, "%.*E", mant_digits, n);
    char *e = strchr(tmp, 'E');
    if (!e) { snprintf(out, cap, "%s", tmp); return; }
    *e = 0;
    strip_zeros(tmp);
    int ex = atoi(e + 1);
    snprintf(out, cap, "%sE%c%02d", tmp, ex < 0 ? '-' : '+', ex < 0 ? -ex : ex);
}

void ns_format_general(double n, int digits, char *out, size_t cap)
{
    if (!isfinite(n)) { snprintf(out, cap, "#NUM!"); return; }
    if (n == 0) { snprintf(out, cap, "0"); return; }
    double a = fabs(n);
    if (digits >= 15) {
        char tmp[64];
        snprintf(tmp, sizeof tmp, "%.15g", n);
        if (strchr(tmp, 'e')) sci(n, 14, out, cap);
        else snprintf(out, cap, "%s", tmp);
        return;
    }
    if (a >= 1e11 || a < 1e-9) { sci(n, 5, out, cap); return; }
    int k = a >= 1 ? (int)floor(log10(a)) + 1 : 1;
    int dec = digits - k;
    if (dec < 0) dec = 0;
    char tmp[64];
    snprintf(tmp, sizeof tmp, "%.*f", dec, n);
    strip_zeros(tmp);
    if (strcmp(tmp, "-0") == 0) snprintf(tmp, sizeof tmp, "0");
    snprintf(out, cap, "%s", tmp);
}

/* ---- dates ---- */

static long days_from_civil(long y, long m, long d)
{
    y -= m <= 2;
    long era = (y >= 0 ? y : y - 399) / 400;
    long yoe = y - era * 400;
    long doy = (153 * (m + (m > 2 ? -3 : 9)) + 2) / 5 + d - 1;
    long doe = yoe * 365 + yoe / 4 - yoe / 100 + doy;
    return era * 146097 + doe - 719468;
}

static void civil_from_days(long z, int *y, int *m, int *d)
{
    z += 719468;
    long era = (z >= 0 ? z : z - 146096) / 146097;
    long doe = z - era * 146097;
    long yoe = (doe - doe / 1460 + doe / 36524 - doe / 146096) / 365;
    long yy = yoe + era * 400;
    long doy = doe - (365 * yoe + yoe / 4 - yoe / 100);
    long mp = (5 * doy + 2) / 153;
    long dd = doy - (153 * mp + 2) / 5 + 1;
    long mm = mp + (mp < 10 ? 3 : -9);
    *y = (int)(yy + (mm <= 2));
    *m = (int)mm;
    *d = (int)dd;
}

bool ns_is_leap(int y) { return (y % 4 == 0 && y % 100 != 0) || y % 400 == 0; }

int ns_days_in_month(int y, int m)
{
    static const int dm[12] = {31, 28, 31, 30, 31, 30, 31, 31, 30, 31, 30, 31};
    if (m < 1 || m > 12) return 30;
    return m == 2 && ns_is_leap(y) ? 29 : dm[m - 1];
}

double ns_date_serial(long y, long m, long d)
{
    if (y < 0 || y > 9999) return NAN;
    if (y < 1900) y += 1900;
    long mz = m - 1;
    y += mz >= 0 ? mz / 12 : -((11 - mz) / 12);
    mz = ((mz % 12) + 12) % 12;
    m = mz + 1;
    if (y == 1900 && m == 2 && d == 29) return 60;
    long days = days_from_civil(y, m, 1) + (d - 1);
    double serial = (double)days + 25569.0;
    if (serial < 61) serial -= 1;
    if (serial < 0 || serial > 2958465) return NAN;
    return serial;
}

bool ns_serial_to_ymd(double serial, int *y, int *m, int *d)
{
    if (!(serial >= 0 && serial < 2958466)) return false;
    long s = (long)floor(serial);
    if (s == 0) { *y = 1900; *m = 1; *d = 0; return true; }
    if (s == 60) { *y = 1900; *m = 2; *d = 29; return true; }
    if (s < 61) s += 1;
    civil_from_days(s - 25569, y, m, d);
    return true;
}

void ns_serial_to_hms(double serial, int *h, int *mi, int *s, double *frac)
{
    double f = serial - floor(serial);
    /* Round to the millisecond so 0.5/24 does not display as 11:59:59. */
    double ms = floor(f * 86400000.0 + 0.5);
    if (ms >= 86400000.0) ms = 86400000.0 - 1;
    long secs = (long)(ms / 1000.0);
    if (frac) *frac = (ms - (double)secs * 1000.0) / 1000.0;
    *h = (int)(secs / 3600);
    *mi = (int)((secs / 60) % 60);
    *s = (int)(secs % 60);
}

int ns_weekday(double serial) { return (int)(((long)floor(serial) % 7 + 6) % 7); }

/* ---- typed input recognition ---- */

static const char *const month_names[12] = {"january", "february", "march", "april", "may", "june", "july",
                                            "august", "september", "october", "november", "december"};

static int match_month(const char *s, size_t len, size_t *consumed)
{
    for (int i = 0; i < 12; i++) {
        size_t full = strlen(month_names[i]);
        if (len >= full && ns_strcasecmp_n(s, full, month_names[i], full) == 0 &&
            (len == full || !isalpha((unsigned char)s[full]))) {
            *consumed = full;
            return i + 1;
        }
        if (len >= 3 && ns_strcasecmp_n(s, 3, month_names[i], 3) == 0 && (len == 3 || !isalpha((unsigned char)s[3]))) {
            *consumed = 3;
            return i + 1;
        }
    }
    return 0;
}

static bool read_int(const char *s, size_t len, size_t *i, long *out, int maxdigits)
{
    size_t st = *i;
    long v = 0;
    while (*i < len && isdigit((unsigned char)s[*i]) && (int)(*i - st) < maxdigits) {
        v = v * 10 + (s[*i] - '0');
        (*i)++;
    }
    if (*i == st) return false;
    *out = v;
    return true;
}

static void skip_sp(const char *s, size_t len, size_t *i)
{
    while (*i < len && s[*i] == ' ') (*i)++;
}

/* Parses "h:mm[:ss[.fff]] [AM|PM]" at *i. */
static bool parse_time_part(const char *s, size_t len, size_t *i, double *frac, int *parts, bool *ampm)
{
    size_t p = *i;
    long h, mi, sec = 0;
    double sub = 0;
    *parts = 2;
    *ampm = false;
    if (!read_int(s, len, &p, &h, 4)) return false;
    if (p >= len || s[p] != ':') return false;
    p++;
    if (!read_int(s, len, &p, &mi, 2)) return false;
    if (p < len && s[p] == ':') {
        p++;
        if (!read_int(s, len, &p, &sec, 2)) return false;
        *parts = 3;
        if (p < len && s[p] == '.') {
            p++;
            double scale = 0.1;
            while (p < len && isdigit((unsigned char)s[p])) { sub += (s[p] - '0') * scale; scale /= 10; p++; }
        }
    }
    size_t q = p;
    skip_sp(s, len, &q);
    if (q + 1 < len + 1 && q < len) {
        if ((q + 2 <= len) && (s[q] == 'a' || s[q] == 'A' || s[q] == 'p' || s[q] == 'P') && (s[q + 1] == 'm' || s[q + 1] == 'M')) {
            bool pm = s[q] == 'p' || s[q] == 'P';
            if (h < 1 || h > 12) return false;
            if (h == 12) h = 0;
            if (pm) h += 12;
            *ampm = true;
            p = q + 2;
        }
    }
    if (mi > 59 || sec > 59) return false;
    *frac = ((double)h * 3600 + (double)mi * 60 + (double)sec + sub) / 86400.0;
    *i = p;
    return true;
}

static bool parse_date_text(const char *s, size_t len, double *out, const char **fmt)
{
    size_t i = 0;
    long a, b, c;
    int year_now = 1900, mon_now = 1, day_now = 1;
    ns_serial_to_ymd(floor(ns_now_serial()), &year_now, &mon_now, &day_now);
    double date = NAN;
    const char *dfmt = NULL;

    if (read_int(s, len, &i, &a, 4)) {
        if (i - 0 == 4 && i < len && (s[i] == '-' || s[i] == '/')) {
            /* yyyy-mm-dd */
            char sep = s[i++];
            if (!read_int(s, len, &i, &b, 2) || i >= len || s[i] != sep) return false;
            i++;
            if (!read_int(s, len, &i, &c, 2)) return false;
            if (b < 1 || b > 12 || c < 1 || c > ns_days_in_month((int)a, (int)b)) return false;
            date = ns_date_serial(a, b, c);
            dfmt = "yyyy-mm-dd";
        } else if (i <= 2 && i < len && s[i] == '/') {
            /* m/d[/yy[yy]] */
            i++;
            if (!read_int(s, len, &i, &b, 2)) return false;
            long y = year_now;
            if (i < len && s[i] == '/') {
                i++;
                size_t ys = i;
                if (!read_int(s, len, &i, &y, 4)) return false;
                if (i - ys <= 2) y += y < 30 ? 2000 : 1900;
            }
            if (a < 1 || a > 12 || b < 1 || b > ns_days_in_month((int)y, (int)a)) return false;
            date = ns_date_serial(y, a, b);
            dfmt = "m/d/yyyy";
        } else if (i <= 2 && i < len && (s[i] == '-' || s[i] == ' ')) {
            /* d-mon[-yy[yy]] or "15 January 2024" */
            i++;
            size_t used;
            int mo = match_month(s + i, len - i, &used);
            if (!mo) return false;
            i += used;
            long y = year_now;
            if (i < len && (s[i] == '-' || s[i] == ' ')) {
                i++;
                size_t ys = i;
                if (!read_int(s, len, &i, &y, 4)) return false;
                if (i - ys <= 2) y += y < 30 ? 2000 : 1900;
            }
            if (a < 1 || a > ns_days_in_month((int)y, mo)) return false;
            date = ns_date_serial(y, mo, a);
            dfmt = "d-mmm-yy";
        } else {
            return false;
        }
    } else {
        /* "Jan 15, 2024" / "January 15 2024" */
        size_t used;
        int mo = match_month(s, len, &used);
        if (!mo) return false;
        i = used;
        skip_sp(s, len, &i);
        if (!read_int(s, len, &i, &a, 2)) return false;
        long y = year_now;
        if (i < len && s[i] == ',') i++;
        skip_sp(s, len, &i);
        if (i < len && isdigit((unsigned char)s[i])) {
            if (!read_int(s, len, &i, &y, 4)) return false;
        }
        if (a < 1 || a > ns_days_in_month((int)y, mo)) return false;
        date = ns_date_serial(y, mo, a);
        dfmt = "mmm d, yyyy";
    }
    if (isnan(date)) return false;
    size_t j = i;
    skip_sp(s, len, &j);
    if (j < len && (s[j] == 'T' || j > i)) {
        if (s[j] == 'T') j++;
        double frac;
        int parts;
        bool ampm;
        if (!parse_time_part(s, len, &j, &frac, &parts, &ampm)) return false;
        date += frac;
        dfmt = "yyyy-mm-dd h:mm";
        i = j;
    }
    skip_sp(s, len, &i);
    if (i != len) return false;
    *out = date;
    if (fmt) *fmt = dfmt;
    return true;
}

bool ns_parse_number_text(const char *s, size_t len, double *out, const char **fmt)
{
    if (fmt) *fmt = NULL;
    while (len && s[0] == ' ') { s++; len--; }
    while (len && s[len - 1] == ' ') len--;
    if (!len || len > 400) return false;

    /* Time of day alone. */
    {
        size_t i = 0;
        double frac;
        int parts;
        bool ampm;
        if (parse_time_part(s, len, &i, &frac, &parts, &ampm)) {
            skip_sp(s, len, &i);
            if (i == len) {
                *out = frac;
                if (fmt) *fmt = ampm ? (parts == 3 ? "h:mm:ss AM/PM" : "h:mm AM/PM") : (parts == 3 ? "h:mm:ss" : "h:mm");
                return true;
            }
        }
    }

    size_t i = 0;
    bool neg = false, paren = false, currency = false, percent = false, thousands = false;
    if (s[i] == '(' && s[len - 1] == ')') { paren = true; i++; len--; }
    if (i < len && (s[i] == '+' || s[i] == '-')) { neg = s[i] == '-'; i++; }
    if (i < len && s[i] == '$') { currency = true; i++; }
    if (!currency && i + 1 < len && (unsigned char)s[i] == 0xE2 && i + 2 < len && (unsigned char)s[i + 1] == 0x82 && (unsigned char)s[i + 2] == 0xAC) {
        currency = true; /* euro sign */
        i += 3;
    }
    if (i < len && (s[i] == '+' || s[i] == '-') && !neg) { neg = s[i] == '-'; i++; }
    if (len && s[len - 1] == '%') { percent = true; len--; while (len && s[len - 1] == ' ') len--; }

    char digits[512];
    size_t nd = 0;
    size_t group = 0;
    bool seen_digit = false, seen_point = false, seen_comma = false;
    int decimals = 0;
    while (i < len) {
        char c = s[i];
        if (isdigit((unsigned char)c)) {
            digits[nd++] = c;
            seen_digit = true;
            if (seen_point) decimals++;
            else group++;
        } else if (c == ',' && !seen_point && seen_digit) {
            if (seen_comma && group != 3) return false;
            if (!seen_comma && group > 3) return false;
            seen_comma = true;
            thousands = true;
            group = 0;
        } else if (c == '.' && !seen_point) {
            if (seen_comma && group != 3) return false;
            digits[nd++] = '.';
            seen_point = true;
        } else {
            break;
        }
        i++;
        if (nd >= sizeof digits - 16) return false;
    }
    if (!seen_digit) goto try_date;
    if (seen_comma && !seen_point && group != 3) goto try_date;
    if (i < len && (s[i] == 'e' || s[i] == 'E') && !currency && !percent) {
        size_t st = i;
        digits[nd++] = 'e';
        i++;
        if (i < len && (s[i] == '+' || s[i] == '-')) digits[nd++] = s[i++];
        size_t ds = i;
        while (i < len && isdigit((unsigned char)s[i]) && nd < sizeof digits - 2) digits[nd++] = s[i++];
        if (i == ds) { i = st; nd = (size_t)(strchr(digits, 'e') - digits); }
    }
    if (i != len) goto try_date;
    digits[nd] = 0;
    {
        double v = strtod(digits, NULL);
        if (!isfinite(v)) return false;
        if (neg || paren) v = -v;
        if (percent) v /= 100.0;
        *out = v;
        if (fmt) {
            if (percent) *fmt = decimals ? "0.00%" : "0%";
            else if (currency) *fmt = decimals ? "$#,##0.00" : "$#,##0";
            else if (thousands) *fmt = decimals ? "#,##0.00" : "#,##0";
        }
        return true;
    }
try_date:
    if (neg || paren || currency || percent) return false;
    return parse_date_text(s, len, out, fmt);
}
