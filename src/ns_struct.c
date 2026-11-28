/* Structural edits (insert/delete rows, columns and cells), copy, move and
 * undo snapshots. */
#include "ns_core.h"

/* ---- reference adjustment across the whole workbook ---- */

static void adjust_everything(NsBook *b, const NsAdjust *adj)
{
    for (size_t i = 0; i < b->nformulas; i++) {
        NsFormula *f = b->formulas[i];
        if (ns_adjust_tree(b, f->ast, adj)) {
            char *t = ns_formula_to_text(b, f->sheet, f->ast, 0, 0);
            free(f->text);
            f->text = t;
        }
    }
    for (size_t i = 0; i < b->nnames; i++) {
        NsName *n = b->names[i];
        if (n->ast && ns_adjust_tree(b, n->ast, adj)) {
            NsSheet *home = n->scope ? ns_book_sheet_by_id(b, n->scope) : b->sheets[0];
            char *t = ns_formula_to_text(b, home, n->ast, 0, 0);
            free(n->formula);
            n->formula = t;
        }
    }
    for (size_t i = 0; i < b->nsheets; i++) ns_adjust_json(b, b->sheets[i], b->sheets[i]->meta, adj);
    if (b->nsheets) ns_adjust_json(b, b->sheets[0], b->meta, adj);
}

static void adjust_merges(NsBook *b, NsSheet *s, const NsAdjust *adj)
{
    for (size_t i = 0; i < s->nmerges;) {
        NsRect m = s->merges[i];
        NsArea a = {s->id, m.r1, m.c1, m.r2, m.c2};
        char *t = ns_area_to_text(b, &a, false, false);
        char *nt = ns_adjust_ref_text(b, s, t, adj);
        free(t);
        if (nt) {
            NsArea na;
            if (*nt && ns_parse_area(b, s, nt, strlen(nt), &na) && !(na.r1 == na.r2 && na.c1 == na.c2)) {
                s->merges[i].r1 = na.r1; s->merges[i].c1 = na.c1;
                s->merges[i].r2 = na.r2; s->merges[i].c2 = na.c2;
                i++;
            } else {
                s->merges[i] = s->merges[--s->nmerges];
            }
            free(nt);
        } else {
            i++;
        }
    }
}

/* After references were rewritten and formulas moved, every formula's
 * precedents are collected again: the trees changed, and structured
 * references depend on the formula's row. */
static void finish_structural(NsBook *b)
{
    for (size_t i = 0; i < b->nformulas; i++) ns_formula_update_deps(b, b->formulas[i]);
    ns_mark_all_dirty(b);
    b->version++;
}

/* ---- row/column moves of raw storage ---- */

static void ensure_rows(NsSheet *s, uint32_t n)
{
    if (n <= s->nrows) return;
    if (n > NS_MAX_ROWS) n = NS_MAX_ROWS;
    s->rows = ns_realloc(s->rows, (size_t)n * sizeof(NsRow));
    memset(s->rows + s->nrows, 0, (size_t)(n - s->nrows) * sizeof(NsRow));
    s->nrows = n;
}

static void free_row_cells(NsBook *b, NsRow *row)
{
    for (uint32_t i = 0; i < row->n; i++) {
        if (row->cells[i].f) ns_formula_free(b, row->cells[i].f);
        nv_release(&row->cells[i].v);
    }
    free(row->cells);
    memset(row, 0, sizeof *row);
}

static bool rows_have_content(const NsSheet *s, uint32_t from, uint32_t to)
{
    for (uint32_t r = from; r <= to && r < s->nrows; r++)
        if (s->rows[r].n) return true;
    return false;
}

static void formulas_shift_home(NsBook *b, NsSheet *s, bool rows, uint32_t at, int64_t delta, uint32_t band1, uint32_t band2)
{
    for (size_t i = 0; i < b->nformulas; i++) {
        NsFormula *f = b->formulas[i];
        if (f->sheet != s) continue;
        if (rows) {
            if (f->row >= at && f->col >= band1 && f->col <= band2) f->row = (uint32_t)((int64_t)f->row + delta);
        } else {
            if (f->col >= at && f->row >= band1 && f->row <= band2) f->col = (uint32_t)((int64_t)f->col + delta);
        }
    }
}

static void rebuild_colformulas(NsBook *b, NsSheet *s)
{
    if (!s->colformulas) return;
    memset(s->colformulas, 0, NS_MAX_COLS * sizeof(uint32_t));
    for (size_t i = 0; i < b->nformulas; i++)
        if (b->formulas[i]->sheet == s) s->colformulas[b->formulas[i]->col]++;
}

