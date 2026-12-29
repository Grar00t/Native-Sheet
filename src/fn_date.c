/* Date & Time functions. Serial numbers follow the 1900 date system. */
#include "ns_fn.h"

#include <ctype.h>

static bool serial_arg(NsEval *e, NsValue v, double *out, NsErr *err)
{
    v = ns_scalar(e, v);
    if (v.t == NV_STR) {
        double d;
        if (!ns_parse_number_text(v.s->s, v.s->len, &d, NULL)) { *err = NE_VALUE; return false; }
        *out = d;
    } else if (!ns_to_num(e, v, out, err)) {
        return false;
    }
    if (*out < 0 || *out >= 2958466) { *err = NE_NUM; return false; }
    return true;
}

#define SERIAL(i, v)                                                    \
    double v;                                                           \
    do {                                                                \
        NsErr e_ = NE_VALUE;                                            \
        if (!serial_arg(e, argv[i], &v, &e_)) return nv_err(e_);        \
    } while (0)

static void ymd(double s, int *y, int *m, int *d) { ns_serial_to_ymd(floor(s), y, m, d); }

FN(f_date)
{
    (void)argc;
    NUM(0, y);
    NUM(1, m);
    NUM(2, d);
    double s = ns_date_serial((long)trunc(y), (long)trunc(m), (long)trunc(d));
    if (isnan(s)) return nv_err(NE_NUM);
    return nv_num(s);
}

FN(f_time)
{
    (void)argc;
    NUM(0, h);
    NUM(1, m);
    NUM(2, s);
    double t = trunc(h) * 3600 + trunc(m) * 60 + trunc(s);
    if (t < 0) return nv_err(NE_NUM);
    t = fmod(t, 86400.0);
    return nv_num(t / 86400.0);
}

FN(f_year) { (void)argc; SERIAL(0, s); int y, m, d; ymd(s, &y, &m, &d); return nv_num(y); }
FN(f_month) { (void)argc; SERIAL(0, s); int y, m, d; ymd(s, &y, &m, &d); return nv_num(m); }
FN(f_day) { (void)argc; SERIAL(0, s); int y, m, d; ymd(s, &y, &m, &d); return nv_num(d); }

FN(f_hour) { (void)argc; SERIAL(0, s); int h, mi, se; ns_serial_to_hms(s, &h, &mi, &se, NULL); return nv_num(h); }
FN(f_minute) { (void)argc; SERIAL(0, s); int h, mi, se; ns_serial_to_hms(s, &h, &mi, &se, NULL); return nv_num(mi); }
FN(f_second) { (void)argc; SERIAL(0, s); int h, mi, se; ns_serial_to_hms(s, &h, &mi, &se, NULL); return nv_num(se); }

FN(f_now) { (void)e; (void)argc; (void)argv; return nv_num(ns_now_serial()); }
FN(f_today) { (void)e; (void)argc; (void)argv; return nv_num(floor(ns_now_serial())); }

FN(f_datevalue)
{
    (void)argc;
    STR(0, s);
    double d;
    if (!ns_parse_number_text(s->s, s->len, &d, NULL) || d < 0) return nv_err(NE_VALUE);
    return nv_num(floor(d));
}

FN(f_timevalue)
{
    (void)argc;
    STR(0, s);
    double d;
    if (!ns_parse_number_text(s->s, s->len, &d, NULL) || d < 0) return nv_err(NE_VALUE);
    return nv_num(d - floor(d));
}

FN(f_days)
{
    (void)argc;
    SERIAL(0, end);
    SERIAL(1, start);
    return nv_num(floor(end) - floor(start));
}

FN(f_edate)
{
    (void)argc;
    SERIAL(0, s);
    NUM(1, months);
    int y, m, d;
    ymd(s, &y, &m, &d);
    long mm = m + (long)trunc(months);
    long yy = y + (mm - 1 >= 0 ? (mm - 1) / 12 : -((12 - mm) / 12));
    mm = ((mm - 1) % 12 + 12) % 12 + 1;
    int dim = ns_days_in_month((int)yy, (int)mm);
    double r = ns_date_serial(yy, mm, d > dim ? dim : d);
    if (isnan(r)) return nv_err(NE_NUM);
    return nv_num(r);
}

