/* Recalculation consistency.
 *
 * Incremental recalculation only evaluates the formulas an edit can affect,
 * found through the dependency index. A mistake there leaves a cell showing
 * a stale value, so this test applies long random sequences of edits
 * (values, formulas, clears, inserted and deleted rows and columns, shifted
 * cells, copy, cut and paste, sheet rename, undo snapshots) and, at random
 * intervals, compares every cell with a full recalculation of the same
 * workbook. Any difference fails with the seed, step and cell.
 *
 *   test_recalc [seeds] [steps]   (defaults 24 and 1500)
 *
 * A scale check then confirms that an edit reaches only the formulas that
 * read the edited cell, in a sheet with 100,000 formulas, and a last check
 * covers a cell evaluated inside another cell's evaluation. */
#include "ns_core.h"

#include <stdarg.h>

static int g_fail;
static uint64_t g_rng;

static uint32_t rnd(uint32_t n)
{
    g_rng ^= g_rng << 13;
    g_rng ^= g_rng >> 7;
    g_rng ^= g_rng << 17;
    return (uint32_t)(g_rng % n);
}

#define ROWS 20 /* where edits land */
#define COLS 7
#define SCAN_ROWS 48 /* where results are compared (content drifts with inserts) */
#define SCAN_COLS 18

static NsBook *g_book;
static bool g_seen_circular; /* any recalculation since the last check */
static char g_log[8][200];
static int g_nlog;

static void note(const char *fmt, ...)
{
    va_list ap;
    va_start(ap, fmt);
    vsnprintf(g_log[g_nlog++ % 8], sizeof g_log[0], fmt, ap);
    va_end(ap);
}

static NsSheet *sheet(int i) { return g_book->sheets[i]; }

/* Formulas only read rows above their own and never sit in the last column,
 * which holds constants for whole-column references. With every precedent
 * strictly higher up, no edit sequence of values and formulas can create a
 * circular reference, whose values are a warning state rather than a result
 * to compare. (Moves and shifts can still reorder rows; such states are
 * counted and skipped.) */
static uint32_t g_row; /* row of the formula being written */

static uint32_t ref_row(void) { return g_row ? rnd(g_row) : 0; }

static void cell_ref(char *out, size_t cap, bool allow_abs)
{
    uint32_t r = ref_row(), c = rnd(COLS);
    char col[4] = {(char)('A' + c), 0};
    bool ar = allow_abs && rnd(4) == 0, ac = allow_abs && rnd(4) == 0;
    snprintf(out, cap, "%s%s%s%u", ac ? "$" : "", col, ar ? "$" : "", r + 1);
}

static void range_ref(char *out, size_t cap)
{
    uint32_t r1 = ref_row(), r2 = r1 + rnd(6), c1 = rnd(COLS), c2 = c1 + rnd(3);
    if (r2 >= g_row && g_row) r2 = g_row - 1;
    if (r2 >= ROWS) r2 = ROWS - 1;
    if (c2 >= COLS) c2 = COLS - 1;
    snprintf(out, cap, "%c%u:%c%u", 'A' + c1, r1 + 1, 'A' + c2, r2 + 1);
}