static void dims_insert(NsDim **arr, uint32_t *n, uint32_t at, uint32_t count, uint32_t max)
{
    if (at >= *n) return;
    uint32_t need = *n + count;
    if (need > max) need = max;
    *arr = ns_realloc(*arr, (size_t)need * sizeof(NsDim));
    memset(*arr + *n, 0, (size_t)(need - *n) * sizeof(NsDim));
    uint32_t move = *n - at;
    if (at + count + move > need) move = need - at - count;
    memmove(*arr + at + count, *arr + at, (size_t)move * sizeof(NsDim));
    /* Inserted rows take the formatting of the row above, like the usual UI. */
    for (uint32_t i = 0; i < count; i++) {
        NsDim d = at > 0 ? (*arr)[at - 1] : (NsDim){0};
        d.hidden = 0; d.filtered = 0; d.collapsed = 0;
        (*arr)[at + i] = d;
    }
    *n = need;
}

static void dims_delete(NsDim *arr, uint32_t *n, uint32_t at, uint32_t count)
{
    if (at >= *n) return;
    uint32_t end = at + count;
    if (end > *n) end = *n;
    memmove(arr + at, arr + end, (size_t)(*n - end) * sizeof(NsDim));
    memset(arr + *n - (end - at), 0, (size_t)(end - at) * sizeof(NsDim));
}

bool ns_insert_rows(NsBook *b, NsSheet *s, uint32_t at, uint32_t n)
{
    if (n == 0 || at >= NS_MAX_ROWS) return false;
    if (n > NS_MAX_ROWS - at) n = NS_MAX_ROWS - at;
    if (rows_have_content(s, NS_MAX_ROWS - n, NS_MAX_ROWS - 1)) return false;
    NsAdjust adj = {.kind = NS_ADJ_INS_ROWS, .sheet_id = s->id, .at = at, .n = n};
    adjust_everything(b, &adj);
    adjust_merges(b, s, &adj);
    if (at < s->nrows) {
        uint32_t old = s->nrows;
        ensure_rows(s, NS_MIN(NS_MAX_ROWS, old + n));
        uint32_t move = old - at;
        if (at + n + move > s->nrows) move = s->nrows - at - n;
        memmove(s->rows + at + n, s->rows + at, (size_t)move * sizeof(NsRow));
        memset(s->rows + at, 0, (size_t)n * sizeof(NsRow));
    }
    dims_insert(&s->rowdim, &s->nrowdim, at, n, NS_MAX_ROWS);
    formulas_shift_home(b, s, true, at, n, 0, NS_MAX_COLS);
    finish_structural(b);
    return true;
}

bool ns_delete_rows(NsBook *b, NsSheet *s, uint32_t at, uint32_t n)
{
    if (n == 0 || at >= NS_MAX_ROWS) return false;
    if (n > NS_MAX_ROWS - at) n = NS_MAX_ROWS - at;
    for (uint32_t r = at; r < at + n && r < s->nrows; r++) free_row_cells(b, &s->rows[r]);
    NsAdjust adj = {.kind = NS_ADJ_DEL_ROWS, .sheet_id = s->id, .at = at, .n = n};
    adjust_everything(b, &adj);
    adjust_merges(b, s, &adj);
    if (at < s->nrows) {
        uint32_t end = NS_MIN(s->nrows, at + n);
        memmove(s->rows + at, s->rows + end, (size_t)(s->nrows - end) * sizeof(NsRow));
        memset(s->rows + s->nrows - (end - at), 0, (size_t)(end - at) * sizeof(NsRow));
    }
    dims_delete(s->rowdim, &s->nrowdim, at, n);
    formulas_shift_home(b, s, true, at + n, -(int64_t)n, 0, NS_MAX_COLS);
    finish_structural(b);
    return true;
}

/* Column moves operate inside every row. */
static void row_shift_cols(NsBook *b, NsSheet *s, NsRow *row, uint32_t at, uint32_t n, bool insert, uint32_t from_col_limit)
{
    (void)s;
    if (insert) {
        for (uint32_t i = 0; i < row->n; i++)
            if (row->cells[i].col >= at) row->cells[i].col += n;
        (void)from_col_limit;
    } else {
        uint32_t w = 0;
        for (uint32_t i = 0; i < row->n; i++) {
            NsCell *c = &row->cells[i];
            if (c->col >= at && c->col < at + n) {
                if (c->f) ns_formula_free(b, c->f);
                nv_release(&c->v);
                continue;
            }
            if (c->col >= at + n) c->col -= n;
            row->cells[w++] = *c;
        }
        row->n = w;
    }
}

