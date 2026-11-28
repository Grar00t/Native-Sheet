/* Feature tests through the JSON command API: each test sends commands the
 * way the browser UI does and checks the resulting workbook. */
#include "ns_app.h"

#include <stdarg.h>

static int g_fail, g_pass;

#define CHECK(cond, ...)                                              \
    do {                                                              \
        if (cond) g_pass++;                                           \
        else {                                                        \
            g_fail++;                                                 \
            fprintf(stderr, "%s:%d: ", __FILE__, __LINE__);           \
            fprintf(stderr, __VA_ARGS__);                             \
            fputc('\n', stderr);                                      \
        }                                                             \
    } while (0)

static NsJson *call(NsApp *app, const char *cmd, const char *fmt, ...)
{
    char body[8192];
    va_list ap;
    va_start(ap, fmt);
    vsnprintf(body, sizeof body, fmt, ap);
    va_end(ap);
    NsResponse r;
    ns_api_call(app, cmd, "", body, strlen(body), &r);
    char err[128];
    NsJson *j = nj_parse(r.body.data, r.body.len, err, sizeof err);
    if (!j) fprintf(stderr, "bad JSON from %s: %.*s\n", cmd, (int)r.body.len, r.body.data);
    nsb_free(&r.body);
    return j;
}

static bool ok(NsApp *app, const char *cmd, const char *fmt, ...)
{
    char body[8192];
    va_list ap;
    va_start(ap, fmt);
    vsnprintf(body, sizeof body, fmt, ap);
    va_end(ap);
    NsJson *j = call(app, cmd, "%s", body);
    bool res = nj_get_bool(j, "ok", false);
    if (!res) fprintf(stderr, "  %s %s -> %s\n", cmd, body, nj_get_str(j, "error", "?"));
    nj_free(j);
    return res;
}

static NsSheet *sheet(NsApp *app, size_t i) { return app->book->sheets[i]; }

/* Display text of a cell given as A1 on sheet index i. */
static char g_text[1024];
static const char *txt(NsApp *app, size_t i, const char *ref)
{
    uint32_t r, c;
    ns_parse_cell_ref(ref, strlen(ref), &r, &c);
    ns_recalc(app->book, true);
    char *d = ns_cell_display(app->book, sheet(app, i), r, c, NULL);
    snprintf(g_text, sizeof g_text, "%s", d);
    free(d);
    return g_text;
}

static double num(NsApp *app, size_t i, const char *ref)
{
    uint32_t r, c;
    ns_parse_cell_ref(ref, strlen(ref), &r, &c);
    ns_recalc(app->book, true);
    NsValue v = ns_sheet_value(sheet(app, i), r, c);
    return v.t == NV_NUM ? v.n : NAN;
}

static void put(NsApp *app, const char *ref, const char *text)
{
    uint32_t r, c;
    ns_parse_cell_ref(ref, strlen(ref), &r, &c);
    char body[2048];
    NsBuf esc = {0};
    nj_write_cstr(&esc, text);
    snprintf(body, sizeof body, "{\"r\":%u,\"c\":%u,\"text\":%s}", r, c, nsb_cstr(&esc));
    nsb_free(&esc);
    if (!ok(app, "set", "%s", body)) fprintf(stderr, "  set %s failed\n", ref);
}

/* Fills A1 with a small table: Region, Product, Units, Price. */
static void sales(NsApp *app)
{
    static const char *const rows[][4] = {
        {"Region", "Product", "Units", "Price"}, {"East", "Pen", "10", "1.5"}, {"West", "Pen", "4", "1.5"},
        {"East", "Book", "3", "12"},             {"North", "Book", "7", "12"}, {"West", "Lamp", "2", "30"},
        {"East", "Lamp", "1", "30"},             {"North", "Pen", "6", "1.5"}};
    for (int r = 0; r < 8; r++)
        for (int c = 0; c < 4; c++) {
            char ref[8];
            snprintf(ref, sizeof ref, "%c%d", 'A' + c, r + 1);
            put(app, ref, rows[r][c]);
        }
}

static NsApp *fresh(void)
{
    NsApp *app = ns_app_new();
    return app;
}

static void test_edit_undo(void)
{
    NsApp *app = fresh();
    put(app, "A1", "5");
    put(app, "A2", "=A1*2");
    CHECK(num(app, 0, "A2") == 10, "formula");
    put(app, "A1", "7");
    CHECK(num(app, 0, "A2") == 14, "recalc after edit");
    CHECK(ok(app, "undo", "{}"), "undo");
    CHECK(num(app, 0, "A2") == 10, "undo restores value, got %g", num(app, 0, "A2"));
    CHECK(ok(app, "undo", "{\"redo\":true}"), "redo");
    CHECK(num(app, 0, "A2") == 14, "redo");
    /* A failing command leaves no trace. */
    NsJson *j = call(app, "set", "{\"r\":0,\"c\":0,\"text\":\"=SUM(\"}");
    CHECK(!nj_get_bool(j, "ok", true), "bad formula rejected");
    nj_free(j);
    CHECK(num(app, 0, "A1") == 7, "failed edit rolled back");
    ns_app_free(app);
}

