#include "ns_core.h"

#include <ctype.h>

const char *const ns_border_style_names[14] = {
    "none", "thin", "medium", "dashed", "dotted", "thick", "double", "hair",
    "mediumDashed", "dashDot", "mediumDashDot", "dashDotDot", "mediumDashDotDot", "slantDashDot"};

/* ===================================================================== */
/* Book and sheets                                                        */
/* ===================================================================== */

void ns_style_default(NsStyle *st)
{
    memset(st, 0, sizeof *st);
    snprintf(st->font, sizeof st->font, "Calibri");
    st->size = 11;
    st->color = NS_NOCOLOR;
    st->fill = NS_NOCOLOR;
    for (int i = 0; i < NS_BD_COUNT; i++) st->border[i].color = NS_NOCOLOR;
    st->locked = 1;
}

NsBook *ns_book_new_empty(void)
{
    NsBook *b = ns_alloc(sizeof *b);
    b->next_sheet_id = 1;
    b->meta = nj_obj();
    b->max_iter = 100;
    b->max_change = 0.001;
    NsStyle st;
    ns_style_default(&st);
    ns_numfmt_intern(b, "General");
    ns_style_intern(b, &st);
    return b;
}

NsBook *ns_book_new(void)
{
    NsBook *b = ns_book_new_empty();
    ns_book_add_sheet(b, "Sheet1", -1);
    return b;
}

static void sheet_clear_cells(NsBook *b, NsSheet *s)
{
    for (uint32_t r = 0; r < s->nrows; r++) {
        NsRow *row = &s->rows[r];
        for (uint32_t i = 0; i < row->n; i++) {
            NsCell *c = &row->cells[i];
            if (c->f) ns_formula_free(b, c->f);
            nv_release(&c->v);
        }
        free(row->cells);
    }
    free(s->rows);
    s->rows = NULL;
    s->nrows = 0;
    s->nspills = 0;
}

static void sheet_free(NsBook *b, NsSheet *s)
{
    sheet_clear_cells(b, s);
    free(s->rowdim);
    free(s->coldim);
    free(s->merges);
    free(s->spills);
    free(s->colformulas);
    nj_free(s->meta);
    free(s->name);
    free(s);
}

static void name_free(NsName *n)
{
    free(n->name);
    free(n->formula);
    free(n->comment);
    ns_arena_free(&n->arena);
    free(n);
}

void ns_book_free(NsBook *b)
{
    if (!b) return;
    ns_deps_free(b); /* first, so freeing each formula skips unindexing it */
    for (size_t i = 0; i < b->nsheets; i++) sheet_free(b, b->sheets[i]);
    free(b->sheets);
    free(b->dirty);
    free(b->volatiles);
    for (size_t i = 0; i < b->nnames; i++) name_free(b->names[i]);
    free(b->names);
    free(b->styles);
    for (size_t i = 0; i < b->nnumfmts; i++) free(b->numfmts[i]);
    free(b->numfmts);
    free(b->formulas);
    free(b->changes);
    nj_free(b->meta);
    ns_arena_free(&b->eval_arena);
    free(b);
}

bool ns_sheet_name_valid(const char *name, char *err, size_t errlen)
{
    size_t len = strlen(name);
    if (len == 0 || ns_utf8_count(name, len) > 31) {
        if (err) snprintf(err, errlen, "sheet names must be 1 to 31 characters");
        return false;
    }
    if (name[0] == '\'' || name[len - 1] == '\'') {
        if (err) snprintf(err, errlen, "sheet names cannot begin or end with an apostrophe");
        return false;
    }
    for (size_t i = 0; i < len; i++) {
        if (strchr("\\/?*[]:", name[i]) || (unsigned char)name[i] < 0x20) {
            if (err) snprintf(err, errlen, "sheet names cannot contain \\ / ? * [ ] :");
            return false;
        }
    }
    if (ns_stricmp(name, "History") == 0) {
        if (err) snprintf(err, errlen, "\"History\" is a reserved sheet name");
        return false;
    }
    return true;
}

NsSheet *ns_book_sheet_by_id(const NsBook *b, uint32_t id)
{
    for (size_t i = 0; i < b->nsheets; i++)
        if (b->sheets[i]->id == id) return b->sheets[i];
    return NULL;
}

int ns_book_sheet_index(const NsBook *b, uint32_t id)
{
    for (size_t i = 0; i < b->nsheets; i++)
        if (b->sheets[i]->id == id) return (int)i;
    return -1;
}

NsSheet *ns_book_sheet_by_name(const NsBook *b, const char *name, size_t len)
{
    for (size_t i = 0; i < b->nsheets; i++) {
        const char *n = b->sheets[i]->name;
        if (ns_strcasecmp_n(n, strlen(n), name, len) == 0) return b->sheets[i];
    }
    return NULL;
}

char *ns_book_unique_sheet_name(const NsBook *b, const char *base)
{
    if (!ns_book_sheet_by_name(b, base, strlen(base))) return ns_strdup(base);
    NsBuf buf = {0};
    for (int k = 2;; k++) {
        nsb_clear(&buf);
        nsb_printf(&buf, "%.*s (%d)", 24, base, k);
        if (!ns_book_sheet_by_name(b, buf.data, buf.len)) return nsb_detach(&buf);
    }
}

