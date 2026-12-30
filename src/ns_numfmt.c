/* Number format codes (the ECMA-376 / spreadsheet format language). */
#include "ns_core.h"

#include <ctype.h>

static const char *const builtin[50] = {
    [0] = "General", [1] = "0", [2] = "0.00", [3] = "#,##0", [4] = "#,##0.00",
    [5] = "\"$\"#,##0_);(\"$\"#,##0)", [6] = "\"$\"#,##0_);[Red](\"$\"#,##0)",
    [7] = "\"$\"#,##0.00_);(\"$\"#,##0.00)", [8] = "\"$\"#,##0.00_);[Red](\"$\"#,##0.00)",
    [9] = "0%", [10] = "0.00%", [11] = "0.00E+00", [12] = "# ?/?", [13] = "# ?\?/??",
    [14] = "m/d/yyyy", [15] = "d-mmm-yy", [16] = "d-mmm", [17] = "mmm-yy", [18] = "h:mm AM/PM",
    [19] = "h:mm:ss AM/PM", [20] = "h:mm", [21] = "h:mm:ss", [22] = "m/d/yyyy h:mm",
    [37] = "#,##0 ;(#,##0)", [38] = "#,##0 ;[Red](#,##0)", [39] = "#,##0.00;(#,##0.00)",
    [40] = "#,##0.00;[Red](#,##0.00)",
    [41] = "_(* #,##0_);_(* \\(#,##0\\);_(* \"-\"_);_(@_)",
    [42] = "_(\"$\"* #,##0_);_(\"$\"* \\(#,##0\\);_(\"$\"* \"-\"_);_(@_)",
    [43] = "_(* #,##0.00_);_(* \\(#,##0.00\\);_(* \"-\"??_);_(@_)",
    [44] = "_(\"$\"* #,##0.00_);_(\"$\"* \\(#,##0.00\\);_(\"$\"* \"-\"??_);_(@_)",
    [45] = "mm:ss", [46] = "[h]:mm:ss", [47] = "mmss.0", [48] = "##0.0E+0", [49] = "@"};

const char *ns_numfmt_builtin(int id) { return (id >= 0 && id < 50) ? builtin[id] : NULL; }

int ns_numfmt_builtin_id(const char *code)
{
    for (int i = 0; i < 50; i++)
        if (builtin[i] && strcmp(builtin[i], code) == 0) return i;
    return -1;
}

/* ---- sections ---- */

typedef struct {
    const char *s;
    size_t      len;
    bool        has_cond;
    char        cond_op[3];
    double      cond_val;
    uint32_t    color;
} Section;

static size_t split_sections(const char *code, Section *out, size_t max)
{
    size_t n = 0, start = 0, len = strlen(code);
    bool q = false;
    int br = 0;
    for (size_t i = 0; i <= len; i++) {
        char c = i < len ? code[i] : ';';
        if (c == '"' ) { q = !q; continue; }
        if (q) continue;
        if (c == '\\' && i + 1 < len) { i++; continue; }
        if (c == '[') br++;
        else if (c == ']' && br) br--;
        else if (c == ';' && !br) {
            if (n < max) { out[n].s = code + start; out[n].len = i - start; n++; }
            start = i + 1;
        }
    }
    return n;
}