static void test_format_merge(void)
{
    NsApp *app = fresh();
    put(app, "B2", "1234.5");
    CHECK(ok(app, "format", "{\"ranges\":[[1,1,1,1]],\"patch\":{\"fmt\":\"#,##0.00\",\"b\":1}}"), "format");
    CHECK(!strcmp(txt(app, 0, "B2"), "1,234.50"), "number format applied: %s", g_text);
    CHECK(ns_style_get(app->book, ns_cell_style(sheet(app, 0), 1, 1))->bold, "bold");
    CHECK(ok(app, "format", "{\"ranges\":[[0,0,2,2]],\"border\":{\"preset\":\"outside\",\"style\":\"thick\"}}"), "borders");
    const NsStyle *st = ns_style_get(app->book, ns_cell_style(sheet(app, 0), 0, 0));
    CHECK(st->border[NS_BD_TOP].style == 5 && st->border[NS_BD_LEFT].style == 5 && !st->border[NS_BD_BOTTOM].style, "outside border corner");
    st = ns_style_get(app->book, ns_cell_style(sheet(app, 0), 1, 1));
    CHECK(!st->border[NS_BD_TOP].style, "inner cell has no outside border");
    put(app, "D1", "x");
    put(app, "E1", "y");
    CHECK(ok(app, "merge", "{\"ranges\":[[0,3,0,5]],\"mode\":\"center\"}"), "merge");
    CHECK(sheet(app, 0)->nmerges == 1, "merged");
    CHECK(!strcmp(txt(app, 0, "E1"), ""), "merge keeps upper-left only");
    CHECK(ok(app, "undo", "{}"), "undo merge");
    CHECK(sheet(app, 0)->nmerges == 0 && !strcmp(txt(app, 0, "E1"), "y"), "merge undone");
    /* Whole column formatting goes to the column style. */
    CHECK(ok(app, "format", "{\"ranges\":[[0,7,1048575,7]],\"patch\":{\"fill\":\"#FFFF00\"}}"), "column format");
    CHECK(ns_style_get(app->book, ns_cell_style(sheet(app, 0), 5000, 7))->fill == 0xFFFF00, "column style applies to new cells");

    /* A number format widens a default-width column so a formula result
     * fits; undo restores the width. A column sized by hand keeps it. */
    put(app, "J1", "152474.75");
    put(app, "J2", "=J1*1000");
    float w0 = ns_col_width(sheet(app, 0), 9);
    CHECK(ok(app, "format", "{\"ranges\":[[0,9,1,9]],\"patch\":{\"fmt\":\"#,##0.00\"}}"), "number format on J1:J2");
    float w1 = ns_col_width(sheet(app, 0), 9);
    CHECK(w1 > w0 && w1 >= 14 * 7, "column widened for 152,474,750.00: %g -> %g", w0, w1);
    CHECK(ok(app, "undo", "{}"), "undo format");
    CHECK(ns_col_width(sheet(app, 0), 9) == w0, "undo restores the width: %g", ns_col_width(sheet(app, 0), 9));
    CHECK(ok(app, "dims", "{\"axis\":\"cols\",\"a\":9,\"z\":9,\"size\":40}"), "set width by hand");
    CHECK(ok(app, "format", "{\"ranges\":[[0,9,1,9]],\"patch\":{\"fmt\":\"#,##0.00\"}}"), "format again");
    CHECK(ns_col_width(sheet(app, 0), 9) == 40, "explicit width kept: %g", ns_col_width(sheet(app, 0), 9));

    /* Typing a long number widens; undo restores. */
    w0 = ns_col_width(sheet(app, 0), 11);
    put(app, "L1", "$1,234,567.89");
    CHECK(ns_col_width(sheet(app, 0), 11) > w0, "typed currency widens the column");
    CHECK(ok(app, "undo", "{}") && ns_col_width(sheet(app, 0), 11) == w0, "undo restores the typed width");
    ns_app_free(app);
}

static void test_structure_paste_fill(void)
{
    NsApp *app = fresh();
    put(app, "A1", "1");
    put(app, "A2", "2");
    put(app, "B1", "=A1+A2");
    CHECK(ok(app, "insertDelete", "{\"what\":\"rows\",\"at\":0,\"n\":2}"), "insert rows");
    CHECK(num(app, 0, "B3") == 3, "formula moved with insert");
    char *in = ns_cell_input(app->book, sheet(app, 0), 2, 1);
    CHECK(!strcmp(in, "=A3+A4"), "references adjusted: %s", in);
    free(in);
    CHECK(ok(app, "insertDelete", "{\"what\":\"rows\",\"at\":0,\"n\":2,\"delete\":true}"), "delete rows");
    CHECK(num(app, 0, "B1") == 3, "back in place");
    /* Copy a formula: relative references shift. */
    CHECK(ok(app, "paste", "{\"src\":{\"rect\":[0,1,0,1]},\"rect\":[1,1,1,1]}"), "paste");
    in = ns_cell_input(app->book, sheet(app, 0), 1, 1);
    CHECK(!strcmp(in, "=A2+A3"), "pasted formula shifted: %s", in);
    free(in);
    CHECK(ok(app, "paste", "{\"src\":{\"rect\":[0,0,1,0]},\"rect\":[0,3,0,3],\"what\":\"values\",\"transpose\":true}"), "paste transpose");
    CHECK(num(app, 0, "D1") == 1 && num(app, 0, "E1") == 2, "transposed values");
    /* AutoFill a linear series and a month list. */
    CHECK(ok(app, "fill", "{\"src\":[0,0,1,0],\"dst\":[0,0,5,0]}"), "fill");
    CHECK(num(app, 0, "A6") == 6, "series extended: %g", num(app, 0, "A6"));
    put(app, "G1", "Jan");
    CHECK(ok(app, "fill", "{\"src\":[0,6,0,6],\"dst\":[0,6,3,6]}"), "fill months");
    CHECK(!strcmp(txt(app, 0, "G4"), "Apr"), "month series: %s", g_text);
    put(app, "H1", "Item 9");
    CHECK(ok(app, "fill", "{\"src\":[0,7,0,7],\"dst\":[0,7,2,7]}"), "fill text number");
    CHECK(!strcmp(txt(app, 0, "H3"), "Item 11"), "text with number: %s", g_text);
    /* Cut moves and re-targets references. */
    put(app, "J1", "5");
    put(app, "K1", "=J1");
    CHECK(ok(app, "paste", "{\"src\":{\"rect\":[0,9,0,9]},\"rect\":[9,9,9,9],\"cut\":true}"), "cut");
    in = ns_cell_input(app->book, sheet(app, 0), 0, 10);
    CHECK(!strcmp(in, "=J10"), "reference follows cut cell: %s", in);
    free(in);
    ns_app_free(app);
}

