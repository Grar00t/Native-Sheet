/* Formula registry, dirty propagation and recalculation.
 *
 * Every formula records the areas it reads (its static precedents). An edit
 * appends the changed area to book->changes. ns_recalc then:
 *   1. marks dirty every formula whose precedents intersect a changed area,
 *      transitively (the anchor and spill area of a newly dirty formula are
 *      themselves treated as changed), plus volatile formulas;
 *   2. evaluates each dirty formula after its dirty precedents, using an
 *      explicit stack so long dependency chains do not consume C stack;
 *   3. repeats when a spill range changed size, since cells entering or
 *      leaving a spill are changes too. */
#include "ns_core.h"

static void set_dirty(NsFormula *f)
{
    if (f->flags & NS_F_DIRTY) return;
    f->flags |= NS_F_DIRTY;
    f->sheet->ndirty++;
}

static void clear_dirty(NsFormula *f)
{
    if (!(f->flags & NS_F_DIRTY)) return;
    f->flags &= ~(uint32_t)NS_F_DIRTY;
    if (f->sheet->ndirty) f->sheet->ndirty--;
}

static void spills_remove(NsSheet *s, NsFormula *f)
{
    for (size_t i = 0; i < s->nspills; i++) {
        if (s->spills[i] == f) {
            s->spills[i] = s->spills[--s->nspills];
            return;
        }
    }
}

static void spills_add(NsSheet *s, NsFormula *f)
{
    for (size_t i = 0; i < s->nspills; i++)
        if (s->spills[i] == f) return;
    NS_PUSH(s->spills, s->nspills, s->spills_cap, f);
}

NsFormula *ns_formula_new(NsBook *b, NsSheet *s, uint32_t r, uint32_t c)
{
    NsFormula *f = ns_alloc(sizeof *f);
    f->sheet = s;
    f->row = r;
    f->col = c;
    f->index = b->nformulas;
    NS_PUSH(b->formulas, b->nformulas, b->formulas_cap, f);
    if (!s->colformulas) s->colformulas = ns_alloc(NS_MAX_COLS * sizeof(uint32_t));
    s->colformulas[c]++;
    return f;
}

void ns_formula_free(NsBook *b, NsFormula *f)
{
    if (!f) return;
    size_t i = f->index;
    if (i < b->nformulas && b->formulas[i] == f) {
        b->formulas[i] = b->formulas[--b->nformulas];
        b->formulas[i]->index = i;
    }
    NsSheet *s = f->sheet;
    if (s->colformulas && s->colformulas[f->col]) s->colformulas[f->col]--;
    if (f->flags & NS_F_SPILLED)
        ns_mark_changed(b, s->id, f->row, f->col, f->row + f->spill_r - 1, f->col + f->spill_c - 1);
    spills_remove(s, f);
    clear_dirty(f);
    nv_release(&f->result);
    free(f->text);
    free(f->deps);
    ns_arena_free(&f->arena);
    free(f);
}

void ns_formula_update_deps(NsBook *b, NsFormula *f)
{
    free(f->deps);
    f->deps = NULL;
    f->ndeps = 0;
    size_t cap = 0;
    uint32_t flags = 0;
    ns_collect_deps(b, f->sheet, f->row, f->col, f->ast, &f->deps, &f->ndeps, &cap, &flags);
    f->flags &= ~(uint32_t)(NS_F_VOLATILE | NS_F_DYNREF);
    f->flags |= flags;
}

void ns_mark_changed(NsBook *b, uint32_t sheet_id, uint32_t r1, uint32_t c1, uint32_t r2, uint32_t c2)
{
    NsArea a = {sheet_id, NS_MIN(r1, r2), NS_MIN(c1, c2), NS_MAX(r1, r2), NS_MAX(c1, c2)};
    NS_PUSH(b->changes, b->nchanges, b->changes_cap, a);
    b->version++;
}

void ns_mark_all_dirty(NsBook *b)
{
    for (size_t i = 0; i < b->nformulas; i++) set_dirty(b->formulas[i]);
    b->needs_full_calc = true;
    b->version++;
}

static bool area_hit(const NsArea *a, const NsArea *b)
{
    return a->sheet_id == b->sheet_id && a->r1 <= b->r2 && b->r1 <= a->r2 && a->c1 <= b->c2 && b->c1 <= a->c2;
}

static NsArea formula_extent(const NsFormula *f)
{
    uint32_t h = 1, w = 1;
    if (f->flags & NS_F_SPILLED) { h = f->spill_r; w = f->spill_c; }
    if (f->want_r > h) h = f->want_r;
    if (f->want_c > w) w = f->want_c;
    NsArea a = {f->sheet->id, f->row, f->col, f->row + h - 1, f->col + w - 1};
    if (a.r2 >= NS_MAX_ROWS) a.r2 = NS_MAX_ROWS - 1;
    if (a.c2 >= NS_MAX_COLS) a.c2 = NS_MAX_COLS - 1;
    return a;
}