static uint32_t color_name(const char *s, size_t n)
{
    static const struct { const char *name; uint32_t rgb; } colors[] = {
        {"black", 0x000000}, {"white", 0xFFFFFF}, {"red", 0xFF0000}, {"green", 0x00FF00},
        {"blue", 0x0000FF}, {"yellow", 0xFFFF00}, {"magenta", 0xFF00FF}, {"cyan", 0x00FFFF}};
    for (size_t i = 0; i < NS_COUNT(colors); i++)
        if (strlen(colors[i].name) == n && ns_strcasecmp_n(s, n, colors[i].name, n) == 0) return colors[i].rgb;
    if (n > 5 && ns_strcasecmp_n(s, 5, "color", 5) == 0) {
        static const uint32_t pal[56] = {
            0x000000, 0xFFFFFF, 0xFF0000, 0x00FF00, 0x0000FF, 0xFFFF00, 0xFF00FF, 0x00FFFF, 0x800000, 0x008000,
            0x000080, 0x808000, 0x800080, 0x008080, 0xC0C0C0, 0x808080, 0x9999FF, 0x993366, 0xFFFFCC, 0xCCFFFF,
            0x660066, 0xFF8080, 0x0066CC, 0xCCCCFF, 0x000080, 0xFF00FF, 0xFFFF00, 0x00FFFF, 0x800080, 0x800000,
            0x008080, 0x0000FF, 0x00CCFF, 0xCCFFFF, 0xCCFFCC, 0xFFFF99, 0x99CCFF, 0xFF99CC, 0xCC99FF, 0xFFCC99,
            0x3366FF, 0x33CCCC, 0x99CC00, 0xFFCC00, 0xFF9900, 0xFF6600, 0x666699, 0x969696, 0x003366, 0x339966,
            0x003300, 0x333300, 0x993300, 0x993366, 0x333399, 0x333333};
        int k = atoi(s + 5);
        if (k >= 1 && k <= 56) return pal[k - 1];
    }
    return NS_NOCOLOR;
}

/* Strips leading [..] blocks into the section fields; returns pointer past them. */
static void parse_section_head(Section *sec)
{
    sec->color = NS_NOCOLOR;
    sec->has_cond = false;
    const char *s = sec->s;
    size_t len = sec->len;
    (void)len;
    for (size_t i = 0; i < sec->len; i++) {
        if (s[i] != '[') continue;
        size_t j = i + 1;
        while (j < sec->len && s[j] != ']') j++;
        const char *in = s + i + 1;
        size_t n = j - i - 1;
        if (n && (in[0] == '<' || in[0] == '>' || in[0] == '=')) {
            size_t k = 0;
            sec->cond_op[0] = in[k++];
            sec->cond_op[1] = 0;
            if (k < n && (in[k] == '=' || in[k] == '>')) sec->cond_op[1] = in[k++];
            sec->cond_op[2] = 0;
            char tmp[64];
            size_t m = NS_MIN(n - k, sizeof tmp - 1);
            memcpy(tmp, in + k, m);
            tmp[m] = 0;
            sec->cond_val = strtod(tmp, NULL);
            sec->has_cond = true;
        } else {
            uint32_t c = color_name(in, n);
            if (c != NS_NOCOLOR) sec->color = c;
        }
        i = j;
    }
}

static bool cond_true(const Section *s, double v)
{
    const char *op = s->cond_op;
    double c = s->cond_val;
    if (!strcmp(op, "<")) return v < c;
    if (!strcmp(op, "<=")) return v <= c;
    if (!strcmp(op, ">")) return v > c;
    if (!strcmp(op, ">=")) return v >= c;
    if (!strcmp(op, "=")) return v == c;
    if (!strcmp(op, "<>")) return v != c;
    return false;
}

/* ---- classification ---- */

static bool section_is_date(const char *s, size_t len)
{
    bool q = false;
    for (size_t i = 0; i < len; i++) {
        char c = s[i];
        if (c == '"') { q = !q; continue; }
        if (q) continue;
        if (c == '\\' || c == '_' || c == '*') { i++; continue; }
        if (c == '[') {
            size_t j = i + 1;
            while (j < len && s[j] != ']') j++;
            char k = (char)tolower((unsigned char)(i + 1 < len ? s[i + 1] : 0));
            if (k == 'h' || k == 'm' || k == 's') return true;
            i = j;
            continue;
        }
        char l = (char)tolower((unsigned char)c);
        if (l == 'e' && i + 1 < len && (s[i + 1] == '+' || s[i + 1] == '-')) { i++; continue; } /* scientific */
        if (l == 'y' || l == 'd' || l == 'h' || l == 's' || l == 'e') return true;
        if (l == 'm') return true;
        if (l == 'g' && len - i >= 7 && ns_strcasecmp_n(s + i, 7, "General", 7) == 0) { i += 6; continue; }
        if (l == 'a' && len - i >= 5 && (ns_strcasecmp_n(s + i, 5, "AM/PM", 5) == 0)) return true;
    }
    return false;
}

bool ns_numfmt_is_date(const char *code)
{
    Section secs[4];
    size_t n = split_sections(code, secs, 4);
    return n > 0 && section_is_date(secs[0].s, secs[0].len);
}