static void random_formula(char *out, size_t cap)
{
    char a[16], b[16], r[24], r2[24];
    cell_ref(a, sizeof a, true);
    cell_ref(b, sizeof b, true);
    range_ref(r, sizeof r);
    range_ref(r2, sizeof r2);
    switch (rnd(19)) {
    case 0: snprintf(out, cap, "=%s+%s", a, b); break;
    case 1: snprintf(out, cap, "=%s*2-1", a); break;
    case 2: snprintf(out, cap, "=SUM(%s)", r); break;
    case 3: snprintf(out, cap, "=IF(%s>3,%s,SUM(%s))", a, b, r); break;
    case 4: snprintf(out, cap, "=COUNT(%s)+%s", r, a); break;
    case 5: snprintf(out, cap, "=SEQUENCE(%u,%u,%s)", 1 + rnd(3), 1 + rnd(2), a); break;
    case 6: snprintf(out, cap, "=SUM(%s#)", a); break;
    case 7: snprintf(out, cap, "=INDIRECT(\"%c\"&%u)*1", 'A' + rnd(COLS), 1 + ref_row()); break;
    case 8: snprintf(out, cap, "=Second!%s+%s", a, b); break;
    case 9:
        /* Whole columns cover spills and moved formulas too, so they close
         * circular references easily; keep them rare. */
        if (rnd(4) == 0) snprintf(out, cap, "=SUM(%c:%c)", 'A' + COLS - 1, 'A' + COLS - 1);
        else snprintf(out, cap, "=SUM(%s)+%s", r, a);
        break;
    case 10: snprintf(out, cap, "=MAX(%s)-MIN(%s)", r, r2); break;
    case 11: snprintf(out, cap, "=%s&\"x\"", a); break;
    case 12: snprintf(out, cap, "=IFERROR(1/%s,\"z\")", a); break;
    case 13: snprintf(out, cap, "=SUMIF(%s,\">2\")", r); break;
    case 14: snprintf(out, cap, "=TRANSPOSE(%s)", r); break;
    /* Lookups read their table in place, so a formula cell in the table is
     * computed when the search reaches it. */
    case 15: snprintf(out, cap, "=IFERROR(VLOOKUP(%s,%s,1,FALSE),-1)", a, r); break;
    case 16: snprintf(out, cap, "=IFERROR(MATCH(%s,%s,1),0)", a, r); break;
    case 17: snprintf(out, cap, "=XLOOKUP(%s,%s,%s,\"none\",-1)", a, r, r); break;
    default: snprintf(out, cap, "=SUM(First!%s)+Second!%s", r, b); break;
    }
}

static void put(NsSheet *s, uint32_t r, uint32_t c, const char *text)
{
    char err[160];
    note("set %s!R%uC%u %s", s->name, r + 1, c + 1, text);
    if (!ns_set_input(g_book, s, r, c, text, strlen(text), false, err, sizeof err)) {
        /* A formula the parser refuses is not part of what is tested. */
    }
}

static NsRect small_rect(void)
{
    uint32_t r1 = rnd(ROWS), c1 = rnd(COLS);
    NsRect x = {r1, c1, r1 + rnd(3), c1 + rnd(3)};
    return x;
}