/* Marks dependents of pending changes dirty, transitively. */
static void propagate(NsBook *b)
{
    NsArea *wave = b->changes;
    size_t nwave = b->nchanges;
    size_t wave_cap = b->changes_cap;
    b->changes = NULL;
    b->nchanges = b->changes_cap = 0;
    int guard = 0;
    while (nwave && guard++ < 100000) {
        NsArea *next = NULL;
        size_t nnext = 0, next_cap = 0;
        for (size_t i = 0; i < b->nformulas; i++) {
            NsFormula *f = b->formulas[i];
            if (f->flags & NS_F_DIRTY) continue;
            bool hit = false;
            for (uint32_t d = 0; d < f->ndeps && !hit; d++)
                for (size_t k = 0; k < nwave && !hit; k++)
                    if (area_hit(&f->deps[d], &wave[k])) hit = true;
            if (!hit && (f->flags & (NS_F_SPILLED | NS_F_BLOCKED))) {
                /* Content typed into (or removed from) the spill area. */
                NsArea ext = formula_extent(f);
                for (size_t k = 0; k < nwave && !hit; k++) {
                    const NsArea *w = &wave[k];
                    if (!area_hit(&ext, w)) continue;
                    if (w->r1 == f->row && w->r2 == f->row && w->c1 == f->col && w->c2 == f->col) continue;
                    hit = true;
                }
            }
            if (hit) {
                set_dirty(f);
                NsArea ext = formula_extent(f);
                NS_PUSH(next, nnext, next_cap, ext);
            }
        }
        free(wave);
        wave = next;
        nwave = nnext;
        wave_cap = next_cap;
    }
    (void)wave_cap;
    free(wave);
}

/* ---- evaluation of one formula ---- */

static bool spill_blocked(NsBook *b, NsFormula *f, uint32_t h, uint32_t w)
{
    NsSheet *s = f->sheet;
    (void)b;
    if ((uint64_t)f->row + h > NS_MAX_ROWS || (uint64_t)f->col + w > NS_MAX_COLS) return true;
    uint32_t r2 = f->row + h - 1, c2 = f->col + w - 1;
    for (uint32_t r = f->row; r <= r2 && r < s->nrows; r++) {
        NsRow *row = &s->rows[r];
        for (uint32_t i = 0; i < row->n; i++) {
            NsCell *c = &row->cells[i];
            if (c->col < f->col) continue;
            if (c->col > c2) break;
            if (r == f->row && c->col == f->col) continue;
            if (ns_cell_has_content(c)) return true;
        }
    }
    for (size_t i = 0; i < s->nspills; i++) {
        NsFormula *g = s->spills[i];
        if (g == f || !(g->flags & NS_F_SPILLED)) continue;
        if (g->row <= r2 && g->row + g->spill_r > f->row && g->col <= c2 && g->col + g->spill_c > f->col) return true;
    }
    /* Merged cells cannot receive spilled values. */
    for (size_t i = 0; i < s->nmerges; i++) {
        NsRect m = s->merges[i];
        if (m.r1 <= r2 && m.r2 >= f->row && m.c1 <= c2 && m.c2 >= f->col) return true;
    }
    return false;
}

static NsValue normalise_result(NsEval *e, NsValue v)
{
    if (v.t == NV_REF) v = ns_deref(e, v);
    if (v.t == NV_LAMBDA) return nv_err(NE_CALC);
    if (v.t == NV_BLANK || v.t == NV_MISSING) return nv_num(0);
    if (v.t == NV_ARR) {
        NsArray *a = v.a;
        size_t n = (size_t)a->rows * a->cols;
        if (n == 0) return nv_err(NE_CALC);
        if (n == 1) return normalise_result(e, a->v[0]);
        for (size_t i = 0; i < n; i++) {
            NsValue x = a->v[i];
            if (x.t == NV_BLANK || x.t == NV_MISSING) a->v[i] = nv_num(0);
            else if (x.t == NV_LAMBDA) a->v[i] = nv_err(NE_CALC);
            else if (x.t == NV_REF || x.t == NV_ARR) a->v[i] = ns_scalar(e, x);
        }
    }
    return v;
}

