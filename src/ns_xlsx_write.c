/* XLSX (SpreadsheetML, ECMA-376) export. */
#include "ns_io.h"

#define NS_MAIN "http://schemas.openxmlformats.org/spreadsheetml/2006/main"
#define NS_REL "http://schemas.openxmlformats.org/officeDocument/2006/relationships"
#define NS_PKG_REL "http://schemas.openxmlformats.org/package/2006/relationships"
#define REL_BASE "http://schemas.openxmlformats.org/officeDocument/2006/relationships/"
#define CT_BASE "application/vnd.openxmlformats-officedocument.spreadsheetml."
#define XML_HEAD "<?xml version=\"1.0\" encoding=\"UTF-8\" standalone=\"yes\"?>\n"

/* ---- shared strings ---- */

typedef struct {
    char   **strs;
    uint32_t *lens;
    size_t   n, cap, lcap;
    int64_t *table;
    size_t   tsize;
} Sst;

static uint32_t sst_add(Sst *t, const char *s, uint32_t len)
{
    if (!t->table || t->n * 2 >= t->tsize) {
        size_t ns = t->tsize ? t->tsize * 2 : 1024;
        int64_t *nt = ns_alloc(sizeof(int64_t) * ns);
        for (size_t i = 0; i < ns; i++) nt[i] = -1;
        for (size_t i = 0; i < t->n; i++) {
            size_t h = (size_t)ns_hash_bytes(t->strs[i], t->lens[i]) & (ns - 1);
            while (nt[h] >= 0) h = (h + 1) & (ns - 1);
            nt[h] = (int64_t)i;
        }
        free(t->table);
        t->table = nt;
        t->tsize = ns;
    }
    size_t h = (size_t)ns_hash_bytes(s, len) & (t->tsize - 1);
    while (t->table[h] >= 0) {
        size_t i = (size_t)t->table[h];
        if (t->lens[i] == len && memcmp(t->strs[i], s, len) == 0) return (uint32_t)i;
        h = (h + 1) & (t->tsize - 1);
    }
    char *copy = ns_strndup(s, len);
    size_t n2 = t->n;
    NS_PUSH(t->strs, t->n, t->cap, copy);
    NS_PUSH(t->lens, n2, t->lcap, len);
    t->table[h] = (int64_t)(t->n - 1);
    return (uint32_t)(t->n - 1);
}

static void sst_free(Sst *t)
{
    for (size_t i = 0; i < t->n; i++) free(t->strs[i]);
    free(t->strs);
    free(t->lens);
    free(t->table);
}

/* ---- helpers ---- */

static void esc(NsBuf *b, const char *s) { ns_xml_escape(b, s, strlen(s), true); }

static void put_num(NsBuf *b, double v)
{
    char tmp[40];
    snprintf(tmp, sizeof tmp, "%.15g", v);
    if (strtod(tmp, NULL) != v) snprintf(tmp, sizeof tmp, "%.17g", v);
    nsb_puts(b, tmp);
}

static void put_ref(NsBuf *b, uint32_t r, uint32_t c)
{
    char cn[8];
    ns_col_name(c, cn);
    nsb_printf(b, "%s%u", cn, r + 1);
}

static void put_rgb(NsBuf *b, const char *tag, uint32_t c)
{
    nsb_printf(b, "<%s rgb=\"FF%06X\"/>", tag, c & 0xFFFFFF);
}

/* ---- styles ---- */

typedef struct {
    int *font, *fill, *border, *numfmt;
} StyleMap;

static bool font_eq(const NsStyle *a, const NsStyle *b)
{
    return !strcmp(a->font, b->font) && a->size == b->size && a->color == b->color && a->bold == b->bold &&
           a->italic == b->italic && a->underline == b->underline && a->strike == b->strike && a->vert == b->vert;
}

static bool border_eq(const NsStyle *a, const NsStyle *b)
{
    for (int i = 0; i < NS_BD_COUNT; i++)
        if (a->border[i].style != b->border[i].style || a->border[i].color != b->border[i].color) return false;
    return true;
}

static void put_border_side(NsBuf *b, const char *tag, NsBorder side)
{
    if (!side.style) { nsb_printf(b, "<%s/>", tag); return; }
    nsb_printf(b, "<%s style=\"%s\">", tag, ns_border_style_names[side.style]);
    if (side.color != NS_NOCOLOR) put_rgb(b, "color", side.color);
    else nsb_puts(b, "<color auto=\"1\"/>");
    nsb_printf(b, "</%s>", tag);
}

static void put_patch_dxf(NsBuf *b, const NsJson *st)
{
    nsb_puts(b, "<dxf>");
    bool font = nj_get(st, "b") || nj_get(st, "i") || nj_get(st, "u") || nj_get(st, "s") || nj_get_str(st, "color", NULL);
    if (font) {
        nsb_puts(b, "<font>");
        if (nj_get_num(st, "b", 0)) nsb_puts(b, "<b/>");
        if (nj_get_num(st, "i", 0)) nsb_puts(b, "<i/>");
        if (nj_get_num(st, "s", 0)) nsb_puts(b, "<strike/>");
        if (nj_get_num(st, "u", 0)) nsb_puts(b, "<u/>");
        uint32_t c = ns_color_parse(nj_get_str(st, "color", ""));
        if (c != NS_NOCOLOR) put_rgb(b, "color", c);
        nsb_puts(b, "</font>");
    }
    const char *fmt = nj_get_str(st, "fmt", NULL);
    if (fmt) {
        nsb_puts(b, "<numFmt numFmtId=\"300\" formatCode=\"");
        esc(b, fmt);
        nsb_puts(b, "\"/>");
    }
    uint32_t fill = ns_color_parse(nj_get_str(st, "fill", ""));
    if (fill != NS_NOCOLOR) {
        nsb_puts(b, "<fill><patternFill patternType=\"solid\">");
        put_rgb(b, "fgColor", fill);
        put_rgb(b, "bgColor", fill);
        nsb_puts(b, "</patternFill></fill>");
    }
    nsb_puts(b, "</dxf>");
}