static bool cols_have_content(const NsSheet *s, uint32_t from)
{
    for (uint32_t r = 0; r < s->nrows; r++) {
        const NsRow *row = &s->rows[r];
        if (row->n && row->cells[row->n - 1].col >= from) return true;
    }
    return false;
}

bool ns_insert_cols(NsBook *b, NsSheet *s, uint32_t at, uint32_t n)
{
    if (n == 0 || at >= NS_MAX_COLS) return false;
    if (n > NS_MAX_COLS - at) n = NS_MAX_COLS - at;
    if (cols_have_content(s, NS_MAX_COLS - n)) return false;
    NsAdjust adj = {.kind = NS_ADJ_INS_COLS, .sheet_id = s->id, .at = at, .n = n};
    adjust_everything(b, &adj);
    adjust_merges(b, s, &adj);
    for (uint32_t r = 0; r < s->nrows; r++) row_shift_cols(b, s, &s->rows[r], at, n, true, 0);
    dims_insert(&s->coldim, &s->ncoldim, at, n, NS_MAX_COLS);
    formulas_shift_home(b, s, false, at, n, 0, NS_MAX_ROWS);
    rebuild_colformulas(b, s);
    finish_structural(b);
    return true;
}

bool ns_delete_cols(NsBook *b, NsSheet *s, uint32_t at, uint32_t n)
{
    if (n == 0 || at >= NS_MAX_COLS) return false;
    if (n > NS_MAX_COLS - at) n = NS_MAX_COLS - at;
    for (uint32_t r = 0; r < s->nrows; r++) row_shift_cols(b, s, &s->rows[r], at, n, false, 0);
    NsAdjust adj = {.kind = NS_ADJ_DEL_COLS, .sheet_id = s->id, .at = at, .n = n};
    adjust_everything(b, &adj);
    adjust_merges(b, s, &adj);
    dims_delete(s->coldim, &s->ncoldim, at, n);
    formulas_shift_home(b, s, false, at + n, -(int64_t)n, 0, NS_MAX_ROWS);
    rebuild_colformulas(b, s);
    finish_structural(b);
    return true;
}

/* ---- shifting a block of cells ---- */

typedef struct {
    uint32_t r, c;
    NsCell   cell;
} Moved;

/* Detaches cells inside rect (without freeing) into a list. */
static Moved *detach_rect(NsSheet *s, NsRect rect, size_t *count)
{
    Moved *out = NULL;
    size_t n = 0, cap = 0;
    for (uint32_t r = rect.r1; r <= rect.r2 && r < s->nrows; r++) {
        NsRow *row = &s->rows[r];
        uint32_t w = 0;
        for (uint32_t i = 0; i < row->n; i++) {
            NsCell *c = &row->cells[i];
            if (c->col >= rect.c1 && c->col <= rect.c2) {
                Moved m = {r, c->col, *c};
                NS_PUSH(out, n, cap, m);
            } else {
                row->cells[w++] = *c;
            }
        }
        row->n = w;
    }
    *count = n;
    return out;
}

static void attach_cells(NsBook *b, NsSheet *s, Moved *list, size_t n, int64_t dr, int64_t dc)
{
    for (size_t i = 0; i < n; i++) {
        int64_t r = (int64_t)list[i].r + dr, c = (int64_t)list[i].c + dc;
        if (r < 0 || c < 0 || r >= NS_MAX_ROWS || c >= NS_MAX_COLS) {
            if (list[i].cell.f) ns_formula_free(b, list[i].cell.f);
            nv_release(&list[i].cell.v);
            continue;
        }
        NsCell *dst = ns_cell_touch(s, (uint32_t)r, (uint32_t)c);
        if (dst->f) ns_formula_free(b, dst->f);
        nv_release(&dst->v);
        *dst = list[i].cell;
        dst->col = (uint32_t)c;
        if (dst->f) {
            if (dst->f->sheet != s && dst->f->sheet->colformulas) dst->f->sheet->colformulas[dst->f->col]--;
            if (dst->f->sheet != s && s->colformulas) s->colformulas[c]++;
            ns_formula_set_sheet(dst->f, s);
            dst->f->row = (uint32_t)r;
            dst->f->col = (uint32_t)c;
        }
    }
}

static void free_moved(NsBook *b, Moved *list, size_t n)
{
    for (size_t i = 0; i < n; i++) {
        if (list[i].cell.f) ns_formula_free(b, list[i].cell.f);
        nv_release(&list[i].cell.v);
    }
    free(list);
}