static void evaluate(NsBook *b, NsFormula *f)
{
    if ((f->flags & NS_F_CYCLE) && !b->iterative) {
        /* Without iterative calculation a circular reference evaluates to 0,
         * which is deterministic regardless of evaluation order. */
        f->flags &= ~(uint32_t)(NS_F_CYCLE | NS_F_SPILLED | NS_F_BLOCKED);
        spills_remove(f->sheet, f);
        nv_release(&f->result);
        f->result = nv_num(0);
        f->want_r = f->want_c = 0;
        clear_dirty(f);
        b->calc_count++;
        return;
    }
    f->flags &= ~(uint32_t)NS_F_CYCLE;
    NsEval e;
    ns_eval_init(&e, b, f->sheet, f->row, f->col, &b->eval_arena);
    e.self = f;
    NsValue v = normalise_result(&e, ns_eval_node(&e, f->ast));
    if (e.volatile_hit) f->flags |= NS_F_VOLATILE;

    uint32_t old_h = (f->flags & NS_F_SPILLED) ? f->spill_r : 1;
    uint32_t old_w = (f->flags & NS_F_SPILLED) ? f->spill_c : 1;
    bool was_spilled = f->flags & NS_F_SPILLED;
    f->flags &= ~(uint32_t)(NS_F_SPILLED | NS_F_BLOCKED);
    f->want_r = f->want_c = 0;
    if (v.t == NV_ARR) {
        uint32_t h = v.a->rows, w = v.a->cols;
        f->want_r = h;
        f->want_c = w;
        if (spill_blocked(b, f, h, w)) {
            f->flags |= NS_F_BLOCKED;
            v = nv_err(NE_SPILL);
        } else {
            f->flags |= NS_F_SPILLED;
            f->spill_r = h;
            f->spill_c = w;
        }
    }
    if (f->flags & (NS_F_SPILLED | NS_F_BLOCKED)) spills_add(f->sheet, f);
    else spills_remove(f->sheet, f);
    uint32_t new_h = (f->flags & NS_F_SPILLED) ? f->spill_r : 1;
    uint32_t new_w = (f->flags & NS_F_SPILLED) ? f->spill_c : 1;
    nv_release(&f->result);
    f->result = nv_persist(v);
    clear_dirty(f);
    b->calc_count++;
    if (was_spilled != !!(f->flags & NS_F_SPILLED) || old_h != new_h || old_w != new_w) {
        uint32_t h = NS_MAX(old_h, new_h), w = NS_MAX(old_w, new_w);
        NsArea a = {f->sheet->id, f->row, f->col, f->row + h - 1, f->col + w - 1};
        NS_PUSH(b->changes, b->nchanges, b->changes_cap, a);
    }
}

/* Depth-first ordering. NS_F_ACTIVE marks formulas on the current path
 * (grey); meeting a grey formula again is a circular reference. Formulas
 * merely queued as children of a path node are not grey. */
typedef struct {
    NsFormula  *f;
    bool        expanded;
    NsFormula **kids;
    size_t      nkids, kids_cap, next;
} Frame;

static void note_circular(NsBook *b, NsFormula *f)
{
    b->circular = true;
    b->circ_sheet = f->sheet->id;
    b->circ_row = f->row;
    b->circ_col = f->col;
}

static void collect_precedents(NsBook *b, const NsArea *a, Frame *fr)
{
    NsSheet *s = ns_book_sheet_by_id(b, a->sheet_id);
    if (!s || !s->ndirty) return;
    if (s->colformulas) {
        bool any = false;
        for (uint32_t c = a->c1; c <= a->c2 && !any; c++) if (s->colformulas[c]) any = true;
        if (any && s->nrows) {
            uint32_t rend = NS_MIN(a->r2, s->nrows - 1);
            for (uint32_t r = a->r1; r <= rend; r++) {
                NsRow *row = &s->rows[r];
                for (uint32_t i = 0; i < row->n; i++) {
                    NsCell *c = &row->cells[i];
                    if (c->col < a->c1) continue;
                    if (c->col > a->c2) break;
                    if (c->f && (c->f->flags & NS_F_DIRTY)) NS_PUSH(fr->kids, fr->nkids, fr->kids_cap, c->f);
                }
            }
        }
    }
    for (size_t i = 0; i < s->nspills; i++) {
        NsFormula *f = s->spills[i];
        if (!(f->flags & NS_F_DIRTY)) continue;
        NsArea ext = formula_extent(f);
        if (area_hit(&ext, a)) NS_PUSH(fr->kids, fr->nkids, fr->kids_cap, f);
    }
}

static NsFormula **g_round = NULL;
static size_t g_round_n = 0, g_round_cap = 0;
static bool g_track_round = false;