static void test_sort_filter(void)
{
    NsApp *app = fresh();
    sales(app);
    CHECK(ok(app, "sort", "{\"rect\":[0,0,7,3],\"header\":true,\"keys\":[{\"col\":0},{\"col\":2,\"desc\":true}]}"), "sort");
    CHECK(!strcmp(txt(app, 0, "A2"), "East") && num(app, 0, "C2") == 10 && num(app, 0, "C4") == 1, "sorted by region then units");
    CHECK(!strcmp(txt(app, 0, "A8"), "West"), "last region");
    CHECK(ok(app, "filter", "{\"action\":\"toggle\",\"rect\":[0,0,7,3]}"), "filter on");
    CHECK(ok(app, "filter", "{\"action\":\"column\",\"col\":0,\"spec\":{\"values\":[\"North\"]}}"), "filter values");
    int visible = 0;
    for (uint32_t r = 1; r <= 7; r++) visible += ns_row_visible(sheet(app, 0), r);
    CHECK(visible == 2, "two North rows visible: %d", visible);
    CHECK(ok(app, "filter", "{\"action\":\"column\",\"col\":2,\"spec\":{\"custom\":[{\"op\":\"greaterThan\",\"val\":\"6\"}]}}"), "custom filter");
    visible = 0;
    for (uint32_t r = 1; r <= 7; r++) visible += ns_row_visible(sheet(app, 0), r);
    CHECK(visible == 1, "North and Units > 6: %d", visible);
    CHECK(ok(app, "filter", "{\"action\":\"clear\"}"), "clear filter");
    visible = 0;
    for (uint32_t r = 1; r <= 7; r++) visible += ns_row_visible(sheet(app, 0), r);
    CHECK(visible == 7, "all rows visible");
    NsJson *j = call(app, "filterValues", "{\"c\":0}");
    CHECK(nj_get(j, "values") && nj_get(j, "values")->count == 3, "three distinct regions");
    nj_free(j);
    /* Remove duplicates on Region keeps the first of each. */
    j = call(app, "removeDuplicates", "{\"rect\":[0,0,7,3],\"cols\":[0],\"header\":true}");
    CHECK(nj_get_num(j, "removed", 0) == 4, "removed %g", nj_get_num(j, "removed", 0));
    nj_free(j);
    ns_app_free(app);
}

static void test_pivot(void)
{
    NsApp *app = fresh();
    sales(app);
    NsJson *j = call(app, "pivot", "{\"action\":\"create\",\"spec\":{\"source\":\"Sheet1!A1:D8\",\"rows\":[\"Region\"],\"cols\":[\"Product\"],"
                                    "\"values\":[{\"field\":\"Units\",\"fn\":\"sum\"}]}}");
    CHECK(nj_get_bool(j, "ok", false), "pivot created: %s", nj_get_str(j, "error", ""));
    nj_free(j);
    /* The pivot sheet is inserted before the source and becomes active. */
    size_t pi = app->book->active;
    NsSheet *ps = sheet(app, pi);
    CHECK(!strncmp(ps->name, "Pivot", 5), "pivot sheet: %s", ps->name);
    /* Layout from row 3: title row, header row, then East/North/West, Grand Total.
     * Columns: Row Labels, Book, Lamp, Pen, Grand Total. */
    CHECK(!strcmp(txt(app, pi, "A4"), "Row Labels"), "row labels header: %s", g_text);
    CHECK(!strcmp(txt(app, pi, "B4"), "Book") && !strcmp(txt(app, pi, "D4"), "Pen"), "column items sorted");
    CHECK(!strcmp(txt(app, pi, "A5"), "East") && num(app, pi, "B5") == 3 && num(app, pi, "D5") == 10 && num(app, pi, "E5") == 14, "East row");
    CHECK(!strcmp(txt(app, pi, "A8"), "Grand Total") && num(app, pi, "E8") == 33, "grand total %g", num(app, pi, "E8"));
    CHECK(!strcmp(txt(app, pi, "C6"), ""), "empty intersection blank");
    /* Change aggregation and refresh after a source edit. */
    const char *id = nj_get_str(nj_get(app->book->meta, "pivots")->items[0], "id", "");
    char idc[64];
    snprintf(idc, sizeof idc, "%s", id);
    put(app, "C2", "20"); /* source is sheet index 1 now */
    CHECK(ok(app, "pivot", "{\"action\":\"refresh\",\"id\":\"%s\"}", idc), "refresh");
    CHECK(num(app, pi, "E8") == 33, "edit went to the active pivot sheet, not the source");
    app->book->active = 1;
    put(app, "C2", "20");
    CHECK(ok(app, "pivot", "{\"action\":\"update\",\"id\":\"%s\",\"patch\":{\"cols\":[],\"values\":[{\"field\":\"Units\",\"fn\":\"average\"}]}}", idc), "update");
    /* Without column fields the header row is row 3 and East is row 4. */
    CHECK(!strcmp(txt(app, pi, "B3"), "Average of Units"), "value header: %s", g_text);
    CHECK(fabs(num(app, pi, "B4") - (20 + 3 + 1) / 3.0) < 1e-12, "average East %g", num(app, pi, "B4"));
    /* Calculated field over sums. */
    CHECK(ok(app, "pivot", "{\"action\":\"update\",\"id\":\"%s\",\"patch\":{\"values\":[{\"calc\":\"Units*Price\",\"name\":\"Revenue\"}]}}", idc), "calc field");
    /* East: units 20+3+1 = 24, price sum 1.5+12+30 = 43.5 -> calculated fields multiply sums. */
    CHECK(num(app, pi, "B4") == 24 * 43.5, "calculated field %g", num(app, pi, "B4"));
    CHECK(ok(app, "pivot", "{\"action\":\"delete\",\"id\":\"%s\"}", idc), "delete");
    CHECK(!strcmp(txt(app, pi, "A5"), ""), "pivot cells cleared");
    ns_app_free(app);
}