static void write_styles(NsBook *b, NsBuf *x, NsJson *dxfs)
{
    size_t n = b->nstyles;
    StyleMap m;
    m.font = ns_alloc(sizeof(int) * n);
    m.fill = ns_alloc(sizeof(int) * n);
    m.border = ns_alloc(sizeof(int) * n);
    m.numfmt = ns_alloc(sizeof(int) * n);
    size_t *font_src = ns_alloc(sizeof(size_t) * n), nfont = 0;
    uint32_t *fills = ns_alloc(sizeof(uint32_t) * n);
    size_t nfill = 0;
    size_t *border_src = ns_alloc(sizeof(size_t) * n), nborder = 0;
    for (size_t i = 0; i < n; i++) {
        const NsStyle *st = &b->styles[i];
        size_t k;
        for (k = 0; k < nfont; k++) if (font_eq(&b->styles[font_src[k]], st)) break;
        if (k == nfont) font_src[nfont++] = i;
        m.font[i] = (int)k;
        if (st->fill == NS_NOCOLOR) m.fill[i] = 0;
        else {
            for (k = 0; k < nfill; k++) if (fills[k] == st->fill) break;
            if (k == nfill) fills[nfill++] = st->fill;
            m.fill[i] = (int)k + 2;
        }
        for (k = 0; k < nborder; k++) if (border_eq(&b->styles[border_src[k]], st)) break;
        if (k == nborder) border_src[nborder++] = i;
        m.border[i] = (int)k;
        const char *code = ns_numfmt_code(b, st->numfmt);
        int bid = ns_numfmt_builtin_id(code);
        m.numfmt[i] = bid >= 0 ? bid : 164 + st->numfmt;
    }
    nsb_puts(x, XML_HEAD "<styleSheet xmlns=\"" NS_MAIN "\">");
    size_t custom = 0;
    for (size_t i = 0; i < b->nnumfmts; i++) if (ns_numfmt_builtin_id(b->numfmts[i]) < 0) custom++;
    if (custom) {
        nsb_printf(x, "<numFmts count=\"%zu\">", custom);
        for (size_t i = 0; i < b->nnumfmts; i++) {
            if (ns_numfmt_builtin_id(b->numfmts[i]) >= 0) continue;
            nsb_printf(x, "<numFmt numFmtId=\"%zu\" formatCode=\"", 164 + i);
            esc(x, b->numfmts[i]);
            nsb_puts(x, "\"/>");
        }
        nsb_puts(x, "</numFmts>");
    }
    nsb_printf(x, "<fonts count=\"%zu\">", nfont);
    for (size_t k = 0; k < nfont; k++) {
        const NsStyle *st = &b->styles[font_src[k]];
        nsb_puts(x, "<font>");
        if (st->bold) nsb_puts(x, "<b/>");
        if (st->italic) nsb_puts(x, "<i/>");
        if (st->strike) nsb_puts(x, "<strike/>");
        if (st->underline == 1) nsb_puts(x, "<u/>");
        if (st->underline == 2) nsb_puts(x, "<u val=\"double\"/>");
        if (st->vert) nsb_printf(x, "<vertAlign val=\"%s\"/>", st->vert == 1 ? "superscript" : "subscript");
        nsb_printf(x, "<sz val=\"%g\"/>", st->size);
        if (st->color != NS_NOCOLOR) put_rgb(x, "color", st->color);
        else nsb_puts(x, "<color theme=\"1\"/>");
        nsb_puts(x, "<name val=\"");
        esc(x, st->font);
        nsb_puts(x, "\"/><family val=\"2\"/></font>");
    }
    nsb_printf(x, "</fonts><fills count=\"%zu\"><fill><patternFill patternType=\"none\"/></fill>"
                  "<fill><patternFill patternType=\"gray125\"/></fill>", nfill + 2);
    for (size_t k = 0; k < nfill; k++) {
        nsb_puts(x, "<fill><patternFill patternType=\"solid\">");
        put_rgb(x, "fgColor", fills[k]);
        nsb_puts(x, "<bgColor indexed=\"64\"/></patternFill></fill>");
    }
    nsb_printf(x, "</fills><borders count=\"%zu\">", nborder);
    for (size_t k = 0; k < nborder; k++) {
        const NsStyle *st = &b->styles[border_src[k]];
        nsb_puts(x, "<border");
        if (st->border[NS_BD_DIAG_UP].style) nsb_puts(x, " diagonalUp=\"1\"");
        if (st->border[NS_BD_DIAG_DOWN].style) nsb_puts(x, " diagonalDown=\"1\"");
        nsb_putc(x, '>');
        put_border_side(x, "left", st->border[NS_BD_LEFT]);
        put_border_side(x, "right", st->border[NS_BD_RIGHT]);
        put_border_side(x, "top", st->border[NS_BD_TOP]);
        put_border_side(x, "bottom", st->border[NS_BD_BOTTOM]);
        NsBorder diag = st->border[NS_BD_DIAG_UP].style ? st->border[NS_BD_DIAG_UP] : st->border[NS_BD_DIAG_DOWN];
        put_border_side(x, "diagonal", diag);
        nsb_puts(x, "</border>");
    }
    nsb_puts(x, "</borders><cellStyleXfs count=\"1\"><xf numFmtId=\"0\" fontId=\"0\" fillId=\"0\" borderId=\"0\"/></cellStyleXfs>");
    static const char *const hn[] = {"general", "left", "center", "right", "fill", "justify", "centerContinuous", "distributed"};
    static const char *const vn[] = {"bottom", "center", "top", "justify", "distributed"};
    nsb_printf(x, "<cellXfs count=\"%zu\">", n);
    for (size_t i = 0; i < n; i++) {
        const NsStyle *st = &b->styles[i];
        nsb_printf(x, "<xf numFmtId=\"%d\" fontId=\"%d\" fillId=\"%d\" borderId=\"%d\" xfId=\"0\"", m.numfmt[i], m.font[i], m.fill[i], m.border[i]);
        if (m.numfmt[i]) nsb_puts(x, " applyNumberFormat=\"1\"");
        if (m.font[i]) nsb_puts(x, " applyFont=\"1\"");
        if (m.fill[i]) nsb_puts(x, " applyFill=\"1\"");
        if (m.border[i]) nsb_puts(x, " applyBorder=\"1\"");
        bool align = st->halign || st->valign || st->wrap || st->shrink || st->indent || st->rotation;
        bool prot = !st->locked || st->hidden;
        if (align) nsb_puts(x, " applyAlignment=\"1\"");
        if (prot) nsb_puts(x, " applyProtection=\"1\"");
        if (!align && !prot) { nsb_puts(x, "/>"); continue; }
        nsb_putc(x, '>');
        if (align) {
            nsb_puts(x, "<alignment");
            if (st->halign) nsb_printf(x, " horizontal=\"%s\"", hn[st->halign < 8 ? st->halign : 0]);
            if (st->valign) nsb_printf(x, " vertical=\"%s\"", vn[st->valign < 5 ? st->valign : 0]);
            if (st->wrap) nsb_puts(x, " wrapText=\"1\"");
            if (st->shrink) nsb_puts(x, " shrinkToFit=\"1\"");
            if (st->indent) nsb_printf(x, " indent=\"%d\"", st->indent);
            if (st->rotation) nsb_printf(x, " textRotation=\"%d\"", st->rotation == 255 ? 255 : (st->rotation < 0 ? 90 - st->rotation : st->rotation));
            nsb_puts(x, "/>");
        }
        if (prot) nsb_printf(x, "<protection locked=\"%d\" hidden=\"%d\"/>", st->locked ? 1 : 0, st->hidden ? 1 : 0);
        nsb_puts(x, "</xf>");
    }
    nsb_puts(x, "</cellXfs><cellStyles count=\"1\"><cellStyle name=\"Normal\" xfId=\"0\" builtinId=\"0\"/></cellStyles>");
    nsb_printf(x, "<dxfs count=\"%zu\">", dxfs->count);
    for (size_t i = 0; i < dxfs->count; i++) put_patch_dxf(x, dxfs->items[i]);
    nsb_puts(x, "</dxfs><tableStyles count=\"0\" defaultTableStyle=\"TableStyleMedium2\" defaultPivotStyle=\"PivotStyleLight16\"/></styleSheet>");
    free(m.font);
    free(m.fill);
    free(m.border);
    free(m.numfmt);
    free(font_src);
    free(fills);
    free(border_src);
}

/* ---- worksheets ---- */

typedef struct {
    NsBuf  ct;      /* content type overrides */
    Sst    sst;
    NsJson *dxfs;
    int    table_id;
    int    comment_id;
    bool   dynamic;
    NsZipWriter *zip;
} Wr;

static double px_to_width(double px)
{
    double chars = floor((px - 5) / 7 * 100 + 0.5) / 100;
    if (chars < 0) chars = 0;
    return floor((chars * 7 + 5) / 7 * 256) / 256;
}

static bool bool_attr(const NsJson *o, const char *k, bool def) { return nj_get_bool(o, k, def); }

static void write_value(NsBuf *x, Wr *w, NsValue v, bool formula)
{
    switch (v.t) {
    case NV_NUM: nsb_puts(x, "><v>"); put_num(x, v.n); nsb_puts(x, "</v>"); break;
    case NV_STR:
        if (formula) {
            nsb_puts(x, " t=\"str\"><v>");
            ns_xml_escape(x, v.s->s, v.s->len, false);
            nsb_puts(x, "</v>");
        } else {
            nsb_printf(x, " t=\"s\"><v>%u</v>", sst_add(&w->sst, v.s->s, v.s->len));
        }
        break;
    case NV_BOOL: nsb_printf(x, " t=\"b\"><v>%d</v>", v.b ? 1 : 0); break;
    case NV_ERR: nsb_printf(x, " t=\"e\"><v>%s</v>", ns_err_name((NsErr)v.err)); break;
    default: nsb_putc(x, '>'); break;
    }
}

static int cmp_u32(const void *a, const void *b)
{
    uint32_t x = *(const uint32_t *)a, y = *(const uint32_t *)b;
    return x < y ? -1 : x > y;
}