NsSheet *ns_book_add_sheet(NsBook *b, const char *name, int index)
{
    NsSheet *s = ns_alloc(sizeof *s);
    s->id = b->next_sheet_id++;
    s->book = b;
    s->def_row_h = 20;
    s->def_col_w = 64;
    s->meta = nj_obj();
    if (name && *name && ns_sheet_name_valid(name, NULL, 0)) {
        s->name = ns_book_unique_sheet_name(b, name);
    } else {
        for (uint32_t k = (uint32_t)b->nsheets + 1;; k++) {
            char tmp[32];
            snprintf(tmp, sizeof tmp, "Sheet%u", k);
            if (!ns_book_sheet_by_name(b, tmp, strlen(tmp))) { s->name = ns_strdup(tmp); break; }
        }
    }
    if (b->nsheets + 1 > b->sheets_cap) b->sheets = ns_grow(b->sheets, &b->sheets_cap, b->nsheets + 1, sizeof *b->sheets);
    if (index < 0 || (size_t)index > b->nsheets) index = (int)b->nsheets;
    memmove(b->sheets + index + 1, b->sheets + index, (b->nsheets - (size_t)index) * sizeof *b->sheets);
    b->sheets[index] = s;
    b->nsheets++;
    b->version++;
    b->needs_full_calc = true;
    return s;
}

bool ns_book_delete_sheet(NsBook *b, uint32_t id)
{
    int idx = ns_book_sheet_index(b, id);
    if (idx < 0 || b->nsheets <= 1) return false;
    NsSheet *s = b->sheets[idx];
    memmove(b->sheets + idx, b->sheets + idx + 1, (b->nsheets - (size_t)idx - 1) * sizeof *b->sheets);
    b->nsheets--;
    /* Names scoped to the sheet go with it. */
    for (size_t i = 0; i < b->nnames;) {
        if (b->names[i]->scope == id) {
            name_free(b->names[i]);
            memmove(b->names + i, b->names + i + 1, (b->nnames - i - 1) * sizeof *b->names);
            b->nnames--;
        } else {
            i++;
        }
    }
    sheet_free(b, s);
    if (b->active >= b->nsheets) b->active = (uint32_t)b->nsheets - 1;
    ns_book_reparse_all(b); /* references to the sheet become #REF! */
    b->version++;
    return true;
}

bool ns_book_move_sheet(NsBook *b, uint32_t id, int to)
{
    int idx = ns_book_sheet_index(b, id);
    if (idx < 0) return false;
    if (to < 0) to = 0;
    if ((size_t)to >= b->nsheets) to = (int)b->nsheets - 1;
    NsSheet *s = b->sheets[idx];
    uint32_t active_id = b->sheets[b->active]->id;
    memmove(b->sheets + idx, b->sheets + idx + 1, (b->nsheets - (size_t)idx - 1) * sizeof *b->sheets);
    memmove(b->sheets + to + 1, b->sheets + to, (b->nsheets - 1 - (size_t)to) * sizeof *b->sheets);
    b->sheets[to] = s;
    b->active = (uint32_t)ns_book_sheet_index(b, active_id);
    b->version++;
    return true;
}

bool ns_book_rename_sheet(NsBook *b, uint32_t id, const char *name, char *err, size_t errlen)
{
    NsSheet *s = ns_book_sheet_by_id(b, id);
    if (!s) { snprintf(err, errlen, "no such sheet"); return false; }
    if (!ns_sheet_name_valid(name, err, errlen)) return false;
    NsSheet *other = ns_book_sheet_by_name(b, name, strlen(name));
    if (other && other != s) { snprintf(err, errlen, "a sheet named \"%s\" already exists", name); return false; }
    free(s->name);
    s->name = ns_strdup(name);
    /* Formula text embeds sheet names; regenerate it. */
    for (size_t i = 0; i < b->nformulas; i++) {
        NsFormula *f = b->formulas[i];
        char *t = ns_formula_to_text(b, f->sheet, f->ast, 0, 0);
        free(f->text);
        f->text = t;
    }
    for (size_t i = 0; i < b->nnames; i++) {
        NsName *n = b->names[i];
        if (!n->ast) continue;
        NsSheet *home = n->scope ? ns_book_sheet_by_id(b, n->scope) : b->sheets[0];
        char *t = ns_formula_to_text(b, home, n->ast, 0, 0);
        free(n->formula);
        n->formula = t;
    }
    b->version++;
    return true;
}

/* ===================================================================== */
/* Cell storage                                                           */
/* ===================================================================== */

static NsRow *row_get(const NsSheet *s, uint32_t r) { return r < s->nrows ? &s->rows[r] : NULL; }

static long row_find(const NsRow *row, uint32_t c, bool *found)
{
    long lo = 0, hi = (long)row->n - 1;
    while (lo <= hi) {
        long mid = (lo + hi) / 2;
        uint32_t mc = row->cells[mid].col;
        if (mc == c) { *found = true; return mid; }
        if (mc < c) lo = mid + 1;
        else hi = mid - 1;
    }
    *found = false;
    return lo;
}

NsCell *ns_cell_get(const NsSheet *s, uint32_t r, uint32_t c)
{
    NsRow *row = row_get(s, r);
    if (!row || !row->n) return NULL;
    bool found;
    long i = row_find(row, c, &found);
    return found ? &row->cells[i] : NULL;
}