static void test_whatif(void)
{
    NsApp *app = fresh();
    put(app, "A1", "1");
    put(app, "B1", "=A1^2+3*A1");
    NsJson *j = call(app, "goalSeek", "{\"set\":\"B1\",\"value\":40,\"by\":\"A1\"}");
    CHECK(nj_get_bool(j, "ok", false) && fabs(num(app, 0, "B1") - 40) < 1e-6, "goal seek %g", num(app, 0, "B1"));
    CHECK(fabs(num(app, 0, "A1") - 5) < 1e-6, "root found %g", num(app, 0, "A1"));
    nj_free(j);
    /* Linear program: maximise 3x + 5y, x <= 4, 2y <= 12, 3x + 2y <= 18 -> (2, 6), 36. */
    put(app, "D1", "0");
    put(app, "D2", "0");
    put(app, "E1", "=3*D1+5*D2");
    put(app, "E2", "=2*D2");
    put(app, "E3", "=3*D1+2*D2");
    j = call(app, "solver", "{\"spec\":{\"objective\":\"E1\",\"goal\":\"max\",\"vars\":\"D1:D2\",\"method\":\"simplex\","
                            "\"constraints\":[{\"ref\":\"D1\",\"op\":\"<=\",\"rhs\":\"4\"},{\"ref\":\"E2\",\"op\":\"<=\",\"rhs\":\"12\"},"
                            "{\"ref\":\"E3\",\"op\":\"<=\",\"rhs\":\"18\"}]}}");
    NsJson *res = nj_get(j, "result");
    CHECK(!strcmp(nj_get_str(res, "status", ""), "optimal"), "simplex status %s %s", nj_get_str(res, "status", ""), nj_get_str(j, "error", ""));
    CHECK(fabs(num(app, 0, "E1") - 36) < 1e-9 && fabs(num(app, 0, "D1") - 2) < 1e-9, "optimum 36 at x=2: %g %g", num(app, 0, "E1"), num(app, 0, "D1"));
    nj_free(j);
    /* Integer program: max x + y, 2x + 2y <= 7 with integers -> 3. */
    put(app, "G1", "0");
    put(app, "G2", "0");
    put(app, "H1", "=G1+G2");
    put(app, "H2", "=2*G1+2*G2");
    j = call(app, "solver", "{\"spec\":{\"objective\":\"H1\",\"goal\":\"max\",\"vars\":\"G1:G2\",\"method\":\"simplex\","
                            "\"constraints\":[{\"ref\":\"H2\",\"op\":\"<=\",\"rhs\":\"7\"},{\"ref\":\"G1:G2\",\"op\":\"int\"}]}}");
    CHECK(fabs(num(app, 0, "H1") - 3) < 1e-9, "integer optimum %g", num(app, 0, "H1"));
    nj_free(j);
    /* Nonlinear: minimise (x-3)^2 + 1. */
    put(app, "J1", "0");
    put(app, "K1", "=(J1-3)^2+1");
    j = call(app, "solver", "{\"spec\":{\"objective\":\"K1\",\"goal\":\"min\",\"vars\":\"J1\",\"method\":\"grg\"}}");
    CHECK(fabs(num(app, 0, "J1") - 3) < 1e-4, "GRG minimum at 3: %g", num(app, 0, "J1"));
    nj_free(j);
    /* Not linear -> refused by simplex. */
    j = call(app, "solver", "{\"spec\":{\"objective\":\"K1\",\"goal\":\"min\",\"vars\":\"J1\",\"method\":\"simplex\"}}");
    CHECK(!strcmp(nj_get_str(nj_get(j, "result"), "status", ""), "notLinear"), "linearity check");
    nj_free(j);
    /* One-variable data table. */
    put(app, "M1", "=A1*10");
    put(app, "L2", "1");
    put(app, "L3", "2");
    put(app, "L4", "3");
    CHECK(ok(app, "dataTable", "{\"rect\":[0,11,3,12],\"colInput\":\"A1\"}"), "data table");
    CHECK(num(app, 0, "M2") == 10 && num(app, 0, "M4") == 30, "data table values");
    CHECK(fabs(num(app, 0, "A1") - 5) < 1e-6, "input restored");
    /* Scenarios. */
    CHECK(ok(app, "scenario", "{\"action\":\"add\",\"name\":\"Low\",\"cells\":\"A1\",\"values\":[\"2\"]}"), "scenario add");
    CHECK(ok(app, "scenario", "{\"action\":\"show\",\"name\":\"Low\"}"), "scenario show");
    CHECK(num(app, 0, "B1") == 10, "scenario applied: %g", num(app, 0, "B1"));
    ns_app_free(app);
}

static void test_analysis_tools(void)
{
    NsApp *app = fresh();
    static const char *const xs[] = {"1", "2", "3", "4", "5", "6"}, *const ys[] = {"2.1", "3.9", "6.2", "7.8", "10.1", "12"};
    put(app, "A1", "X");
    put(app, "B1", "Y");
    for (int i = 0; i < 6; i++) {
        char ref[8];
        snprintf(ref, sizeof ref, "A%d", i + 2);
        put(app, ref, xs[i]);
        snprintf(ref, sizeof ref, "B%d", i + 2);
        put(app, ref, ys[i]);
    }
    NsJson *j = call(app, "analysis", "{\"spec\":{\"tool\":\"descriptive\",\"input\":\"A1:B7\",\"labels\":true}}");
    CHECK(nj_get_bool(j, "ok", false), "descriptive: %s", nj_get_str(j, "error", ""));
    size_t si = app->book->active;
    CHECK(num(app, si, "B3") == 3.5, "mean of X %g", num(app, si, "B3"));
    CHECK(num(app, si, "B15") == 6, "count");
    nj_free(j);
    app->book->active = 0;
    j = call(app, "analysis", "{\"spec\":{\"tool\":\"regression\",\"y\":\"B1:B7\",\"x\":\"A1:A7\",\"labels\":true}}");
    CHECK(nj_get_bool(j, "ok", false), "regression: %s", nj_get_str(j, "error", ""));
    si = app->book->active;
    /* Least squares: slope = Sxy/Sxx = 34.85/17.5, R^2 = 0.998459931149057. */
    double slope = num(app, si, "B18");
    CHECK(fabs(slope - 1.991428571428571) < 1e-12, "slope %.15g", slope);
    CHECK(fabs(num(app, si, "B5") - 0.998459931149057) < 1e-12, "R square %.15g", num(app, si, "B5"));
    nj_free(j);
    app->book->active = 0;
    j = call(app, "analysis", "{\"spec\":{\"tool\":\"ttestPaired\",\"input1\":\"A1:A7\",\"input2\":\"B1:B7\",\"labels\":true}}");
    CHECK(nj_get_bool(j, "ok", false), "t-test: %s", nj_get_str(j, "error", ""));
    nj_free(j);
    app->book->active = 0;
    j = call(app, "analysis", "{\"spec\":{\"tool\":\"fourier\",\"input\":\"A2:A5\"}}");
    si = app->book->active;
    CHECK(!strcmp(txt(app, si, "A2"), "10") && !strcmp(txt(app, si, "A3"), "-2+2i"), "FFT: %s", txt(app, si, "A3"));
    nj_free(j);
    app->book->active = 0;
    j = call(app, "analysis", "{\"spec\":{\"tool\":\"movingAverage\",\"input\":\"B2:B7\",\"interval\":3,\"output\":\"D1\"}}");
    CHECK(nj_get_bool(j, "ok", false) && fabs(num(app, 0, "D4") - (2.1 + 3.9 + 6.2) / 3) < 1e-12, "moving average live formula %g", num(app, 0, "D4"));
    nj_free(j);
    /* Forecast sheet over a perfectly linear series extends it exactly. */
    for (int i = 0; i < 12; i++) {
        char ref[8], v[16];
        snprintf(ref, sizeof ref, "F%d", i + 1);
        snprintf(v, sizeof v, "%d", i + 1);
        put(app, ref, v);
        snprintf(ref, sizeof ref, "G%d", i + 1);
        snprintf(v, sizeof v, "%d", 100 + 5 * i);
        put(app, ref, v);
    }
    j = call(app, "analysis", "{\"kind\":\"forecast\",\"spec\":{\"timeline\":\"F1:F12\",\"values\":\"G1:G12\",\"end\":15}}");
    CHECK(nj_get_bool(j, "ok", false), "forecast: %s", nj_get_str(j, "error", ""));
    si = app->book->active;
    CHECK(fabs(num(app, si, "C16") - 170) < 1e-6, "linear forecast %g", num(app, si, "C16"));
    nj_free(j);
    ns_app_free(app);
}