static bool shift_block(NsBook *b, NsSheet *s, NsRect rect, int kind)
{
    uint32_t h = rect.r2 - rect.r1 + 1, w = rect.c2 - rect.c1 + 1;
    NsAdjust adj = {.kind = kind, .sheet_id = s->id};
    NsRect moving;
    int64_t dr = 0, dc = 0;
    switch (kind) {
    case NS_ADJ_SHIFT_DOWN:
        adj.at = rect.r1; adj.n = h; adj.band1 = rect.c1; adj.band2 = rect.c2;
        moving = (NsRect){rect.r1, rect.c1, NS_MAX_ROWS - 1, rect.c2};
        dr = h;
        break;
    case NS_ADJ_SHIFT_UP:
        adj.at = rect.r1; adj.n = h; adj.band1 = rect.c1; adj.band2 = rect.c2;
        moving = (NsRect){rect.r2 + 1, rect.c1, NS_MAX_ROWS - 1, rect.c2};
        dr = -(int64_t)h;
        break;
    case NS_ADJ_SHIFT_RIGHT:
        adj.at = rect.c1; adj.n = w; adj.band1 = rect.r1; adj.band2 = rect.r2;
        moving = (NsRect){rect.r1, rect.c1, rect.r2, NS_MAX_COLS - 1};
        dc = w;
        break;
    default:
        adj.at = rect.c1; adj.n = w; adj.band1 = rect.r1; adj.band2 = rect.r2;
        moving = (NsRect){rect.r1, rect.c2 + 1, rect.r2, NS_MAX_COLS - 1};
        dc = -(int64_t)w;
        break;
    }
    if (kind == NS_ADJ_SHIFT_UP || kind == NS_ADJ_SHIFT_LEFT) {
        size_t nd;
        Moved *gone = detach_rect(s, rect, &nd);
        free_moved(b, gone, nd);
    }
    adjust_everything(b, &adj);
    adjust_merges(b, s, &adj);
    size_t n;
    Moved *list = detach_rect(s, moving, &n);
    attach_cells(b, s, list, n, dr, dc);
    free(list);
    rebuild_colformulas(b, s);
    finish_structural(b);
    return true;
}

bool ns_shift_cells_down(NsBook *b, NsSheet *s, NsRect r) { return shift_block(b, s, r, NS_ADJ_SHIFT_DOWN); }
bool ns_shift_cells_up(NsBook *b, NsSheet *s, NsRect r) { return shift_block(b, s, r, NS_ADJ_SHIFT_UP); }
bool ns_shift_cells_right(NsBook *b, NsSheet *s, NsRect r) { return shift_block(b, s, r, NS_ADJ_SHIFT_RIGHT); }
bool ns_shift_cells_left(NsBook *b, NsSheet *s, NsRect r) { return shift_block(b, s, r, NS_ADJ_SHIFT_LEFT); }

/* ---- copy and move ---- */

typedef struct {
    uint32_t r, c, style;
    bool     has_cell;
    NsValue  v;       /* arena copy of constant or computed value */
    char    *formula; /* heap; source text */
} CopyItem;