bool ns_numfmt_is_percent(const char *code)
{
    bool q = false;
    for (const char *c = code; *c; c++) {
        if (*c == '"') q = !q;
        else if (!q && *c == '\\' && c[1]) c++;
        else if (!q && *c == '%') return true;
        else if (!q && *c == ';') return false;
    }
    return false;
}

/* ---- dates ---- */

static const char *const mon_full[12] = {"January", "February", "March", "April", "May", "June", "July", "August", "September", "October", "November", "December"};
static const char *const day_full[7] = {"Sunday", "Monday", "Tuesday", "Wednesday", "Thursday", "Friday", "Saturday"};

static void render_date(const char *s, size_t len, double v, NsBuf *out)
{
    if (v < 0 || v >= 2958466) { nsb_puts(out, "########"); return; }
    /* Precision shown for seconds decides the rounding. */
    int subsec = 0;
    bool ampm = false;
    {
        bool q = false;
        for (size_t i = 0; i < len; i++) {
            if (s[i] == '"') { q = !q; continue; }
            if (q) continue;
            if ((s[i] == 's' || s[i] == 'S') && i + 1 < len && s[i + 1] == '.') {
                size_t j = i + 2;
                int k = 0;
                while (j < len && s[j] == '0') { j++; k++; }
                if (k > subsec) subsec = k;
            }
            if (len - i >= 5 && ns_strcasecmp_n(s + i, 5, "AM/PM", 5) == 0) ampm = true;
            if (len - i >= 3 && ns_strcasecmp_n(s + i, 3, "A/P", 3) == 0) ampm = true;
        }
    }
    double scale = pow(10, subsec);
    double total = floor(v * 86400.0 * scale + 0.5) / scale; /* seconds */
    double days = floor(total / 86400.0);
    double secs_in_day = total - days * 86400.0;
    int y, mo, d;
    ns_serial_to_ymd(days, &y, &mo, &d);
    long isec = (long)floor(secs_in_day);
    double frac = secs_in_day - (double)isec;
    int h = (int)(isec / 3600), mi = (int)((isec / 60) % 60), se = (int)(isec % 60);
    int wd = ns_weekday(days);
    bool last_was_hour = false;
    bool q = false;
    for (size_t i = 0; i < len; i++) {
        char c = s[i];
        char l = (char)tolower((unsigned char)c);
        if (c == '"') { q = !q; continue; }
        if (q) { nsb_putc(out, c); continue; }
        if (c == '\\' && i + 1 < len) { nsb_putc(out, s[++i]); continue; }
        if (c == '_' && i + 1 < len) { nsb_putc(out, ' '); i++; continue; }
        if (c == '*' && i + 1 < len) { i++; continue; }
        if (c == '[') {
            size_t j = i + 1;
            while (j < len && s[j] != ']') j++;
            char k = (char)tolower((unsigned char)s[i + 1]);
            size_t n = j - i - 1;
            if (k == 'h') nsb_printf(out, "%0*.0f", (int)n, floor(total / 3600.0));
            else if (k == 'm') nsb_printf(out, "%0*.0f", (int)n, floor(total / 60.0));
            else if (k == 's') nsb_printf(out, "%0*.0f", (int)n, floor(total));
            else if (k == '$') {
                /* [$€-407]: currency text up to '-' */
                size_t m = i + 2;
                while (m < j && s[m] != '-') nsb_putc(out, s[m++]);
            }
            if (k == 'h') last_was_hour = true;
            i = j;
            continue;
        }
        size_t run = 1;
        while (i + run < len && tolower((unsigned char)s[i + run]) == l) run++;
        if (l == 'y' || l == 'e') {
            if (run <= 2 && l == 'y') nsb_printf(out, "%02d", y % 100);
            else nsb_printf(out, "%04d", y);
            i += run - 1;
            last_was_hour = false;
            continue;
        }
        if (l == 'm') {
            /* minutes when after h or before s */
            bool minutes = last_was_hour;
            if (!minutes) {
                size_t j = i + run;
                while (j < len && strchr(":. ", s[j])) j++;
                if (j < len && (s[j] == 's' || s[j] == 'S')) minutes = true;
            }
            if (minutes && run <= 2) nsb_printf(out, run == 2 ? "%02d" : "%d", mi);
            else if (run == 1) nsb_printf(out, "%d", mo);
            else if (run == 2) nsb_printf(out, "%02d", mo);
            else if (run == 3) nsb_printf(out, "%.3s", mon_full[mo - 1]);
            else if (run == 5) nsb_printf(out, "%.1s", mon_full[mo - 1]);
            else nsb_puts(out, mon_full[mo - 1]);
            i += run - 1;
            last_was_hour = false;
            continue;
        }
        if (l == 'd') {
            if (run == 1) nsb_printf(out, "%d", d);
            else if (run == 2) nsb_printf(out, "%02d", d);
            else if (run == 3) nsb_printf(out, "%.3s", day_full[wd]);
            else nsb_puts(out, day_full[wd]);
            i += run - 1;
            last_was_hour = false;
            continue;
        }
        if (l == 'h') {
            int hh = h;
            if (ampm) { hh = h % 12; if (hh == 0) hh = 12; }
            nsb_printf(out, run >= 2 ? "%02d" : "%d", hh);
            i += run - 1;
            last_was_hour = true;
            continue;
        }
        if (l == 's') {
            nsb_printf(out, run >= 2 ? "%02d" : "%d", se);
            i += run - 1;
            if (i + 1 < len && s[i + 1] == '.' && subsec) {
                size_t j = i + 2;
                int k = 0;
                while (j < len && s[j] == '0') { j++; k++; }
                if (k) {
                    char tmp[16];
                    snprintf(tmp, sizeof tmp, "%.*f", k, frac);
                    nsb_puts(out, tmp + 1); /* ".xx" */
                    i = j - 1;
                }
            }
            last_was_hour = false;
            continue;
        }
        if ((l == 'a') && len - i >= 5 && ns_strcasecmp_n(s + i, 5, "AM/PM", 5) == 0) {
            nsb_puts(out, h < 12 ? (c == 'a' ? "am" : "AM") : (c == 'a' ? "pm" : "PM"));
            i += 4;
            continue;
        }
        if ((l == 'a') && len - i >= 3 && ns_strcasecmp_n(s + i, 3, "A/P", 3) == 0) {
            nsb_putc(out, h < 12 ? (c == 'a' ? 'a' : 'A') : (c == 'a' ? 'p' : 'P'));
            i += 2;
            continue;
        }
        nsb_putc(out, c);
    }
}