static void test_query(void)
{
    NsApp *app = fresh();
    sales(app);
    NsJson *j = call(app, "query", "{\"action\":\"add\",\"query\":{\"name\":\"Sales\",\"source\":{\"type\":\"range\",\"ref\":\"Sheet1!A1:D8\"},"
                                   "\"steps\":[{\"op\":\"filter\",\"col\":\"Units\",\"cmp\":\"ge\",\"value\":3},"
                                   "{\"op\":\"addColumn\",\"name\":\"Revenue\",\"formula\":\"[Units]*[Price]\"},"
                                   "{\"op\":\"groupBy\",\"keys\":[\"Region\"],\"aggs\":[{\"col\":\"Revenue\",\"fn\":\"sum\",\"name\":\"Total\"}]},"
                                   "{\"op\":\"sort\",\"col\":\"Total\",\"desc\":true}],\"load\":{\"enabled\":true}}}");
    CHECK(nj_get_bool(j, "ok", false), "query: %s", nj_get_str(j, "error", ""));
    nj_free(j);
    size_t qi = app->book->nsheets - 1;
    /* East: 10*1.5 + 3*12 = 51; North: 7*12 + 6*1.5 = 93; West: 4*1.5 = 6. */
    CHECK(!strcmp(txt(app, qi, "A2"), "North") && num(app, qi, "B2") == 93 && num(app, qi, "B3") == 51 && num(app, qi, "B4") == 6, "grouped result");
    NsJson *tables = nj_get(sheet(app, qi)->meta, "tables");
    CHECK(tables && tables->count == 1, "loaded as a table");
    /* Structured references work against the loaded table. */
    put(app, "F1", "=SUM(Sales[Total])");
    CHECK(num(app, 0, "F1") == 150, "structured ref to query table %g", num(app, 0, "F1"));
    /* Edit the source and refresh. */
    put(app, "C3", "40");
    CHECK(ok(app, "query", "{\"action\":\"refresh\",\"name\":\"Sales\"}"), "refresh");
    /* West units 4 -> 40: revenue 60, now second after North (93). */
    CHECK(!strcmp(txt(app, qi, "A3"), "West") && num(app, qi, "B3") == 60, "refreshed: %s", txt(app, qi, "A3"));
    /* CSV source, unpivot and merge. */
    j = call(app, "query", "{\"action\":\"add\",\"query\":{\"name\":\"Targets\",\"source\":{\"type\":\"csv\",\"text\":\"Region,Q1,Q2\\nEast,5,6\\nWest,7,8\\n\"},"
                           "\"steps\":[{\"op\":\"unpivot\",\"cols\":[\"Q1\",\"Q2\"],\"attribute\":\"Quarter\",\"value\":\"Target\"}]}}");
    CHECK(nj_get_bool(j, "ok", false), "csv query: %s", nj_get_str(j, "error", ""));
    nj_free(j);
    j = call(app, "queryPreview", "{\"query\":{\"source\":{\"type\":\"query\",\"name\":\"Targets\"},"
                                  "\"steps\":[{\"op\":\"merge\",\"query\":\"Sales\",\"left\":\"Region\",\"right\":\"Region\",\"kind\":\"inner\"}]}}");
    NsJson *pv = nj_get(j, "preview");
    CHECK(pv && nj_get_num(pv, "total", 0) == 4 && nj_get(pv, "cols")->count == 5, "merge preview rows %g", nj_get_num(pv, "total", 0));
    nj_free(j);
    ns_app_free(app);
}

static void test_tables_names(void)
{
    NsApp *app = fresh();
    sales(app);
    NsJson *j = call(app, "table", "{\"action\":\"create\",\"rect\":[0,0,7,3]}");
    CHECK(nj_get_bool(j, "ok", false) && !strcmp(nj_get_str(j, "name", ""), "Table1"), "table created");
    nj_free(j);
    put(app, "F1", "=SUM(Table1[Units])");
    CHECK(num(app, 0, "F1") == 33, "structured sum");
    CHECK(ok(app, "table", "{\"action\":\"update\",\"name\":\"Table1\",\"patch\":{\"totals\":true}}"), "totals row");
    CHECK(num(app, 0, "D9") == 1.5 + 1.5 + 12 + 12 + 30 + 30 + 1.5, "totals SUBTOTAL %g", num(app, 0, "D9"));
    CHECK(num(app, 0, "F1") == 33, "totals row excluded from data");
    CHECK(ok(app, "table", "{\"action\":\"update\",\"name\":\"Table1\",\"patch\":{\"name\":\"Sales\"}}"), "rename");
    char *in = ns_cell_input(app->book, sheet(app, 0), 0, 5);
    CHECK(!strcmp(in, "=SUM(Sales[Units])"), "formula follows rename: %s", in);
    free(in);
    /* Renaming a header renames the column. */
    put(app, "C1", "Qty");
    in = ns_cell_input(app->book, sheet(app, 0), 0, 5);
    CHECK(num(app, 0, "F1") == 33 || !strcmp(in, "=SUM(Sales[Units])"), "header rename keeps value");
    free(in);
    put(app, "G1", "=SUM(Sales[Qty])");
    CHECK(num(app, 0, "G1") == 33, "new column name resolves %g", num(app, 0, "G1"));
    CHECK(ok(app, "table", "{\"action\":\"convert\",\"name\":\"Sales\"}"), "convert");
    in = ns_cell_input(app->book, sheet(app, 0), 0, 6);
    CHECK(!strcmp(in, "=SUM($C$2:$C$8)"), "converted to A1: %s", in);
    free(in);
    CHECK(num(app, 0, "G1") == 33, "converted still computes");
    /* Names. */
    CHECK(ok(app, "name", "{\"action\":\"set\",\"name\":\"Rate\",\"formula\":\"=0.5\"}"), "define name");
    put(app, "H1", "=Rate*10");
    CHECK(num(app, 0, "H1") == 5, "name used");
    NsJson *bad = call(app, "name", "{\"action\":\"set\",\"name\":\"A1\",\"formula\":\"1\"}");
    CHECK(!nj_get_bool(bad, "ok", true), "cell-like name rejected");
    nj_free(bad);
    CHECK(ok(app, "name", "{\"action\":\"fromSelection\",\"rect\":[0,0,7,1],\"top\":true}"), "create from selection");
    put(app, "H2", "=COUNTA(Region)");
    CHECK(num(app, 0, "H2") == 7, "name from header %g", num(app, 0, "H2"));
    ns_app_free(app);
}