static void calc_formula(NsBook *b, NsFormula *root)
{
    if (!(root->flags & NS_F_DIRTY) || (root->flags & NS_F_ACTIVE)) return;
    Frame *st = NULL;
    size_t n = 0, cap = 0;
    Frame first = {root, false, NULL, 0, 0, 0};
    root->flags |= NS_F_ACTIVE;
    NS_PUSH(st, n, cap, first);
    while (n) {
        Frame *top = &st[n - 1];
        NsFormula *f = top->f;
        if (!top->expanded) {
            top->expanded = true;
            for (uint32_t d = 0; d < f->ndeps; d++) collect_precedents(b, &f->deps[d], top);
        }
        NsFormula *child = NULL;
        while (top->next < top->nkids) {
            NsFormula *k = top->kids[top->next++];
            if (k == f || !(k->flags & NS_F_DIRTY)) {
                if (k == f) { note_circular(b, f); f->flags |= NS_F_CYCLE; }
                continue;
            }
            if (k->flags & NS_F_ACTIVE) {
                /* Grey node: every frame from k up to the top is on the cycle. */
                note_circular(b, k);
                for (size_t q = n; q-- > 0;) {
                    st[q].f->flags |= NS_F_CYCLE;
                    if (st[q].f == k) break;
                }
                continue;
            }
            child = k;
            break;
        }
        if (child) {
            Frame fr = {child, false, NULL, 0, 0, 0};
            child->flags |= NS_F_ACTIVE;
            NS_PUSH(st, n, cap, fr);
            continue;
        }
        free(top->kids);
        n--;
        if (f->flags & NS_F_DIRTY) {
            evaluate(b, f);
            if (g_track_round) NS_PUSH(g_round, g_round_n, g_round_cap, f);
        }
        f->flags &= ~(uint32_t)NS_F_ACTIVE;
    }
    free(st);
}

/* Entry used by the evaluator when it reads a dirty cell that static
 * precedents did not cover (INDIRECT, OFFSET, spill references). */
NsValue ns_calc_dirty_formula(NsBook *b, NsFormula *f)
{
    static int depth = 0;
    if (depth > 64) return nv_blank();
    depth++;
    calc_formula(b, f);
    depth--;
    return nv_blank();
}

size_t ns_recalc(NsBook *b, bool force)
{
    uint64_t before = b->calc_count;
    b->circular = false;
    bool manual = b->calc_mode == NS_CALC_MANUAL && !force;
    for (int round = 0; round < 16; round++) {
        if (round == 0) {
            for (size_t i = 0; i < b->nformulas; i++) {
                NsFormula *f = b->formulas[i];
                if (f->flags & (NS_F_VOLATILE | NS_F_DYNREF)) {
                    if (!(f->flags & NS_F_DIRTY)) {
                        set_dirty(f);
                        NsArea ext = formula_extent(f);
                        NS_PUSH(b->changes, b->nchanges, b->changes_cap, ext);
                    }
                }
            }
        }
        if (b->needs_full_calc) {
            for (size_t i = 0; i < b->nformulas; i++) set_dirty(b->formulas[i]);
            b->nchanges = 0;
            b->needs_full_calc = false;
        }
        if (b->nchanges) propagate(b);
        if (manual) break;
        bool any = false;
        g_round_n = 0;
        g_track_round = b->iterative;
        for (size_t i = 0; i < b->nformulas; i++) {
            NsFormula *f = b->formulas[i];
            if (f->flags & NS_F_DIRTY) {
                any = true;
                calc_formula(b, f);
            }
        }
        g_track_round = false;
        if (b->iterative && b->circular && g_round_n) {
            /* Iterate the formulas of this round until results settle. */
            for (int it = 1; it < b->max_iter; it++) {
                double maxdelta = 0;
                for (size_t k = 0; k < g_round_n; k++) {
                    NsFormula *f = g_round[k];
                    double old = f->result.t == NV_NUM ? f->result.n : 0;
                    set_dirty(f);
                    evaluate(b, f);
                    double nw = f->result.t == NV_NUM ? f->result.n : 0;
                    if (fabs(nw - old) > maxdelta) maxdelta = fabs(nw - old);
                }
                if (maxdelta < b->max_change) break;
            }
            b->nchanges = 0;
        }
        ns_arena_reset(&b->eval_arena);
        if (!any && !b->nchanges) break;
        if (!b->nchanges) break;
    }
    return (size_t)(b->calc_count - before);
}

void ns_recalc_sheet(NsBook *b, NsSheet *s)
{
    for (size_t i = 0; i < b->nformulas; i++)
        if (b->formulas[i]->sheet == s) set_dirty(b->formulas[i]);
    for (size_t i = 0; i < b->nformulas; i++) {
        NsFormula *f = b->formulas[i];
        if (f->sheet == s && (f->flags & NS_F_DIRTY)) calc_formula(b, f);
    }
    ns_arena_reset(&b->eval_arena);
    b->version++;
}