/* ---- numbers ---- */

typedef struct {
    int  int_req, int_opt;          /* placeholders before the decimal point */
    int  frac_digits;               /* placeholders after the point */
    bool has_point;
    bool thousands;
    int  scale_commas;
    int  percent;
    bool exp;
    int  exp_digits;
    bool exp_plus;
    bool fraction;
    int  den_fixed;
    int  den_digits;
    bool has_digits;
} NumSpec;

static bool is_ph(char c) { return c == '0' || c == '#' || c == '?'; }

static void analyse(const char *s, size_t len, NumSpec *sp)
{
    memset(sp, 0, sizeof *sp);
    bool q = false, after_point = false, in_exp = false, after_slash = false;
    int last_ph = -1;
    for (size_t i = 0; i < len; i++) {
        char c = s[i];
        if (c == '"') { q = !q; continue; }
        if (q) continue;
        if (c == '\\' || c == '_' || c == '*') { i++; continue; }
        if (c == '[') { while (i < len && s[i] != ']') i++; continue; }
        if (is_ph(c)) {
            sp->has_digits = true;
            if (in_exp) sp->exp_digits++;
            else if (after_slash) { sp->den_digits++; }
            else if (after_point) sp->frac_digits++;
            else { if (c == '0') sp->int_req++; else sp->int_opt++; }
            last_ph = (int)i;
            continue;
        }
        if (isdigit((unsigned char)c) && after_slash) {
            sp->den_fixed = sp->den_fixed * 10 + (c - '0');
            continue;
        }
        if (c == '.' && !after_point && !in_exp && !after_slash) { after_point = true; sp->has_point = true; continue; }
        if (c == ',') {
            /* thousands separator if between placeholders, scaling otherwise */
            bool before_ph = last_ph >= 0 && last_ph == (int)i - 1;
            size_t j = i + 1;
            while (j < len && s[j] == ',') j++;
            bool after_ph = j < len && is_ph(s[j]);
            if (before_ph && after_ph && !after_point) sp->thousands = true;
            else if (before_ph && !after_ph) {
                sp->scale_commas += (int)(j - i);
                i = j - 1;
            }
            continue;
        }
        if (c == '%') { sp->percent++; continue; }
        if ((c == 'E' || c == 'e') && i + 1 < len && (s[i + 1] == '+' || s[i + 1] == '-')) {
            sp->exp = true;
            sp->exp_plus = s[i + 1] == '+';
            in_exp = true;
            i++;
            continue;
        }
        if (c == '/' && !in_exp) {
            sp->fraction = true;
            after_slash = true;
            continue;
        }
    }
}