static void test_rules(void)
{
    NsApp *app = fresh();
    for (int i = 1; i <= 5; i++) {
        char ref[8], v[8];
        snprintf(ref, sizeof ref, "A%d", i);
        snprintf(v, sizeof v, "%d", i * 10);
        put(app, ref, v);
    }
    CHECK(ok(app, "cf", "{\"action\":\"add\",\"ranges\":[[0,0,4,0]],\"rule\":{\"type\":\"cellIs\",\"operator\":\"greaterThan\",\"formula1\":\"25\",\"style\":{\"fill\":\"#FFC7CE\"}}}"), "cf add");
    CHECK(ok(app, "cf", "{\"action\":\"add\",\"ranges\":[[0,0,4,0]],\"rule\":{\"type\":\"colorScale\",\"colors\":[\"#FFFFFF\",\"#000000\"],\"cfvo\":[{\"type\":\"min\"},{\"type\":\"max\"}]}}"), "scale");
    NsJson *j = call(app, "view", "{\"rect\":[0,0,4,0]}");
    NsJson *cf = nj_get(j, "cf");
    CHECK(cf && cf->count == 5, "every cell styled by the scale: %zu", cf ? cf->count : 0);
    /* Row 3 (30) gets both; the scale has priority 1 so its fill wins. */
    NsJson *third = cf ? cf->items[2] : NULL;
    CHECK(third && !strcmp(nj_get_str(nj_at(third, 2), "fill", ""), "#808080"), "midpoint colour %s", third ? nj_get_str(nj_at(third, 2), "fill", "") : "");
    nj_free(j);
    /* Validation stops a bad value and allows a good one. */
    CHECK(ok(app, "validation", "{\"ranges\":[[0,2,9,2]],\"rule\":{\"type\":\"whole\",\"operator\":\"between\",\"formula1\":\"1\",\"formula2\":\"10\",\"error\":\"1 to 10\"}}"), "dv");
    j = call(app, "set", "{\"r\":0,\"c\":2,\"text\":\"11\"}");
    CHECK(!nj_get_bool(j, "ok", true) && !strcmp(nj_get_str(j, "message", ""), "1 to 10"), "validation stops input");
    nj_free(j);
    put(app, "C1", "7");
    CHECK(num(app, 0, "C1") == 7, "valid input accepted");
    CHECK(ok(app, "validation", "{\"ranges\":[[0,3,0,3]],\"rule\":{\"type\":\"list\",\"formula1\":\"\\\"Red,Green, Blue\\\"\"}}"), "list dv");
    j = call(app, "cell", "{\"r\":0,\"c\":3}");
    CHECK(nj_get(j, "list") && nj_get(j, "list")->count == 3 && !strcmp(nj_as_str(nj_get(j, "list")->items[2], ""), "Blue"), "list items");
    nj_free(j);
    j = call(app, "audit", "{\"what\":\"invalid\"}");
    CHECK(nj_get(j, "items") && nj_get(j, "items")->count == 0, "no invalid cells");
    nj_free(j);
    ns_app_free(app);
}

static void test_protection(void)
{
    NsApp *app = fresh();
    put(app, "A1", "1");
    CHECK(ok(app, "format", "{\"ranges\":[[1,0,1,0]],\"patch\":{\"locked\":0}}"), "unlock A2");
    CHECK(ok(app, "protect", "{\"action\":\"sheet\",\"password\":\"s3cret\"}"), "protect");
    NsJson *j = call(app, "set", "{\"r\":0,\"c\":0,\"text\":\"2\"}");
    CHECK(!nj_get_bool(j, "ok", true), "locked cell refused");
    nj_free(j);
    put(app, "A2", "5");
    CHECK(num(app, 0, "A2") == 5, "unlocked cell editable");
    j = call(app, "insertDelete", "{\"what\":\"rows\",\"at\":0}");
    CHECK(!nj_get_bool(j, "ok", true), "insert rows refused");
    nj_free(j);
    j = call(app, "protect", "{\"action\":\"unsheet\",\"password\":\"wrong\"}");
    CHECK(!nj_get_bool(j, "ok", true), "wrong password");
    nj_free(j);
    j = call(app, "sheet", "{}");
    NsJson *p = nj_get(nj_get(j, "meta"), "protection");
    CHECK(p && !nj_get(p, "hashValue") && nj_get_bool(p, "hasPassword", false), "hash not sent to client");
    nj_free(j);
    CHECK(ok(app, "protect", "{\"action\":\"unsheet\",\"password\":\"s3cret\"}"), "unprotect");
    put(app, "A1", "2");
    CHECK(num(app, 0, "A1") == 2, "editable again");
    CHECK(ok(app, "protect", "{\"action\":\"book\",\"password\":\"pw\"}"), "protect structure");
    j = call(app, "sheetOp", "{\"action\":\"add\"}");
    CHECK(!nj_get_bool(j, "ok", true), "add sheet refused");
    nj_free(j);
    CHECK(ok(app, "protect", "{\"action\":\"unbook\",\"password\":\"pw\"}"), "unprotect book");
    /* Protection survives a save/load round trip. */
    CHECK(ok(app, "protect", "{\"action\":\"sheet\",\"password\":\"abc\"}"), "protect again");
    NsBuf out = {0};
    char err[256];
    CHECK(ns_xlsx_write(app->book, &out, err, sizeof err), "write");
    NsBook *b2 = ns_xlsx_read((const uint8_t *)out.data, out.len, err, sizeof err);
    CHECK(b2 && nj_get_bool(nj_get(b2->sheets[0]->meta, "protection"), "enabled", false), "protected after reload");
    CHECK(b2 && ns_protect_check(nj_get(b2->sheets[0]->meta, "protection"), "abc", ""), "password verifies after reload");
    if (b2) ns_book_free(b2);
    nsb_free(&out);
    ns_app_free(app);
}