FN(f_eomonth)
{
    (void)argc;
    SERIAL(0, s);
    NUM(1, months);
    int y, m, d;
    ymd(s, &y, &m, &d);
    double r = ns_date_serial(y, m + (long)trunc(months) + 1, 0);
    if (isnan(r)) return nv_err(NE_NUM);
    return nv_num(r);
}

static int weekday_type(double serial, int type, bool *ok)
{
    int w = ns_weekday(serial); /* 0 = Sunday */
    *ok = true;
    switch (type) {
    case 1: case 17: return w + 1;
    case 2: case 11: return (w + 6) % 7 + 1;
    case 3: return (w + 6) % 7;
    case 12: return (w + 5) % 7 + 1;
    case 13: return (w + 4) % 7 + 1;
    case 14: return (w + 3) % 7 + 1;
    case 15: return (w + 2) % 7 + 1;
    case 16: return (w + 1) % 7 + 1;
    default: *ok = false; return 0;
    }
}

FN(f_weekday)
{
    SERIAL(0, s);
    ONUM(1, type, 1);
    bool ok;
    int r = weekday_type(s, (int)type, &ok);
    if (!ok) return nv_err(NE_NUM);
    return nv_num(r);
}

FN(f_isoweeknum)
{
    (void)argc;
    SERIAL(0, s);
    s = floor(s);
    int w = (ns_weekday(s) + 6) % 7; /* Monday = 0 */
    double thursday = s - w + 3;
    int y, m, d;
    ymd(thursday, &y, &m, &d);
    double jan1 = ns_date_serial(y, 1, 1);
    return nv_num(floor((thursday - jan1) / 7) + 1);
}

FN(f_weeknum)
{
    SERIAL(0, s);
    ONUM(1, type, 1);
    int t = (int)type;
    s = floor(s);
    if (t == 21) {
        NsValue arg = nv_num(s);
        return f_isoweeknum(e, 1, &arg);
    }
    int start; /* weekday the week starts on, 0 = Sunday */
    switch (t) {
    case 1: case 17: start = 0; break;
    case 2: case 11: start = 1; break;
    case 12: start = 2; break;
    case 13: start = 3; break;
    case 14: start = 4; break;
    case 15: start = 5; break;
    case 16: start = 6; break;
    default: return nv_err(NE_NUM);
    }
    int y, m, d;
    ymd(s, &y, &m, &d);
    double jan1 = ns_date_serial(y, 1, 1);
    int off = (ns_weekday(jan1) - start + 7) % 7;
    return nv_num(floor((s - jan1 + off) / 7) + 1);
}

FN(f_datedif)
{
    (void)argc;
    SERIAL(0, s1);
    SERIAL(1, s2);
    STR(2, unit);
    s1 = floor(s1);
    s2 = floor(s2);
    if (s1 > s2) return nv_err(NE_NUM);
    int y1, m1, d1, y2, m2, d2;
    ymd(s1, &y1, &m1, &d1);
    ymd(s2, &y2, &m2, &d2);
    char u[4] = {0};
    for (uint32_t i = 0; i < unit->len && i < 3; i++) u[i] = (char)toupper((unsigned char)unit->s[i]);
    long months = (long)(y2 - y1) * 12 + (m2 - m1) - (d2 < d1 ? 1 : 0);
    if (!strcmp(u, "D")) return nv_num(s2 - s1);
    if (!strcmp(u, "M")) return nv_num((double)months);
    if (!strcmp(u, "Y")) return nv_num((double)(months / 12));
    if (!strcmp(u, "YM")) return nv_num((double)(months % 12));
    if (!strcmp(u, "MD")) {
        if (d2 >= d1) return nv_num(d2 - d1);
        int pm = m2 - 1, py = y2;
        if (pm < 1) { pm = 12; py--; }
        return nv_num(ns_days_in_month(py, pm) - d1 + d2);
    }
    if (!strcmp(u, "YD")) {
        int yy = y2;
        if (m2 < m1 || (m2 == m1 && d2 < d1)) yy--;
        double anchor = ns_date_serial(yy, m1, d1 > ns_days_in_month(yy, m1) ? ns_days_in_month(yy, m1) : d1);
        return nv_num(s2 - anchor);
    }
    return nv_err(NE_NUM);
}