static void best_fraction(double x, int maxden, long *num, long *den)
{
    /* Stern-Brocot / continued fractions with bounded denominator. */
    long p0 = 0, q0 = 1, p1 = 1, q1 = 0;
    double v = x;
    for (int it = 0; it < 64; it++) {
        double a = floor(v);
        long p2 = (long)a * p1 + p0, q2 = (long)a * q1 + q0;
        if (q2 > maxden) {
            long k = (maxden - q0) / (q1 ? q1 : 1);
            long pk = k * p1 + p0, qk = k * q1 + q0;
            if (qk > 0 && fabs(x - (double)pk / qk) < fabs(x - (double)p1 / q1)) { p1 = pk; q1 = qk; }
            break;
        }
        p0 = p1; q0 = q1; p1 = p2; q1 = q2;
        if (fabs(v - a) < 1e-12) break;
        v = 1.0 / (v - a);
        if (v > 1e12) break;
    }
    if (q1 == 0) { p1 = (long)round(x); q1 = 1; }
    *num = p1;
    *den = q1;
}

/* Literal text of s[from,to) with placeholders removed. */
static void emit_literals(const char *s, size_t from, size_t to, NsBuf *out)
{
    bool q = false;
    for (size_t i = from; i < to; i++) {
        char c = s[i];
        if (c == '"') { q = !q; continue; }
        if (q) { nsb_putc(out, c); continue; }
        if (c == '\\' && i + 1 < to) { nsb_putc(out, s[++i]); continue; }
        if (c == '_' && i + 1 < to) { nsb_putc(out, ' '); i++; continue; }
        if (c == '*' && i + 1 < to) { i++; continue; }
        if (c == '[') {
            size_t j = i + 1;
            while (j < to && s[j] != ']') j++;
            if (i + 1 < to && s[i + 1] == '$') {
                size_t m = i + 2;
                while (m < j && s[m] != '-') nsb_putc(out, s[m++]);
            }
            i = j;
            continue;
        }
        if (is_ph(c) || c == ',') continue;
        nsb_putc(out, c);
    }
}