static void step(void)
{
    NsSheet *s = sheet(rnd(5) == 0 ? 1 : 0);
    uint32_t r = rnd(ROWS), c = rnd(COLS);
    uint32_t k = rnd(100);
    char text[160];
    if (k < 40) {
        snprintf(text, sizeof text, "%d", (int)rnd(9) - 2);
        put(s, r, c, text);
    } else if (k < 64) {
        g_row = r ? r : 1; /* row 1 has nothing above it to read */
        random_formula(text, sizeof text);
        put(s, g_row, c % (COLS - 1), text);
    } else if (k < 72) {
        note("clear %s!R%uC%u", s->name, r + 1, c + 1);
        ns_clear_contents(g_book, s, r, c);
    } else if (k < 76) {
        put(s, r, c, rnd(2) ? "word" : "TRUE");
    } else if (k < 82) {
        uint32_t at = rnd(ROWS), n = 1 + rnd(2);
        static const char *const what[] = {"insert rows", "delete rows", "insert cols", "delete cols"};
        int w = (int)rnd(4);
        note("%s %s at %u, %u", what[w], s->name, at + 1, n);
        if (w == 0) ns_insert_rows(g_book, s, at, n);
        else if (w == 1) ns_delete_rows(g_book, s, at, n);
        else if (w == 2) ns_insert_cols(g_book, s, at % COLS, n);
        else ns_delete_cols(g_book, s, at % COLS, n);
    } else if (k < 86) {
        NsRect x = small_rect();
        int w = (int)rnd(4);
        note("shift %s R%uC%u:R%uC%u %s", s->name, x.r1 + 1, x.c1 + 1, x.r2 + 1, x.c2 + 1, w == 0 ? "down" : w == 1 ? "up" : w == 2 ? "right" : "left");
        if (w == 0) ns_shift_cells_down(g_book, s, x);
        else if (w == 1) ns_shift_cells_up(g_book, s, x);
        else if (w == 2) ns_shift_cells_right(g_book, s, x);
        else ns_shift_cells_left(g_book, s, x);
    } else if (k < 91) {
        NsRect x = small_rect();
        NsSheet *d = sheet(rnd(2));
        uint32_t dr = rnd(ROWS), dc = rnd(COLS);
        bool tr = rnd(4) == 0;
        note("copy %s R%uC%u:R%uC%u to %s R%uC%u%s", s->name, x.r1 + 1, x.c1 + 1, x.r2 + 1, x.c2 + 1, d->name, dr + 1, dc + 1, tr ? " transposed" : "");
        ns_copy_range(g_book, s, x, d, dr, dc, NS_COPY_CONTENT, tr, false, 0);
    } else if (k < 95) {
        NsRect x = small_rect();
        NsSheet *d = sheet(rnd(2));
        uint32_t dr = rnd(ROWS), dc = rnd(COLS);
        note("move %s R%uC%u:R%uC%u to %s R%uC%u", s->name, x.r1 + 1, x.c1 + 1, x.r2 + 1, x.c2 + 1, d->name, dr + 1, dc + 1);
        ns_move_range(g_book, s, x, d, dr, dc);
    } else if (k < 98) {
        /* Undo: snapshot an area, change it, put it back. */
        NsRect x = small_rect();
        note("undo %s R%uC%u:R%uC%u", s->name, x.r1 + 1, x.c1 + 1, x.r2 + 1, x.c2 + 1);
        NsSnapshot *snap = ns_snapshot_rect(g_book, s, x);
        g_row = x.r1 ? x.r1 : 1;
        random_formula(text, sizeof text);
        put(s, g_row, x.c1 % (COLS - 1), text);
        ns_recalc(g_book, false);
        put(s, x.r2, x.c2, "7");
        ns_recalc(g_book, false);
        g_seen_circular |= g_book->circular;
        ns_snapshot_restore(g_book, snap);
        ns_snapshot_free(snap);
    } else {
        char err[100];
        const char *name = strcmp(sheet(1)->name, "Second") ? "Second" : "Other";
        note("rename Second sheet to %s", name);
        ns_book_rename_sheet(g_book, sheet(1)->id, name, err, sizeof err);
        /* Formulas written as Second! refer to a missing sheet while it is
         * named Other; renaming back must reconnect them. */
    }
    ns_recalc(g_book, false);
    g_seen_circular |= g_book->circular;
}

typedef struct {
    uint8_t t, err;
    double  n;
    char   *s;
} Cell;

static void capture(Cell *out)
{
    for (int si = 0; si < 2; si++)
        for (uint32_t r = 0; r < SCAN_ROWS; r++)
            for (uint32_t c = 0; c < SCAN_COLS; c++) {
                NsValue v = ns_sheet_value(sheet(si), r, c);
                Cell *x = &out[(si * SCAN_ROWS + r) * SCAN_COLS + c];
                x->t = v.t;
                x->err = v.t == NV_ERR ? v.err : 0;
                x->n = v.t == NV_NUM ? v.n : v.t == NV_BOOL ? v.b : 0;
                x->s = v.t == NV_STR ? ns_strndup(v.s->s, v.s->len) : NULL;
            }
}

static bool same(const Cell *a, const Cell *b)
{
    if (a->t != b->t || a->err != b->err) return false;
    if (a->t == NV_NUM) return a->n == b->n || (a->n != a->n && b->n != b->n);
    if (a->t == NV_BOOL) return a->n == b->n;
    if (a->t == NV_STR) return !strcmp(a->s, b->s);
    return true;
}

static void show(const Cell *x, char *out, size_t cap)
{
    if (x->t == NV_NUM) snprintf(out, cap, "%.17g", x->n);
    else if (x->t == NV_STR) snprintf(out, cap, "\"%s\"", x->s);
    else if (x->t == NV_BOOL) snprintf(out, cap, "%s", x->n ? "TRUE" : "FALSE");
    else if (x->t == NV_ERR) snprintf(out, cap, "error %d", x->err);
    else snprintf(out, cap, "blank");
}

/* Compares incremental results with a full recalculation; returns false on
 * the first difference after printing it. */
static int g_checks, g_circular, g_conflicts;