static void test_sheets_comments_scripts(void)
{
    NsApp *app = fresh();
    put(app, "A1", "3");
    CHECK(ok(app, "sheetOp", "{\"action\":\"add\",\"name\":\"Data\"}"), "add sheet");
    CHECK(app->book->nsheets == 2 && !strcmp(sheet(app, 1)->name, "Data"), "added after active");
    put(app, "A1", "=Sheet1!A1*2");
    CHECK(num(app, 1, "A1") == 6, "cross-sheet");
    CHECK(ok(app, "sheetOp", "{\"action\":\"rename\",\"sheet\":1,\"name\":\"Main Sheet\"}"), "rename");
    char *in = ns_cell_input(app->book, sheet(app, 1), 0, 0);
    CHECK(!strcmp(in, "='Main Sheet'!A1*2"), "reference follows rename: %s", in);
    free(in);
    CHECK(ok(app, "sheetOp", "{\"action\":\"copy\",\"sheet\":%u}", sheet(app, 1)->id), "copy sheet");
    CHECK(app->book->nsheets == 3 && num(app, 2, "A1") == 6, "copied sheet computes");
    NsJson *j = call(app, "sheetOp", "{\"action\":\"rename\",\"sheet\":%u,\"name\":\"Main Sheet\"}", sheet(app, 2)->id);
    CHECK(!nj_get_bool(j, "ok", true), "duplicate name refused");
    nj_free(j);
    /* Threaded comment with a mention, reply, resolve. */
    CHECK(ok(app, "comment", "{\"action\":\"add\",\"sheet\":1,\"r\":0,\"c\":0,\"text\":\"Check this @Sam\"}"), "comment");
    NsJson *cm = nj_get(sheet(app, 0)->meta, "comments");
    CHECK(cm && cm->count == 1, "stored");
    const char *cid = nj_get_str(cm->items[0], "id", "");
    char idc[32];
    snprintf(idc, sizeof idc, "%s", cid);
    CHECK(!strcmp(nj_as_str(nj_at(nj_get(nj_at(nj_get(cm->items[0], "thread"), 0), "mentions"), 0), ""), "Sam"), "mention parsed");
    CHECK(ok(app, "comment", "{\"action\":\"reply\",\"sheet\":1,\"id\":\"%s\",\"text\":\"Done\"}", idc), "reply");
    CHECK(ok(app, "comment", "{\"action\":\"resolve\",\"sheet\":1,\"id\":\"%s\"}", idc), "resolve");
    CHECK(nj_get_bool(nj_get(sheet(app, 0)->meta, "comments")->items[0], "resolved", false), "resolved");
    CHECK(ok(app, "note", "{\"sheet\":1,\"r\":1,\"c\":0,\"text\":\"plain note\"}"), "note");
    /* Record a macro, then replay it. */
    CHECK(ok(app, "script", "{\"action\":\"record\",\"name\":\"Bold\"}"), "record");
    CHECK(ok(app, "format", "{\"sheet\":1,\"ranges\":[[0,0,0,0]],\"patch\":{\"b\":1}}"), "recorded step");
    CHECK(ok(app, "script", "{\"action\":\"stop\"}"), "stop");
    CHECK(ok(app, "format", "{\"sheet\":1,\"ranges\":[[0,0,0,0]],\"patch\":{\"b\":0}}"), "unbold");
    CHECK(ok(app, "script", "{\"action\":\"run\",\"name\":\"Bold\"}"), "run macro");
    CHECK(ns_style_get(app->book, ns_cell_style(sheet(app, 0), 0, 0))->bold, "macro applied bold");
    CHECK(ok(app, "undo", "{}"), "undo macro as one step");
    CHECK(!ns_style_get(app->book, ns_cell_style(sheet(app, 0), 0, 0))->bold, "macro undone");
    ns_app_free(app);
}

static void test_find_flash_misc(void)
{
    NsApp *app = fresh();
    put(app, "A1", "Ada Lovelace");
    put(app, "A2", "Alan Turing");
    put(app, "A3", "Grace Hopper");
    put(app, "B1", "Lovelace, A.");
    NsJson *j = call(app, "flashFill", "{\"r\":0,\"c\":1}");
    CHECK(nj_get_bool(j, "ok", false) && nj_get_num(j, "filled", 0) == 2, "flash fill: %s", nj_get_str(j, "error", ""));
    nj_free(j);
    CHECK(!strcmp(txt(app, 0, "B2"), "Turing, A."), "flash fill pattern: %s", g_text);
    CHECK(!strcmp(txt(app, 0, "B3"), "Hopper, G."), "flash fill pattern 2: %s", g_text);
    j = call(app, "find", "{\"query\":\"*ing*\"}");
    CHECK(nj_get(j, "matches") && nj_get(j, "matches")->count == 2, "wildcard find");
    nj_free(j);
    put(app, "C1", "=1/0");
    j = call(app, "audit", "{\"what\":\"errors\"}");
    CHECK(nj_get(j, "items") && nj_get(j, "items")->count == 1, "error check");
    nj_free(j);
    put(app, "D1", "=SUM(1,2)*3");
    j = call(app, "audit", "{\"what\":\"evaluate\",\"r\":0,\"c\":3}");
    NsJson *steps = nj_get(j, "steps");
    CHECK(steps && steps->count == 3 && !strcmp(nj_as_str(steps->items[1], ""), "=3*3"), "evaluate steps: %s", steps && steps->count > 1 ? nj_as_str(steps->items[1], "") : "");
    nj_free(j);
    j = call(app, "stats", "{\"ranges\":[[0,0,3,3]]}");
    CHECK(nj_get_num(j, "count", 0) == 8 && nj_get_num(j, "sum", 0) == 9, "status bar stats count=%g sum=%g", nj_get_num(j, "count", 0), nj_get_num(j, "sum", 0));
    nj_free(j);
    /* Text to columns. */
    put(app, "F1", "a;b;3");
    CHECK(ok(app, "textToColumns", "{\"rect\":[0,5,0,5],\"delimiters\":\";\"}"), "text to columns");
    CHECK(!strcmp(txt(app, 0, "G1"), "b") && num(app, 0, "H1") == 3, "split");
    /* AutoSum suggestion. */
    put(app, "J1", "1");
    put(app, "J2", "2");
    j = call(app, "autoSum", "{\"rect\":[2,9,2,9]}");
    CHECK(!strcmp(nj_get_str(j, "formula", ""), "=SUM(J1:J2)"), "autosum suggestion %s", nj_get_str(j, "formula", ""));
    nj_free(j);
    /* Subtotals insert rows with SUBTOTAL formulas and outline levels. */
    NsApp *s2 = fresh();
    sales(s2);
    CHECK(ok(s2, "sort", "{\"rect\":[0,0,7,3],\"header\":true,\"keys\":[{\"col\":0}]}"), "sort for subtotal");
    CHECK(ok(s2, "subtotal", "{\"rect\":[0,0,7,3],\"groupCol\":0,\"fn\":9,\"cols\":[2]}"), "subtotal");
    CHECK(!strcmp(txt(s2, 0, "A5"), "East Total") && num(s2, 0, "C5") == 14, "group subtotal: %s", txt(s2, 0, "A5"));
    CHECK(!strcmp(txt(s2, 0, "A12"), "Grand Total") && num(s2, 0, "C12") == 33, "grand total excludes subtotals %g", num(s2, 0, "C12"));
    ns_app_free(s2);
    ns_app_free(app);
}