static void write_cell(NsBook *b, NsSheet *s, Wr *w, NsBuf *x, uint32_t r, uint32_t c)
{
    NsCell *cell = ns_cell_get(s, r, c);
    NsFormula *f = cell ? cell->f : NULL;
    NsValue v = ns_sheet_value(s, r, c);
    uint32_t style = ns_cell_style(s, r, c);
    if (!f && v.t == NV_BLANK && style == 0) return;
    nsb_puts(x, "<c r=\"");
    put_ref(x, r, c);
    nsb_putc(x, '"');
    if (style) nsb_printf(x, " s=\"%u\"", style);
    if (f) {
        bool spilled = (f->flags & NS_F_SPILLED) && (f->spill_r > 1 || f->spill_c > 1);
        char *text = ns_formula_to_file_text_at(b, s, r, c, f->ast);
        /* Type attribute belongs before children; emit value type now. */
        NsValue cached = v;
        if (cached.t == NV_STR) nsb_puts(x, " t=\"str\"");
        else if (cached.t == NV_BOOL) nsb_puts(x, " t=\"b\"");
        else if (cached.t == NV_ERR) nsb_puts(x, " t=\"e\"");
        if (spilled) {
            nsb_puts(x, " cm=\"1\"><f t=\"array\" ref=\"");
            put_ref(x, r, c);
            nsb_putc(x, ':');
            put_ref(x, r + f->spill_r - 1, c + f->spill_c - 1);
            nsb_puts(x, "\">");
            w->dynamic = true;
        } else {
            nsb_puts(x, "><f>");
        }
        ns_xml_escape(x, text, strlen(text), false);
        free(text);
        nsb_puts(x, "</f>");
        switch (cached.t) {
        case NV_NUM: nsb_puts(x, "<v>"); put_num(x, cached.n); nsb_puts(x, "</v>"); break;
        case NV_STR: nsb_puts(x, "<v>"); ns_xml_escape(x, cached.s->s, cached.s->len, false); nsb_puts(x, "</v>"); break;
        case NV_BOOL: nsb_printf(x, "<v>%d</v>", cached.b ? 1 : 0); break;
        case NV_ERR: nsb_printf(x, "<v>%s</v>", ns_err_name((NsErr)cached.err)); break;
        default: break;
        }
        nsb_puts(x, "</c>");
        return;
    }
    if (v.t == NV_BLANK) { nsb_puts(x, "/>"); return; }
    write_value(x, w, v, false);
    nsb_puts(x, "</c>");
}

static void write_cf(NsBook *b, NsSheet *s, Wr *w, NsBuf *x)
{
    NsJson *cf = nj_get(s->meta, "cf");
    if (!cf || !cf->count) return;
    int priority = 1;
    for (size_t i = 0; i < cf->count; i++) {
        NsJson *rule = cf->items[i];
        const char *sq = nj_get_str(rule, "sqref", "");
        const char *type = nj_get_str(rule, "type", "expression");
        if (!*sq) continue;
        nsb_puts(x, "<conditionalFormatting sqref=\"");
        esc(x, sq);
        nsb_printf(x, "\"><cfRule type=\"%s\" priority=\"%d\"", type, priority++);
        NsJson *st = nj_get(rule, "style");
        if (st && st->type == NJ_OBJ) {
            nsb_printf(x, " dxfId=\"%zu\"", w->dxfs->count);
            nj_push(w->dxfs, nj_clone(st));
        }
        static const char *const sattr[] = {"operator", "text", "timePeriod"};
        for (size_t k = 0; k < NS_COUNT(sattr); k++) {
            const char *v = nj_get_str(rule, sattr[k], NULL);
            if (v) { nsb_printf(x, " %s=\"", sattr[k]); esc(x, v); nsb_putc(x, '"'); }
        }
        if (nj_get(rule, "rank")) nsb_printf(x, " rank=\"%lld\"", nj_get_int(rule, "rank", 10));
        if (nj_get_bool(rule, "percent", false)) nsb_puts(x, " percent=\"1\"");
        if (nj_get_bool(rule, "bottom", false)) nsb_puts(x, " bottom=\"1\"");
        if (nj_get(rule, "above") && !nj_get_bool(rule, "above", true)) nsb_puts(x, " aboveAverage=\"0\"");
        if (nj_get_bool(rule, "stopIfTrue", false)) nsb_puts(x, " stopIfTrue=\"1\"");
        nsb_putc(x, '>');
        NsJson *cfvo = nj_get(rule, "cfvo"), *colors = nj_get(rule, "colors");
        if (!strcmp(type, "colorScale") || !strcmp(type, "dataBar") || !strcmp(type, "iconSet")) {
            bool scale = !strcmp(type, "colorScale"), bar = !strcmp(type, "dataBar");
            if (scale) nsb_puts(x, "<colorScale>");
            else if (bar) nsb_puts(x, "<dataBar>");
            else {
                nsb_printf(x, "<iconSet iconSet=\"%s\"", nj_get_str(rule, "iconSet", "3TrafficLights1"));
                if (nj_get_bool(rule, "reverse", false)) nsb_puts(x, " reverse=\"1\"");
                if (!nj_get_bool(rule, "showValue", true)) nsb_puts(x, " showValue=\"0\"");
                nsb_putc(x, '>');
            }
            size_t nv = cfvo ? cfvo->count : 0;
            for (size_t k = 0; k < nv; k++) {
                nsb_printf(x, "<cfvo type=\"%s\"", nj_get_str(cfvo->items[k], "type", "min"));
                const char *v = nj_get_str(cfvo->items[k], "val", NULL);
                if (v) { nsb_puts(x, " val=\""); esc(x, v); nsb_putc(x, '"'); }
                nsb_puts(x, "/>");
            }
            if (scale || bar) {
                for (size_t k = 0; colors && k < colors->count; k++) put_rgb(x, "color", ns_color_parse(nj_as_str(colors->items[k], "#000000")));
            }
            nsb_puts(x, scale ? "</colorScale>" : (bar ? "</dataBar>" : "</iconSet>"));
        } else {
            for (int k = 1; k <= 2; k++) {
                char key[12];
                snprintf(key, sizeof key, "formula%d", k);
                const char *fm = nj_get_str(rule, key, NULL);
                if (!fm) continue;
                nsb_puts(x, "<formula>");
                ns_xml_escape(x, fm[0] == '=' ? fm + 1 : fm, strlen(fm[0] == '=' ? fm + 1 : fm), false);
                nsb_puts(x, "</formula>");
            }
        }
        nsb_puts(x, "</cfRule></conditionalFormatting>");
    }
    (void)b;
}

static void write_validations(NsBuf *x, NsSheet *s)
{
    NsJson *dv = nj_get(s->meta, "validations");
    if (!dv || !dv->count) return;
    nsb_printf(x, "<dataValidations count=\"%zu\">", dv->count);
    for (size_t i = 0; i < dv->count; i++) {
        NsJson *v = dv->items[i];
        const char *type = nj_get_str(v, "type", "any");
        nsb_printf(x, "<dataValidation type=\"%s\"", type);
        static const char *const keys[] = {"operator", "errorStyle", "errorTitle", "error", "promptTitle", "prompt"};
        for (size_t k = 0; k < NS_COUNT(keys); k++) {
            const char *val = nj_get_str(v, keys[k], NULL);
            if (val && *val && !(k == 0 && !strcmp(type, "list"))) { nsb_printf(x, " %s=\"", keys[k]); esc(x, val); nsb_putc(x, '"'); }
        }
        if (bool_attr(v, "allowBlank", true)) nsb_puts(x, " allowBlank=\"1\"");
        if (!bool_attr(v, "showDropdown", true)) nsb_puts(x, " showDropDown=\"1\"");
        if (bool_attr(v, "showPrompt", true)) nsb_puts(x, " showInputMessage=\"1\"");
        if (bool_attr(v, "showError", true)) nsb_puts(x, " showErrorMessage=\"1\"");
        nsb_puts(x, " sqref=\"");
        esc(x, nj_get_str(v, "sqref", "A1"));
        nsb_puts(x, "\">");
        for (int k = 1; k <= 2; k++) {
            char key[12];
            snprintf(key, sizeof key, "formula%d", k);
            const char *fm = nj_get_str(v, key, NULL);
            if (!fm || !*fm) continue;
            nsb_printf(x, "<formula%d>", k);
            ns_xml_escape(x, fm[0] == '=' ? fm + 1 : fm, strlen(fm[0] == '=' ? fm + 1 : fm), false);
            nsb_printf(x, "</formula%d>", k);
        }
        nsb_puts(x, "</dataValidation>");
    }
    nsb_puts(x, "</dataValidations>");
}