static bool last_of_feb(int y, int m, int d) { return m == 2 && d == ns_days_in_month(y, 2); }

FN(f_days360)
{
    SERIAL(0, s1);
    SERIAL(1, s2);
    OBOOL(2, european, false);
    int y1, m1, d1, y2, m2, d2;
    ymd(s1, &y1, &m1, &d1);
    ymd(s2, &y2, &m2, &d2);
    if (european) {
        if (d1 == 31) d1 = 30;
        if (d2 == 31) d2 = 30;
    } else {
        if (d1 == 31 || last_of_feb(y1, m1, d1)) d1 = 30;
        if (d2 == 31) {
            if (d1 < 30) {
                d2 = 1;
                if (++m2 > 12) { m2 = 1; y2++; }
            } else {
                d2 = 30;
            }
        }
    }
    return nv_num((double)(y2 - y1) * 360 + (m2 - m1) * 30 + (d2 - d1));
}

double ns_yearfrac(double start, double end, int basis, bool *ok)
{
    *ok = true;
    if (start > end) { double t = start; start = end; end = t; }
    start = floor(start);
    end = floor(end);
    int y1, m1, d1, y2, m2, d2;
    ymd(start, &y1, &m1, &d1);
    ymd(end, &y2, &m2, &d2);
    switch (basis) {
    case 0: {
        if (d1 == 31 && d2 == 31) { d1 = 30; d2 = 30; }
        else if (d1 == 31) d1 = 30;
        else if (d1 == 30 && d2 == 31) d2 = 30;
        else if (last_of_feb(y1, m1, d1) && last_of_feb(y2, m2, d2)) { d1 = 30; d2 = 30; }
        else if (last_of_feb(y1, m1, d1)) d1 = 30;
        return ((double)(y2 - y1) * 360 + (m2 - m1) * 30 + (d2 - d1)) / 360;
    }
    case 1: {
        bool within_year = y1 == y2 || (y2 == y1 + 1 && (m1 > m2 || (m1 == m2 && d1 >= d2)));
        if (within_year) {
            double den = 365;
            if (y1 == y2 && ns_is_leap(y1)) den = 366;
            else if (y1 != y2) {
                /* A Feb 29 between the dates (inclusive) makes it 366. */
                if (ns_is_leap(y1) && (m1 < 3)) den = 366;
                if (ns_is_leap(y2) && (m2 > 2 || (m2 == 2 && d2 == 29))) den = 366;
            }
            return (end - start) / den;
        }
        double total = ns_date_serial(y2 + 1, 1, 1) - ns_date_serial(y1, 1, 1);
        return (end - start) / (total / (double)(y2 - y1 + 1));
    }
    case 2: return (end - start) / 360;
    case 3: return (end - start) / 365;
    case 4: {
        if (d1 == 31) d1 = 30;
        if (d2 == 31) d2 = 30;
        return ((double)(y2 - y1) * 360 + (m2 - m1) * 30 + (d2 - d1)) / 360;
    }
    default: *ok = false; return 0;
    }
}

FN(f_yearfrac)
{
    SERIAL(0, s1);
    SERIAL(1, s2);
    ONUM(2, basis, 0);
    bool ok;
    double r = ns_yearfrac(s1, s2, (int)trunc(basis), &ok);
    if (!ok) return nv_err(NE_NUM);
    RET(r);
}

