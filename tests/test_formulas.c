/* Formula test runner.
 *
 * Reads the .txt files in tests/formulas. Line forms:
 *   # comment
 *   @reset                      start a new workbook
 *   @sheet NAME                 add a sheet
 *   @set REF INPUT              type INPUT into REF (e.g. @set B2 =A1*2)
 *   @name NAME FORMULA          define a workbook name
 *   @table NAME REF             declare a table with a header row
 *   @check REF => EXPECTED      value of a cell after recalculation
 *   FORMULA => EXPECTED         evaluate FORMULA on Sheet1 at Z1000
 * EXPECTED is itself formula text ({1,2;3,4}, "text", #N/A, TRUE, -1.5),
 * optionally preceded by ~TOL for an absolute tolerance.
 *
 * Every function in the registry must be used by at least one test; the run
 * fails otherwise, so no function can ship without being exercised. */
#include "ns_core.h"

#include <ctype.h>

static int g_pass, g_fail;
static bool *g_used;

static void mark_used(const char *text)
{
    size_t n = strlen(text);
    for (size_t i = 0; i < n; i++) {
        if (!(isalpha((unsigned char)text[i]) || text[i] == '_')) continue;
        if (i > 0 && (isalnum((unsigned char)text[i - 1]) || text[i - 1] == '.' || text[i - 1] == '_')) continue;
        size_t j = i;
        while (j < n && (isalnum((unsigned char)text[j]) || text[j] == '.' || text[j] == '_')) j++;
        size_t k = j;
        while (k < n && text[k] == ' ') k++;
        if (k < n && text[k] == '(') {
            const NsFunc *f = ns_func_find(text + i, j - i);
            if (f) {
                for (size_t x = 0; x < ns_func_count(); x++)
                    if (ns_func_at(x) == f) g_used[x] = true;
            }
        }
        i = j;
    }
}

static bool values_match(NsValue a, NsValue b, double tol)
{
    if (a.t == NV_ARR && b.t == NV_ARR) {
        if (a.a->rows != b.a->rows || a.a->cols != b.a->cols) return false;
        for (size_t i = 0; i < (size_t)a.a->rows * a.a->cols; i++)
            if (!values_match(a.a->v[i], b.a->v[i], tol)) return false;
        return true;
    }
    if (a.t == NV_ARR && a.a->rows == 1 && a.a->cols == 1) return values_match(a.a->v[0], b, tol);
    if (a.t != b.t) return false;
    switch (a.t) {
    case NV_NUM: {
        double d = fabs(a.n - b.n);
        if (tol > 0) return d <= tol;
        return d <= 1e-9 * fmax(fabs(a.n), fabs(b.n)) || d < 1e-12;
    }
    case NV_STR: return a.s->len == b.s->len && memcmp(a.s->s, b.s->s, a.s->len) == 0;
    case NV_BOOL: return a.b == b.b;
    case NV_ERR: return a.err == b.err;
    case NV_BLANK: return true;
    default: return false;
    }
}

static void describe(NsValue v, NsBuf *out)
{
    char tmp[64];
    switch (v.t) {
    case NV_NUM: snprintf(tmp, sizeof tmp, "%.17g", v.n); nsb_puts(out, tmp); break;
    case NV_STR: nsb_putc(out, '"'); nsb_put(out, v.s->s, v.s->len); nsb_putc(out, '"'); break;
    case NV_BOOL: nsb_puts(out, v.b ? "TRUE" : "FALSE"); break;
    case NV_ERR: nsb_puts(out, ns_err_name((NsErr)v.err)); break;
    case NV_BLANK: nsb_puts(out, "<blank>"); break;
    case NV_ARR:
        nsb_putc(out, '{');
        for (uint32_t r = 0; r < v.a->rows; r++)
            for (uint32_t c = 0; c < v.a->cols; c++) {
                if (r || c) nsb_putc(out, c ? ',' : ';');
                describe(NS_AT(v.a, r, c), out);
            }
        nsb_putc(out, '}');
        break;
    default: nsb_puts(out, "<other>"); break;
    }
}