NsCell *ns_cell_touch(NsSheet *s, uint32_t r, uint32_t c)
{
    if (r >= NS_MAX_ROWS || c >= NS_MAX_COLS) return NULL;
    if (r >= s->nrows) {
        uint32_t n = s->nrows ? s->nrows : 64;
        while (n <= r) n *= 2;
        if (n > NS_MAX_ROWS) n = NS_MAX_ROWS;
        s->rows = ns_realloc(s->rows, (size_t)n * sizeof(NsRow));
        memset(s->rows + s->nrows, 0, (size_t)(n - s->nrows) * sizeof(NsRow));
        s->nrows = n;
    }
    NsRow *row = &s->rows[r];
    bool found;
    long i = row_find(row, c, &found);
    if (found) return &row->cells[i];
    uint32_t inherited = 0;
    if (r < s->nrowdim && s->rowdim[r].style) inherited = s->rowdim[r].style;
    else if (c < s->ncoldim && s->coldim[c].style) inherited = s->coldim[c].style;
    if (row->n + 1 > row->cap) {
        uint32_t cap = row->cap ? row->cap * 2 : 4;
        row->cells = ns_realloc(row->cells, (size_t)cap * sizeof(NsCell));
        row->cap = cap;
    }
    memmove(row->cells + i + 1, row->cells + i, (size_t)(row->n - (uint32_t)i) * sizeof(NsCell));
    NsCell *cell = &row->cells[i];
    memset(cell, 0, sizeof *cell);
    cell->col = c;
    cell->style = inherited;
    row->n++;
    /* Pointers into this row moved; formulas keep (row,col), not pointers. */
    return cell;
}

void ns_cell_remove(NsSheet *s, uint32_t r, uint32_t c)
{
    NsRow *row = row_get(s, r);
    if (!row) return;
    bool found;
    long i = row_find(row, c, &found);
    if (!found) return;
    NsCell *cell = &row->cells[i];
    if (cell->f) ns_formula_free(s->book, cell->f);
    nv_release(&cell->v);
    memmove(row->cells + i, row->cells + i + 1, (size_t)(row->n - (uint32_t)i - 1) * sizeof(NsCell));
    row->n--;
}

bool ns_cell_has_content(const NsCell *cell)
{
    return cell && (cell->f || cell->v.t != NV_BLANK);
}

NsFormula *ns_spill_owner(const NsSheet *s, uint32_t r, uint32_t c)
{
    for (size_t i = 0; i < s->nspills; i++) {
        NsFormula *f = s->spills[i];
        if (!(f->flags & NS_F_SPILLED)) continue;
        if (r >= f->row && r < f->row + f->spill_r && c >= f->col && c < f->col + f->spill_c) return f;
    }
    return NULL;
}

static NsValue formula_scalar(const NsFormula *f, uint32_t dr, uint32_t dc)
{
    if (f->result.t == NV_ARR) {
        if (!(f->flags & NS_F_SPILLED)) return nv_err(NE_SPILL);
        if (dr < f->result.a->rows && dc < f->result.a->cols) return NS_AT(f->result.a, dr, dc);
        return nv_blank();
    }
    if (dr || dc) return nv_blank();
    return f->result;
}

NsValue ns_sheet_value(const NsSheet *s, uint32_t r, uint32_t c)
{
    NsCell *cell = ns_cell_get(s, r, c);
    if (cell && cell->f) return formula_scalar(cell->f, 0, 0);
    if (cell && cell->v.t != NV_BLANK) return cell->v;
    if (s->nspills) {
        NsFormula *f = ns_spill_owner(s, r, c);
        if (f) return formula_scalar(f, r - f->row, c - f->col);
    }
    return nv_blank();
}

uint32_t ns_cell_style(const NsSheet *s, uint32_t r, uint32_t c)
{
    NsCell *cell = ns_cell_get(s, r, c);
    if (cell) return cell->style;
    if (r < s->nrowdim && s->rowdim[r].style) return s->rowdim[r].style;
    if (c < s->ncoldim && s->coldim[c].style) return s->coldim[c].style;
    return 0;
}

void ns_set_cell_style(NsSheet *s, uint32_t r, uint32_t c, uint32_t style)
{
    NsCell *cell = ns_cell_get(s, r, c);
    if (!cell) {
        if (style == ns_cell_style(s, r, c)) return;
        cell = ns_cell_touch(s, r, c);
        if (!cell) return;
    }
    cell->style = style;
    if (style == 0 && !ns_cell_has_content(cell) &&
        !(r < s->nrowdim && s->rowdim[r].style) && !(c < s->ncoldim && s->coldim[c].style))
        ns_cell_remove(s, r, c);
    s->book->version++;
}

/* ===================================================================== */
/* Content edits                                                          */
/* ===================================================================== */

static void cell_drop_content(NsBook *b, NsSheet *s, NsCell *cell)
{
    if (cell->f) {
        ns_formula_free(b, cell->f);
        cell->f = NULL;
    }
    nv_release(&cell->v);
    (void)s;
}

void ns_set_value(NsBook *b, NsSheet *s, uint32_t r, uint32_t c, NsValue v)
{
    NsCell *cell = ns_cell_touch(s, r, c);
    if (!cell) return;
    cell_drop_content(b, s, cell);
    cell = ns_cell_get(s, r, c);
    cell->v = nv_persist(v);
    if (cell->v.t == NV_BLANK && cell->style == 0) ns_cell_remove(s, r, c);
    ns_mark_changed(b, s->id, r, c, r, c);
}

void ns_clear_contents(NsBook *b, NsSheet *s, uint32_t r, uint32_t c)
{
    NsCell *cell = ns_cell_get(s, r, c);
    if (!cell || !ns_cell_has_content(cell)) return;
    cell_drop_content(b, s, cell);
    cell = ns_cell_get(s, r, c);
    if (cell && cell->style == 0) ns_cell_remove(s, r, c);
    ns_mark_changed(b, s->id, r, c, r, c);
}