void ns_copy_range(NsBook *b, NsSheet *src, NsRect from, NsSheet *dst, uint32_t r0, uint32_t c0,
                   int what, bool transpose, bool skip_blanks, int op)
{
    NsArena arena = {0};
    uint32_t h = from.r2 - from.r1 + 1, w = from.c2 - from.c1 + 1;
    size_t total = (size_t)h * w;
    if (total > 4000000) total = 4000000;
    CopyItem *items = ns_alloc(sizeof(CopyItem) * total);
    size_t n = 0;
    for (uint32_t r = from.r1; r <= from.r2; r++) {
        for (uint32_t c = from.c1; c <= from.c2 && n < total; c++) {
            CopyItem *it = &items[n++];
            it->r = r;
            it->c = c;
            NsCell *cell = ns_cell_get(src, r, c);
            it->has_cell = cell != NULL;
            it->style = ns_cell_style(src, r, c);
            if (what & NS_COPY_VALUES) {
                it->v = nv_copy_to(&arena, ns_sheet_value(src, r, c));
            } else if (cell && cell->f) {
                it->formula = ns_strdup(cell->f->text);
            } else if (cell) {
                it->v = nv_copy_to(&arena, cell->v);
            }
        }
    }
    for (size_t i = 0; i < n; i++) {
        CopyItem *it = &items[i];
        uint32_t dr = it->r - from.r1, dc = it->c - from.c1;
        uint64_t tr = (uint64_t)r0 + (transpose ? dc : dr);
        uint64_t tc = (uint64_t)c0 + (transpose ? dr : dc);
        if (tr >= NS_MAX_ROWS || tc >= NS_MAX_COLS) continue;
        bool blank = !it->formula && it->v.t == NV_BLANK;
        if (skip_blanks && blank) continue;
        if (what & (NS_COPY_CONTENT | NS_COPY_VALUES)) {
            if (it->formula) {
                char *t = ns_formula_shift_text(b, src, it->r, it->c, it->formula,
                                                (int64_t)tr - it->r, (int64_t)tc - it->c);
                char err[160];
                if (dst != src) {
                    /* Unqualified references keep pointing at the source sheet's
                     * coordinates in the destination sheet, as in other
                     * spreadsheet programs; the text is re-parsed in dst. */
                }
                if (!ns_set_formula(b, dst, (uint32_t)tr, (uint32_t)tc, t, strlen(t), err, sizeof err))
                    ns_set_value(b, dst, (uint32_t)tr, (uint32_t)tc, nv_err(NE_REF));
                free(t);
            } else if (op && it->v.t == NV_NUM) {
                NsValue cur = ns_sheet_value(dst, (uint32_t)tr, (uint32_t)tc);
                double a = cur.t == NV_NUM ? cur.n : 0, x = it->v.n, res = a;
                switch (op) {
                case 1: res = a + x; break;
                case 2: res = a - x; break;
                case 3: res = a * x; break;
                case 4: res = x != 0 ? a / x : NAN; break;
                }
                ns_set_value(b, dst, (uint32_t)tr, (uint32_t)tc, isfinite(res) ? nv_num(res) : nv_err(NE_DIV0));
            } else if (blank) {
                ns_clear_contents(b, dst, (uint32_t)tr, (uint32_t)tc);
            } else {
                ns_set_value(b, dst, (uint32_t)tr, (uint32_t)tc, it->v);
            }
        }
        if (what & NS_COPY_STYLE) ns_set_cell_style(dst, (uint32_t)tr, (uint32_t)tc, it->style);
    }
    for (size_t i = 0; i < n; i++) free(items[i].formula);
    free(items);
    ns_arena_free(&arena);
    b->version++;
}

void ns_move_range(NsBook *b, NsSheet *src, NsRect from, NsSheet *dst, uint32_t r0, uint32_t c0)
{
    int64_t dr = (int64_t)r0 - from.r1, dc = (int64_t)c0 - from.c1;
    if (dr == 0 && dc == 0 && src == dst) return;
    uint32_t h = from.r2 - from.r1, w = from.c2 - from.c1;
    if ((uint64_t)r0 + h >= NS_MAX_ROWS || (uint64_t)c0 + w >= NS_MAX_COLS) return;
    NsAdjust adj = {.kind = NS_ADJ_MOVE, .sheet_id = src->id, .src = from, .dst_sheet_id = dst->id, .dr = dr, .dc = dc};
    /* Cells overwritten at the destination disappear first. */
    NsRect target = {r0, c0, r0 + h, c0 + w};
    size_t nsrc;
    Moved *list = detach_rect(src, from, &nsrc);
    size_t nold;
    Moved *old = detach_rect(dst, target, &nold);
    free_moved(b, old, nold);
    adjust_everything(b, &adj);
    /* Merges entirely inside the source move along; merges already at the
     * destination are dropped. */
    NsRect *carried = NULL;
    size_t ncarried = 0, carried_cap = 0;
    for (size_t i = 0; i < src->nmerges;) {
        NsRect m = src->merges[i];
        if (m.r1 >= from.r1 && m.r2 <= from.r2 && m.c1 >= from.c1 && m.c2 <= from.c2) {
            NsRect moved = {(uint32_t)(m.r1 + dr), (uint32_t)(m.c1 + dc), (uint32_t)(m.r2 + dr), (uint32_t)(m.c2 + dc)};
            src->merges[i] = src->merges[--src->nmerges];
            NS_PUSH(carried, ncarried, carried_cap, moved);
        } else {
            i++;
        }
    }
    ns_merge_remove_at(dst, target);
    for (size_t i = 0; i < ncarried; i++) NS_PUSH(dst->merges, dst->nmerges, dst->merges_cap, carried[i]);
    free(carried);
    attach_cells(b, dst, list, nsrc, dr, dc);
    free(list);
    if (src != dst) rebuild_colformulas(b, src);
    rebuild_colformulas(b, dst);
    finish_structural(b);
}

/* ===================================================================== */
/* Snapshots                                                              */
/* ===================================================================== */

typedef struct SnapCell {
    uint32_t row, col, style;
    NsValue  v;
    char    *formula;
} SnapCell;