static void emit_fraction(const char *s, size_t len, double x, NsBuf *out, bool neg_sign)
{
    size_t slash = 0;
    bool q = false;
    for (size_t i = 0; i < len; i++) {
        if (s[i] == '"') q = !q;
        else if (!q && s[i] == '\\') i++;
        else if (!q && s[i] == '/') { slash = i; break; }
    }
    size_t num_start = slash;
    while (num_start > 0 && is_ph(s[num_start - 1])) num_start--;
    size_t int_start = len, int_end = 0;
    for (size_t i = 0; i < num_start; i++) {
        if (is_ph(s[i])) { if (int_start == len) int_start = i; int_end = i + 1; }
    }
    bool int_present = int_start != len;
    size_t den_start = slash + 1, den_end = den_start;
    int fixed = 0, den_digits = 0;
    while (den_end < len && (isdigit((unsigned char)s[den_end]) || is_ph(s[den_end]))) {
        if (isdigit((unsigned char)s[den_end])) fixed = fixed * 10 + (s[den_end] - '0');
        else den_digits++;
        den_end++;
    }
    if (den_digits) fixed = 0;
    int num_width = (int)(slash - num_start);
    int den_width = (int)(den_end - den_start);
    double a = fabs(x);
    double ip = int_present ? floor(a) : 0;
    double fp = a - ip;
    long num, den;
    if (fixed) { den = fixed; num = (long)round(fp * fixed); }
    else best_fraction(fp, (int)pow(10, den_digits ? den_digits : 1) - 1, &num, &den);
    if (int_present && num == den && den) { ip += 1; num = 0; }
    if (neg_sign) nsb_putc(out, '-');
    if (int_present) {
        emit_literals(s, 0, int_start, out);
        bool zero_req = false;
        for (size_t i = int_start; i < int_end; i++) if (s[i] == '0') zero_req = true;
        if (ip > 0 || zero_req || num == 0) nsb_printf(out, "%.0f", ip);
        if (num == 0) {
            for (size_t i = int_end; i < num_start; i++) nsb_putc(out, ' ');
            for (int k = 0; k < num_width + 1 + den_width; k++) nsb_putc(out, ' ');
            emit_literals(s, den_end, len, out);
            return;
        }
        emit_literals(s, int_end, num_start, out);
    } else {
        emit_literals(s, 0, num_start, out);
    }
    char nb[32], db[32];
    snprintf(nb, sizeof nb, "%ld", num);
    snprintf(db, sizeof db, "%ld", den);
    for (int k = (int)strlen(nb); k < num_width; k++) nsb_putc(out, ' ');
    nsb_puts(out, nb);
    nsb_putc(out, '/');
    nsb_puts(out, db);
    for (int k = (int)strlen(db); k < den_width; k++) nsb_putc(out, ' ');
    emit_literals(s, den_end, len, out);
}

