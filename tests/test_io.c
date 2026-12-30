/* DEFLATE, ZIP, XML, CSV, atomic file and XLSX round-trip tests, plus malformed-input checks. */
#ifndef _WIN32
#define _POSIX_C_SOURCE 200809L
#include <sys/stat.h>
#include <unistd.h>
#endif
#include "ns_io.h"

static int g_fail, g_pass;

#define CHECK(cond)                                                              \
    do {                                                                         \
        if (cond) g_pass++;                                                      \
        else { g_fail++; printf("%s:%d: CHECK failed: %s\n", __FILE__, __LINE__, #cond); } \
    } while (0)

static void deflate_roundtrip(const uint8_t *data, size_t len)
{
    NsBuf comp = {0}, back = {0};
    ns_deflate(data, len, &comp);
    char err[100];
    bool ok = ns_inflate((const uint8_t *)comp.data, comp.len, &back, len + 1, err, sizeof err);
    CHECK(ok);
    CHECK(back.len == len && (len == 0 || memcmp(back.data, data, len) == 0));
    nsb_free(&comp);
    nsb_free(&back);
}

static void test_deflate(void)
{
    deflate_roundtrip((const uint8_t *)"", 0);
    deflate_roundtrip((const uint8_t *)"a", 1);
    const char *text = "<row r=\"1\"><c r=\"A1\"><v>1</v></c></row><row r=\"2\"><c r=\"A2\"><v>2</v></c></row>";
    deflate_roundtrip((const uint8_t *)text, strlen(text));
    size_t n = 300000;
    uint8_t *buf = malloc(n);
    for (size_t i = 0; i < n; i++) buf[i] = 'x';
    deflate_roundtrip(buf, n); /* long overlapping matches */
    ns_random_seed_os();
    for (size_t i = 0; i < n; i++) buf[i] = (uint8_t)ns_random_u64();
    deflate_roundtrip(buf, n); /* incompressible */
    for (size_t i = 0; i < n; i++) buf[i] = (uint8_t)("abcabdabe"[i % 9] + (i / 5000) % 3);
    deflate_roundtrip(buf, n);

    /* The size limit is enforced. */
    NsBuf comp = {0}, back = {0};
    ns_deflate(buf, n, &comp);
    char err[100];
    CHECK(!ns_inflate((const uint8_t *)comp.data, comp.len, &back, n - 1, err, sizeof err));
    /* Truncated and corrupted streams fail cleanly. */
    nsb_clear(&back);
    CHECK(!ns_inflate((const uint8_t *)comp.data, comp.len / 2, &back, n, err, sizeof err));
    for (int trial = 0; trial < 200; trial++) {
        NsBuf c = {0};
        nsb_put(&c, comp.data, comp.len);
        c.data[ns_random_u64() % c.len] ^= (char)(1 + ns_random_u64() % 255);
        nsb_clear(&back);
        ns_inflate((const uint8_t *)c.data, c.len, &back, n * 2, err, sizeof err);
        nsb_free(&c);
    }
    nsb_free(&comp);
    nsb_free(&back);
    free(buf);
}

static void test_csv(void)
{
    const char *csv = "name,qty,when\r\n\"Smith, J\",3,2024-01-15\n\"say \"\"hi\"\"\",=1+1,\"multi\nline\"\n";
    CHECK(ns_csv_detect(csv, strlen(csv)) == ',');
    CHECK(ns_csv_detect("a;b;c\n1;2;3\n", 12) == ';');
    CHECK(ns_csv_detect("a\tb\n1\t2\n", 8) == '\t');
    NsBook *b = ns_book_new();
    NsSheet *s = b->sheets[0];
    size_t rows, cols;
    char err[200];
    CHECK(ns_csv_import(b, s, csv, strlen(csv), ',', 0, 0, false, &rows, &cols, err, sizeof err));
    CHECK(rows == 3 && cols == 3);
    NsValue v = ns_sheet_value(s, 1, 0);
    CHECK(v.t == NV_STR && !strcmp(v.s->s, "Smith, J"));
    v = ns_sheet_value(s, 1, 1);
    CHECK(v.t == NV_NUM && v.n == 3);
    v = ns_sheet_value(s, 1, 2);
    CHECK(v.t == NV_NUM && v.n == 45306);
    v = ns_sheet_value(s, 2, 0);
    CHECK(v.t == NV_STR && !strcmp(v.s->s, "say \"hi\""));
    /* Formulas in data files stay text. */
    v = ns_sheet_value(s, 2, 1);
    CHECK(v.t == NV_STR && !strcmp(v.s->s, "=1+1"));
    v = ns_sheet_value(s, 2, 2);
    CHECK(v.t == NV_STR && !strcmp(v.s->s, "multi\nline"));
    size_t len;
    char *out = ns_csv_export(b, s, ',', &len);
    CHECK(strstr(out, "\"Smith, J\",3,2024-01-15\r\n") != NULL);
    CHECK(strstr(out, "\"'=1+1\"") != NULL); /* formula injection neutralised */
    CHECK(strstr(out, "\"multi\nline\"") != NULL);
    free(out);
    NsJson *rows_json = ns_csv_parse("a,b\n1,2\n", 8, ',', 10);
    CHECK(rows_json->count == 2 && rows_json->items[1]->count == 2);
    nj_free(rows_json);
    ns_book_free(b);
}

static void set(NsBook *b, NsSheet *s, const char *ref, const char *input)
{
    uint32_t r, c;
    ns_parse_cell_ref(ref, strlen(ref), &r, &c);
    char err[200];
    if (!ns_set_input(b, s, r, c, input, strlen(input), true, err, sizeof err)) { printf("set %s: %s\n", ref, err); g_fail++; }
}

static bool input_is(NsBook *b, NsSheet *s, const char *ref, const char *want)
{
    uint32_t r, c;
    ns_parse_cell_ref(ref, strlen(ref), &r, &c);
    char *got = ns_cell_input(b, s, r, c);
    bool ok = strcmp(got, want) == 0;
    if (!ok) printf("  %s: got '%s' want '%s'\n", ref, got, want);
    free(got);
    return ok;
}

static bool display_is(NsBook *b, NsSheet *s, const char *ref, const char *want)
{
    uint32_t r, c;
    ns_parse_cell_ref(ref, strlen(ref), &r, &c);
    ns_recalc(b, true);
    char *got = ns_cell_display(b, s, r, c, NULL);
    bool ok = strcmp(got, want) == 0;
    if (!ok) printf("  %s: got '%s' want '%s'\n", ref, got, want);
    free(got);
    return ok;
}

static void test_xlsx_roundtrip(const char *save_path)
{
    NsBook *b = ns_book_new();
    NsSheet *s = b->sheets[0];
    NsSheet *d = ns_book_add_sheet(b, "Data Set", -1);
    set(b, s, "A1", "Item");
    set(b, s, "B1", "Amount");
    set(b, s, "A2", "Rent");
    set(b, s, "B2", "1200.5");
    set(b, s, "A3", "Food");
    set(b, s, "B3", "310");
    set(b, s, "B4", "=SUM(B2:B3)");
    set(b, s, "C1", "=SEQUENCE(3)");
    set(b, s, "D1", "=XLOOKUP(\"Food\",A2:A3,B2:B3)");
    set(b, s, "D2", "=LET(x,2,LAMBDA(y,x*y)(21))");
    set(b, s, "D3", "='Data Set'!A1&\"!\"");
    set(b, s, "D4", "=SUM(C1#)");
    set(b, s, "E1", "15%");
    set(b, s, "E2", "2024-02-29");
    set(b, s, "E3", "TRUE");
    set(b, s, "E4", "#N/A");
    set(b, s, "E5", "  spaced  ");
    set(b, d, "A1", "<tag> & \"quote\"");
    char err[200];
    ns_name_set(b, "Total", 0, "Sheet1!$B$4", "grand total", err, sizeof err);
    set(b, s, "F1", "=Total*2");
    NsStyle st;
    ns_style_default(&st);
    st.bold = 1;
    st.fill = 0xFFEE00;
    st.halign = NS_HA_CENTER;
    st.border[NS_BD_BOTTOM].style = 6;
    st.border[NS_BD_BOTTOM].color = 0x112233;
    st.numfmt = ns_numfmt_intern(b, "#,##0.00");
    ns_set_cell_style(s, 1, 1, ns_style_intern(b, &st));
    ns_col_dim(s, 0, true)->size = 120;
    ns_row_dim(s, 2, true)->size = 30;
    ns_row_dim(s, 5, true)->hidden = 1;
    ns_merge_add(s, (NsRect){7, 0, 8, 2}, err, sizeof err);
    NsJson *note = nj_obj();
    nj_set(note, "ref", nj_str("A2"));
    nj_set(note, "text", nj_str("monthly"));
    nj_set(note, "author", nj_str("Ana"));
    nj_push(nj_ensure_arr(s->meta, "notes"), note);
    NsJson *view = nj_obj();
    NsJson *fz = nj_obj();
    nj_set(fz, "rows", nj_num(1));
    nj_set(fz, "cols", nj_num(0));
    nj_set(view, "freeze", fz);
    nj_set(view, "gridlines", nj_bool(false));
    nj_set(s->meta, "view", view);
    NsJson *dv = nj_obj();
    nj_set(dv, "sqref", nj_str("A2:A3"));
    nj_set(dv, "type", nj_str("list"));
    nj_set(dv, "formula1", nj_str("\"Rent,Food,Other\""));
    nj_push(nj_ensure_arr(s->meta, "validations"), dv);
    NsJson *cf = nj_obj();
    nj_set(cf, "sqref", nj_str("B2:B3"));
    nj_set(cf, "type", nj_str("cellIs"));
    nj_set(cf, "operator", nj_str("greaterThan"));
    nj_set(cf, "formula1", nj_str("1000"));
    NsJson *cfs = nj_obj();
    nj_set(cfs, "fill", nj_str("#FFC7CE"));
    nj_set(cf, "style", cfs);
    nj_push(nj_ensure_arr(s->meta, "cf"), cf);
    NsJson *obj = nj_obj();
    nj_set(obj, "type", nj_str("chart"));
    nj_set(obj, "valuesRef", nj_str("Sheet1!B2:B3"));
    nj_push(nj_ensure_arr(s->meta, "objects"), obj);

    NsBuf out = {0};
    CHECK(ns_xlsx_write(b, &out, err, sizeof err));
    if (save_path) ns_write_file_atomic(save_path, out.data, out.len);
    NsBook *r = ns_xlsx_read((const uint8_t *)out.data, out.len, err, sizeof err);
    if (!r) printf("read failed: %s\n", err);
    CHECK(r != NULL);
    if (r) {
        CHECK(r->nsheets == 2);
        NsSheet *rs = r->sheets[0], *rd = r->sheets[1];
        CHECK(!strcmp(rd->name, "Data Set"));
        CHECK(input_is(r, rs, "B4", "=SUM(B2:B3)"));
        CHECK(display_is(r, rs, "B4", "1510.5"));
        CHECK(input_is(r, rs, "C1", "=SEQUENCE(3)"));
        CHECK(display_is(r, rs, "C3", "3"));
        CHECK(input_is(r, rs, "D1", "=XLOOKUP(\"Food\",A2:A3,B2:B3)"));
        CHECK(display_is(r, rs, "D1", "310"));
        CHECK(input_is(r, rs, "D2", "=LET(x,2,LAMBDA(y,x*y)(21))"));
        CHECK(display_is(r, rs, "D2", "42"));
        CHECK(display_is(r, rs, "D3", "<tag> & \"quote\"!"));
        CHECK(input_is(r, rs, "D4", "=SUM(C1#)"));
        CHECK(display_is(r, rs, "D4", "6"));
        CHECK(display_is(r, rs, "E1", "15%"));
        CHECK(display_is(r, rs, "E2", "2024-02-29"));
        CHECK(display_is(r, rs, "E3", "TRUE"));
        CHECK(display_is(r, rs, "E4", "#N/A"));
        CHECK(display_is(r, rs, "E5", "  spaced  "));
        CHECK(display_is(r, rs, "F1", "3021"));
        CHECK(display_is(r, rs, "B2", "1,200.50"));
        const NsStyle *rst = ns_style_get(r, ns_cell_style(rs, 1, 1));
        CHECK(rst->bold && rst->fill == 0xFFEE00 && rst->halign == NS_HA_CENTER);
        CHECK(rst->border[NS_BD_BOTTOM].style == 6 && rst->border[NS_BD_BOTTOM].color == 0x112233);
        CHECK(fabs(ns_col_width(rs, 0) - 120) <= 1);
        CHECK(fabs(ns_row_height(rs, 2) - 30) < 0.01);
        CHECK(!ns_row_visible(rs, 5));
        CHECK(rs->nmerges == 1);
        NsName *nm = ns_name_find(r, "Total", 5, 0);
        CHECK(nm && !strcmp(nm->formula, "Sheet1!$B$4"));
        NsJson *notes = nj_get(rs->meta, "notes");
        CHECK(notes && notes->count == 1 && !strcmp(nj_get_str(notes->items[0], "text", ""), "monthly"));
        NsJson *v = nj_get(rs->meta, "view");
        CHECK(nj_get_int(nj_get(v, "freeze"), "rows", 0) == 1 && !nj_get_bool(v, "gridlines", true));
        NsJson *vals = nj_get(rs->meta, "validations");
        CHECK(vals && vals->count == 1);
        NsJson *cfr = nj_get(rs->meta, "cf");
        CHECK(cfr && cfr->count == 1 && !strcmp(nj_get_str(nj_get(cfr->items[0], "style"), "fill", ""), "#FFC7CE"));
        NsJson *objs = nj_get(rs->meta, "objects");
        CHECK(objs && objs->count == 1);
        ns_book_free(r);
    }
    /* Malformed archives never crash and report an error. */
    for (int trial = 0; trial < 300; trial++) {
        NsBuf c = {0};
        nsb_put(&c, out.data, out.len);
        int flips = 1 + (int)(ns_random_u64() % 8);
        for (int k = 0; k < flips; k++) c.data[ns_random_u64() % c.len] ^= (char)(1 + ns_random_u64() % 255);
        NsBook *x = ns_xlsx_read((const uint8_t *)c.data, c.len, err, sizeof err);
        ns_book_free(x);
        nsb_free(&c);
    }
    CHECK(ns_xlsx_read((const uint8_t *)"PK\x05\x06", 4, err, sizeof err) == NULL);
    CHECK(ns_xlsx_read((const uint8_t *)"hello world, not a zip file at all", 34, err, sizeof err) == NULL);
    nsb_free(&out);
    ns_book_free(b);
}

static void test_xml_and_files(void)
{
    /* Valid numeric entities decode; malformed/NUL/illegal XML 1.0 controls do not inject NUL. */
    const char *xml = "<r>&#65;&#x42;&#0;&#x;&#;&#1114112;&#55296;&#x1F600;</r>";
    NsXml x;
    ns_xml_init(&x, xml, strlen(xml));
    CHECK(ns_xml_next(&x) == NX_START && ns_xml_is(&x, "r"));
    CHECK(ns_xml_next(&x) == NX_TEXT);
    CHECK(memchr(x.text.data, '\0', x.text.len) == NULL);
    CHECK(ns_utf8_valid(x.text.data, x.text.len));
    CHECK(x.text.len >= 2 && x.text.data[0] == 'A' && x.text.data[1] == 'B');
    CHECK(strstr(x.text.data, "&#0;") != NULL);
    CHECK(strstr(x.text.data, "&#x;") != NULL);
    CHECK(strstr(x.text.data, "&#;") != NULL);
    CHECK(strstr(x.text.data, "\xF0\x9F\x98\x80") != NULL);
    CHECK(ns_xml_next(&x) == NX_END);
    ns_xml_free(&x);

    /* DOCTYPE is rejected (no XXE). */
    const char *xxe = "<!DOCTYPE foo [<!ENTITY x SYSTEM \"file:///etc/passwd\">]><r>&x;</r>";
    ns_xml_init(&x, xxe, strlen(xxe));
    CHECK(ns_xml_next(&x) == NX_ERROR);
    ns_xml_free(&x);

    /* Truncated ZIP central directory extra field is rejected cleanly. */
    NsZipWriter zw = {0};
    ns_zip_add(&zw, "a.txt", "hi", 2);
    NsBuf zip = {0};
    ns_zip_finish(&zw, &zip);
    /* Archive comment containing forged EOCD bytes still opens cleanly. */
    {
        NsBuf zc = {0};
        nsb_put(&zc, zip.data, zip.len);
        const char fake_comment[] = "note PK\x05\x06 trailing comment";
        size_t clen = sizeof(fake_comment) - 1;
        zc.data[zc.len - 2] = (char)(clen & 0xFF);
        zc.data[zc.len - 1] = (char)((clen >> 8) & 0xFF);
        nsb_put(&zc, fake_comment, clen);
        NsZipReader zr;
        char err[128];
        CHECK(ns_zip_open(&zr, (const uint8_t *)zc.data, zc.len, err, sizeof err));
        NsBuf item = {0};
        CHECK(ns_zip_read(&zr, "a.txt", &item, err, sizeof err) && item.len == 2 && memcmp(item.data, "hi", 2) == 0);
        nsb_free(&item);
        ns_zip_close(&zr);
        nsb_free(&zc);
    }
    /* Stored ZIP entry with csize != usize is rejected. */
    {
        NsBuf zm = {0};
        nsb_put(&zm, zip.data, zip.len);
        size_t cdp = 0;
        for (size_t i = 0; i + 4 <= zm.len; i++) if (!memcmp(zm.data + i, "PK\x01\x02", 4)) { cdp = i; break; }
        CHECK(cdp > 0);
        if (cdp > 0) {
            zm.data[cdp + 24] = 9; /* usize = 9 != csize = 2 */
            NsZipReader zr;
            char err[128];
            CHECK(ns_zip_open(&zr, (const uint8_t *)zm.data, zm.len, err, sizeof err));
            NsBuf item = {0};
            CHECK(!ns_zip_read(&zr, "a.txt", &item, err, sizeof err));
            nsb_free(&item);
            ns_zip_close(&zr);
        }
        nsb_free(&zm);
    }
    /* Inflate extra-field length in the single central-directory entry past cd_size. */
    size_t cd_pos = 0;
    for (size_t i = 0; i + 4 <= zip.len; i++) {
        if (!memcmp(zip.data + i, "PK\x01\x02", 4)) { cd_pos = i; break; }
    }
    CHECK(cd_pos > 0);
    if (cd_pos > 0) {
        zip.data[cd_pos + 30] = (char)0xFF;
        zip.data[cd_pos + 31] = (char)0x0F;
        NsZipReader zr;
        char err[128];
        CHECK(!ns_zip_open(&zr, (const uint8_t *)zip.data, zip.len, err, sizeof err));
    }
    nsb_free(&zip);

    /* JSON parser rejects embedded NUL inside numbers. */
    {
        const char bad_json[] = "{\"a\":1\0garbage}";
        char jerr[128];
        NsJson *j = nj_parse(bad_json, sizeof(bad_json) - 1, jerr, sizeof jerr);
        CHECK(j == NULL);
        nj_free(j);
    }

    /* Crafted XLSX with malformed styles (out-of-range/negative ids, stray elements) loads safely. */
    {
        NsZipWriter xw = {0};
        const char *rels = "<?xml version=\"1.0\"?><Relationships xmlns=\"http://schemas.openxmlformats.org/package/2006/relationships\">"
                           "<Relationship Id=\"rId1\" Type=\"http://schemas.openxmlformats.org/officeDocument/2006/relationships/officeDocument\" Target=\"xl/workbook.xml\"/></Relationships>";
        const char *wb = "<?xml version=\"1.0\"?><workbook xmlns=\"http://schemas.openxmlformats.org/spreadsheetml/2006/main\" xmlns:r=\"http://schemas.openxmlformats.org/officeDocument/2006/relationships\">"
                         "<sheets><sheet name=\"S1\" sheetId=\"1\" r:id=\"rId1\"/></sheets></workbook>";
        const char *wbrels = "<?xml version=\"1.0\"?><Relationships xmlns=\"http://schemas.openxmlformats.org/package/2006/relationships\">"
                             "<Relationship Id=\"rId1\" Type=\"http://schemas.openxmlformats.org/officeDocument/2006/relationships/worksheet\" Target=\"worksheets/sheet1.xml\"/>"
                             "<Relationship Id=\"rId2\" Type=\"http://schemas.openxmlformats.org/officeDocument/2006/relationships/styles\" Target=\"styles.xml\"/></Relationships>";
        const char *styles = "<?xml version=\"1.0\"?><styleSheet xmlns=\"http://schemas.openxmlformats.org/spreadsheetml/2006/main\">"
                             "<fills><stop/><color rgb=\"FF112233\"/></fills>"
                             "<borders><diagonal style=\"thin\"/></borders>"
                             "<cellXfs><xf fontId=\"-1\" fillId=\"99\" borderId=\"-5\"/></cellXfs></styleSheet>";
        const char *sheet = "<?xml version=\"1.0\"?><worksheet xmlns=\"http://schemas.openxmlformats.org/spreadsheetml/2006/main\">"
                            "<sheetData><row r=\"1\"><c r=\"A1\" s=\"0\"><v>42</v></c></row></sheetData></worksheet>";
        ns_zip_add(&xw, "_rels/.rels", rels, strlen(rels));
        ns_zip_add(&xw, "xl/workbook.xml", wb, strlen(wb));
        ns_zip_add(&xw, "xl/_rels/workbook.xml.rels", wbrels, strlen(wbrels));
        ns_zip_add(&xw, "xl/styles.xml", styles, strlen(styles));
        ns_zip_add(&xw, "xl/worksheets/sheet1.xml", sheet, strlen(sheet));
        NsBuf xbuf = {0};
        ns_zip_finish(&xw, &xbuf);
        char err[256];
        NsBook *xb = ns_xlsx_read((const uint8_t *)xbuf.data, xbuf.len, err, sizeof err);
        CHECK(xb != NULL && xb->nsheets == 1);
        if (xb) {
            NsValue v = ns_sheet_value(xb->sheets[0], 0, 0);
            CHECK(v.t == NV_NUM && v.n == 42);
            ns_book_free(xb);
        }
        nsb_free(&xbuf);
    }

#ifndef _WIN32
    /* Private atomic write creates a 0600 file and round-trips exact bytes. */
    char path[128];
    unsigned char rnd[4] = {0};
    ns_os_random_bytes(rnd, sizeof rnd);
    snprintf(path, sizeof path, "/tmp/ns-io-priv-%02x%02x%02x%02x.bin", rnd[0], rnd[1], rnd[2], rnd[3]);
    CHECK(ns_write_file_atomic_private(path, "secret-data", 11));
    struct stat st;
    CHECK(stat(path, &st) == 0 && (st.st_mode & 0777) == 0600);
    size_t rlen = 0;
    char *back = ns_read_file(path, &rlen);
    CHECK(back != NULL && rlen == 11 && memcmp(back, "secret-data", 11) == 0);
    free(back);
    unlink(path);
#endif
}

int main(int argc, char **argv)
{
    test_deflate();
    test_csv();
    test_xml_and_files();
    test_xlsx_roundtrip(argc > 1 ? argv[1] : NULL);
    printf("io: %d passed, %d failed\n", g_pass, g_fail);
    return g_fail ? 1 : 0;
}