static bool resolve_ref(NsBook *b, const char *text, NsSheet **sheet, uint32_t *row, uint32_t *col)
{
    NsArea a;
    if (!ns_parse_area(b, b->sheets[0], text, strlen(text), &a)) return false;
    *sheet = ns_book_sheet_by_id(b, a.sheet_id);
    *row = a.r1;
    *col = a.c1;
    return *sheet != NULL;
}

static char *trim(char *s)
{
    while (*s == ' ' || *s == '\t') s++;
    size_t n = strlen(s);
    while (n && (s[n - 1] == ' ' || s[n - 1] == '\t' || s[n - 1] == '\r' || s[n - 1] == '\n')) s[--n] = 0;
    return s;
}

static void expect(NsBook *b, const char *file, int line, const char *what, NsValue got, char *exp_text)
{
    double tol = 0;
    exp_text = trim(exp_text);
    if (exp_text[0] == '~') {
        char *end;
        tol = strtod(exp_text + 1, &end);
        exp_text = trim(end);
    }
    NsArena a = {0};
    bool ok;
    NsValue want = ns_eval_text(b, b->sheets[0], 0, 0, exp_text, &a, &ok);
    if (!ok) {
        printf("%s:%d: bad expectation '%s'\n", file, line, exp_text);
        g_fail++;
    } else if (values_match(got, want, tol)) {
        g_pass++;
    } else {
        NsBuf g = {0}, w = {0};
        describe(got, &g);
        describe(want, &w);
        printf("%s:%d: %s\n    got  %s\n    want %s\n", file, line, what, nsb_cstr(&g), nsb_cstr(&w));
        nsb_free(&g);
        nsb_free(&w);
        g_fail++;
    }
    ns_arena_free(&a);
}