typedef struct SheetData {
    uint32_t  id;
    char     *name;
    uint8_t   kind, visibility;
    float     def_row_h, def_col_w;
    SnapCell *cells;
    size_t    ncells;
    NsDim    *rowdim;
    uint32_t  nrowdim;
    NsDim    *coldim;
    uint32_t  ncoldim;
    NsRect   *merges;
    size_t    nmerges;
    NsJson   *meta;
} SheetData;

typedef struct NameData {
    char    *name;
    uint32_t scope;
    char    *formula;
    char    *comment;
    bool     hidden;
} NameData;

enum { SNAP_RECT, SNAP_SHEET, SNAP_BOOK };

struct NsSnapshot {
    int        kind;
    size_t     bytes;
    /* RECT */
    uint32_t   sheet_id;
    NsRect     rect;
    SnapCell  *cells;
    size_t     ncells;
    NsDim     *cols;  /* dimensions of columns rect.c1.. (typing or formatting
                         a number may widen its column) */
    uint32_t   ncols;
    /* SHEET / BOOK */
    SheetData *sheets;
    size_t     nsheets;
    NameData  *names;
    size_t     nnames;
    NsJson    *book_meta;
    uint32_t   active_id;
    int        calc_mode;
    bool       iterative;
};

static void snap_cell(NsSnapshot *snap, const NsCell *cell, uint32_t r, SnapCell *out)
{
    out->row = r;
    out->col = cell->col;
    out->style = cell->style;
    if (cell->f) {
        out->formula = ns_strdup(cell->f->text);
        snap->bytes += strlen(out->formula) + 1;
    } else {
        out->v = nv_persist(cell->v);
        if (out->v.t == NV_STR) snap->bytes += out->v.s->len;
    }
    snap->bytes += sizeof(SnapCell);
}

static SnapCell *snap_cells(NsSnapshot *snap, const NsSheet *s, NsRect rect, size_t *count)
{
    SnapCell *out = NULL;
    size_t n = 0, cap = 0;
    for (uint32_t r = rect.r1; r <= rect.r2 && r < s->nrows; r++) {
        const NsRow *row = &s->rows[r];
        for (uint32_t i = 0; i < row->n; i++) {
            const NsCell *c = &row->cells[i];
            if (c->col < rect.c1 || c->col > rect.c2) continue;
            SnapCell sc = {0};
            snap_cell(snap, c, r, &sc);
            NS_PUSH(out, n, cap, sc);
        }
    }
    *count = n;
    return out;
}

static void snap_sheet_data(NsSnapshot *snap, const NsSheet *s, SheetData *d)
{
    memset(d, 0, sizeof *d);
    d->id = s->id;
    d->name = ns_strdup(s->name);
    d->kind = s->kind;
    d->visibility = s->visibility;
    d->def_row_h = s->def_row_h;
    d->def_col_w = s->def_col_w;
    NsRect all = {0, 0, NS_MAX_ROWS - 1, NS_MAX_COLS - 1};
    d->cells = snap_cells(snap, s, all, &d->ncells);
    if (s->nrowdim) {
        d->rowdim = ns_alloc(sizeof(NsDim) * s->nrowdim);
        memcpy(d->rowdim, s->rowdim, sizeof(NsDim) * s->nrowdim);
        d->nrowdim = s->nrowdim;
        snap->bytes += sizeof(NsDim) * s->nrowdim;
    }
    if (s->ncoldim) {
        d->coldim = ns_alloc(sizeof(NsDim) * s->ncoldim);
        memcpy(d->coldim, s->coldim, sizeof(NsDim) * s->ncoldim);
        d->ncoldim = s->ncoldim;
    }
    if (s->nmerges) {
        d->merges = ns_alloc(sizeof(NsRect) * s->nmerges);
        memcpy(d->merges, s->merges, sizeof(NsRect) * s->nmerges);
        d->nmerges = s->nmerges;
    }
    d->meta = nj_clone(s->meta);
}

NsSnapshot *ns_snapshot_rect(NsBook *b, NsSheet *s, NsRect rect)
{
    (void)b;
    NsSnapshot *snap = ns_alloc(sizeof *snap);
    snap->kind = SNAP_RECT;
    snap->sheet_id = s->id;
    snap->rect = rect;
    snap->cells = snap_cells(snap, s, rect, &snap->ncells);
    if (rect.c1 < s->ncoldim) {
        uint32_t end = NS_MIN(rect.c2 + 1, s->ncoldim);
        snap->ncols = end - rect.c1;
        snap->cols = ns_alloc(sizeof(NsDim) * snap->ncols);
        memcpy(snap->cols, s->coldim + rect.c1, sizeof(NsDim) * snap->ncols);
        snap->bytes += sizeof(NsDim) * snap->ncols;
    }
    return snap;
}