/* Two dynamic arrays whose spill areas overlap: whichever is evaluated
 * first spills and the other shows #SPILL!, as in other spreadsheet
 * programs, so the outcome depends on calculation order. True when a
 * blocked formula's wanted area overlaps another formula's spill (blocking
 * by ordinary content is order-independent and still compared). */
static bool spill_conflict(void)
{
    for (size_t i = 0; i < g_book->nformulas; i++) {
        NsFormula *f = g_book->formulas[i];
        if (!(f->flags & NS_F_BLOCKED)) continue;
        uint32_t r2 = f->row + f->want_r - 1, c2 = f->col + f->want_c - 1;
        for (size_t k = 0; k < f->sheet->nspills; k++) {
            NsFormula *g = f->sheet->spills[k];
            if (g == f || !(g->flags & NS_F_SPILLED)) continue;
            if (g->row <= r2 && g->row + g->spill_r - 1 >= f->row && g->col <= c2 && g->col + g->spill_c - 1 >= f->col) return true;
        }
    }
    return false;
}

static bool check(uint64_t seed, int at)
{
    size_t n = 2 * SCAN_ROWS * SCAN_COLS;
    Cell *inc = ns_alloc(sizeof(Cell) * n), *full = ns_alloc(sizeof(Cell) * n);
    bool conflict = spill_conflict();
    capture(inc);
    ns_mark_all_dirty(g_book);
    ns_recalc(g_book, true);
    capture(full);
    bool ok = true;
    g_checks++;
    /* A workbook with a circular reference shows a warning and its values
     * depend on the order the loop was met (a link through INDIRECT, for
     * one, is only seen while evaluating), so they are not compared. That
     * covers loops reported by the full recalculation or by any incremental
     * one since the last check, whose values persist. */
    size_t compare = n;
    if (g_book->circular || g_seen_circular) { g_circular++; compare = 0; }
    else if (conflict || spill_conflict()) { g_conflicts++; compare = 0; }
    /* The next edits start from this full recalculation's values. */
    g_seen_circular = g_book->circular;
    for (size_t i = 0; i < compare && ok; i++) {
        if (same(&inc[i], &full[i])) continue;
        ok = false;
        int si = (int)(i / (SCAN_ROWS * SCAN_COLS));
        uint32_t r = (uint32_t)(i / SCAN_COLS % SCAN_ROWS), c = (uint32_t)(i % SCAN_COLS);
        char a[96], b[96];
        show(&inc[i], a, sizeof a);
        show(&full[i], b, sizeof b);
        NsCell *cell = ns_cell_get(sheet(si), r, c);
        printf("MISMATCH seed %llu step %d: %s!R%uC%u incremental %s, full %s, formula %s\n", (unsigned long long)seed, at,
               sheet(si)->name, r + 1, c + 1, a, b, cell && cell->f ? cell->f->text : "(none)");
        printf("last operations:\n");
        for (int k = g_nlog > 8 ? g_nlog - 8 : 0; k < g_nlog; k++) printf("  %s\n", g_log[k % 8]);
    }
    for (size_t i = 0; i < n; i++) {
        free(inc[i].s);
        free(full[i].s);
    }
    free(inc);
    free(full);
    return ok;
}

static void run(uint64_t seed, int steps)
{
    g_rng = seed * 0x9E3779B97F4A7C15ull + 1;
    g_nlog = 0;
    g_book = ns_book_new();
    char err[100];
    ns_book_add_sheet(g_book, "Second", -1);
    ns_book_rename_sheet(g_book, sheet(0)->id, "First", err, sizeof err);
    int next_check = 1 + (int)rnd(6);
    for (int i = 1; i <= steps; i++) {
        step();
        if (i == next_check || i == steps) {
            if (!check(seed, i)) { g_fail++; break; }
            next_check = i + 1 + (int)rnd(6);
        }
    }
    ns_book_free(g_book);
}