static void run_file(const char *path)
{
    size_t len;
    char *text = ns_read_file(path, &len);
    if (!text) {
        printf("cannot read %s\n", path);
        g_fail++;
        return;
    }
    const char *file = strrchr(path, '/');
    file = file ? file + 1 : path;
    NsBook *b = ns_book_new();
    int line = 0;
    char *save = text;
    for (char *p = text; p && *p;) {
        char *nl = strchr(p, '\n');
        if (nl) *nl = 0;
        line++;
        char *s = trim(p);
        p = nl ? nl + 1 : NULL;
        if (!*s || *s == '#') continue;
        char err[256] = "";
        if (strncmp(s, "@reset", 6) == 0) {
            ns_book_free(b);
            b = ns_book_new();
        } else if (strncmp(s, "@sheet ", 7) == 0) {
            ns_book_add_sheet(b, trim(s + 7), -1);
        } else if (strncmp(s, "@set ", 5) == 0) {
            char *rest = trim(s + 5);
            /* The reference ends at the first space outside 'quotes'. */
            char *sp = rest;
            bool q = false;
            while (*sp && (q || *sp != ' ')) { if (*sp == '\'') q = !q; sp++; }
            char *input = *sp ? (*sp = 0, sp + 1) : sp;
            NsSheet *sh;
            uint32_t r, c;
            if (!resolve_ref(b, rest, &sh, &r, &c)) { printf("%s:%d: bad ref %s\n", file, line, rest); g_fail++; continue; }
            if (input[0] == '=') mark_used(input);
            if (!ns_set_input(b, sh, r, c, input, strlen(input), false, err, sizeof err)) {
                printf("%s:%d: set failed: %s\n", file, line, err);
                g_fail++;
            }
        } else if (strncmp(s, "@name ", 6) == 0) {
            char *rest = trim(s + 6);
            char *sp = strchr(rest, ' ');
            if (!sp) { g_fail++; continue; }
            *sp = 0;
            mark_used(sp + 1);
            if (!ns_name_set(b, rest, 0, trim(sp + 1), NULL, err, sizeof err)) {
                printf("%s:%d: name failed: %s\n", file, line, err);
                g_fail++;
            }
        } else if (strncmp(s, "@table ", 7) == 0) {
            char *rest = trim(s + 7);
            char *sp = strchr(rest, ' ');
            if (!sp) { g_fail++; continue; }
            *sp = 0;
            const char *ref = trim(sp + 1);
            NsArea area;
            if (!ns_parse_area(b, b->sheets[0], ref, strlen(ref), &area)) { g_fail++; continue; }
            NsSheet *sh = ns_book_sheet_by_id(b, area.sheet_id);
            NsJson *t = nj_obj();
            nj_set(t, "name", nj_str(rest));
            char *r = ns_area_to_text(b, &area, false, false);
            nj_set(t, "ref", nj_str(r));
            free(r);
            nj_set(t, "header", nj_bool(true));
            NsJson *cols = nj_arr();
            for (uint32_t c = area.c1; c <= area.c2; c++) {
                NsJson *col = nj_obj();
                char *d = ns_cell_display(b, sh, area.r1, c, NULL);
                nj_set(col, "name", nj_str(d));
                free(d);
                nj_push(cols, col);
            }
            nj_set(t, "columns", cols);
            nj_push(nj_ensure_arr(sh->meta, "tables"), t);
            ns_book_reparse_all(b);
        } else if (strncmp(s, "@check ", 7) == 0) {
            char *rest = trim(s + 7);
            char *arrow = strstr(rest, "=>");
            if (!arrow) { g_fail++; continue; }
            *arrow = 0;
            char *ref = trim(rest);
            NsSheet *sh;
            uint32_t r, c;
            if (!resolve_ref(b, ref, &sh, &r, &c)) { printf("%s:%d: bad ref %s\n", file, line, ref); g_fail++; continue; }
            ns_recalc(b, true);
            NsValue v = ns_sheet_value(sh, r, c);
            char what[300];
            snprintf(what, sizeof what, "cell %s", ref);
            expect(b, file, line, what, v, arrow + 2);
        } else {
            char *arrow = strstr(s, " => ");
            if (!arrow) { printf("%s:%d: missing =>\n", file, line); g_fail++; continue; }
            *arrow = 0;
            char *formula = trim(s);
            mark_used(formula);
            ns_recalc(b, true);
            NsArena a = {0};
            bool ok;
            NsValue v = ns_eval_text(b, b->sheets[0], 999, 25, formula, &a, &ok);
            if (!ok) {
                NsParseError pe;
                NsArena tmp = {0};
                ns_parse_formula(b, b->sheets[0], 999, 25, formula + (formula[0] == '='), strlen(formula) - (formula[0] == '='), &tmp, &pe);
                printf("%s:%d: parse error in %s: %s at %zu\n", file, line, formula, pe.msg, pe.pos);
                ns_arena_free(&tmp);
                g_fail++;
            } else {
                if (v.t == NV_LAMBDA) v = nv_err(NE_CALC);
                expect(b, file, line, formula, v, arrow + 4);
            }
            ns_arena_free(&a);
        }
    }
    ns_book_free(b);
    free(save);
}

int main(int argc, char **argv)
{
    g_used = calloc(ns_func_count(), sizeof(bool));
    for (int i = 1; i < argc; i++) run_file(argv[i]);
    size_t missing = 0;
    for (size_t i = 0; i < ns_func_count(); i++) {
        if (!g_used[i]) {
            if (!missing) printf("functions without tests:");
            printf(" %s", ns_func_at(i)->name);
            missing++;
        }
    }
    if (missing) printf("\n%zu of %zu functions have no test\n", missing, ns_func_count());
    printf("formulas: %d passed, %d failed, %zu functions covered of %zu\n", g_pass, g_fail, ns_func_count() - missing,
           ns_func_count());
    free(g_used);
    return (g_fail || missing) ? 1 : 0;
}