static void emit_number(const char *s, size_t len, double v, const NumSpec *sp, NsBuf *out, bool neg_sign)
{
    if (sp->fraction) {
        double a = v;
        for (int i = 0; i < sp->percent; i++) a *= 100;
        emit_fraction(s, len, a, out, neg_sign);
        return;
    }
    double a = fabs(v);
    for (int i = 0; i < sp->percent; i++) a *= 100;
    for (int i = 0; i < sp->scale_commas; i++) a /= 1000;

    char intd[400] = "", fracd[64] = "", expd[16] = "";
    bool exp_neg = false;
    if (sp->exp) {
        int e = 0;
        int ipl = sp->int_req + sp->int_opt;
        if (ipl < 1) ipl = 1;
        if (a != 0) {
            e = (int)floor(log10(a));
            if (ipl > 1) e = (int)(floor((double)e / ipl) * ipl);
        }
        char tmp[64];
        snprintf(tmp, sizeof tmp, "%.*f", sp->frac_digits, ns_round_digits(a / pow(10, e), sp->frac_digits));
        if (ipl == 1 && strtod(tmp, NULL) >= 10) {
            e += 1;
            snprintf(tmp, sizeof tmp, "%.*f", sp->frac_digits, ns_round_digits(a / pow(10, e), sp->frac_digits));
        }
        char *dot = strchr(tmp, '.');
        if (dot) { *dot = 0; snprintf(fracd, sizeof fracd, "%s", dot + 1); }
        snprintf(intd, sizeof intd, "%s", tmp);
        exp_neg = e < 0;
        snprintf(expd, sizeof expd, "%0*d", sp->exp_digits ? sp->exp_digits : 1, e < 0 ? -e : e);
    } else {
        char tmp[400];
        if (a >= 1e300) a = 1e300;
        /* printf rounds half to even; spreadsheets round half away from zero. */
        if (a < 1e15) a = ns_round_digits(a, sp->frac_digits);
        snprintf(tmp, sizeof tmp, "%.*f", sp->frac_digits, a);
        char *dot = strchr(tmp, '.');
        if (dot) { *dot = 0; snprintf(fracd, sizeof fracd, "%s", dot + 1); }
        snprintf(intd, sizeof intd, "%s", tmp);
    }
    if (strcmp(intd, "0") == 0 && sp->int_req == 0) intd[0] = 0;
    int nint = (int)strlen(intd);
    int nph = sp->int_req + sp->int_opt;
    int nfrac = (int)strlen(fracd);
    if (neg_sign) nsb_putc(out, '-');

    bool q = false, after_point = false, in_exp = false, int_done = false;
    int ph_index = 0, frac_index = 0, exp_index = 0;
    for (size_t i = 0; i < len; i++) {
        char c = s[i];
        if (c == '"') { q = !q; continue; }
        if (q) { nsb_putc(out, c); continue; }
        if (c == '\\' && i + 1 < len) { nsb_putc(out, s[++i]); continue; }
        if (c == '_' && i + 1 < len) { nsb_putc(out, ' '); i++; continue; }
        if (c == '*' && i + 1 < len) { i++; continue; }
        if (c == '[') {
            size_t j = i + 1;
            while (j < len && s[j] != ']') j++;
            if (i + 1 < len && s[i + 1] == '$') {
                size_t m = i + 2;
                while (m < j && s[m] != '-') nsb_putc(out, s[m++]);
            }
            i = j;
            continue;
        }
        if (is_ph(c) && in_exp) {
            if (exp_index++ == 0) nsb_puts(out, expd);
            continue;
        }
        if (is_ph(c) && !after_point) {
            if (ph_index == 0 && nint > nph) {
                for (int k = 0; k < nint - nph; k++) {
                    nsb_putc(out, intd[k]);
                    int right = nint - k - 1;
                    if (sp->thousands && right > 0 && right % 3 == 0) nsb_putc(out, ',');
                }
            }
            int pos = nint - nph + ph_index;
            if (pos >= 0 && pos < nint) {
                nsb_putc(out, intd[pos]);
                int right = nint - pos - 1;
                if (sp->thousands && right > 0 && right % 3 == 0) nsb_putc(out, ',');
            } else if (c == '0') {
                nsb_putc(out, '0');
            } else if (c == '?') {
                nsb_putc(out, ' ');
            }
            ph_index++;
            int_done = true;
            continue;
        }
        if (is_ph(c) && after_point) {
            char d = frac_index < nfrac ? fracd[frac_index] : '0';
            bool rest_zero = true;
            for (int k = frac_index; k < nfrac; k++) if (fracd[k] != '0') { rest_zero = false; break; }
            if (c == '0' || !rest_zero) nsb_putc(out, d);
            else if (c == '?') nsb_putc(out, ' ');
            frac_index++;
            continue;
        }
        if (c == '.' && !in_exp && !after_point) {
            if (!int_done && nph == 0 && nint > 0) {
                for (int k = 0; k < nint; k++) {
                    nsb_putc(out, intd[k]);
                    int right = nint - k - 1;
                    if (sp->thousands && right > 0 && right % 3 == 0) nsb_putc(out, ',');
                }
            }
            int_done = true;
            after_point = true;
            nsb_putc(out, '.');
            continue;
        }
        if (c == ',') continue;
        if ((c == 'E' || c == 'e') && i + 1 < len && (s[i + 1] == '+' || s[i + 1] == '-')) {
            nsb_putc(out, (char)toupper((unsigned char)c));
            if (exp_neg) nsb_putc(out, '-');
            else if (sp->exp_plus) nsb_putc(out, '+');
            in_exp = true;
            i++;
            continue;
        }
        nsb_putc(out, c);
    }
}

static void render_text_section(const char *s, size_t len, const char *text, size_t tlen, NsBuf *out)
{
    bool q = false;
    for (size_t i = 0; i < len; i++) {
        char c = s[i];
        if (c == '"') { q = !q; continue; }
        if (q) { nsb_putc(out, c); continue; }
        if (c == '\\' && i + 1 < len) { nsb_putc(out, s[++i]); continue; }
        if (c == '_' && i + 1 < len) { nsb_putc(out, ' '); i++; continue; }
        if (c == '*' && i + 1 < len) { i++; continue; }
        if (c == '[') { while (i < len && s[i] != ']') i++; continue; }
        if (c == '@') { nsb_put(out, text, tlen); continue; }
        nsb_putc(out, c);
    }
}

static bool section_has_at(const char *s, size_t len)
{
    bool q = false;
    for (size_t i = 0; i < len; i++) {
        if (s[i] == '"') q = !q;
        else if (!q && s[i] == '\\') i++;
        else if (!q && s[i] == '@') return true;
    }
    return false;
}