static void write_filter(NsBuf *x, NsJson *filter)
{
    const char *ref = nj_get_str(filter, "ref", "");
    if (!*ref) return;
    nsb_puts(x, "<autoFilter ref=\"");
    esc(x, ref);
    NsJson *cols = nj_get(filter, "columns");
    if (!cols || !cols->count) { nsb_puts(x, "\"/>"); return; }
    nsb_puts(x, "\">");
    for (size_t i = 0; i < cols->count; i++) {
        NsJson *c = cols->items[i];
        nsb_printf(x, "<filterColumn colId=\"%lld\">", nj_get_int(c, "col", 0));
        NsJson *vals = nj_get(c, "values"), *custom = nj_get(c, "custom"), *top = nj_get(c, "top");
        if (vals) {
            nsb_puts(x, nj_get_bool(c, "blanks", false) ? "<filters blank=\"1\">" : "<filters>");
            for (size_t k = 0; k < vals->count; k++) {
                nsb_puts(x, "<filter val=\"");
                esc(x, nj_as_str(vals->items[k], ""));
                nsb_puts(x, "\"/>");
            }
            nsb_puts(x, "</filters>");
        } else if (custom) {
            nsb_puts(x, nj_get_bool(c, "and", false) ? "<customFilters and=\"1\">" : "<customFilters>");
            for (size_t k = 0; k < custom->count; k++) {
                nsb_printf(x, "<customFilter operator=\"%s\" val=\"", nj_get_str(custom->items[k], "op", "equal"));
                esc(x, nj_get_str(custom->items[k], "val", ""));
                nsb_puts(x, "\"/>");
            }
            nsb_puts(x, "</customFilters>");
        } else if (top) {
            nsb_printf(x, "<top10 top=\"%d\" percent=\"%d\" val=\"%g\"/>", nj_get_bool(top, "bottom", false) ? 0 : 1,
                       nj_get_bool(top, "percent", false) ? 1 : 0, nj_get_num(top, "n", 10));
        }
        nsb_puts(x, "</filterColumn>");
    }
    nsb_puts(x, "</autoFilter>");
}

static void write_vml(NsBuf *v, NsJson *notes)
{
    nsb_puts(v, "<xml xmlns:v=\"urn:schemas-microsoft-com:vml\" xmlns:o=\"urn:schemas-microsoft-com:office:office\" "
                "xmlns:x=\"urn:schemas-microsoft-com:office:excel\">"
                "<o:shapelayout v:ext=\"edit\"><o:idmap v:ext=\"edit\" data=\"1\"/></o:shapelayout>"
                "<v:shapetype id=\"_x0000_t202\" coordsize=\"21600,21600\" o:spt=\"202\" path=\"m,l,21600r21600,l21600,xe\">"
                "<v:stroke joinstyle=\"miter\"/><v:path gradientshapeok=\"t\" o:connecttype=\"rect\"/></v:shapetype>");
    for (size_t i = 0; i < notes->count; i++) {
        uint32_t r = 0, c = 0;
        const char *ref = nj_get_str(notes->items[i], "ref", "A1");
        ns_parse_cell_ref(ref, strlen(ref), &r, &c);
        nsb_printf(v, "<v:shape id=\"_x0000_s%zu\" type=\"#_x0000_t202\" style=\"position:absolute;margin-left:59.25pt;"
                      "margin-top:1.5pt;width:108pt;height:59.25pt;z-index:%zu;visibility:hidden\" fillcolor=\"#ffffe1\" "
                      "o:insetmode=\"auto\"><v:fill color2=\"#ffffe1\"/><v:shadow on=\"t\" color=\"black\" obscured=\"t\"/>"
                      "<v:path o:connecttype=\"none\"/><v:textbox style=\"mso-direction-alt:auto\"><div style=\"text-align:left\">"
                      "</div></v:textbox><x:ClientData ObjectType=\"Note\"><x:MoveWithCells/><x:SizeWithCells/>"
                      "<x:Anchor>%u, 15, %u, 2, %u, 15, %u, 16</x:Anchor><x:AutoFill>False</x:AutoFill>"
                      "<x:Row>%u</x:Row><x:Column>%u</x:Column></x:ClientData></v:shape>",
                   1025 + i, i + 1, c + 1, r, c + 3, r + 3, r, c);
    }
    nsb_puts(v, "</xml>");
}

