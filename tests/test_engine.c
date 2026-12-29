/* Engine operations that are not expressible as single formulas:
 * structural edits, copy/move, snapshots, typed input and display. */
#include "ns_core.h"

static int g_fail, g_pass;

#define CHECK(cond)                                                              \
    do {                                                                         \
        if (cond) g_pass++;                                                      \
        else { g_fail++; printf("%s:%d: CHECK failed: %s\n", __FILE__, __LINE__, #cond); } \
    } while (0)

static void set(NsBook *b, NsSheet *s, const char *ref, const char *input)
{
    uint32_t r, c;
    if (!ns_parse_cell_ref(ref, strlen(ref), &r, &c)) { printf("bad ref %s\n", ref); g_fail++; return; }
    char err[200];
    if (!ns_set_input(b, s, r, c, input, strlen(input), true, err, sizeof err)) { printf("set %s: %s\n", ref, err); g_fail++; }
}

static char *input_of(NsBook *b, NsSheet *s, const char *ref)
{
    uint32_t r, c;
    ns_parse_cell_ref(ref, strlen(ref), &r, &c);
    return ns_cell_input(b, s, r, c);
}

static char *display_of(NsBook *b, NsSheet *s, const char *ref)
{
    uint32_t r, c;
    ns_parse_cell_ref(ref, strlen(ref), &r, &c);
    ns_recalc(b, true);
    return ns_cell_display(b, s, r, c, NULL);
}

static bool input_is(NsBook *b, NsSheet *s, const char *ref, const char *want)
{
    char *got = input_of(b, s, ref);
    bool ok = strcmp(got, want) == 0;
    if (!ok) printf("  %s input: got '%s' want '%s'\n", ref, got, want);
    free(got);
    return ok;
}

static bool display_is(NsBook *b, NsSheet *s, const char *ref, const char *want)
{
    char *got = display_of(b, s, ref);
    bool ok = strcmp(got, want) == 0;
    if (!ok) printf("  %s display: got '%s' want '%s'\n", ref, got, want);
    free(got);
    return ok;
}

static void test_structural(void)
{
    NsBook *b = ns_book_new();
    NsSheet *s = b->sheets[0];
    set(b, s, "A1", "1");
    set(b, s, "A2", "2");
    set(b, s, "A3", "3");
    set(b, s, "A5", "=SUM(A1:A3)");
    set(b, s, "B1", "=A2*10");
    set(b, s, "C1", "=$A$3");
    ns_merge_add(s, (NsRect){6, 0, 7, 1}, (char[64]){0}, 64);
    NsJson *note = nj_obj();
    nj_set(note, "ref", nj_str("A3"));
    nj_push(nj_ensure_arr(s->meta, "notes"), note);

    CHECK(ns_insert_rows(b, s, 1, 2));
    CHECK(input_is(b, s, "A7", "=SUM(A1:A5)"));
    CHECK(input_is(b, s, "B1", "=A4*10"));
    CHECK(input_is(b, s, "C1", "=$A$5"));
    CHECK(display_is(b, s, "A7", "6"));
    CHECK(s->nmerges == 1 && s->merges[0].r1 == 8 && s->merges[0].r2 == 9);
    CHECK(strcmp(nj_get_str(nj_at(nj_get(s->meta, "notes"), 0), "ref", ""), "A5") == 0);

    CHECK(ns_delete_rows(b, s, 3, 1)); /* deletes row 4 (the old A2) */
    CHECK(input_is(b, s, "B1", "=#REF!*10"));
    CHECK(input_is(b, s, "A6", "=SUM(A1:A4)"));
    CHECK(display_is(b, s, "A6", "4"));
    CHECK(display_is(b, s, "B1", "#REF!"));

    CHECK(ns_insert_cols(b, s, 0, 1));
    CHECK(input_is(b, s, "B6", "=SUM(B1:B4)"));
    CHECK(input_is(b, s, "D1", "=$B$4"));
    CHECK(ns_delete_cols(b, s, 0, 1));
    CHECK(input_is(b, s, "A6", "=SUM(A1:A4)"));

    /* Whole-column references are unaffected by row edits. */
    set(b, s, "E1", "=SUM(A:A)");
    CHECK(ns_insert_rows(b, s, 0, 1));
    CHECK(input_is(b, s, "E2", "=SUM(A:A)"));

    /* Shift cells down inside column A only. */
    ns_book_free(b);
    b = ns_book_new();
    s = b->sheets[0];
    set(b, s, "A1", "1");
    set(b, s, "A2", "2");
    set(b, s, "B2", "=A2");
    CHECK(ns_shift_cells_down(b, s, (NsRect){0, 0, 0, 0}));
    CHECK(input_is(b, s, "A3", "2"));
    CHECK(input_is(b, s, "B2", "=A3"));
    CHECK(ns_shift_cells_up(b, s, (NsRect){0, 0, 0, 0}));
    CHECK(input_is(b, s, "A2", "2"));
    CHECK(input_is(b, s, "B2", "=A2"));
    ns_book_free(b);
}

static void test_copy_move(void)
{
    NsBook *b = ns_book_new();
    NsSheet *s = b->sheets[0];
    set(b, s, "A1", "1");
    set(b, s, "A2", "2");
    set(b, s, "B1", "=A1*2");
    set(b, s, "C1", "=$A$1+A1");
    ns_copy_range(b, s, (NsRect){0, 1, 0, 2}, s, 1, 1, NS_COPY_CONTENT | NS_COPY_STYLE, false, false, 0);
    CHECK(input_is(b, s, "B2", "=A2*2"));
    CHECK(input_is(b, s, "C2", "=$A$1+A2"));
    CHECK(display_is(b, s, "B2", "4"));
    CHECK(display_is(b, s, "C2", "3"));

    /* Paste values. */
    ns_copy_range(b, s, (NsRect){1, 1, 1, 1}, s, 5, 5, NS_COPY_VALUES, false, false, 0);
    CHECK(input_is(b, s, "F6", "4"));

    /* Transpose. */
    ns_copy_range(b, s, (NsRect){0, 0, 1, 0}, s, 9, 0, NS_COPY_CONTENT, true, false, 0);
    CHECK(input_is(b, s, "A10", "1"));
    CHECK(input_is(b, s, "B10", "2"));

    /* Paste special: add. */
    ns_copy_range(b, s, (NsRect){0, 0, 1, 0}, s, 9, 0, NS_COPY_VALUES, true, false, 1);
    CHECK(input_is(b, s, "A10", "2"));
    CHECK(input_is(b, s, "B10", "4"));

    /* Moving cells re-targets references to them. */
    set(b, s, "D1", "=SUM(A1:A2)");
    ns_move_range(b, s, (NsRect){0, 0, 1, 0}, s, 20, 3);
    CHECK(input_is(b, s, "D1", "=SUM(D21:D22)"));
    CHECK(input_is(b, s, "B1", "=D21*2"));
    CHECK(display_is(b, s, "D1", "3"));
    CHECK(input_is(b, s, "A1", ""));
    ns_book_free(b);
}

static void test_sheets(void)
{
    NsBook *b = ns_book_new();
    NsSheet *s1 = b->sheets[0];
    NsSheet *s2 = ns_book_add_sheet(b, "Data", -1);
    set(b, s2, "A1", "7");
    set(b, s1, "A1", "=Data!A1*2");
    CHECK(display_is(b, s1, "A1", "14"));
    char err[200];
    CHECK(ns_book_rename_sheet(b, s2->id, "Raw Numbers", err, sizeof err));
    CHECK(input_is(b, s1, "A1", "='Raw Numbers'!A1*2"));
    CHECK(!ns_book_rename_sheet(b, s2->id, "bad/name", err, sizeof err));
    CHECK(!ns_book_rename_sheet(b, s2->id, "sheet1", err, sizeof err));
    CHECK(display_is(b, s1, "A1", "14"));
    CHECK(ns_book_delete_sheet(b, s2->id));
    CHECK(input_is(b, s1, "A1", "=#REF!*2"));
    CHECK(display_is(b, s1, "A1", "#REF!"));
    ns_book_free(b);
}

static void test_snapshots(void)
{
    NsBook *b = ns_book_new();
    NsSheet *s = b->sheets[0];
    set(b, s, "A1", "10");
    set(b, s, "A2", "=A1+1");
    NsSnapshot *before = ns_snapshot_rect(b, s, (NsRect){0, 0, 0, 0});
    set(b, s, "A1", "20");
    CHECK(display_is(b, s, "A2", "21"));
    ns_snapshot_restore(b, before);
    CHECK(display_is(b, s, "A2", "11"));
    ns_snapshot_free(before);

    NsSnapshot *book = ns_snapshot_book(b);
    ns_insert_rows(b, s, 0, 3);
    ns_book_add_sheet(b, "Extra", -1);
    CHECK(b->nsheets == 2);
    CHECK(input_is(b, s, "A5", "=A4+1"));
    ns_snapshot_restore(b, book);
    CHECK(b->nsheets == 1);
    CHECK(input_is(b, s, "A2", "=A1+1"));
    CHECK(display_is(b, s, "A2", "11"));
    ns_snapshot_free(book);
    ns_book_free(b);
}

static void test_input_display(void)
{
    NsBook *b = ns_book_new();
    NsSheet *s = b->sheets[0];
    set(b, s, "A1", "15%");
    CHECK(display_is(b, s, "A1", "15%"));
    CHECK(input_is(b, s, "A1", "15%"));
    set(b, s, "A2", "$1,234.50");
    CHECK(display_is(b, s, "A2", "$1,234.50"));
    CHECK(input_is(b, s, "A2", "1234.5"));
    set(b, s, "A3", "2024-01-15");
    CHECK(display_is(b, s, "A3", "2024-01-15"));
    CHECK(input_is(b, s, "A3", "2024-01-15"));
    set(b, s, "A4", "'007");
    CHECK(display_is(b, s, "A4", "007"));
    CHECK(input_is(b, s, "A4", "'007"));
    set(b, s, "A5", "0.1");
    set(b, s, "A6", "=A5+0.2");
    CHECK(display_is(b, s, "A6", "0.3"));
    set(b, s, "A7", "=1/3");
    CHECK(display_is(b, s, "A7", "0.333333333"));
    set(b, s, "A8", "123456789012");
    CHECK(display_is(b, s, "A8", "1.23457E+11"));
    set(b, s, "A9", "true");
    CHECK(display_is(b, s, "A9", "TRUE"));
    set(b, s, "A10", "#n/a");
    CHECK(display_is(b, s, "A10", "#N/A"));
    set(b, s, "A11", "13:30");
    CHECK(display_is(b, s, "A11", "13:30"));
    set(b, s, "A12", "1,234");
    CHECK(display_is(b, s, "A12", "1,234"));
    set(b, s, "A13", "=SEQUENCE(2,2)");
    CHECK(display_is(b, s, "B14", "4"));
    char err[200];
    CHECK(!ns_set_input(b, s, 0, 5, "=SUM(", 5, true, err, sizeof err));
    CHECK(input_is(b, s, "F1", ""));
    CHECK(!ns_set_input(b, s, 0, 5, "=1+)", 4, true, err, sizeof err));
    ns_book_free(b);
}

static void test_styles(void)
{
    NsBook *b = ns_book_new();
    NsStyle st;
    ns_style_default(&st);
    uint32_t a = ns_style_intern(b, &st);
    st.bold = 1;
    uint32_t bold = ns_style_intern(b, &st);
    CHECK(a == 0);
    CHECK(bold != 0);
    CHECK(ns_style_intern(b, &st) == bold);
    const char *json = "{\"fill\":\"#FF0000\",\"fmt\":\"0.00\",\"bb\":{\"s\":\"double\",\"c\":\"#000000\"}}";
    NsJson *patch = nj_parse(json, strlen(json), NULL, 0);
    CHECK(patch != NULL);
    NsStyle out;
    CHECK(ns_style_from_json(b, &st, patch, &out));
    CHECK(out.fill == 0xFF0000 && out.bold == 1 && out.border[NS_BD_BOTTOM].style == 6);
    CHECK(strcmp(ns_numfmt_code(b, out.numfmt), "0.00") == 0);
    nj_free(patch);
    ns_book_free(b);
}

int main(void)
{
    test_structural();
    test_copy_move();
    test_sheets();
    test_snapshots();
    test_input_display();
    test_styles();
    printf("engine: %d passed, %d failed\n", g_pass, g_fail);
    return g_fail ? 1 : 0;
}