static bool is_general(const char *s, size_t len)
{
    while (len && s[0] == ' ') { s++; len--; }
    return len == 7 && ns_strcasecmp_n(s, 7, "General", 7) == 0;
}

void ns_numfmt_render(const char *code, NsValue v, NsBuf *out, uint32_t *color)
{
    if (color) *color = NS_NOCOLOR;
    if (!code || !*code) code = "General";
    Section secs[4] = {{0}};
    size_t n = split_sections(code, secs, 4);
    if (n == 0) { secs[0].s = "General"; secs[0].len = 7; n = 1; }
    for (size_t i = 0; i < n; i++) parse_section_head(&secs[i]);

    if (v.t == NV_STR) {
        const Section *ts = NULL;
        if (n >= 4) ts = &secs[3];
        else if (n >= 1 && section_has_at(secs[0].s, secs[0].len) && n == 1) ts = &secs[0];
        if (ts) {
            render_text_section(ts->s, ts->len, v.s->s, v.s->len, out);
            if (color) *color = ts->color;
        } else {
            nsb_put(out, v.s->s, v.s->len);
        }
        return;
    }
    if (v.t == NV_BOOL) { nsb_puts(out, v.b ? "TRUE" : "FALSE"); return; }
    if (v.t != NV_NUM) return;
    double x = v.n;
    const Section *sec = &secs[0];
    bool neg_sign = false;
    bool any_cond = false;
    for (size_t i = 0; i < n; i++) any_cond |= secs[i].has_cond;
    if (any_cond) {
        if (n >= 1 && secs[0].has_cond && cond_true(&secs[0], x)) sec = &secs[0];
        else if (n >= 2 && secs[1].has_cond && cond_true(&secs[1], x)) sec = &secs[1];
        else if (n >= 3) sec = &secs[2];
        else if (n == 2 && !secs[1].has_cond) sec = &secs[1];
        else { sec = &secs[0]; neg_sign = x < 0; }
        if (x < 0 && sec != &secs[0] && sec->has_cond == false) neg_sign = false;
        if (x < 0 && sec->has_cond && sec->cond_op[0] == '<' && sec->cond_val <= 0) neg_sign = false;
        else if (x < 0 && sec == &secs[0]) neg_sign = true;
    } else {
        if (x < 0 && n >= 2) sec = &secs[1];
        else if (x == 0 && n >= 3) sec = &secs[2];
        else if (x < 0) neg_sign = true;
    }
    if (color) *color = sec->color;
    /* Skip the leading [..] blocks for analysis but keep literals. */
    const char *s = sec->s;
    size_t len = sec->len;
    if (is_general(s, len) || len == 0) {
        char tmp[64];
        ns_format_general(neg_sign || sec != &secs[0] ? (neg_sign ? x : fabs(x)) : x, 10, tmp, sizeof tmp);
        nsb_puts(out, tmp);
        return;
    }
    /* Strip color/condition blocks inside the section for generality check. */
    {
        size_t i = 0;
        while (i < len && s[i] == '[') {
            size_t j = i;
            while (j < len && s[j] != ']') j++;
            char k = (char)tolower((unsigned char)(i + 1 < len ? s[i + 1] : 0));
            if (k == 'h' || k == 'm' || k == 's' || k == '$') break;
            i = j + 1;
        }
        if (is_general(s + i, len - i)) {
            char tmp[64];
            ns_format_general(neg_sign ? x : fabs(x), 10, tmp, sizeof tmp);
            nsb_puts(out, tmp);
            return;
        }
    }
    if (section_is_date(s, len)) {
        render_date(s, len, x, out);
        return;
    }
    NumSpec sp;
    analyse(s, len, &sp);
    if (!sp.has_digits) {
        if (neg_sign) nsb_putc(out, '-');
        render_text_section(s, len, "", 0, out);
        return;
    }
    /* A negative number whose rounded display is zero shows no sign. */
    if (neg_sign) {
        double a = fabs(x);
        for (int i = 0; i < sp.percent; i++) a *= 100;
        double r = round(a * pow(10, sp.frac_digits)) / pow(10, sp.frac_digits);
        if (r == 0 && !sp.exp) neg_sign = false;
    }
    emit_number(s, len, x, &sp, out, neg_sign);
}