bool ns_set_formula(NsBook *b, NsSheet *s, uint32_t r, uint32_t c, const char *text, size_t len,
                    char *err, size_t errlen)
{
    NsArena arena = {0};
    NsParseError pe = {0};
    NsNode *ast = ns_parse_formula(b, s, r, c, text, len, &arena, &pe);
    if (!ast) {
        if (err) snprintf(err, errlen, "%s (at character %zu)", pe.msg, pe.pos + 1);
        ns_arena_free(&arena);
        return false;
    }
    NsCell *cell = ns_cell_touch(s, r, c);
    if (!cell) { ns_arena_free(&arena); return false; }
    cell_drop_content(b, s, cell);
    NsFormula *f = ns_formula_new(b, s, r, c);
    f->arena = arena;
    f->ast = ast;
    f->text = ns_formula_to_text(b, s, ast, 0, 0);
    cell = ns_cell_get(s, r, c);
    cell->f = f;
    ns_formula_update_deps(b, f);
    ns_formula_mark_dirty(b, f);
    ns_mark_changed(b, s->id, r, c, r, c);
    return true;
}

static bool looks_like_number(const char *t, size_t len)
{
    double d;
    return ns_parse_number_text(t, len, &d, NULL);
}

bool ns_set_input(NsBook *b, NsSheet *s, uint32_t r, uint32_t c, const char *text, size_t len,
                  bool auto_format, char *err, size_t errlen)
{
    if (len > 32767) { snprintf(err, errlen, "cell text is limited to 32767 characters"); return false; }
    if (len > 1 && text[0] == '=') return ns_set_formula(b, s, r, c, text + 1, len - 1, err, errlen);
    if (len == 0) { ns_clear_contents(b, s, r, c); return true; }
    if (text[0] == '\'') {
        NsArena a = {0};
        ns_set_value(b, s, r, c, nv_str(&a, text + 1, len - 1));
        ns_arena_free(&a);
        return true;
    }
    if ((len == 4 || len == 5) && (ns_strcasecmp_n(text, len, "TRUE", 4) == 0 || ns_strcasecmp_n(text, len, "FALSE", 5) == 0)) {
        ns_set_value(b, s, r, c, nv_bool(len == 4));
        return true;
    }
    NsErr e;
    if (text[0] == '#' && ns_err_parse(text, len, &e)) {
        ns_set_value(b, s, r, c, nv_err(e));
        return true;
    }
    double d;
    const char *fmt = NULL;
    if (ns_parse_number_text(text, len, &d, &fmt)) {
        ns_set_value(b, s, r, c, nv_num(d));
        if (auto_format && fmt) {
            uint32_t sid = ns_cell_style(s, r, c);
            const NsStyle *st = ns_style_get(b, sid);
            const char *cur = ns_numfmt_code(b, st->numfmt);
            if (strcmp(cur, "General") == 0) {
                NsStyle ns = *st;
                ns.numfmt = ns_numfmt_intern(b, fmt);
                ns_set_cell_style(s, r, c, ns_style_intern(b, &ns));
            }
        }
        return true;
    }
    if (!ns_utf8_valid(text, len)) { snprintf(err, errlen, "text is not valid UTF-8"); return false; }
    NsArena a = {0};
    ns_set_value(b, s, r, c, nv_str(&a, text, len));
    ns_arena_free(&a);
    return true;
}

/* ===================================================================== */
/* Input and display text                                                 */
/* ===================================================================== */

char *ns_cell_input(const NsBook *b, const NsSheet *s, uint32_t r, uint32_t c)
{
    NsCell *cell = ns_cell_get(s, r, c);
    NsBuf out = {0};
    if (!cell) return ns_strdup("");
    if (cell->f) {
        nsb_putc(&out, '=');
        nsb_puts(&out, cell->f->text);
        return nsb_detach(&out);
    }
    NsValue v = cell->v;
    switch (v.t) {
    case NV_NUM: {
        const char *code = ns_numfmt_code(b, ns_style_get(b, cell->style)->numfmt);
        if (ns_numfmt_is_date(code) && v.n >= 0) {
            bool has_date = v.n >= 1, has_time = v.n != floor(v.n);
            NsValue tmp = v;
            if (has_date && has_time) ns_numfmt_render("yyyy-mm-dd h:mm:ss", tmp, &out, NULL);
            else if (has_date) ns_numfmt_render("yyyy-mm-dd", tmp, &out, NULL);
            else ns_numfmt_render("h:mm:ss", tmp, &out, NULL);
            return nsb_detach(&out);
        }
        char tmp[64];
        if (ns_numfmt_is_percent(code)) {
            ns_format_general(v.n * 100, 15, tmp, sizeof tmp);
            nsb_printf(&out, "%s%%", tmp);
        } else {
            ns_format_general(v.n, 15, tmp, sizeof tmp);
            nsb_puts(&out, tmp);
        }
        return nsb_detach(&out);
    }
    case NV_STR: {
        const char *t = v.s->s;
        size_t n = v.s->len;
        NsErr e;
        bool needs_quote = (n && (t[0] == '=' || t[0] == '\'')) || looks_like_number(t, n) ||
                           (n == 4 && ns_strcasecmp_n(t, n, "TRUE", 4) == 0) ||
                           (n == 5 && ns_strcasecmp_n(t, n, "FALSE", 5) == 0) ||
                           (n && t[0] == '#' && ns_err_parse(t, n, &e));
        if (needs_quote) nsb_putc(&out, '\'');
        nsb_put(&out, t, n);
        return nsb_detach(&out);
    }
    case NV_BOOL: return ns_strdup(v.b ? "TRUE" : "FALSE");
    case NV_ERR: return ns_strdup(ns_err_name((NsErr)v.err));
    default: return ns_strdup("");
    }
}