static void write_sheet(NsBook *b, NsSheet *s, size_t idx, Wr *w)
{
    NsBuf x = {0}, rels = {0};
    int rid = 1;
    nsb_puts(&x, XML_HEAD "<worksheet xmlns=\"" NS_MAIN "\" xmlns:r=\"" NS_REL "\">");
    NsJson *view = nj_get(s->meta, "view"), *print = nj_get(s->meta, "print");
    const char *tab = nj_get_str(view, "tabColor", NULL);
    NsJson *outline = nj_get(s->meta, "outline");
    bool fit = print && (nj_get_num(print, "fitWidth", 0) > 0 || nj_get_num(print, "fitHeight", 0) > 0);
    if (tab || outline || fit) {
        nsb_puts(&x, "<sheetPr>");
        if (tab) put_rgb(&x, "tabColor", ns_color_parse(tab));
        if (outline)
            nsb_printf(&x, "<outlinePr summaryBelow=\"%d\" summaryRight=\"%d\"/>", nj_get_bool(outline, "summaryBelow", true),
                       nj_get_bool(outline, "summaryRight", true));
        if (fit) nsb_puts(&x, "<pageSetUpPr fitToPage=\"1\"/>");
        nsb_puts(&x, "</sheetPr>");
    }
    NsRect used;
    bool empty;
    ns_sheet_used_rect(s, &used, &empty);
    nsb_puts(&x, "<dimension ref=\"");
    if (empty) nsb_puts(&x, "A1");
    else { put_ref(&x, used.r1, used.c1); nsb_putc(&x, ':'); put_ref(&x, used.r2, used.c2); }
    nsb_puts(&x, "\"/><sheetViews><sheetView workbookViewId=\"0\"");
    if (idx == b->active) nsb_puts(&x, " tabSelected=\"1\"");
    if (view) {
        if (!nj_get_bool(view, "gridlines", true)) nsb_puts(&x, " showGridLines=\"0\"");
        if (!nj_get_bool(view, "headings", true)) nsb_puts(&x, " showRowColHeaders=\"0\"");
        if (nj_get_bool(view, "showFormulas", false)) nsb_puts(&x, " showFormulas=\"1\"");
        if (!nj_get_bool(view, "showZeros", true)) nsb_puts(&x, " showZeros=\"0\"");
        if (nj_get_bool(view, "rtl", false)) nsb_puts(&x, " rightToLeft=\"1\"");
        long long z = nj_get_int(view, "zoom", 100);
        if (z != 100 && z >= 10 && z <= 400) nsb_printf(&x, " zoomScale=\"%lld\"", z);
        const char *mode = nj_get_str(view, "mode", "normal");
        if (!strcmp(mode, "pageBreak")) nsb_puts(&x, " view=\"pageBreakPreview\"");
        else if (!strcmp(mode, "pageLayout")) nsb_puts(&x, " view=\"pageLayout\"");
    }
    nsb_putc(&x, '>');
    NsJson *fz = nj_get(view, "freeze");
    long long frows = nj_get_int(fz, "rows", 0), fcols = nj_get_int(fz, "cols", 0);
    if (frows > 0 || fcols > 0) {
        nsb_puts(&x, "<pane");
        if (fcols > 0) nsb_printf(&x, " xSplit=\"%lld\"", fcols);
        if (frows > 0) nsb_printf(&x, " ySplit=\"%lld\"", frows);
        nsb_puts(&x, " topLeftCell=\"");
        put_ref(&x, (uint32_t)frows, (uint32_t)fcols);
        nsb_printf(&x, "\" activePane=\"%s\" state=\"frozen\"/>",
                   frows > 0 && fcols > 0 ? "bottomRight" : (frows > 0 ? "bottomLeft" : "topRight"));
    }
    const char *active = nj_get_str(view, "active", NULL);
    if (active) { nsb_puts(&x, "<selection activeCell=\""); esc(&x, active); nsb_puts(&x, "\" sqref=\""); esc(&x, active); nsb_puts(&x, "\"/>"); }
    nsb_printf(&x, "</sheetView></sheetViews><sheetFormatPr defaultRowHeight=\"%g\"", s->def_row_h * 0.75);
    if (s->def_col_w != 64) nsb_printf(&x, " defaultColWidth=\"%g\"", px_to_width(s->def_col_w));
    if (s->def_row_h != 20) nsb_puts(&x, " customHeight=\"1\"");
    nsb_puts(&x, "/>");
    bool any_col = false;
    for (uint32_t c = 0; c < s->ncoldim; c++) {
        NsDim *d = &s->coldim[c];
        if (!d->size && !d->hidden && !d->style && !d->level) continue;
        if (!any_col) { nsb_puts(&x, "<cols>"); any_col = true; }
        /* Merge runs of identical settings. */
        uint32_t e = c;
        while (e + 1 < s->ncoldim && !memcmp(&s->coldim[e + 1], d, sizeof *d)) e++;
        double width = px_to_width(d->size > 0 ? d->size : s->def_col_w);
        nsb_printf(&x, "<col min=\"%u\" max=\"%u\" width=\"%g\"", c + 1, e + 1, width);
        if (d->size > 0) nsb_puts(&x, " customWidth=\"1\"");
        if (d->hidden) nsb_puts(&x, " hidden=\"1\"");
        if (d->style) nsb_printf(&x, " style=\"%u\"", d->style);
        if (d->level) nsb_printf(&x, " outlineLevel=\"%u\"", d->level);
        if (d->collapsed) nsb_puts(&x, " collapsed=\"1\"");
        nsb_puts(&x, "/>");
        c = e;
    }
    if (any_col) nsb_puts(&x, "</cols>");
    nsb_puts(&x, "<sheetData>");
    uint32_t maxrow = s->nrows;
    for (size_t i = 0; i < s->nspills; i++) {
        NsFormula *f = s->spills[i];
        if ((f->flags & NS_F_SPILLED) && f->row + f->spill_r > maxrow) maxrow = f->row + f->spill_r;
    }
    if (s->nrowdim > maxrow) maxrow = s->nrowdim;
    uint32_t *cols = NULL;
    size_t ncols = 0, ccols = 0;
    for (uint32_t r = 0; r < maxrow; r++) {
        ncols = 0;
        if (r < s->nrows)
            for (uint32_t i = 0; i < s->rows[r].n; i++) NS_PUSH(cols, ncols, ccols, s->rows[r].cells[i].col);
        size_t stored = ncols;
        for (size_t i = 0; i < s->nspills; i++) {
            NsFormula *f = s->spills[i];
            if (!(f->flags & NS_F_SPILLED) || r < f->row || r >= f->row + f->spill_r) continue;
            for (uint32_t c = f->col; c < f->col + f->spill_c; c++) {
                bool dup = false;
                for (size_t k = 0; k < stored; k++) if (cols[k] == c) { dup = true; break; }
                if (!dup) NS_PUSH(cols, ncols, ccols, c);
            }
        }
        NsDim *d = r < s->nrowdim ? &s->rowdim[r] : NULL;
        bool dim = d && (d->size > 0 || d->hidden || d->style || d->level || d->filtered);
        if (!ncols && !dim) continue;
        if (ncols > stored) ns_sort(cols, ncols, sizeof(uint32_t), cmp_u32);
        nsb_printf(&x, "<row r=\"%u\"", r + 1);
        if (d && d->size > 0) nsb_printf(&x, " ht=\"%g\" customHeight=\"1\"", d->size * 0.75);
        if (d && (d->hidden || d->filtered)) nsb_puts(&x, " hidden=\"1\"");
        if (d && d->style) nsb_printf(&x, " s=\"%u\" customFormat=\"1\"", d->style);
        if (d && d->level) nsb_printf(&x, " outlineLevel=\"%u\"", d->level);
        if (d && d->collapsed) nsb_puts(&x, " collapsed=\"1\"");
        nsb_putc(&x, '>');
        for (size_t k = 0; k < ncols; k++) write_cell(b, s, w, &x, r, cols[k]);
        nsb_puts(&x, "</row>");
    }
    free(cols);
    nsb_puts(&x, "</sheetData>");
    NsJson *prot = nj_get(s->meta, "protection");
    if (prot && nj_get_bool(prot, "enabled", false)) {
        nsb_puts(&x, "<sheetProtection sheet=\"1\"");
        static const char *const keys[] = {"algorithmName", "hashValue", "saltValue", "spinCount", "password"};
        for (size_t k = 0; k < NS_COUNT(keys); k++) {
            const char *v = nj_get_str(prot, keys[k], NULL);
            if (v) { nsb_printf(&x, " %s=\"", keys[k]); esc(&x, v); nsb_putc(&x, '"'); }
        }
        NsJson *opts = nj_get(prot, "options");
        for (size_t k = 0; opts && k < opts->count; k++)
            nsb_printf(&x, " %s=\"%d\"", opts->keys[k], nj_as_num(opts->items[k], 0) != 0);
        nsb_puts(&x, " objects=\"1\" scenarios=\"1\"/>");
    }
    NsJson *filter = nj_get(s->meta, "filter");
    if (filter) write_filter(&x, filter);
    if (s->nmerges) {
        nsb_printf(&x, "<mergeCells count=\"%zu\">", s->nmerges);
        for (size_t i = 0; i < s->nmerges; i++) {
            nsb_puts(&x, "<mergeCell ref=\"");
            put_ref(&x, s->merges[i].r1, s->merges[i].c1);
            nsb_putc(&x, ':');
            put_ref(&x, s->merges[i].r2, s->merges[i].c2);
            nsb_puts(&x, "\"/>");
        }
        nsb_puts(&x, "</mergeCells>");
    }
    write_cf(b, s, w, &x);
    write_validations(&x, s);
    NsJson *links = nj_get(s->meta, "links");
    if (links && links->count) {
        nsb_puts(&x, "<hyperlinks>");
        for (size_t i = 0; i < links->count; i++) {
            NsJson *l = links->items[i];
            nsb_puts(&x, "<hyperlink ref=\"");
            esc(&x, nj_get_str(l, "ref", "A1"));
            nsb_putc(&x, '"');
            const char *url = nj_get_str(l, "url", NULL), *loc = nj_get_str(l, "location", NULL), *tip = nj_get_str(l, "tip", NULL);
            if (url) {
                nsb_printf(&x, " r:id=\"rId%d\"", rid);
                nsb_printf(&rels, "<Relationship Id=\"rId%d\" Type=\"" REL_BASE "hyperlink\" Target=\"", rid++);
                esc(&rels, url);
                nsb_puts(&rels, "\" TargetMode=\"External\"/>");
            }
            if (loc) { nsb_puts(&x, " location=\""); esc(&x, loc); nsb_putc(&x, '"'); }
            if (tip) { nsb_puts(&x, " tooltip=\""); esc(&x, tip); nsb_putc(&x, '"'); }
            nsb_puts(&x, "/>");
        }
        nsb_puts(&x, "</hyperlinks>");
    }
    if (print) {
        if (nj_get_bool(print, "gridlines", false) || nj_get_bool(print, "headings", false) || nj_get_bool(print, "centerH", false) ||
            nj_get_bool(print, "centerV", false))
            nsb_printf(&x, "<printOptions gridLines=\"%d\" headings=\"%d\" horizontalCentered=\"%d\" verticalCentered=\"%d\"/>",
                       nj_get_bool(print, "gridlines", false), nj_get_bool(print, "headings", false),
                       nj_get_bool(print, "centerH", false), nj_get_bool(print, "centerV", false));
    }
    NsJson *mg = nj_get(print, "margins");
    nsb_printf(&x, "<pageMargins left=\"%g\" right=\"%g\" top=\"%g\" bottom=\"%g\" header=\"%g\" footer=\"%g\"/>",
               nj_get_num(mg, "left", 0.7), nj_get_num(mg, "right", 0.7), nj_get_num(mg, "top", 0.75), nj_get_num(mg, "bottom", 0.75),
               nj_get_num(mg, "header", 0.3), nj_get_num(mg, "footer", 0.3));
    if (print) {
        nsb_puts(&x, "<pageSetup");
        if (nj_get(print, "paper")) nsb_printf(&x, " paperSize=\"%lld\"", nj_get_int(print, "paper", 1));
        if (nj_get(print, "scale")) nsb_printf(&x, " scale=\"%lld\"", nj_get_int(print, "scale", 100));
        if (fit) nsb_printf(&x, " fitToWidth=\"%lld\" fitToHeight=\"%lld\"", nj_get_int(print, "fitWidth", 1), nj_get_int(print, "fitHeight", 1));
        const char *o = nj_get_str(print, "orientation", NULL);
        if (o) nsb_printf(&x, " orientation=\"%s\"", !strcmp(o, "landscape") ? "landscape" : "portrait");
        nsb_puts(&x, "/>");
        const char *hd = nj_get_str(print, "header", NULL), *ft = nj_get_str(print, "footer", NULL);
        if ((hd && *hd) || (ft && *ft)) {
            nsb_puts(&x, "<headerFooter>");
            if (hd && *hd) { nsb_puts(&x, "<oddHeader>"); ns_xml_escape(&x, hd, strlen(hd), false); nsb_puts(&x, "</oddHeader>"); }
            if (ft && *ft) { nsb_puts(&x, "<oddFooter>"); ns_xml_escape(&x, ft, strlen(ft), false); nsb_puts(&x, "</oddFooter>"); }
            nsb_puts(&x, "</headerFooter>");
        }
        NsJson *br = nj_get(print, "breaks");
        static const char *const bk[2] = {"rows", "cols"};
        for (int k = 0; k < 2; k++) {
            NsJson *list = nj_get(br, bk[k]);
            if (!list || !list->count) continue;
            nsb_printf(&x, "<%s count=\"%zu\" manualBreakCount=\"%zu\">", k ? "colBreaks" : "rowBreaks", list->count, list->count);
            for (size_t i = 0; i < list->count; i++)
                nsb_printf(&x, "<brk id=\"%lld\" max=\"%u\" man=\"1\"/>", (long long)nj_as_num(list->items[i], 0),
                           k ? NS_MAX_ROWS - 1 : NS_MAX_COLS - 1);
            nsb_printf(&x, "</%s>", k ? "colBreaks" : "rowBreaks");
        }
    }
    NsJson *notes = nj_get(s->meta, "notes");
    if (notes && notes->count) {
        int cid = ++w->comment_id;
        NsBuf c = {0}, vml = {0};
        nsb_puts(&c, XML_HEAD "<comments xmlns=\"" NS_MAIN "\"><authors>");
        /* One author list per sheet. */
        char **authors = NULL;
        size_t na = 0, ca = 0;
        for (size_t i = 0; i < notes->count; i++) {
            const char *a = nj_get_str(notes->items[i], "author", "");
            size_t k;
            for (k = 0; k < na; k++) if (!strcmp(authors[k], a)) break;
            if (k == na) { char *dup = ns_strdup(a); NS_PUSH(authors, na, ca, dup); }
        }
        for (size_t k = 0; k < na; k++) { nsb_puts(&c, "<author>"); ns_xml_escape(&c, authors[k], strlen(authors[k]), false); nsb_puts(&c, "</author>"); }
        nsb_puts(&c, "</authors><commentList>");
        for (size_t i = 0; i < notes->count; i++) {
            const char *a = nj_get_str(notes->items[i], "author", "");
            size_t k;
            for (k = 0; k < na; k++) if (!strcmp(authors[k], a)) break;
            nsb_puts(&c, "<comment ref=\"");
            esc(&c, nj_get_str(notes->items[i], "ref", "A1"));
            nsb_printf(&c, "\" authorId=\"%zu\"><text><t xml:space=\"preserve\">", k);
            const char *t = nj_get_str(notes->items[i], "text", "");
            ns_xml_escape(&c, t, strlen(t), false);
            nsb_puts(&c, "</t></text></comment>");
        }
        nsb_puts(&c, "</commentList></comments>");
        for (size_t k = 0; k < na; k++) free(authors[k]);
        free(authors);
        write_vml(&vml, notes);
        char path[64];
        snprintf(path, sizeof path, "xl/comments%d.xml", cid);
        ns_zip_add(w->zip, path, c.data, c.len);
        snprintf(path, sizeof path, "xl/drawings/vmlDrawing%d.vml", cid);
        ns_zip_add(w->zip, path, vml.data, vml.len);
        nsb_printf(&w->ct, "<Override PartName=\"/xl/comments%d.xml\" ContentType=\"" CT_BASE "comments+xml\"/>", cid);
        nsb_printf(&rels, "<Relationship Id=\"rId%d\" Type=\"" REL_BASE "comments\" Target=\"../comments%d.xml\"/>", rid++, cid);
        nsb_printf(&rels, "<Relationship Id=\"rId%d\" Type=\"" REL_BASE "vmlDrawing\" Target=\"../drawings/vmlDrawing%d.vml\"/>", rid, cid);
        nsb_printf(&x, "<legacyDrawing r:id=\"rId%d\"/>", rid++);
        nsb_free(&c);
        nsb_free(&vml);
    }
    NsJson *tables = nj_get(s->meta, "tables");
    if (tables && tables->count) {
        nsb_printf(&x, "<tableParts count=\"%zu\">", tables->count);
        for (size_t i = 0; i < tables->count; i++) {
            NsJson *t = tables->items[i];
            int tid = ++w->table_id;
            NsBuf tx = {0};
            const char *ref = nj_get_str(t, "ref", "A1");
            const char *name = nj_get_str(t, "name", "Table");
            bool totals = nj_get_bool(t, "totals", false), header = nj_get_bool(t, "header", true);
            nsb_printf(&tx, XML_HEAD "<table xmlns=\"" NS_MAIN "\" id=\"%d\" name=\"", tid);
            esc(&tx, name);
            nsb_puts(&tx, "\" displayName=\"");
            esc(&tx, name);
            nsb_puts(&tx, "\" ref=\"");
            esc(&tx, ref);
            nsb_putc(&tx, '"');
            if (!header) nsb_puts(&tx, " headerRowCount=\"0\"");
            nsb_printf(&tx, " totalsRowCount=\"%d\"", totals ? 1 : 0);
            nsb_puts(&tx, ">");
            if (header && nj_get_bool(t, "filterButton", true)) {
                NsArea a;
                if (ns_parse_area(b, s, ref, strlen(ref), &a)) {
                    if (totals && a.r2 > a.r1) a.r2--;
                    char *fr = ns_area_to_text(b, &a, false, false);
                    nsb_printf(&tx, "<autoFilter ref=\"%s\"/>", fr);
                    free(fr);
                }
            }
            NsJson *tcols = nj_get(t, "columns");
            nsb_printf(&tx, "<tableColumns count=\"%zu\">", tcols ? tcols->count : 0);
            for (size_t k = 0; tcols && k < tcols->count; k++) {
                nsb_printf(&tx, "<tableColumn id=\"%zu\" name=\"", k + 1);
                esc(&tx, nj_get_str(tcols->items[k], "name", ""));
                nsb_putc(&tx, '"');
                const char *fn = nj_get_str(tcols->items[k], "totalsFn", NULL);
                if (fn && strcmp(fn, "none")) nsb_printf(&tx, " totalsRowFunction=\"%s\"", fn);
                const char *lbl = nj_get_str(tcols->items[k], "totalsLabel", NULL);
                if (lbl) { nsb_puts(&tx, " totalsRowLabel=\""); esc(&tx, lbl); nsb_putc(&tx, '"'); }
                nsb_puts(&tx, "/>");
            }
            nsb_printf(&tx, "</tableColumns><tableStyleInfo name=\"%s\" showFirstColumn=\"%d\" showLastColumn=\"%d\" "
                            "showRowStripes=\"%d\" showColumnStripes=\"%d\"/></table>",
                       nj_get_str(t, "style", "TableStyleMedium2"), nj_get_bool(t, "firstCol", false),
                       nj_get_bool(t, "lastCol", false), nj_get_bool(t, "bandedRows", true), nj_get_bool(t, "bandedCols", false));
            char path[64];
            snprintf(path, sizeof path, "xl/tables/table%d.xml", tid);
            ns_zip_add(w->zip, path, tx.data, tx.len);
            nsb_free(&tx);
            nsb_printf(&w->ct, "<Override PartName=\"/xl/tables/table%d.xml\" ContentType=\"" CT_BASE "table+xml\"/>", tid);
            nsb_printf(&rels, "<Relationship Id=\"rId%d\" Type=\"" REL_BASE "table\" Target=\"../tables/table%d.xml\"/>", rid, tid);
            nsb_printf(&x, "<tablePart r:id=\"rId%d\"/>", rid++);
        }
        nsb_puts(&x, "</tableParts>");
    }
    nsb_puts(&x, "</worksheet>");
    char path[64];
    snprintf(path, sizeof path, "xl/worksheets/sheet%zu.xml", idx + 1);
    ns_zip_add(w->zip, path, x.data, x.len);
    if (rels.len) {
        NsBuf rx = {0};
        nsb_puts(&rx, XML_HEAD "<Relationships xmlns=\"" NS_PKG_REL "\">");
        nsb_put(&rx, rels.data, rels.len);
        nsb_puts(&rx, "</Relationships>");
        snprintf(path, sizeof path, "xl/worksheets/_rels/sheet%zu.xml.rels", idx + 1);
        ns_zip_add(w->zip, path, rx.data, rx.len);
        nsb_free(&rx);
    }
    nsb_free(&x);
    nsb_free(&rels);
}