/* Weekend mask: bit i set means weekday i (0 = Monday) is a weekend day. */
static bool weekend_mask(NsEval *e, NsValue v, int *mask, NsErr *err)
{
    v = ns_scalar(e, v);
    if (v.t == NV_MISSING || v.t == NV_BLANK) { *mask = (1 << 5) | (1 << 6); return true; }
    if (v.t == NV_STR) {
        if (v.s->len != 7) { *err = NE_VALUE; return false; }
        int m = 0;
        for (int i = 0; i < 7; i++) {
            if (v.s->s[i] == '1') m |= 1 << i;
            else if (v.s->s[i] != '0') { *err = NE_VALUE; return false; }
        }
        if (m == 0x7F) { *err = NE_VALUE; return false; }
        *mask = m;
        return true;
    }
    double n;
    if (!ns_to_num(e, v, &n, err)) return false;
    int k = (int)n;
    if (k >= 1 && k <= 7) {
        /* 1: Sat+Sun, 2: Sun+Mon, ... 7: Fri+Sat */
        int a = (k + 4) % 7, b = (k + 5) % 7;
        *mask = (1 << a) | (1 << b);
        return true;
    }
    if (k >= 11 && k <= 17) { *mask = 1 << ((k - 11 + 6) % 7); return true; }
    *err = NE_NUM;
    return false;
}

static bool is_weekend(double s, int mask) { return (mask >> ((ns_weekday(s) + 6) % 7)) & 1; }

/* Holidays may be serial numbers or date text ("2006/1/2"). */
static bool holidays(NsEval *e, int argc, NsValue *argv, int idx, NumList *out, NsErr *err)
{
    if (argc <= idx || argv[idx].t == NV_MISSING) return true;
    NsArray *a = ns_to_array(e, argv[idx], err);
    if (!a) return false;
    for (size_t i = 0; i < (size_t)a->rows * a->cols; i++) {
        NsValue v = a->v[i];
        double d;
        if (v.t == NV_NUM) d = v.n;
        else if (v.t == NV_STR && ns_parse_number_text(v.s->s, v.s->len, &d, NULL)) { }
        else if (v.t == NV_ERR) { *err = (NsErr)v.err; return false; }
        else if (v.t == NV_BLANK) continue;
        else { *err = NE_VALUE; return false; }
        nl_push(out, floor(d));
    }
    if (out->n) ns_sort(out->v, out->n, sizeof(double), ns_cmp_double);
    return true;
}

static bool is_holiday(const NumList *h, double s)
{
    size_t lo = 0, hi = h->n;
    while (lo < hi) {
        size_t mid = (lo + hi) / 2;
        if (h->v[mid] == s) return true;
        if (h->v[mid] < s) lo = mid + 1;
        else hi = mid;
    }
    return false;
}

static NsValue networkdays(NsEval *e, int argc, NsValue *argv, int mask, int hidx)
{
    SERIAL(0, s1);
    SERIAL(1, s2);
    NumList h = {0};
    NsErr err = NE_VALUE;
    if (!holidays(e, argc, argv, hidx, &h, &err)) { nl_free(&h); return nv_err(err); }
    s1 = floor(s1);
    s2 = floor(s2);
    double sign = 1;
    if (s1 > s2) { double t = s1; s1 = s2; s2 = t; sign = -1; }
    double count = 0;
    for (double s = s1; s <= s2; s++)
        if (!is_weekend(s, mask) && !is_holiday(&h, s)) count++;
    nl_free(&h);
    return nv_num(sign * count);
}

FN(f_networkdays) { return networkdays(e, argc, argv, (1 << 5) | (1 << 6), 2); }

FN(f_networkdays_intl)
{
    int mask;
    NsErr err = NE_VALUE;
    if (!weekend_mask(e, argc > 2 ? argv[2] : nv_missing(), &mask, &err)) return nv_err(err);
    return networkdays(e, argc, argv, mask, 3);
}

static NsValue workday(NsEval *e, int argc, NsValue *argv, int mask, int hidx)
{
    SERIAL(0, s);
    NUM(1, days);
    NumList h = {0};
    NsErr err = NE_VALUE;
    if (!holidays(e, argc, argv, hidx, &h, &err)) { nl_free(&h); return nv_err(err); }
    s = floor(s);
    long n = (long)trunc(days);
    int step = n >= 0 ? 1 : -1;
    long left = labs(n);
    while (left > 0) {
        s += step;
        if (s < 1 || s > 2958465) { nl_free(&h); return nv_err(NE_NUM); }
        if (!is_weekend(s, mask) && !is_holiday(&h, s)) left--;
    }
    nl_free(&h);
    return nv_num(s);
}