char *ns_value_display(const NsBook *b, NsValue v, uint32_t style, uint32_t *color)
{
    if (color) *color = NS_NOCOLOR;
    switch (v.t) {
    case NV_BLANK: case NV_MISSING: return ns_strdup("");
    case NV_BOOL: return ns_strdup(v.b ? "TRUE" : "FALSE");
    case NV_ERR: return ns_strdup(ns_err_name((NsErr)v.err));
    case NV_NUM: case NV_STR: {
        NsBuf out = {0};
        const char *code = ns_numfmt_code(b, ns_style_get(b, style)->numfmt);
        ns_numfmt_render(code, v, &out, color);
        return nsb_detach(&out);
    }
    case NV_LAMBDA: return ns_strdup("#CALC!");
    default: return ns_strdup("#VALUE!");
    }
}

char *ns_cell_display(const NsBook *b, const NsSheet *s, uint32_t r, uint32_t c, uint32_t *color)
{
    return ns_value_display(b, ns_sheet_value(s, r, c), ns_cell_style(s, r, c), color);
}

void ns_sheet_used(const NsSheet *s, int64_t *max_row, int64_t *max_col)
{
    int64_t mr = -1, mc = -1;
    for (uint32_t r = 0; r < s->nrows; r++) {
        const NsRow *row = &s->rows[r];
        for (uint32_t i = 0; i < row->n; i++) {
            if (!ns_cell_has_content(&row->cells[i]) && row->cells[i].style == 0) continue;
            mr = r;
            if ((int64_t)row->cells[i].col > mc) mc = row->cells[i].col;
        }
    }
    for (size_t i = 0; i < s->nspills; i++) {
        const NsFormula *f = s->spills[i];
        if (!(f->flags & NS_F_SPILLED)) continue;
        if ((int64_t)(f->row + f->spill_r - 1) > mr) mr = f->row + f->spill_r - 1;
        if ((int64_t)(f->col + f->spill_c - 1) > mc) mc = f->col + f->spill_c - 1;
    }
    *max_row = mr;
    *max_col = mc;
}

void ns_sheet_used_rect(const NsSheet *s, NsRect *rect, bool *empty)
{
    uint32_t r1 = UINT32_MAX, c1 = UINT32_MAX, r2 = 0, c2 = 0;
    bool any = false;
    for (uint32_t r = 0; r < s->nrows; r++) {
        const NsRow *row = &s->rows[r];
        for (uint32_t i = 0; i < row->n; i++) {
            if (!ns_cell_has_content(&row->cells[i])) continue;
            any = true;
            uint32_t c = row->cells[i].col;
            if (r < r1) r1 = r;
            if (r > r2) r2 = r;
            if (c < c1) c1 = c;
            if (c > c2) c2 = c;
        }
    }
    for (size_t i = 0; i < s->nspills; i++) {
        const NsFormula *f = s->spills[i];
        if (!(f->flags & NS_F_SPILLED)) continue;
        any = true;
        if (f->row < r1) r1 = f->row;
        if (f->col < c1) c1 = f->col;
        if (f->row + f->spill_r - 1 > r2) r2 = f->row + f->spill_r - 1;
        if (f->col + f->spill_c - 1 > c2) c2 = f->col + f->spill_c - 1;
    }
    *empty = !any;
    if (any) { rect->r1 = r1; rect->c1 = c1; rect->r2 = r2; rect->c2 = c2; }
    else memset(rect, 0, sizeof *rect);
}

/* ===================================================================== */
/* Dimensions                                                             */
/* ===================================================================== */

static NsDim *dim_get(NsDim **arr, uint32_t *n, uint32_t i, uint32_t max, bool create)
{
    if (i >= max) return NULL;
    if (i >= *n) {
        if (!create) return NULL;
        uint32_t cap = *n ? *n : 64;
        while (cap <= i) cap *= 2;
        if (cap > max) cap = max;
        *arr = ns_realloc(*arr, (size_t)cap * sizeof(NsDim));
        memset(*arr + *n, 0, (size_t)(cap - *n) * sizeof(NsDim));
        *n = cap;
    }
    return &(*arr)[i];
}

NsDim *ns_row_dim(NsSheet *s, uint32_t r, bool create) { return dim_get(&s->rowdim, &s->nrowdim, r, NS_MAX_ROWS, create); }
NsDim *ns_col_dim(NsSheet *s, uint32_t c, bool create) { return dim_get(&s->coldim, &s->ncoldim, c, NS_MAX_COLS, create); }

bool ns_row_visible(const NsSheet *s, uint32_t r)
{
    return !(r < s->nrowdim && (s->rowdim[r].hidden || s->rowdim[r].filtered));
}

bool ns_col_visible(const NsSheet *s, uint32_t c)
{
    return !(c < s->ncoldim && s->coldim[c].hidden);
}

float ns_row_height(const NsSheet *s, uint32_t r)
{
    if (r < s->nrowdim) {
        const NsDim *d = &s->rowdim[r];
        if (d->hidden || d->filtered) return 0;
        if (d->size > 0) return d->size;
    }
    return s->def_row_h;
}

float ns_col_width(const NsSheet *s, uint32_t c)
{
    if (c < s->ncoldim) {
        const NsDim *d = &s->coldim[c];
        if (d->hidden) return 0;
        if (d->size > 0) return d->size;
    }
    return s->def_col_w;
}

/* ===================================================================== */
/* Merges                                                                 */
/* ===================================================================== */

static bool rect_intersects(NsRect a, NsRect b)
{
    return a.r1 <= b.r2 && b.r1 <= a.r2 && a.c1 <= b.c2 && b.c1 <= a.c2;
}