/* Known-answer tests: SHA-512 vectors from FIPS 180-4, protection hashes
 * computed independently from the ECMA-376 algorithm description, so files
 * protected by other programs open with the right password. */
static void test_crypto(void)
{
    static const struct { const char *msg, *hex; } sha[] = {
        {"", "cf83e1357eefb8bdf1542850d66d8007d620e4050b5715dc83f4a921d36ce9ce47d0d13c5d85f2b0ff8318d2877eec2f63b931bd47417a81a538327af927da3e"},
        {"abc", "ddaf35a193617abacc417349ae20413112e6fa4e89a97ea20a9eeee64b55d39a2192992a274fc1a836ba3c23a3feebbd454d4423643ce80e2a9ac94fa54ca49f"},
        {"abcdefghbcdefghicdefghijdefghijkefghijklfghijklmghijklmnhijklmnoijklmnopjklmnopqklmnopqrlmnopqrsmnopqrstnopqrstu",
         "8e959b75dae313da8cf4f72814fc143f8f7779c6eb9f7fa17299aeadb6889018501d289e4900f7e4331b99dec4b5433ac7d329eeb6dd26545e96e55b874be909"},
    };
    for (size_t i = 0; i < NS_COUNT(sha); i++) {
        uint8_t d[64];
        char hex[129];
        ns_sha512(sha[i].msg, strlen(sha[i].msg), d);
        ns_hex(d, sizeof d, hex);
        CHECK(!strcmp(hex, sha[i].hex), "SHA-512(\"%.10s\") = %s", sha[i].msg, hex);
    }

    NsBuf b = {0};
    ns_base64((const uint8_t *)"\x00\x01\x02\x03\x04\x05\x06\x07\x08\x09\x0a\x0b\x0c\x0d\x0e\x0f", 16, &b);
    CHECK(!strcmp(nsb_cstr(&b), "AAECAwQFBgcICQoLDA0ODw=="), "base64 %s", nsb_cstr(&b));
    NsBuf back = {0};
    CHECK(ns_base64_decode(b.data, b.len, &back) && back.len == 16 && back.data[15] == 15, "base64 decode");
    CHECK(!ns_base64_decode("A*==", 4, &back), "base64 rejects invalid characters");
    nsb_free(&b);
    nsb_free(&back);

    char err[128];
    const char *j1 = "{\"algorithmName\":\"SHA-512\",\"saltValue\":\"AAECAwQFBgcICQoLDA0ODw==\",\"spinCount\":\"100000\","
        "\"hashValue\":\"M5SOVnbQG4SHyBnRVAYzAx8mPtxyyzMuWxcMv7tkyFO3MBXX9OJjklwPglNHdoHVkKPm4MPfUblqHmAsXfF5HA==\"}";
    NsJson *p = nj_parse(j1, strlen(j1), err, sizeof err);
    CHECK(p && ns_protect_check(p, "secret", ""), "ECMA-376 SHA-512 hash of \"secret\" accepted");
    CHECK(p && !ns_protect_check(p, "Secret", ""), "wrong password rejected");
    nj_free(p);
    const char *j2 = "{\"workbookAlgorithmName\":\"SHA-512\",\"workbookSaltValue\":\"AAECAwQFBgcICQoLDA0ODw==\",\"workbookSpinCount\":\"10\","
        "\"workbookHashValue\":\"/Iw/5qO9pfhn6NnWj0QHKXrEp0/GW8HX+hNDo1KEx1TYBlLxjIxmLO60tnTFNHfN0x4lxhAtgBiTA9PQZsqwuA==\"}";
    p = nj_parse(j2, strlen(j2), err, sizeof err);
    CHECK(p && ns_protect_check(p, "P\xc3\xa4ssw\xc3\xb6rd", "workbook"), "non-ASCII password hashed as UTF-16LE");
    nj_free(p);

    static const struct { const char *pw, *hash; } legacy[] = {{"password", "83AF"}, {"secret", "DAA7"}, {"abcdefghijklmno", "C6BC"}, {"a", "CE88"}};
    for (size_t i = 0; i < NS_COUNT(legacy); i++) {
        char json[64];
        snprintf(json, sizeof json, "{\"password\":\"%s\"}", legacy[i].hash);
        p = nj_parse(json, strlen(json), err, sizeof err);
        CHECK(p && ns_protect_check(p, legacy[i].pw, ""), "legacy hash of \"%s\" is %s", legacy[i].pw, legacy[i].hash);
        CHECK(p && !ns_protect_check(p, "wrong", ""), "legacy hash rejects a wrong password");
        nj_free(p);
    }

    p = nj_obj();
    ns_protect_set(p, "round trip", "");
    CHECK(ns_protect_check(p, "round trip", "") && !ns_protect_check(p, "round trip ", ""), "set/check round trip");
    CHECK(strlen(nj_get_str(p, "saltValue", "")) == 24, "16-byte salt stored");
    nj_free(p);
}

int main(void)
{
    ns_random_seed_os();
    test_crypto();
    test_edit_undo();
    test_format_merge();
    test_structure_paste_fill();
    test_sort_filter();
    test_pivot();
    test_whatif();
    test_analysis_tools();
    test_query();
    test_tables_names();
    test_rules();
    test_protection();
    test_sheets_comments_scripts();
    test_find_flash_misc();
    printf("app: %d passed, %d failed\n", g_pass, g_fail);
    return g_fail ? 1 : 0;
}