NsSnapshot *ns_snapshot_sheet(NsBook *b, NsSheet *s)
{
    (void)b;
    NsSnapshot *snap = ns_alloc(sizeof *snap);
    snap->kind = SNAP_SHEET;
    snap->sheets = ns_alloc(sizeof(SheetData));
    snap->nsheets = 1;
    snap_sheet_data(snap, s, &snap->sheets[0]);
    return snap;
}

NsSnapshot *ns_snapshot_book(NsBook *b)
{
    NsSnapshot *snap = ns_alloc(sizeof *snap);
    snap->kind = SNAP_BOOK;
    snap->nsheets = b->nsheets;
    snap->sheets = ns_alloc(sizeof(SheetData) * (b->nsheets ? b->nsheets : 1));
    for (size_t i = 0; i < b->nsheets; i++) snap_sheet_data(snap, b->sheets[i], &snap->sheets[i]);
    snap->nnames = b->nnames;
    snap->names = ns_alloc(sizeof(NameData) * (b->nnames ? b->nnames : 1));
    for (size_t i = 0; i < b->nnames; i++) {
        NsName *n = b->names[i];
        snap->names[i] = (NameData){ns_strdup(n->name), n->scope, ns_strdup(n->formula), ns_strdup(n->comment), n->hidden};
    }
    snap->book_meta = nj_clone(b->meta);
    snap->active_id = b->nsheets ? b->sheets[b->active]->id : 0;
    snap->calc_mode = b->calc_mode;
    snap->iterative = b->iterative;
    return snap;
}

size_t ns_snapshot_bytes(const NsSnapshot *snap) { return snap ? snap->bytes + sizeof *snap : 0; }

static void free_snap_cells(SnapCell *cells, size_t n)
{
    for (size_t i = 0; i < n; i++) {
        free(cells[i].formula);
        nv_release(&cells[i].v);
    }
    free(cells);
}

static void free_sheet_data(SheetData *d)
{
    free(d->name);
    free_snap_cells(d->cells, d->ncells);
    free(d->rowdim);
    free(d->coldim);
    free(d->merges);
    nj_free(d->meta);
}

void ns_snapshot_free(NsSnapshot *snap)
{
    if (!snap) return;
    free_snap_cells(snap->cells, snap->ncells);
    free(snap->cols);
    for (size_t i = 0; i < snap->nsheets; i++) free_sheet_data(&snap->sheets[i]);
    free(snap->sheets);
    for (size_t i = 0; i < snap->nnames; i++) {
        free(snap->names[i].name);
        free(snap->names[i].formula);
        free(snap->names[i].comment);
    }
    free(snap->names);
    nj_free(snap->book_meta);
    free(snap);
}

static void restore_cells(NsBook *b, NsSheet *s, const SnapCell *cells, size_t n)
{
    for (size_t i = 0; i < n; i++) {
        const SnapCell *sc = &cells[i];
        if (sc->formula) {
            char err[160];
            if (!ns_set_formula(b, s, sc->row, sc->col, sc->formula, strlen(sc->formula), err, sizeof err))
                ns_set_value(b, s, sc->row, sc->col, nv_err(NE_REF));
        } else {
            NsCell *c = ns_cell_touch(s, sc->row, sc->col);
            if (!c) continue;
            if (c->f) { ns_formula_free(b, c->f); c = ns_cell_get(s, sc->row, sc->col); c->f = NULL; }
            nv_release(&c->v);
            c->v = nv_persist(sc->v);
        }
        NsCell *c = ns_cell_get(s, sc->row, sc->col);
        if (c) c->style = sc->style;
    }
}

static void clear_rect(NsBook *b, NsSheet *s, NsRect rect)
{
    size_t n;
    Moved *gone = detach_rect(s, rect, &n);
    free_moved(b, gone, n);
}

static void restore_sheet_data(NsBook *b, NsSheet *s, const SheetData *d)
{
    clear_rect(b, s, (NsRect){0, 0, NS_MAX_ROWS - 1, NS_MAX_COLS - 1});
    free(s->name);
    s->name = ns_strdup(d->name);
    s->kind = d->kind;
    s->visibility = d->visibility;
    s->def_row_h = d->def_row_h;
    s->def_col_w = d->def_col_w;
    free(s->rowdim);
    s->rowdim = NULL;
    s->nrowdim = 0;
    if (d->nrowdim) {
        s->rowdim = ns_alloc(sizeof(NsDim) * d->nrowdim);
        memcpy(s->rowdim, d->rowdim, sizeof(NsDim) * d->nrowdim);
        s->nrowdim = d->nrowdim;
    }
    free(s->coldim);
    s->coldim = NULL;
    s->ncoldim = 0;
    if (d->ncoldim) {
        s->coldim = ns_alloc(sizeof(NsDim) * d->ncoldim);
        memcpy(s->coldim, d->coldim, sizeof(NsDim) * d->ncoldim);
        s->ncoldim = d->ncoldim;
    }
    s->nmerges = 0;
    for (size_t i = 0; i < d->nmerges; i++) NS_PUSH(s->merges, s->nmerges, s->merges_cap, d->merges[i]);
    nj_free(s->meta);
    s->meta = nj_clone(d->meta);
    restore_cells(b, s, d->cells, d->ncells);
}