bool ns_merge_add(NsSheet *s, NsRect r, char *err, size_t errlen)
{
    if (r.r1 == r.r2 && r.c1 == r.c2) { snprintf(err, errlen, "select more than one cell to merge"); return false; }
    for (size_t i = 0; i < s->nmerges; i++) {
        if (rect_intersects(s->merges[i], r)) {
            snprintf(err, errlen, "the range overlaps an existing merged range");
            return false;
        }
    }
    NS_PUSH(s->merges, s->nmerges, s->merges_cap, r);
    s->book->version++;
    return true;
}

bool ns_merge_remove_at(NsSheet *s, NsRect r)
{
    bool any = false;
    for (size_t i = 0; i < s->nmerges;) {
        if (rect_intersects(s->merges[i], r)) {
            s->merges[i] = s->merges[--s->nmerges];
            any = true;
        } else {
            i++;
        }
    }
    if (any) s->book->version++;
    return any;
}

const NsRect *ns_merge_find(const NsSheet *s, uint32_t r, uint32_t c)
{
    for (size_t i = 0; i < s->nmerges; i++) {
        const NsRect *m = &s->merges[i];
        if (r >= m->r1 && r <= m->r2 && c >= m->c1 && c <= m->c2) return m;
    }
    return NULL;
}

/* ===================================================================== */
/* Styles                                                                 */
/* ===================================================================== */

static bool style_eq(const NsStyle *a, const NsStyle *b)
{
    return memcmp(a, b, sizeof *a) == 0;
}

static void style_normalise(NsStyle *st)
{
    char font[32] = {0};
    snprintf(font, sizeof font, "%s", st->font);
    memcpy(st->font, font, sizeof font);
    for (int i = 0; i < NS_BD_COUNT; i++) {
        if (st->border[i].style == 0) st->border[i].color = NS_NOCOLOR;
        if (st->border[i].style >= 14) st->border[i].style = 1;
    }
    if (st->size < 1) st->size = 1;
    if (st->size > 409) st->size = 409;
    if (st->indent > 250) st->indent = 250;
}

uint32_t ns_style_intern(NsBook *b, const NsStyle *in)
{
    NsStyle st;
    memset(&st, 0, sizeof st); /* padding bytes must compare equal */
    st = *in;
    NsStyle clean;
    memset(&clean, 0, sizeof clean);
    memcpy(clean.font, st.font, sizeof clean.font);
    clean.size = st.size;
    clean.color = st.color;
    clean.bold = st.bold; clean.italic = st.italic; clean.underline = st.underline;
    clean.strike = st.strike; clean.vert = st.vert;
    clean.fill = st.fill;
    for (int i = 0; i < NS_BD_COUNT; i++) clean.border[i] = st.border[i];
    clean.halign = st.halign; clean.valign = st.valign; clean.wrap = st.wrap;
    clean.shrink = st.shrink; clean.indent = st.indent; clean.rotation = st.rotation;
    clean.numfmt = st.numfmt; clean.locked = st.locked; clean.hidden = st.hidden;
    style_normalise(&clean);
    for (size_t i = 0; i < b->nstyles; i++)
        if (style_eq(&b->styles[i], &clean)) return (uint32_t)i;
    NS_PUSH(b->styles, b->nstyles, b->styles_cap, clean);
    return (uint32_t)(b->nstyles - 1);
}

const NsStyle *ns_style_get(const NsBook *b, uint32_t id)
{
    return id < b->nstyles ? &b->styles[id] : &b->styles[0];
}

uint16_t ns_numfmt_intern(NsBook *b, const char *code)
{
    if (!code || !*code) code = "General";
    for (size_t i = 0; i < b->nnumfmts; i++)
        if (strcmp(b->numfmts[i], code) == 0) return (uint16_t)i;
    if (b->nnumfmts >= 65535) return 0;
    char *dup = ns_strdup(code);
    NS_PUSH(b->numfmts, b->nnumfmts, b->numfmts_cap, dup);
    return (uint16_t)(b->nnumfmts - 1);
}

const char *ns_numfmt_code(const NsBook *b, uint16_t id)
{
    return id < b->nnumfmts ? b->numfmts[id] : "General";
}

uint32_t ns_color_parse(const char *s)
{
    if (!s || s[0] != '#' || strlen(s) != 7) return NS_NOCOLOR;
    char *end;
    unsigned long v = strtoul(s + 1, &end, 16);
    if (*end) return NS_NOCOLOR;
    return (uint32_t)v;
}

static void put_color(NsBuf *out, uint32_t c)
{
    if (c == NS_NOCOLOR) nsb_puts(out, "null");
    else nsb_printf(out, "\"#%06X\"", c & 0xFFFFFFu);
}

static const char *const halign_names[] = {"general", "left", "center", "right", "fill", "justify", "centerContinuous", "distributed"};
static const char *const valign_names[] = {"bottom", "center", "top", "justify", "distributed"};
static const char *const border_keys[NS_BD_COUNT] = {"bl", "br", "bt", "bb", "bu", "bd"};