/* An edit must reach only its readers: here one formula out of 100,000. */
static void scale(void)
{
    NsBook *b = ns_book_new();
    NsSheet *s = b->sheets[0];
    char t[48], err[100];
    const uint32_t n = 100000;
    for (uint32_t r = 0; r < n; r++) {
        snprintf(t, sizeof t, "%u", r);
        ns_set_input(b, s, r, 0, t, strlen(t), false, err, sizeof err);
        snprintf(t, sizeof t, "=A%u*2+$D$1", r + 1);
        ns_set_input(b, s, r, 1, t, strlen(t), false, err, sizeof err);
    }
    ns_set_input(b, s, 0, 3, "1", 1, false, err, sizeof err);
    ns_recalc(b, true);
    uint64_t before = ns_deps_examined(b);
    ns_set_input(b, s, 50000, 0, "7", 1, false, err, sizeof err);
    size_t calc = ns_recalc(b, false);
    uint64_t examined = ns_deps_examined(b) - before;
    NsValue v = ns_sheet_value(s, 50000, 1);
    if (calc != 1 || examined > 2 || v.t != NV_NUM || v.n != 15) {
        printf("scale: edit recalculated %zu formulas and examined %llu (want 1 and at most 2), B50001 = %g (want 15)\n", calc,
               (unsigned long long)examined, v.t == NV_NUM ? v.n : -1);
        g_fail++;
    }
    /* Changing the shared cell reaches all of them. */
    ns_set_input(b, s, 0, 3, "2", 1, false, err, sizeof err);
    calc = ns_recalc(b, false);
    v = ns_sheet_value(s, n - 1, 1);
    if (calc != n || v.t != NV_NUM || v.n != (n - 1) * 2.0 + 2) {
        printf("scale: shared cell edit recalculated %zu formulas (want %u)\n", calc, n);
        g_fail++;
    }
    /* Rows inserted above move every reader; the moved precedent must still
     * reach its formula. */
    ns_insert_rows(b, s, 0, 1);
    ns_recalc(b, false);
    ns_set_input(b, s, 50001, 0, "100", 3, false, err, sizeof err);
    calc = ns_recalc(b, false);
    v = ns_sheet_value(s, 50001, 1);
    if (calc != 1 || v.t != NV_NUM || v.n != 202) {
        printf("scale: after inserting a row, the edit recalculated %zu formulas, B50002 = %g (want 1 and 202)\n", calc,
               v.t == NV_NUM ? v.n : -1);
        g_fail++;
    }
    ns_book_free(b);
}

/* Reading a dirty cell through INDIRECT evaluates it inside the reader's
 * evaluation. Both share one scratch arena, so the inner evaluation must not
 * release what the outer one still holds: here, the array SUM received as
 * its first argument, which later allocations of the second would overwrite. */
static void nested(void)
{
    NsBook *b = ns_book_new();
    NsSheet *s = b->sheets[0];
    char err[100];
    const char *a1 = "=SUM(SEQUENCE(100)*0+1,INDIRECT(\"B1\")+SEQUENCE(100)*0)", *b1 = "=SUM(SEQUENCE(100)*0+2)+C1";
    ns_set_input(b, s, 0, 0, a1, strlen(a1), false, err, sizeof err);
    ns_set_input(b, s, 0, 1, b1, strlen(b1), false, err, sizeof err);
    ns_set_input(b, s, 0, 2, "5", 1, false, err, sizeof err);
    ns_recalc(b, true);
    for (int k = 0; k < 2; k++) {
        if (k) {
            ns_set_input(b, s, 0, 2, "6", 1, false, err, sizeof err);
            ns_recalc(b, false);
        }
        double want = 100 + 100 * (200 + 5 + k);
        NsValue v = ns_sheet_value(s, 0, 0);
        if (v.t != NV_NUM || v.n != want) {
            printf("nested: A1 = %g (want %g)\n", v.t == NV_NUM ? v.n : -1, want);
            g_fail++;
        }
    }
    ns_book_free(b);
}

int main(int argc, char **argv)
{
    int seeds = argc > 1 ? atoi(argv[1]) : 24;
    int steps = argc > 2 ? atoi(argv[2]) : 1500;
    for (int i = 0; i < seeds && g_fail < 3; i++) run((uint64_t)i + 1, steps);
    scale();
    nested();
    printf("recalc: %d seeds x %d steps, %d comparisons (skipped: %d circular, %d competing spills), %d failures\n", seeds,
           steps, g_checks, g_circular, g_conflicts, g_fail);
    return g_fail ? 1 : 0;
}