void ns_snapshot_restore(NsBook *b, const NsSnapshot *snap)
{
    if (snap->kind == SNAP_RECT) {
        NsSheet *s = ns_book_sheet_by_id(b, snap->sheet_id);
        if (!s) return;
        clear_rect(b, s, snap->rect);
        restore_cells(b, s, snap->cells, snap->ncells);
        /* Columns the snapshot did not cover had default dimensions then. */
        for (uint32_t c = snap->rect.c1; c <= snap->rect.c2 && c < s->ncoldim; c++)
            s->coldim[c] = c - snap->rect.c1 < snap->ncols ? snap->cols[c - snap->rect.c1] : (NsDim){0};
        ns_mark_changed(b, s->id, snap->rect.r1, snap->rect.c1, snap->rect.r2, snap->rect.c2);
        b->version++;
        return;
    }
    if (snap->kind == SNAP_SHEET) {
        NsSheet *s = ns_book_sheet_by_id(b, snap->sheets[0].id);
        if (!s) return;
        restore_sheet_data(b, s, &snap->sheets[0]);
        ns_book_reparse_all(b);
        b->version++;
        return;
    }
    /* Whole book: rebuild the sheet list in snapshot order, keeping ids. */
    NsSheet **old = b->sheets;
    size_t nold = b->nsheets;
    NsSheet **list = ns_alloc(sizeof(NsSheet *) * (snap->nsheets ? snap->nsheets : 1));
    for (size_t i = 0; i < snap->nsheets; i++) {
        NsSheet *s = NULL;
        for (size_t k = 0; k < nold; k++)
            if (old[k] && old[k]->id == snap->sheets[i].id) { s = old[k]; old[k] = NULL; break; }
        if (!s) {
            s = ns_alloc(sizeof *s);
            s->id = snap->sheets[i].id;
            s->book = b;
            s->meta = nj_obj();
        }
        list[i] = s;
    }
    /* Sheets not in the snapshot are destroyed. Their formulas must be
     * unregistered while the book still lists them. */
    for (size_t k = 0; k < nold; k++) {
        if (!old[k]) continue;
        clear_rect(b, old[k], (NsRect){0, 0, NS_MAX_ROWS - 1, NS_MAX_COLS - 1});
        free(old[k]->rows);
        free(old[k]->rowdim);
        free(old[k]->coldim);
        free(old[k]->merges);
        free(old[k]->spills);
        free(old[k]->colformulas);
        nj_free(old[k]->meta);
        free(old[k]->name);
        free(old[k]);
    }
    free(old);
    b->sheets = list;
    b->nsheets = snap->nsheets;
    b->sheets_cap = snap->nsheets;
    for (size_t i = 0; i < snap->nsheets; i++) {
        if (snap->sheets[i].id >= b->next_sheet_id) b->next_sheet_id = snap->sheets[i].id + 1;
        restore_sheet_data(b, list[i], &snap->sheets[i]);
    }
    for (size_t i = 0; i < b->nnames; i++) {
        free(b->names[i]->name);
        free(b->names[i]->formula);
        free(b->names[i]->comment);
        ns_arena_free(&b->names[i]->arena);
        free(b->names[i]);
    }
    b->nnames = 0;
    for (size_t i = 0; i < snap->nnames; i++) {
        NsName *n = ns_alloc(sizeof *n);
        n->name = ns_strdup(snap->names[i].name);
        n->scope = snap->names[i].scope;
        n->formula = ns_strdup(snap->names[i].formula);
        n->comment = ns_strdup(snap->names[i].comment);
        n->hidden = snap->names[i].hidden;
        NS_PUSH(b->names, b->nnames, b->names_cap, n);
    }
    nj_free(b->meta);
    b->meta = nj_clone(snap->book_meta);
    int idx = ns_book_sheet_index(b, snap->active_id);
    b->active = idx < 0 ? 0 : (uint32_t)idx;
    b->calc_mode = snap->calc_mode;
    b->iterative = snap->iterative;
    ns_book_reparse_all(b);
    b->version++;
}