void ns_style_to_json(const NsBook *b, const NsStyle *st, NsBuf *out)
{
    nsb_puts(out, "{\"font\":");
    nj_write_cstr(out, st->font);
    nsb_printf(out, ",\"size\":%g,\"color\":", st->size);
    put_color(out, st->color);
    nsb_printf(out, ",\"b\":%d,\"i\":%d,\"u\":%d,\"s\":%d,\"va\":%d,\"fill\":", st->bold, st->italic, st->underline, st->strike, st->vert);
    put_color(out, st->fill);
    for (int i = 0; i < NS_BD_COUNT; i++) {
        nsb_printf(out, ",\"%s\":", border_keys[i]);
        if (!st->border[i].style) { nsb_puts(out, "null"); continue; }
        nsb_printf(out, "{\"s\":\"%s\",\"c\":", ns_border_style_names[st->border[i].style]);
        put_color(out, st->border[i].color);
        nsb_putc(out, '}');
    }
    nsb_printf(out, ",\"ha\":\"%s\",\"vat\":\"%s\",\"wrap\":%d,\"shrink\":%d,\"indent\":%d,\"rot\":%d,\"fmt\":",
               halign_names[st->halign < 8 ? st->halign : 0], valign_names[st->valign < 5 ? st->valign : 0],
               st->wrap, st->shrink, st->indent, st->rotation);
    nj_write_cstr(out, ns_numfmt_code(b, st->numfmt));
    nsb_printf(out, ",\"locked\":%d,\"hidden\":%d}", st->locked, st->hidden);
}

static int name_index(const char *const *names, int n, const char *s)
{
    for (int i = 0; i < n; i++)
        if (strcmp(names[i], s) == 0) return i;
    return -1;
}

static bool patch_color(const NsJson *patch, const char *key, uint32_t *dst)
{
    NsJson *j = nj_get(patch, key);
    if (!j) return false;
    *dst = j->type == NJ_STR ? ns_color_parse(j->s) : NS_NOCOLOR;
    return true;
}

bool ns_style_from_json(NsBook *b, const NsStyle *base, const NsJson *patch, NsStyle *out)
{
    *out = *base;
    if (!patch || patch->type != NJ_OBJ) return false;
    const char *font = nj_get_str(patch, "font", NULL);
    if (font && *font) snprintf(out->font, sizeof out->font, "%s", font);
    NsJson *j;
    if ((j = nj_get(patch, "size")) && j->type == NJ_NUM) out->size = (float)j->n;
    if ((j = nj_get(patch, "sizeDelta")) && j->type == NJ_NUM) {
        static const float steps[] = {8, 9, 10, 11, 12, 14, 16, 18, 20, 22, 24, 26, 28, 36, 48, 72};
        float cur = out->size;
        if (j->n > 0) {
            float next = cur + 1;
            for (size_t k = 0; k < NS_COUNT(steps); k++) if (steps[k] > cur) { next = steps[k]; break; }
            out->size = next;
        } else {
            float prev = cur > 1 ? cur - 1 : 1;
            for (size_t k = NS_COUNT(steps); k-- > 0;) if (steps[k] < cur) { prev = steps[k]; break; }
            out->size = prev;
        }
    }
    patch_color(patch, "color", &out->color);
    patch_color(patch, "fill", &out->fill);
    if ((j = nj_get(patch, "b"))) out->bold = (uint8_t)(nj_as_num(j, 0) != 0);
    if ((j = nj_get(patch, "i"))) out->italic = (uint8_t)(nj_as_num(j, 0) != 0);
    if ((j = nj_get(patch, "u"))) out->underline = (uint8_t)NS_MIN(2, (int)nj_as_num(j, 0));
    if ((j = nj_get(patch, "s"))) out->strike = (uint8_t)(nj_as_num(j, 0) != 0);
    if ((j = nj_get(patch, "va"))) out->vert = (uint8_t)NS_MIN(2, (int)nj_as_num(j, 0));
    for (int i = 0; i < NS_BD_COUNT; i++) {
        j = nj_get(patch, border_keys[i]);
        if (!j) continue;
        if (j->type != NJ_OBJ) { out->border[i].style = 0; out->border[i].color = NS_NOCOLOR; continue; }
        int idx = name_index(ns_border_style_names, 14, nj_get_str(j, "s", "thin"));
        out->border[i].style = (uint8_t)(idx < 0 ? 1 : idx);
        out->border[i].color = ns_color_parse(nj_get_str(j, "c", ""));
    }
    const char *ha = nj_get_str(patch, "ha", NULL);
    if (ha) { int k = name_index(halign_names, 8, ha); if (k >= 0) out->halign = (uint8_t)k; }
    const char *vat = nj_get_str(patch, "vat", NULL);
    if (vat) { int k = name_index(valign_names, 5, vat); if (k >= 0) out->valign = (uint8_t)k; }
    if ((j = nj_get(patch, "wrap"))) out->wrap = (uint8_t)(nj_as_num(j, 0) != 0);
    if ((j = nj_get(patch, "shrink"))) out->shrink = (uint8_t)(nj_as_num(j, 0) != 0);
    if ((j = nj_get(patch, "indent"))) out->indent = (uint8_t)NS_MAX(0, NS_MIN(250, (int)nj_as_num(j, 0)));
    if ((j = nj_get(patch, "indentDelta"))) out->indent = (uint8_t)NS_MAX(0, NS_MIN(250, (int)out->indent + (int)nj_as_num(j, 0)));
    if ((j = nj_get(patch, "rot"))) {
        int r = (int)nj_as_num(j, 0);
        out->rotation = (int16_t)((r == 255 || (r >= -90 && r <= 90)) ? r : 0);
    }
    const char *fmt = nj_get_str(patch, "fmt", NULL);
    if (fmt) out->numfmt = ns_numfmt_intern(b, fmt);
    if ((j = nj_get(patch, "locked"))) out->locked = (uint8_t)(nj_as_num(j, 1) != 0);
    if ((j = nj_get(patch, "hidden"))) out->hidden = (uint8_t)(nj_as_num(j, 0) != 0);
    return true;
}

/* ===================================================================== */
/* Names                                                                  */
/* ===================================================================== */