static void put_defined_name(NsBuf *x, const char *name, int local, bool hidden, const char *formula)
{
    nsb_puts(x, "<definedName name=\"");
    esc(x, name);
    nsb_putc(x, '"');
    if (local >= 0) nsb_printf(x, " localSheetId=\"%d\"", local);
    if (hidden) nsb_puts(x, " hidden=\"1\"");
    nsb_putc(x, '>');
    ns_xml_escape(x, formula, strlen(formula), false);
    nsb_puts(x, "</definedName>");
}

/* Prefix sheet-relative references in print areas with the sheet name. */
static char *qualified(NsBook *b, NsSheet *s, const char *refs)
{
    NsBuf out = {0};
    size_t i = 0, len = strlen(refs);
    while (i < len) {
        while (i < len && (refs[i] == ' ' || refs[i] == ',')) i++;
        size_t st = i;
        while (i < len && refs[i] != ',' && refs[i] != ' ') i++;
        if (i == st) break;
        NsArea a;
        if (!ns_parse_area(b, s, refs + st, i - st, &a)) continue;
        char *t = ns_area_to_text(b, &a, true, true);
        if (out.len) nsb_putc(&out, ',');
        nsb_puts(&out, t);
        free(t);
    }
    return out.data ? nsb_detach(&out) : ns_strdup("");
}