FN(f_workday) { return workday(e, argc, argv, (1 << 5) | (1 << 6), 2); }

FN(f_workday_intl)
{
    int mask;
    NsErr err = NE_VALUE;
    if (!weekend_mask(e, argc > 2 ? argv[2] : nv_missing(), &mask, &err)) return nv_err(err);
    return workday(e, argc, argv, mask, 3);
}

#define DT(name, mn, mx, sc, rf, fl, fn, args, desc) {name, mn, mx, NS_CAT_DATE, fl, sc, rf, fn, NULL, args, desc}

const NsFunc ns_fn_date[] = {
    DT("DATE", 3, 3, S_(3), 0, 0, f_date, "year, month, day", "Serial number of a date"),
    DT("DATEDIF", 3, 3, S_(3), 0, 0, f_datedif, "start_date, end_date, unit", "Difference between dates in Y, M, D, MD, YM or YD"),
    DT("DATEVALUE", 1, 1, S_(1), 0, 0, f_datevalue, "date_text", "Date text to serial number"),
    DT("DAY", 1, 1, S_(1), 0, 0, f_day, "serial_number", "Day of the month"),
    DT("DAYS", 2, 2, S_(2), 0, FN_XLFN, f_days, "end_date, start_date", "Days between two dates"),
    DT("DAYS360", 2, 3, S_(3), 0, 0, f_days360, "start_date, end_date, [method]", "Days between dates on a 360-day year"),
    DT("EDATE", 2, 2, S_(2), 0, 0, f_edate, "start_date, months", "Date a number of months away"),
    DT("EOMONTH", 2, 2, S_(2), 0, 0, f_eomonth, "start_date, months", "Last day of a month a number of months away"),
    DT("HOUR", 1, 1, S_(1), 0, 0, f_hour, "serial_number", "Hour of a time"),
    DT("ISOWEEKNUM", 1, 1, S_(1), 0, FN_XLFN, f_isoweeknum, "date", "ISO 8601 week number"),
    DT("MINUTE", 1, 1, S_(1), 0, 0, f_minute, "serial_number", "Minute of a time"),
    DT("MONTH", 1, 1, S_(1), 0, 0, f_month, "serial_number", "Month of a date"),
    DT("NETWORKDAYS", 2, 3, S_(2), R_(2), 0, f_networkdays, "start_date, end_date, [holidays]", "Working days between dates"),
    DT("NETWORKDAYS.INTL", 2, 4, S_(3), R_(3), 0, f_networkdays_intl, "start_date, end_date, [weekend], [holidays]", "Working days with custom weekends"),
    DT("NOW", 0, 0, 0, 0, FN_VOLATILE, f_now, "", "Current date and time"),
    DT("SECOND", 1, 1, S_(1), 0, 0, f_second, "serial_number", "Second of a time"),
    DT("TIME", 3, 3, S_(3), 0, 0, f_time, "hour, minute, second", "Serial number of a time"),
    DT("TIMEVALUE", 1, 1, S_(1), 0, 0, f_timevalue, "time_text", "Time text to serial number"),
    DT("TODAY", 0, 0, 0, 0, FN_VOLATILE, f_today, "", "Current date"),
    DT("WEEKDAY", 1, 2, S_(2), 0, 0, f_weekday, "serial_number, [return_type]", "Day of the week"),
    DT("WEEKNUM", 1, 2, S_(2), 0, 0, f_weeknum, "serial_number, [return_type]", "Week of the year"),
    DT("WORKDAY", 2, 3, S_(2), R_(2), 0, f_workday, "start_date, days, [holidays]", "Date a number of working days away"),
    DT("WORKDAY.INTL", 2, 4, S_(3), R_(3), 0, f_workday_intl, "start_date, days, [weekend], [holidays]", "Working-day offset with custom weekends"),
    DT("YEAR", 1, 1, S_(1), 0, 0, f_year, "serial_number", "Year of a date"),
    DT("YEARFRAC", 2, 3, S_(3), 0, 0, f_yearfrac, "start_date, end_date, [basis]", "Fraction of a year between dates"),
};
const size_t ns_fn_date_count = NS_COUNT(ns_fn_date);