bool ns_name_valid(const char *name, size_t len)
{
    if (len == 0 || len > 255) return false;
    unsigned char c0 = (unsigned char)name[0];
    if (!(isalpha(c0) || c0 == '_' || c0 == '\\' || c0 >= 0x80)) return false;
    for (size_t i = 1; i < len; i++) {
        unsigned char c = (unsigned char)name[i];
        if (!(isalnum(c) || c == '_' || c == '.' || c == '\\' || c == '?' || c >= 0x80)) return false;
    }
    uint32_t r, c;
    if (ns_parse_cell_ref(name, len, &r, &c)) return false;
    if ((len == 1) && (name[0] == 'r' || name[0] == 'R' || name[0] == 'c' || name[0] == 'C')) return false;
    /* R1C1-looking names */
    if ((name[0] == 'R' || name[0] == 'r') && len > 1 && isdigit((unsigned char)name[1])) return false;
    if (ns_strcasecmp_n(name, len, "TRUE", 4) == 0 && len == 4) return false;
    if (ns_strcasecmp_n(name, len, "FALSE", 5) == 0 && len == 5) return false;
    return true;
}

NsName *ns_name_find(const NsBook *b, const char *name, size_t len, uint32_t scope_sheet)
{
    NsName *global = NULL;
    for (size_t i = 0; i < b->nnames; i++) {
        NsName *n = b->names[i];
        if (ns_strcasecmp_n(n->name, strlen(n->name), name, len) != 0) continue;
        if (n->scope == scope_sheet && scope_sheet) return n;
        if (n->scope == 0) global = n;
    }
    return global;
}

static NsName *name_exact(const NsBook *b, const char *name, uint32_t scope, size_t *index)
{
    for (size_t i = 0; i < b->nnames; i++) {
        if (b->names[i]->scope == scope && ns_stricmp(b->names[i]->name, name) == 0) {
            if (index) *index = i;
            return b->names[i];
        }
    }
    return NULL;
}

bool ns_name_set(NsBook *b, const char *name, uint32_t scope, const char *formula, const char *comment,
                 char *err, size_t errlen)
{
    size_t len = strlen(name);
    if (!ns_name_valid(name, len)) {
        snprintf(err, errlen, "\"%s\" is not a valid name", name);
        return false;
    }
    if (ns_func_find(name, len) && strncmp(formula ? formula : "", "LAMBDA", 6) != 0) {
        /* Allowed in other products, but shadowing a function is confusing. */
    }
    NsSheet *home = scope ? ns_book_sheet_by_id(b, scope) : (b->nsheets ? b->sheets[0] : NULL);
    if (!home) { snprintf(err, errlen, "no sheet for name scope"); return false; }
    const char *src = formula ? formula : "";
    if (*src == '=') src++;
    NsArena arena = {0};
    NsParseError pe = {0};
    NsNode *ast = ns_parse_formula(b, home, 0, 0, src, strlen(src), &arena, &pe);
    if (!ast) {
        snprintf(err, errlen, "%s (at character %zu)", pe.msg, pe.pos + 1);
        ns_arena_free(&arena);
        return false;
    }
    NsName *n = name_exact(b, name, scope, NULL);
    if (!n) {
        n = ns_alloc(sizeof *n);
        n->name = ns_strdup(name);
        n->scope = scope;
        NS_PUSH(b->names, b->nnames, b->names_cap, n);
    } else {
        ns_arena_free(&n->arena);
        free(n->formula);
        if (strcmp(n->name, name) != 0) { free(n->name); n->name = ns_strdup(name); }
    }
    n->arena = arena;
    n->ast = ast;
    n->formula = ns_formula_to_text(b, home, ast, 0, 0);
    free(n->comment);
    n->comment = comment ? ns_strdup(comment) : NULL;
    ns_book_reparse_all(b);
    b->version++;
    return true;
}

bool ns_name_delete(NsBook *b, const char *name, uint32_t scope)
{
    size_t idx;
    NsName *n = name_exact(b, name, scope, &idx);
    if (!n) return false;
    name_free(n);
    memmove(b->names + idx, b->names + idx + 1, (b->nnames - idx - 1) * sizeof *b->names);
    b->nnames--;
    ns_book_reparse_all(b);
    b->version++;
    return true;
}

/* Re-parse names and formulas from their text so that sheet ids, function
 * bindings and dependencies reflect the current workbook. */
void ns_book_reparse_all(NsBook *b)
{
    for (size_t i = 0; i < b->nnames; i++) {
        NsName *n = b->names[i];
        NsSheet *home = n->scope ? ns_book_sheet_by_id(b, n->scope) : (b->nsheets ? b->sheets[0] : NULL);
        if (!home) continue;
        NsArena arena = {0};
        NsParseError pe;
        char *src = ns_strdup(n->formula ? n->formula : "");
        NsNode *ast = ns_parse_formula(b, home, 0, 0, src, strlen(src), &arena, &pe);
        free(src);
        if (ast) {
            ns_arena_free(&n->arena);
            n->arena = arena;
            n->ast = ast;
        } else {
            ns_arena_free(&arena);
        }
    }
    for (size_t i = 0; i < b->nformulas; i++) {
        NsFormula *f = b->formulas[i];
        NsArena arena = {0};
        NsParseError pe;
        NsNode *ast = ns_parse_formula(b, f->sheet, f->row, f->col, f->text, strlen(f->text), &arena, &pe);
        if (!ast) { ns_arena_free(&arena); continue; }
        ns_arena_free(&f->arena);
        f->arena = arena;
        f->ast = ast;
        char *t = ns_formula_to_text(b, f->sheet, ast, 0, 0);
        free(f->text);
        f->text = t;
        ns_formula_update_deps(b, f);
    }
    ns_mark_all_dirty(b);
}