bool ns_xlsx_write(NsBook *b, NsBuf *out, char *err, size_t errlen)
{
    (void)err;
    (void)errlen;
    ns_recalc(b, true);
    NsZipWriter zip = {0};
    Wr w;
    memset(&w, 0, sizeof w);
    w.zip = &zip;
    w.dxfs = nj_arr();
    for (size_t i = 0; i < b->nsheets; i++) {
        NsSheet *s = b->sheets[i];
        nsb_printf(&w.ct, "<Override PartName=\"/xl/worksheets/sheet%zu.xml\" ContentType=\"" CT_BASE "worksheet+xml\"/>", i + 1);
        write_sheet(b, s, i, &w);
    }
    /* workbook */
    NsBuf x = {0};
    nsb_puts(&x, XML_HEAD "<workbook xmlns=\"" NS_MAIN "\" xmlns:r=\"" NS_REL "\">");
    nsb_puts(&x, "<workbookPr defaultThemeVersion=\"166925\"/>");
    NsJson *wp = nj_get(b->meta, "protection");
    if (wp && nj_get_bool(wp, "structure", false)) {
        nsb_puts(&x, "<workbookProtection lockStructure=\"1\"");
        static const char *const keys[] = {"workbookAlgorithmName", "workbookHashValue", "workbookSaltValue", "workbookSpinCount", "workbookPassword"};
        for (size_t k = 0; k < NS_COUNT(keys); k++) {
            const char *v = nj_get_str(wp, keys[k], NULL);
            if (v) { nsb_printf(&x, " %s=\"", keys[k]); esc(&x, v); nsb_putc(&x, '"'); }
        }
        nsb_puts(&x, "/>");
    }
    nsb_printf(&x, "<bookViews><workbookView activeTab=\"%u\"/></bookViews><sheets>", b->active);
    for (size_t i = 0; i < b->nsheets; i++) {
        NsSheet *s = b->sheets[i];
        nsb_puts(&x, "<sheet name=\"");
        esc(&x, s->name);
        nsb_printf(&x, "\" sheetId=\"%u\"", s->id);
        if (s->visibility == NS_VIS_HIDDEN) nsb_puts(&x, " state=\"hidden\"");
        if (s->visibility == NS_VIS_VERY_HIDDEN) nsb_puts(&x, " state=\"veryHidden\"");
        nsb_printf(&x, " r:id=\"rId%zu\"/>", i + 1);
    }
    nsb_puts(&x, "</sheets>");
    NsBuf dn = {0};
    for (size_t i = 0; i < b->nnames; i++) {
        NsName *n = b->names[i];
        int local = n->scope ? ns_book_sheet_index(b, n->scope) : -1;
        NsSheet *home = n->scope ? ns_book_sheet_by_id(b, n->scope) : b->sheets[0];
        char *text = n->ast ? ns_formula_to_file_text_at(b, home, 0, 0, n->ast) : ns_strdup(n->formula ? n->formula : "");
        /* Names refer to their sheet explicitly in files. */
        put_defined_name(&dn, n->name, local, n->hidden, text);
        free(text);
    }
    for (size_t i = 0; i < b->nsheets; i++) {
        NsSheet *s = b->sheets[i];
        NsJson *print = nj_get(s->meta, "print");
        const char *area = nj_get_str(print, "area", NULL), *titles = nj_get_str(print, "titles", NULL);
        if (area && *area) { char *q = qualified(b, s, area); if (*q) put_defined_name(&dn, "_xlnm.Print_Area", (int)i, false, q); free(q); }
        if (titles && *titles) { char *q = qualified(b, s, titles); if (*q) put_defined_name(&dn, "_xlnm.Print_Titles", (int)i, false, q); free(q); }
        NsJson *filter = nj_get(s->meta, "filter");
        const char *fref = nj_get_str(filter, "ref", NULL);
        if (fref && *fref) { char *q = qualified(b, s, fref); if (*q) put_defined_name(&dn, "_xlnm._FilterDatabase", (int)i, true, q); free(q); }
    }
    if (dn.len) { nsb_puts(&x, "<definedNames>"); nsb_put(&x, dn.data, dn.len); nsb_puts(&x, "</definedNames>"); }
    nsb_free(&dn);
    nsb_printf(&x, "<calcPr calcId=\"191029\"%s%s", b->calc_mode == NS_CALC_MANUAL ? " calcMode=\"manual\"" : "",
               b->calc_mode == NS_CALC_AUTO_NO_TABLES ? " calcMode=\"autoNoTable\"" : "");
    if (b->iterative) nsb_printf(&x, " iterate=\"1\" iterateCount=\"%d\" iterateDelta=\"%g\"", b->max_iter, b->max_change);
    nsb_puts(&x, "/></workbook>");
    ns_zip_add(&zip, "xl/workbook.xml", x.data, x.len);
    nsb_clear(&x);

    /* styles (after sheets, which collect conditional-format dxfs) */
    write_styles(b, &x, w.dxfs);
    ns_zip_add(&zip, "xl/styles.xml", x.data, x.len);
    nsb_clear(&x);

    /* shared strings */
    nsb_printf(&x, XML_HEAD "<sst xmlns=\"" NS_MAIN "\" count=\"%zu\" uniqueCount=\"%zu\">", w.sst.n, w.sst.n);
    for (size_t i = 0; i < w.sst.n; i++) {
        const char *sv = w.sst.strs[i];
        size_t ln = w.sst.lens[i];
        bool space = ln && (sv[0] == ' ' || sv[ln - 1] == ' ' || memchr(sv, '\n', ln));
        nsb_puts(&x, space ? "<si><t xml:space=\"preserve\">" : "<si><t>");
        ns_xml_escape(&x, sv, ln, false);
        nsb_puts(&x, "</t></si>");
    }
    nsb_puts(&x, "</sst>");
    ns_zip_add(&zip, "xl/sharedStrings.xml", x.data, x.len);
    nsb_clear(&x);

    /* workbook relationships */
    nsb_puts(&x, XML_HEAD "<Relationships xmlns=\"" NS_PKG_REL "\">");
    for (size_t i = 0; i < b->nsheets; i++)
        nsb_printf(&x, "<Relationship Id=\"rId%zu\" Type=\"" REL_BASE "worksheet\" Target=\"worksheets/sheet%zu.xml\"/>", i + 1, i + 1);
    size_t next = b->nsheets + 1;
    nsb_printf(&x, "<Relationship Id=\"rId%zu\" Type=\"" REL_BASE "styles\" Target=\"styles.xml\"/>", next++);
    nsb_printf(&x, "<Relationship Id=\"rId%zu\" Type=\"" REL_BASE "sharedStrings\" Target=\"sharedStrings.xml\"/>", next++);
    if (w.dynamic) nsb_printf(&x, "<Relationship Id=\"rId%zu\" Type=\"" REL_BASE "sheetMetadata\" Target=\"metadata.xml\"/>", next++);
    nsb_puts(&x, "</Relationships>");
    ns_zip_add(&zip, "xl/_rels/workbook.xml.rels", x.data, x.len);
    nsb_clear(&x);

    if (w.dynamic) {
        nsb_puts(&x, XML_HEAD "<metadata xmlns=\"" NS_MAIN "\" xmlns:xda=\"http://schemas.microsoft.com/office/spreadsheetml/2017/dynamicarray\">"
                     "<metadataTypes count=\"1\"><metadataType name=\"XLDAPR\" minSupportedVersion=\"120000\" copy=\"1\" pasteAll=\"1\" "
                     "pasteValues=\"1\" merge=\"1\" splitFirst=\"1\" rowColShift=\"1\" clearFormats=\"1\" clearComments=\"1\" assign=\"1\" "
                     "coerce=\"1\" cellMeta=\"1\"/></metadataTypes><futureMetadata name=\"XLDAPR\" count=\"1\"><bk><extLst>"
                     "<ext uri=\"{bdbb8cdc-fa1e-496e-a857-3c3f30c029c3}\"><xda:dynamicArrayProperties fDynamic=\"1\" fCollapsed=\"0\"/>"
                     "</ext></extLst></bk></futureMetadata><cellMetadata count=\"1\"><bk><rc t=\"1\" v=\"0\"/></bk></cellMetadata></metadata>");
        ns_zip_add(&zip, "xl/metadata.xml", x.data, x.len);
        nsb_clear(&x);
    }

    /* document properties */
    NsJson *props = nj_get(b->meta, "props");
    char now[32];
    ns_iso_timestamp(now);
    nsb_puts(&x, XML_HEAD "<cp:coreProperties xmlns:cp=\"http://schemas.openxmlformats.org/package/2006/metadata/core-properties\" "
                 "xmlns:dc=\"http://purl.org/dc/elements/1.1/\" xmlns:dcterms=\"http://purl.org/dc/terms/\" "
                 "xmlns:xsi=\"http://www.w3.org/2001/XMLSchema-instance\">");
    static const struct { const char *key, *tag; } pm[] = {{"title", "dc:title"}, {"subject", "dc:subject"}, {"author", "dc:creator"},
                                                          {"keywords", "cp:keywords"}, {"description", "dc:description"}, {"category", "cp:category"}};
    for (size_t i = 0; i < NS_COUNT(pm); i++) {
        const char *v = nj_get_str(props, pm[i].key, NULL);
        if (!v || !*v) continue;
        nsb_printf(&x, "<%s>", pm[i].tag);
        ns_xml_escape(&x, v, strlen(v), false);
        nsb_printf(&x, "</%s>", pm[i].tag);
    }
    const char *created = nj_get_str(props, "created", now);
    nsb_printf(&x, "<dcterms:created xsi:type=\"dcterms:W3CDTF\">%s</dcterms:created>"
                   "<dcterms:modified xsi:type=\"dcterms:W3CDTF\">%s</dcterms:modified></cp:coreProperties>", created, now);
    ns_zip_add(&zip, "docProps/core.xml", x.data, x.len);
    nsb_clear(&x);
    nsb_puts(&x, XML_HEAD "<Properties xmlns=\"http://schemas.openxmlformats.org/officeDocument/2006/extended-properties\">"
                 "<Application>Native Sheet</Application></Properties>");
    ns_zip_add(&zip, "docProps/app.xml", x.data, x.len);
    nsb_clear(&x);

    /* native extension part */
    NsJson *native = nj_obj();
    nj_set(native, "format", nj_str("native-sheet/1"));
    NsJson *book = nj_obj();
    for (size_t i = 0; i < b->meta->count; i++) nj_set(book, b->meta->keys[i], nj_clone(b->meta->items[i]));
    nj_set(native, "book", book);
    NsJson *sheets = nj_arr();
    for (size_t i = 0; i < b->nsheets; i++) {
        NsJson *sj = nj_obj();
        nj_set(sj, "name", nj_str(b->sheets[i]->name));
        if (b->sheets[i]->kind == NS_SHEET_CHART) nj_set(sj, "kind", nj_str("chart"));
        nj_set(sj, "meta", nj_clone(b->sheets[i]->meta));
        nj_push(sheets, sj);
    }
    nj_set(native, "sheets", sheets);
    char *njs = nj_to_string(native);
    nj_free(native);
    ns_zip_add(&zip, "xl/nativesheet.json", njs, strlen(njs));
    free(njs);

    /* package relationships and content types */
    nsb_puts(&x, XML_HEAD "<Relationships xmlns=\"" NS_PKG_REL "\">"
                 "<Relationship Id=\"rId1\" Type=\"" REL_BASE "officeDocument\" Target=\"xl/workbook.xml\"/>"
                 "<Relationship Id=\"rId2\" Type=\"http://schemas.openxmlformats.org/package/2006/relationships/metadata/core-properties\" Target=\"docProps/core.xml\"/>"
                 "<Relationship Id=\"rId3\" Type=\"" REL_BASE "extended-properties\" Target=\"docProps/app.xml\"/>"
                 "<Relationship Id=\"rId4\" Type=\"urn:native-sheet:metadata\" Target=\"xl/nativesheet.json\"/>"
                 "</Relationships>");
    ns_zip_add(&zip, "_rels/.rels", x.data, x.len);
    nsb_clear(&x);
    nsb_puts(&x, XML_HEAD "<Types xmlns=\"http://schemas.openxmlformats.org/package/2006/content-types\">"
                 "<Default Extension=\"rels\" ContentType=\"application/vnd.openxmlformats-package.relationships+xml\"/>"
                 "<Default Extension=\"xml\" ContentType=\"application/xml\"/>"
                 "<Default Extension=\"vml\" ContentType=\"application/vnd.openxmlformats-officedocument.vmlDrawing\"/>"
                 "<Default Extension=\"json\" ContentType=\"application/json\"/>"
                 "<Override PartName=\"/xl/workbook.xml\" ContentType=\"" CT_BASE "sheet.main+xml\"/>"
                 "<Override PartName=\"/xl/styles.xml\" ContentType=\"" CT_BASE "styles+xml\"/>"
                 "<Override PartName=\"/xl/sharedStrings.xml\" ContentType=\"" CT_BASE "sharedStrings+xml\"/>"
                 "<Override PartName=\"/docProps/core.xml\" ContentType=\"application/vnd.openxmlformats-package.core-properties+xml\"/>"
                 "<Override PartName=\"/docProps/app.xml\" ContentType=\"application/vnd.openxmlformats-officedocument.extended-properties+xml\"/>");
    if (w.dynamic) nsb_puts(&x, "<Override PartName=\"/xl/metadata.xml\" ContentType=\"" CT_BASE "sheetMetadata+xml\"/>");
    nsb_put(&x, w.ct.data, w.ct.len);
    nsb_puts(&x, "</Types>");
    ns_zip_add(&zip, "[Content_Types].xml", x.data, x.len);
    nsb_free(&x);
    nsb_free(&w.ct);
    sst_free(&w.sst);
    nj_free(w.dxfs);
    ns_zip_finish(&zip, out);
    return true;
}
