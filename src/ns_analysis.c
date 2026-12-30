/* Solver, the analysis tools and forecast sheets. */
#include "ns_app.h"
#include "ns_fn.h"

#include <stdarg.h>

#ifndef M_PI
#define M_PI 3.14159265358979323846
#endif

/* ===================================================================== */
/* Helpers                                                                */
/* ===================================================================== */

static NsSheet *active_sheet(NsBook *b) { return b->sheets[b->active < b->nsheets ? b->active : 0]; }

static bool area_of(NsBook *b, const char *text, NsArea *a)
{
    if (!text || !*text) return false;
    return ns_parse_area(b, active_sheet(b), text, strlen(text), a);
}

static NsArea clip_area(NsBook *b, NsArea a)
{
    NsSheet *s = ns_book_sheet_by_id(b, a.sheet_id);
    int64_t mr, mc;
    ns_sheet_used(s, &mr, &mc);
    if ((int64_t)a.r2 > mr) a.r2 = (uint32_t)NS_MAX(mr, (int64_t)a.r1);
    if ((int64_t)a.c2 > mc) a.c2 = (uint32_t)NS_MAX(mc, (int64_t)a.c1);
    return a;
}

/* Evaluates a worksheet formula and returns a number (NAN on error). */
static double fx(NsBook *b, const char *fmt, ...) NS_FMT(2, 3);
static double fx(NsBook *b, const char *fmt, ...)
{
    char buf[2048];
    va_list ap;
    va_start(ap, fmt);
    vsnprintf(buf, sizeof buf, fmt, ap);
    va_end(ap);
    NsArena a = {0};
    bool ok;
    NsValue v = ns_eval_text(b, active_sheet(b), 0, 0, buf, &a, &ok);
    double r = ok && v.t == NV_NUM ? v.n : NAN;
    ns_arena_free(&a);
    return r;
}

static NsValue numv(double x) { return isfinite(x) ? nv_num(x) : nv_err(isnan(x) ? NE_NA : NE_NUM); }

/* Output writer: a new sheet or a target cell. */
typedef struct {
    NsBook  *b;
    NsSheet *s;
    uint32_t r0, c0;
    NsArena  arena;
    uint32_t bold, italic_border;
} Report;

static bool report_open(NsBook *b, const NsJson *spec, const char *default_name, Report *rp, char *err, size_t errlen)
{
    memset(rp, 0, sizeof *rp);
    rp->b = b;
    const char *out = nj_get_str(spec, "output", "");
    if (*out) {
        NsArea a;
        if (!area_of(b, out, &a)) { snprintf(err, errlen, "the output range \"%s\" is not valid", out); return false; }
        rp->s = ns_book_sheet_by_id(b, a.sheet_id);
        rp->r0 = a.r1;
        rp->c0 = a.c1;
    } else {
        const char *nm = nj_get_str(spec, "sheetName", default_name);
        char *unique = ns_book_unique_sheet_name(b, nm && *nm ? nm : default_name);
        rp->s = ns_book_add_sheet(b, unique, (int)b->active + 1);
        free(unique);
        if (!rp->s) { snprintf(err, errlen, "could not add a sheet"); return false; }
    }
    NsStyle st;
    ns_style_default(&st);
    st.bold = 1;
    rp->bold = ns_style_intern(b, &st);
    ns_style_default(&st);
    st.italic = 1;
    st.border[NS_BD_BOTTOM].style = 1;
    st.border[NS_BD_BOTTOM].color = 0;
    rp->italic_border = ns_style_intern(b, &st);
    return true;
}

static void rput(Report *rp, uint32_t r, uint32_t c, NsValue v)
{
    if (rp->r0 + r >= NS_MAX_ROWS || rp->c0 + c >= NS_MAX_COLS) return;
    if (v.t == NV_BLANK) ns_clear_contents(rp->b, rp->s, rp->r0 + r, rp->c0 + c);
    else ns_set_value(rp->b, rp->s, rp->r0 + r, rp->c0 + c, v);
}
static void rnum(Report *rp, uint32_t r, uint32_t c, double x) { rput(rp, r, c, numv(x)); }
static void rtext(Report *rp, uint32_t r, uint32_t c, const char *t) { rput(rp, r, c, nv_cstr(&rp->arena, t)); }
static void rstyle(Report *rp, uint32_t r, uint32_t c, uint32_t st) { ns_set_cell_style(rp->s, rp->r0 + r, rp->c0 + c, st); }
static void rformula(Report *rp, uint32_t r, uint32_t c, const char *f)
{
    char err[100];
    ns_set_formula(rp->b, rp->s, rp->r0 + r, rp->c0 + c, f, strlen(f), err, sizeof err);
}
static void rheader(Report *rp, uint32_t r, uint32_t c, const char *t)
{
    rtext(rp, r, c, t);
    rstyle(rp, r, c, rp->italic_border);
}

static void report_close(Report *rp, uint32_t width_cols)
{
    for (uint32_t c = 0; c < width_cols; c++) {
        NsDim *d = ns_col_dim(rp->s, rp->c0 + c, true);
        if (d && d->size < 110) d->size = 110;
    }
    ns_arena_free(&rp->arena);
}

/* Columns (or rows) of an input range as separate areas. */
typedef struct {
    NsArea a[256];
    char  *label[256];
    int    n;
} Groups;

static void groups_of(NsBook *b, NsArea in, bool by_rows, bool labels, Groups *g)
{
    memset(g, 0, sizeof *g);
    in = clip_area(b, in);
    NsSheet *s = ns_book_sheet_by_id(b, in.sheet_id);
    uint32_t n = by_rows ? in.r2 - in.r1 + 1 : in.c2 - in.c1 + 1;
    for (uint32_t i = 0; i < n && g->n < 256; i++) {
        NsArea a = in;
        if (by_rows) { a.r1 = a.r2 = in.r1 + i; if (labels) a.c1++; }
        else { a.c1 = a.c2 = in.c1 + i; if (labels) a.r1++; }
        char buf[64];
        if (labels) g->label[g->n] = by_rows ? ns_cell_display(b, s, in.r1 + i, in.c1, NULL) : ns_cell_display(b, s, in.r1, in.c1 + i, NULL);
        else {
            snprintf(buf, sizeof buf, "%s %u", by_rows ? "Row" : "Column", i + 1);
            g->label[g->n] = ns_strdup(buf);
        }
        g->a[g->n++] = a;
    }
}

static void groups_free(Groups *g)
{
    for (int i = 0; i < g->n; i++) free(g->label[i]);
}

static char *ref_text(NsBook *b, const NsArea *a) { return ns_area_to_text(b, a, true, true); }

static void collect(NsBook *b, const NsArea *a, NumList *l)
{
    NsSheet *s = ns_book_sheet_by_id(b, a->sheet_id);
    for (uint32_t r = a->r1; r <= a->r2; r++)
        for (uint32_t c = a->c1; c <= a->c2; c++) {
            NsValue v = ns_sheet_value(s, r, c);
            if (v.t == NV_NUM) nl_push(l, v.n);
        }
}

/* Deterministic generator for reproducible random samples (splitmix64). */
typedef struct { uint64_t s; } Rng;
static double rng_unit(Rng *r)
{
    uint64_t z = (r->s += 0x9E3779B97F4A7C15ull);
    z = (z ^ (z >> 30)) * 0xBF58476D1CE4E5B9ull;
    z = (z ^ (z >> 27)) * 0x94D049BB133111EBull;
    z ^= z >> 31;
    return (double)(z >> 11) / 9007199254740992.0;
}
static double rng_normal(Rng *r)
{
    double u1 = rng_unit(r), u2 = rng_unit(r);
    if (u1 < 1e-300) u1 = 1e-300;
    return sqrt(-2 * log(u1)) * cos(2 * M_PI * u2);
}

/* ===================================================================== */
/* Solver                                                                 */
/* ===================================================================== */

enum { OP_LE, OP_GE, OP_EQ, OP_INT, OP_BIN };

typedef struct {
    NsSheet *ls;
    uint32_t lr, lc;
    int      op;
    bool     rref;
    NsSheet *rs;
    uint32_t rr, rc;
    double   rconst;
} Con;

typedef struct {
    NsBook  *b;
    NsSheet *os;
    uint32_t orow, ocol;
    NsSheet **vs;
    uint32_t *vr, *vc;
    int       nv;
    Con      *cons;
    size_t    ncons, conscap;
    int       goal; /* 0 max, 1 min, 2 value */
    double    target;
    bool      nonneg;
    long      evals;
    bool     *is_int;
} Solv;

static void sv_set(Solv *S, const double *x)
{
    for (int i = 0; i < S->nv; i++) ns_set_value(S->b, S->vs[i], S->vr[i], S->vc[i], nv_num(x[i]));
    ns_recalc(S->b, true);
    S->evals++;
}

static double sv_cell(NsSheet *s, uint32_t r, uint32_t c, bool *ok)
{
    NsValue v = ns_sheet_value(s, r, c);
    if (v.t == NV_NUM) return v.n;
    if (v.t == NV_BLANK) return 0;
    if (v.t == NV_BOOL) return v.b;
    *ok = false;
    return 0;
}

static double sv_obj(Solv *S, bool *ok) { return sv_cell(S->os, S->orow, S->ocol, ok); }

/* lhs - rhs for constraint k (after sv_set). */
static double sv_con(Solv *S, const Con *k, bool *ok)
{
    double l = sv_cell(k->ls, k->lr, k->lc, ok);
    double r = k->rref ? sv_cell(k->rs, k->rr, k->rc, ok) : k->rconst;
    return l - r;
}

static double violation(Solv *S, bool *ok)
{
    double v = 0;
    for (size_t i = 0; i < S->ncons; i++) {
        const Con *k = &S->cons[i];
        if (k->op >= OP_INT) continue;
        double d = sv_con(S, k, ok);
        double scale = 1 + fabs(k->rref ? 0 : k->rconst);
        if (k->op == OP_LE && d > 0) v += (d / scale) * (d / scale);
        else if (k->op == OP_GE && d < 0) v += (d / scale) * (d / scale);
        else if (k->op == OP_EQ) v += (d / scale) * (d / scale);
    }
    return v;
}

/* Dense two-phase simplex. Maximises c.x subject to A x (ops) b and x >= 0.
 * Returns 0 optimal, 1 infeasible, 2 unbounded. */
static int lp(int m, int n, const double *A, const double *b, const int *ops, const double *c, double *x, double *val)
{
    int nsl = 0, nar = 0;
    int *op = ns_alloc(sizeof(int) * (size_t)(m + 1));
    double *bb = ns_alloc(sizeof(double) * (size_t)(m + 1));
    double *AA = ns_alloc(sizeof(double) * (size_t)(m * n + 1));
    memcpy(AA, A, sizeof(double) * (size_t)(m * n));
    for (int i = 0; i < m; i++) {
        op[i] = ops[i];
        bb[i] = b[i];
        if (bb[i] < 0) {
            bb[i] = -bb[i];
            for (int j = 0; j < n; j++) AA[i * n + j] = -AA[i * n + j];
            if (op[i] == OP_LE) op[i] = OP_GE;
            else if (op[i] == OP_GE) op[i] = OP_LE;
        }
        if (op[i] == OP_LE) nsl++;
        else if (op[i] == OP_GE) { nsl++; nar++; }
        else nar++;
    }
    int cols = n + nsl + nar, W = cols + 1;
    double *T = ns_alloc(sizeof(double) * (size_t)((m + 1) * W));
    int *basis = ns_alloc(sizeof(int) * (size_t)(m + 1));
    int sl = n, ar = n + nsl;
    for (int i = 0; i < m; i++) {
        for (int j = 0; j < n; j++) T[i * W + j] = AA[i * n + j];
        T[i * W + cols] = bb[i];
        if (op[i] == OP_LE) { T[i * W + sl] = 1; basis[i] = sl++; }
        else if (op[i] == OP_GE) { T[i * W + sl++] = -1; T[i * W + ar] = 1; basis[i] = ar++; }
        else { T[i * W + ar] = 1; basis[i] = ar++; }
    }
    double *R = &T[m * W];
    const double eps = 1e-9;
    int result = 0;
    for (int phase = 1; phase <= 2 && result == 0; phase++) {
        for (int j = 0; j <= cols; j++) R[j] = 0;
        if (phase == 1) {
            for (int j = n + nsl; j < cols; j++) R[j] = 1;
        } else {
            for (int j = 0; j < n; j++) R[j] = -c[j];
        }
        for (int i = 0; i < m; i++) {
            double f = R[basis[i]];
            if (f != 0)
                for (int j = 0; j <= cols; j++) R[j] -= f * T[i * W + j];
        }
        int limit = phase == 2 ? n + nsl : cols;
        for (int iter = 0; iter < 50000; iter++) {
            int e = -1;
            for (int j = 0; j < limit; j++)
                if (R[j] < -eps) { e = j; break; } /* Bland's rule */
            if (e < 0) break;
            int l = -1;
            double best = 0;
            for (int i = 0; i < m; i++) {
                double a = T[i * W + e];
                if (a > eps) {
                    double ratio = T[i * W + cols] / a;
                    if (l < 0 || ratio < best - eps || (fabs(ratio - best) <= eps && basis[i] < basis[l])) { l = i; best = ratio; }
                }
            }
            if (l < 0) { result = 2; break; }
            double pv = T[l * W + e];
            for (int j = 0; j <= cols; j++) T[l * W + j] /= pv;
            for (int i = 0; i <= m; i++) {
                if (i == l) continue;
                double f = T[i * W + e];
                if (f != 0)
                    for (int j = 0; j <= cols; j++) T[i * W + j] -= f * T[l * W + j];
            }
            basis[l] = e;
        }
        if (phase == 1 && result == 0) {
            if (R[cols] < -1e-7 * (1 + m)) { result = 1; break; }
            /* Drive remaining artificials out of the basis. */
            for (int i = 0; i < m; i++) {
                if (basis[i] < n + nsl) continue;
                for (int j = 0; j < n + nsl; j++)
                    if (fabs(T[i * W + j]) > eps) {
                        double pv = T[i * W + j];
                        for (int k = 0; k <= cols; k++) T[i * W + k] /= pv;
                        for (int r = 0; r <= m; r++) {
                            if (r == i) continue;
                            double f = T[r * W + j];
                            if (f != 0)
                                for (int k = 0; k <= cols; k++) T[r * W + k] -= f * T[i * W + k];
                        }
                        basis[i] = j;
                        break;
                    }
            }
        }
    }
    if (result == 0) {
        for (int j = 0; j < n; j++) x[j] = 0;
        for (int i = 0; i < m; i++)
            if (basis[i] < n) x[basis[i]] = T[i * W + cols];
        *val = 0;
        for (int j = 0; j < n; j++) *val += c[j] * x[j];
    }
    free(op);
    free(bb);
    free(AA);
    free(T);
    free(basis);
    return result;
}

typedef struct {
    int     m, n;
    double *A, *b, *c;
    int    *ops;
    bool   *isint;
    double  best;
    double *bestx;
    bool    found;
    int     nodes;
} BB;

static void bb_solve(BB *P, int m)
{
    if (P->nodes++ > 5000) return;
    double *x = ns_alloc(sizeof(double) * (size_t)P->n);
    double val;
    int st = lp(m, P->n, P->A, P->b, P->ops, P->c, x, &val);
    if (st != 0 || (P->found && val <= P->best + 1e-9)) { free(x); return; }
    int branch = -1;
    double frac_best = 0;
    for (int j = 0; j < P->n; j++) {
        if (!P->isint[j]) continue;
        double f = x[j] - floor(x[j]);
        double dist = fmin(f, 1 - f);
        if (dist > 1e-7 && dist > frac_best) { frac_best = dist; branch = j; }
    }
    if (branch < 0) {
        P->found = true;
        P->best = val;
        for (int j = 0; j < P->n; j++) P->bestx[j] = P->isint[j] ? round(x[j]) : x[j];
        free(x);
        return;
    }
    double xv = x[branch];
    free(x);
    /* Add one bound row and recurse both ways. */
    P->A = ns_realloc(P->A, sizeof(double) * (size_t)((m + 1) * P->n));
    P->b = ns_realloc(P->b, sizeof(double) * (size_t)(m + 1));
    P->ops = ns_realloc(P->ops, sizeof(int) * (size_t)(m + 1));
    for (int dir = 0; dir < 2; dir++) {
        for (int j = 0; j < P->n; j++) P->A[m * P->n + j] = j == branch ? 1 : 0;
        P->b[m] = dir == 0 ? floor(xv) : ceil(xv);
        P->ops[m] = dir == 0 ? OP_LE : OP_GE;
        bb_solve(P, m + 1);
        P->A = ns_realloc(P->A, sizeof(double) * (size_t)((m + 1) * P->n));
        P->b = ns_realloc(P->b, sizeof(double) * (size_t)(m + 1));
        P->ops = ns_realloc(P->ops, sizeof(int) * (size_t)(m + 1));
    }
}

static const char *solve_linear(Solv *S, double *x, char *msg, size_t msglen)
{
    int n = S->nv;
    bool ok = true;
    double *zero = ns_alloc(sizeof(double) * (size_t)n), *e = ns_alloc(sizeof(double) * (size_t)n);
    sv_set(S, zero);
    double f0 = sv_obj(S, &ok);
    size_t nc = 0;
    for (size_t i = 0; i < S->ncons; i++) if (S->cons[i].op < OP_INT) nc++;
    double *g0 = ns_alloc(sizeof(double) * (nc + 1));
    for (size_t i = 0, k = 0; i < S->ncons; i++) if (S->cons[i].op < OP_INT) g0[k++] = sv_con(S, &S->cons[i], &ok);
    double *c = ns_alloc(sizeof(double) * (size_t)n), *G = ns_alloc(sizeof(double) * (nc * (size_t)n + 1));
    for (int j = 0; j < n && ok; j++) {
        memset(e, 0, sizeof(double) * (size_t)n);
        e[j] = 1;
        sv_set(S, e);
        c[j] = sv_obj(S, &ok) - f0;
        for (size_t i = 0, k = 0; i < S->ncons; i++)
            if (S->cons[i].op < OP_INT) { G[k * (size_t)n + (size_t)j] = sv_con(S, &S->cons[i], &ok) - g0[k]; k++; }
    }
    const char *status = NULL;
    if (!ok) { status = "error"; snprintf(msg, msglen, "the objective or a constraint returned an error or text"); goto done; }
    /* Linearity check at two other points. */
    for (int t = 0; t < 2 && !status; t++) {
        for (int j = 0; j < n; j++) e[j] = t == 0 ? 3.7 + j * 0.31 : -1.3 + (j % 3);
        sv_set(S, e);
        double pred = f0;
        for (int j = 0; j < n; j++) pred += c[j] * e[j];
        double got = sv_obj(S, &ok);
        if (!ok || fabs(got - pred) > 1e-6 * (1 + fabs(got) + fabs(pred))) status = "notLinear";
        for (size_t i = 0, k = 0; i < S->ncons && !status; i++) {
            if (S->cons[i].op >= OP_INT) continue;
            double p = g0[k];
            for (int j = 0; j < n; j++) p += G[k * (size_t)n + (size_t)j] * e[j];
            double gv = sv_con(S, &S->cons[i], &ok);
            if (!ok || fabs(gv - p) > 1e-6 * (1 + fabs(gv) + fabs(p))) status = "notLinear";
            k++;
        }
    }
    if (status) {
        snprintf(msg, msglen, "the linearity conditions required by the Simplex LP method are not satisfied; use GRG Nonlinear");
        goto done;
    }
    {
        /* Variables: x = xp - xn when not restricted to non-negative. */
        int nn = S->nonneg ? n : 2 * n;
        int extra = S->goal == 2 ? 2 : 0;
        int m = (int)nc + extra;
        for (int j = 0; j < n; j++) if (S->is_int[j] && 0) m++;
        BB P;
        memset(&P, 0, sizeof P);
        P.n = nn;
        P.m = m;
        P.A = ns_alloc(sizeof(double) * (size_t)(m * nn + 1));
        P.b = ns_alloc(sizeof(double) * (size_t)(m + 1));
        P.ops = ns_alloc(sizeof(int) * (size_t)(m + 1));
        P.c = ns_alloc(sizeof(double) * (size_t)nn);
        P.isint = ns_alloc(sizeof(bool) * (size_t)nn);
        P.bestx = ns_alloc(sizeof(double) * (size_t)nn);
        int row = 0;
        for (size_t i = 0, k = 0; i < S->ncons; i++) {
            if (S->cons[i].op >= OP_INT) continue;
            for (int j = 0; j < n; j++) {
                P.A[row * nn + j] = G[k * (size_t)n + (size_t)j];
                if (!S->nonneg) P.A[row * nn + n + j] = -G[k * (size_t)n + (size_t)j];
            }
            P.b[row] = -g0[k];
            P.ops[row] = S->cons[i].op;
            row++;
            k++;
        }
        if (S->goal == 2) {
            for (int d = 0; d < 2; d++) {
                for (int j = 0; j < n; j++) {
                    P.A[row * nn + j] = c[j];
                    if (!S->nonneg) P.A[row * nn + n + j] = -c[j];
                }
                P.b[row] = S->target - f0;
                P.ops[row] = d == 0 ? OP_LE : OP_GE;
                row++;
            }
        }
        for (int j = 0; j < n; j++) {
            double cj = S->goal == 0 ? c[j] : S->goal == 1 ? -c[j] : 0;
            P.c[j] = cj;
            if (!S->nonneg) P.c[n + j] = -cj;
            P.isint[j] = S->is_int[j];
            if (!S->nonneg) P.isint[n + j] = S->is_int[j];
        }
        bool any_int = false;
        for (int j = 0; j < n; j++) any_int |= S->is_int[j];
        if (any_int) {
            bb_solve(&P, row);
            if (!P.found) {
                status = P.nodes > 5000 ? "maxIter" : "infeasible";
                snprintf(msg, msglen, P.nodes > 5000 ? "the integer search stopped after 5000 subproblems without a solution" : "Solver could not find a feasible solution");
            }
        } else {
            double val;
            int st = lp(row, nn, P.A, P.b, P.ops, P.c, P.bestx, &val);
            if (st == 1) { status = "infeasible"; snprintf(msg, msglen, "Solver could not find a feasible solution"); }
            else if (st == 2) { status = "unbounded"; snprintf(msg, msglen, "the objective cell values do not converge"); }
            else P.found = true;
        }
        if (P.found) {
            for (int j = 0; j < n; j++) x[j] = P.bestx[j] - (S->nonneg ? 0 : P.bestx[n + j]);
            status = "optimal";
            snprintf(msg, msglen, "Solver found a solution. All constraints and optimality conditions are satisfied.");
        }
        free(P.A);
        free(P.b);
        free(P.ops);
        free(P.c);
        free(P.isint);
        free(P.bestx);
    }
done:
    free(zero);
    free(e);
    free(g0);
    free(c);
    free(G);
    return status;
}

/* Penalised objective to minimise. */
static double penalised(Solv *S, const double *x, double mu)
{
    double *y = ns_alloc(sizeof(double) * (size_t)S->nv);
    for (int j = 0; j < S->nv; j++) {
        y[j] = x[j];
        if (S->nonneg && y[j] < 0) y[j] = 0;
    }
    sv_set(S, y);
    free(y);
    bool ok = true;
    double f = sv_obj(S, &ok);
    double v = violation(S, &ok);
    if (!ok || !isfinite(f)) return 1e300;
    double base = S->goal == 0 ? -f : S->goal == 1 ? f : (f - S->target) * (f - S->target);
    double neg = 0;
    if (S->nonneg)
        for (int j = 0; j < S->nv; j++) if (x[j] < 0) neg += x[j] * x[j];
    return base + mu * (v + neg);
}

static void nelder_mead(Solv *S, double *x, double mu, int max_evals)
{
    int n = S->nv;
    int np = n + 1;
    double *P = ns_alloc(sizeof(double) * (size_t)(np * n)), *F = ns_alloc(sizeof(double) * (size_t)np);
    double *cen = ns_alloc(sizeof(double) * (size_t)n), *xr = ns_alloc(sizeof(double) * (size_t)n), *xe = ns_alloc(sizeof(double) * (size_t)n);
    for (int i = 0; i < np; i++) {
        for (int j = 0; j < n; j++) P[i * n + j] = x[j];
        if (i > 0) {
            double step = fabs(x[i - 1]) > 1e-3 ? 0.1 * fabs(x[i - 1]) : 0.5;
            P[i * n + i - 1] += step;
        }
        F[i] = penalised(S, &P[i * n], mu);
    }
    int evals = np;
    while (evals < max_evals) {
        /* Order. */
        for (int i = 1; i < np; i++)
            for (int k = i; k > 0 && F[k] < F[k - 1]; k--) {
                double t = F[k]; F[k] = F[k - 1]; F[k - 1] = t;
                for (int j = 0; j < n; j++) { t = P[k * n + j]; P[k * n + j] = P[(k - 1) * n + j]; P[(k - 1) * n + j] = t; }
            }
        double spread = fabs(F[np - 1] - F[0]);
        double size = 0;
        for (int i = 1; i < np; i++)
            for (int j = 0; j < n; j++) size = fmax(size, fabs(P[i * n + j] - P[j]));
        if (spread <= 1e-12 * (1 + fabs(F[0])) && size <= 1e-9 * (1 + fabs(P[0]))) break;
        for (int j = 0; j < n; j++) {
            cen[j] = 0;
            for (int i = 0; i < np - 1; i++) cen[j] += P[i * n + j];
            cen[j] /= n;
        }
        double *w = &P[(np - 1) * n];
        for (int j = 0; j < n; j++) xr[j] = cen[j] + (cen[j] - w[j]);
        double fr = penalised(S, xr, mu);
        evals++;
        if (fr < F[0]) {
            for (int j = 0; j < n; j++) xe[j] = cen[j] + 2 * (cen[j] - w[j]);
            double fe = penalised(S, xe, mu);
            evals++;
            if (fe < fr) { memcpy(w, xe, sizeof(double) * (size_t)n); F[np - 1] = fe; }
            else { memcpy(w, xr, sizeof(double) * (size_t)n); F[np - 1] = fr; }
        } else if (fr < F[np - 2]) {
            memcpy(w, xr, sizeof(double) * (size_t)n);
            F[np - 1] = fr;
        } else {
            bool outside = fr < F[np - 1];
            for (int j = 0; j < n; j++) xe[j] = outside ? cen[j] + 0.5 * (xr[j] - cen[j]) : cen[j] + 0.5 * (w[j] - cen[j]);
            double fc = penalised(S, xe, mu);
            evals++;
            if (fc < (outside ? fr : F[np - 1])) {
                memcpy(w, xe, sizeof(double) * (size_t)n);
                F[np - 1] = fc;
            } else {
                for (int i = 1; i < np; i++) {
                    for (int j = 0; j < n; j++) P[i * n + j] = P[j] + 0.5 * (P[i * n + j] - P[j]);
                    F[i] = penalised(S, &P[i * n], mu);
                    evals++;
                }
            }
        }
    }
    int best = 0;
    for (int i = 1; i < np; i++) if (F[i] < F[best]) best = i;
    memcpy(x, &P[best * n], sizeof(double) * (size_t)n);
    free(P);
    free(F);
    free(cen);
    free(xr);
    free(xe);
}

static bool bounds_of(Solv *S, int j, double *lo, double *hi)
{
    *lo = S->nonneg ? 0 : -INFINITY;
    *hi = INFINITY;
    for (size_t i = 0; i < S->ncons; i++) {
        const Con *k = &S->cons[i];
        if (k->rref || k->ls != S->vs[j] || k->lr != S->vr[j] || k->lc != S->vc[j]) continue;
        if (k->op == OP_LE || k->op == OP_EQ) *hi = fmin(*hi, k->rconst);
        if (k->op == OP_GE || k->op == OP_EQ) *lo = fmax(*lo, k->rconst);
        if (k->op == OP_BIN) { *lo = fmax(*lo, 0); *hi = fmin(*hi, 1); }
    }
    return isfinite(*lo) && isfinite(*hi);
}

static void evolutionary(Solv *S, double *x, Rng *rng)
{
    int n = S->nv;
    int np = NS_MAX(20, 10 * n);
    if (np > 200) np = 200;
    double *lo = ns_alloc(sizeof(double) * (size_t)n), *hi = ns_alloc(sizeof(double) * (size_t)n);
    for (int j = 0; j < n; j++) bounds_of(S, j, &lo[j], &hi[j]);
    double *pop = ns_alloc(sizeof(double) * (size_t)(np * n)), *fit = ns_alloc(sizeof(double) * (size_t)np);
    double *trial = ns_alloc(sizeof(double) * (size_t)n);
    for (int i = 0; i < np; i++) {
        for (int j = 0; j < n; j++) pop[i * n + j] = i == 0 ? fmin(hi[j], fmax(lo[j], x[j])) : lo[j] + rng_unit(rng) * (hi[j] - lo[j]);
        fit[i] = penalised(S, &pop[i * n], 1e6);
    }
    int gens = 20000 / np;
    for (int g = 0; g < gens; g++) {
        for (int i = 0; i < np; i++) {
            int a, b2, c;
            do a = (int)(rng_unit(rng) * np); while (a == i);
            do b2 = (int)(rng_unit(rng) * np); while (b2 == i || b2 == a);
            do c = (int)(rng_unit(rng) * np); while (c == i || c == a || c == b2);
            int jr = (int)(rng_unit(rng) * n);
            for (int j = 0; j < n; j++) {
                double v = pop[i * n + j];
                if (j == jr || rng_unit(rng) < 0.9) v = pop[a * n + j] + 0.7 * (pop[b2 * n + j] - pop[c * n + j]);
                if (v < lo[j] || v > hi[j]) v = lo[j] + rng_unit(rng) * (hi[j] - lo[j]);
                if (S->is_int[j]) v = round(v);
                trial[j] = v;
            }
            double f = penalised(S, trial, 1e6);
            if (f <= fit[i]) {
                memcpy(&pop[i * n], trial, sizeof(double) * (size_t)n);
                fit[i] = f;
            }
        }
    }
    int best = 0;
    for (int i = 1; i < np; i++) if (fit[i] < fit[best]) best = i;
    memcpy(x, &pop[best * n], sizeof(double) * (size_t)n);
    free(lo);
    free(hi);
    free(pop);
    free(fit);
    free(trial);
}

static bool parse_cell(NsBook *b, const char *t, NsSheet **s, uint32_t *r, uint32_t *c)
{
    NsArea a;
    if (!area_of(b, t, &a)) return false;
    *s = ns_book_sheet_by_id(b, a.sheet_id);
    *r = a.r1;
    *c = a.c1;
    return a.r1 == a.r2 && a.c1 == a.c2;
}

NsJson *ns_solver(NsBook *b, NsSheet *s, const NsJson *spec, char *err, size_t errlen)
{
    (void)s;
    Solv S;
    memset(&S, 0, sizeof S);
    S.b = b;
    if (!parse_cell(b, nj_get_str(spec, "objective", ""), &S.os, &S.orow, &S.ocol)) {
        snprintf(err, errlen, "the objective must be a single cell");
        return NULL;
    }
    NsCell *oc = ns_cell_get(S.os, S.orow, S.ocol);
    if (!oc || !oc->f) { snprintf(err, errlen, "the objective cell must contain a formula"); return NULL; }
    const char *goal = nj_get_str(spec, "goal", "max");
    S.goal = !strcmp(goal, "min") ? 1 : !strcmp(goal, "value") ? 2 : 0;
    S.target = nj_get_num(spec, "value", 0);
    S.nonneg = nj_get_bool(spec, "nonneg", true);
    /* Variable cells: comma separated references. */
    const char *vars = nj_get_str(spec, "vars", "");
    size_t cap = 0;
    for (const char *p = vars; *p;) {
        const char *q = p;
        while (*q && *q != ',') q++;
        char *part = ns_strndup(p, (size_t)(q - p));
        NsArea a;
        if (!area_of(b, part, &a)) {
            snprintf(err, errlen, "\"%s\" is not a valid variable range", part);
            free(part);
            free(S.vs); free(S.vr); free(S.vc);
            return NULL;
        }
        free(part);
        for (uint32_t r = a.r1; r <= a.r2; r++)
            for (uint32_t c = a.c1; c <= a.c2; c++) {
                if (S.nv >= 200) break;
                if ((size_t)S.nv == cap) {
                    cap = cap ? cap * 2 : 16;
                    S.vs = ns_realloc(S.vs, sizeof(NsSheet *) * cap);
                    S.vr = ns_realloc(S.vr, sizeof(uint32_t) * cap);
                    S.vc = ns_realloc(S.vc, sizeof(uint32_t) * cap);
                }
                S.vs[S.nv] = ns_book_sheet_by_id(b, a.sheet_id);
                S.vr[S.nv] = r;
                S.vc[S.nv] = c;
                S.nv++;
            }
        p = *q ? q + 1 : q;
    }
    if (!S.nv) { snprintf(err, errlen, "enter the variable cells"); return NULL; }
    for (int j = 0; j < S.nv; j++) {
        NsCell *vc = ns_cell_get(S.vs[j], S.vr[j], S.vc[j]);
        if (vc && vc->f) {
            snprintf(err, errlen, "variable cells must contain values, not formulas");
            free(S.vs); free(S.vr); free(S.vc);
            return NULL;
        }
    }
    S.is_int = ns_alloc(sizeof(bool) * (size_t)S.nv);
    NsJson *cons = nj_get(spec, "constraints");
    bool fail = false;
    for (size_t i = 0; cons && i < cons->count && !fail; i++) {
        NsJson *k = cons->items[i];
        const char *ref = nj_get_str(k, "ref", ""), *ops = nj_get_str(k, "op", "<="), *rhs = nj_get_str(k, "rhs", "0");
        int op = !strcmp(ops, ">=") ? OP_GE : !strcmp(ops, "=") ? OP_EQ : !strcmp(ops, "int") ? OP_INT : !strcmp(ops, "bin") ? OP_BIN : !strcmp(ops, "<=") ? OP_LE : -1;
        if (op < 0) { snprintf(err, errlen, "unsupported constraint operator \"%s\"", ops); fail = true; break; }
        NsArea la, ra;
        if (!area_of(b, ref, &la)) { snprintf(err, errlen, "\"%s\" is not a valid constraint reference", ref); fail = true; break; }
        bool rref = op < OP_INT && area_of(b, rhs, &ra);
        double rconst = 0;
        if (op < OP_INT && !rref) {
            double t = fx(b, "%s", rhs);
            if (!isfinite(t)) { snprintf(err, errlen, "the constraint value \"%s\" is not a number", rhs); fail = true; break; }
            rconst = t;
        }
        uint32_t h = la.r2 - la.r1 + 1, w = la.c2 - la.c1 + 1;
        if (rref && !((ra.r2 - ra.r1 + 1 == h && ra.c2 - ra.c1 + 1 == w) || (ra.r1 == ra.r2 && ra.c1 == ra.c2))) {
            snprintf(err, errlen, "the two sides of a constraint must be the same size");
            fail = true;
            break;
        }
        for (uint32_t r = 0; r < h; r++)
            for (uint32_t c = 0; c < w; c++) {
                Con con;
                memset(&con, 0, sizeof con);
                con.ls = ns_book_sheet_by_id(b, la.sheet_id);
                con.lr = la.r1 + r;
                con.lc = la.c1 + c;
                con.op = op;
                con.rref = rref;
                con.rconst = rconst;
                if (rref) {
                    bool single = ra.r1 == ra.r2 && ra.c1 == ra.c2;
                    con.rs = ns_book_sheet_by_id(b, ra.sheet_id);
                    con.rr = single ? ra.r1 : ra.r1 + r;
                    con.rc = single ? ra.c1 : ra.c1 + c;
                }
                if (op == OP_INT || op == OP_BIN) {
                    for (int j = 0; j < S.nv; j++)
                        if (S.vs[j] == con.ls && S.vr[j] == con.lr && S.vc[j] == con.lc) S.is_int[j] = true;
                }
                NS_PUSH(S.cons, S.ncons, S.conscap, con);
                if (op == OP_BIN) {
                    Con lo = con, hi = con;
                    lo.op = OP_GE; lo.rconst = 0; lo.rref = false;
                    hi.op = OP_LE; hi.rconst = 1; hi.rref = false;
                    NS_PUSH(S.cons, S.ncons, S.conscap, lo);
                    NS_PUSH(S.cons, S.ncons, S.conscap, hi);
                }
            }
    }
    if (fail) {
        free(S.vs); free(S.vr); free(S.vc); free(S.is_int); free(S.cons);
        return NULL;
    }
    /* Original values, restored when asked or when solving fails badly. */
    double *orig = ns_alloc(sizeof(double) * (size_t)S.nv), *x = ns_alloc(sizeof(double) * (size_t)S.nv);
    bool ok = true;
    ns_recalc(b, true);
    for (int j = 0; j < S.nv; j++) orig[j] = x[j] = sv_cell(S.vs[j], S.vr[j], S.vc[j], &ok);
    double obj0 = sv_obj(&S, &ok);
    const char *method = nj_get_str(spec, "method", "grg");
    char msg[256] = "";
    const char *status = "converged";
    if (!strcmp(method, "simplex")) {
        status = solve_linear(&S, x, msg, sizeof msg);
        if (!status) status = "error";
    } else if (!strcmp(method, "evolutionary")) {
        for (int j = 0; j < S.nv && strcmp(status, "error"); j++) {
            double lo, hi;
            if (!bounds_of(&S, j, &lo, &hi)) {
                snprintf(msg, sizeof msg, "the Evolutionary method needs upper and lower bounds on every variable cell");
                status = "error";
            }
        }
        if (strcmp(status, "error")) {
            Rng rng = {(uint64_t)nj_get_int(spec, "seed", 12345)};
            evolutionary(&S, x, &rng);
            nelder_mead(&S, x, 1e8, 2000);
            for (int j = 0; j < S.nv; j++) if (S.is_int[j]) x[j] = round(x[j]);
            snprintf(msg, sizeof msg, "Solver converged to the current solution. All constraints are satisfied.");
        }
    } else {
        double mu = 1e2;
        for (int round_i = 0; round_i < 5; round_i++, mu *= 100) nelder_mead(&S, x, mu, 4000);
        for (int j = 0; j < S.nv; j++) if (S.is_int[j]) x[j] = round(x[j]);
        snprintf(msg, sizeof msg, "Solver found a solution. All constraints and optimality conditions are satisfied.");
    }
    if (!strcmp(status, "optimal") || !strcmp(status, "converged")) {
        for (int j = 0; j < S.nv; j++) if (S.nonneg && x[j] < 0 && x[j] > -1e-9) x[j] = 0;
        for (int j = 0; j < S.nv; j++) if (fabs(x[j]) < 1e-12) x[j] = 0;
        sv_set(&S, x);
        ok = true;
        double v = violation(&S, &ok);
        if (S.nonneg) for (int j = 0; j < S.nv; j++) if (x[j] < -1e-6) v += 1;
        if (v > 1e-10 || !ok) {
            status = "infeasible";
            snprintf(msg, sizeof msg, "Solver could not find a feasible solution");
        }
    }
    bool keep = !nj_get_bool(spec, "restore", false) && (!strcmp(status, "optimal") || !strcmp(status, "converged"));
    if (!keep) sv_set(&S, orig);
    else sv_set(&S, x);
    ok = true;
    NsJson *res = nj_obj();
    nj_set(res, "status", nj_str(status));
    nj_set(res, "message", nj_str(msg));
    nj_set(res, "objective", nj_num(sv_obj(&S, &ok)));
    nj_set(res, "original", nj_num(obj0));
    nj_set(res, "evaluations", nj_num((double)S.evals));
    NsJson *vals = nj_arr();
    for (int j = 0; j < S.nv; j++) nj_push(vals, nj_num(keep ? x[j] : orig[j]));
    nj_set(res, "values", vals);
    if (nj_get_bool(spec, "report", false) && keep) {
        Report rp;
        char e2[128];
        if (report_open(b, NULL, "Answer Report", &rp, e2, sizeof e2)) {
            uint32_t r = 0;
            rtext(&rp, r++, 0, "Answer Report");
            rstyle(&rp, 0, 0, rp.bold);
            rtext(&rp, r++, 0, msg);
            r++;
            rtext(&rp, r, 0, "Objective Cell");
            rstyle(&rp, r++, 0, rp.bold);
            rheader(&rp, r, 0, "Cell"); rheader(&rp, r, 1, "Original Value"); rheader(&rp, r, 2, "Final Value"); r++;
            NsArea oa = {S.os->id, S.orow, S.ocol, S.orow, S.ocol};
            char *t = ref_text(b, &oa);
            rtext(&rp, r, 0, t); free(t);
            rnum(&rp, r, 1, obj0);
            rnum(&rp, r++, 2, nj_get_num(res, "objective", 0));
            r++;
            rtext(&rp, r, 0, "Variable Cells");
            rstyle(&rp, r++, 0, rp.bold);
            rheader(&rp, r, 0, "Cell"); rheader(&rp, r, 1, "Original Value"); rheader(&rp, r, 2, "Final Value"); rheader(&rp, r, 3, "Integer"); r++;
            for (int j = 0; j < S.nv; j++, r++) {
                NsArea va = {S.vs[j]->id, S.vr[j], S.vc[j], S.vr[j], S.vc[j]};
                t = ref_text(b, &va);
                rtext(&rp, r, 0, t); free(t);
                rnum(&rp, r, 1, orig[j]);
                rnum(&rp, r, 2, x[j]);
                rtext(&rp, r, 3, S.is_int[j] ? "Integer" : "Contin");
            }
            r++;
            rtext(&rp, r, 0, "Constraints");
            rstyle(&rp, r++, 0, rp.bold);
            rheader(&rp, r, 0, "Cell"); rheader(&rp, r, 1, "Cell Value"); rheader(&rp, r, 2, "Formula"); rheader(&rp, r, 3, "Status"); rheader(&rp, r, 4, "Slack"); r++;
            for (size_t i = 0; i < S.ncons; i++) {
                const Con *k = &S.cons[i];
                if (k->op >= OP_INT) continue;
                NsArea la = {k->ls->id, k->lr, k->lc, k->lr, k->lc};
                t = ref_text(b, &la);
                rtext(&rp, r, 0, t);
                bool ok2 = true;
                double lv = sv_cell(k->ls, k->lr, k->lc, &ok2), d = sv_con(&S, k, &ok2);
                rnum(&rp, r, 1, lv);
                NsBuf f = {0};
                nsb_printf(&f, "%s%s", t, k->op == OP_LE ? "<=" : k->op == OP_GE ? ">=" : "=");
                free(t);
                if (k->rref) {
                    NsArea ra = {k->rs->id, k->rr, k->rc, k->rr, k->rc};
                    t = ref_text(b, &ra);
                    nsb_puts(&f, t);
                    free(t);
                } else {
                    char g[32];
                    ns_format_general(k->rconst, 15, g, sizeof g);
                    nsb_puts(&f, g);
                }
                rtext(&rp, r, 2, nsb_cstr(&f));
                nsb_free(&f);
                bool binding = fabs(d) <= 1e-7 * (1 + fabs(lv));
                rtext(&rp, r, 3, binding ? "Binding" : "Not Binding");
                rnum(&rp, r, 4, binding ? 0 : fabs(d));
                r++;
            }
            report_close(&rp, 5);
            nj_set(res, "reportSheet", nj_num(rp.s->id));
        }
    }
    free(orig);
    free(x);
    free(S.vs); free(S.vr); free(S.vc); free(S.is_int); free(S.cons);
    return res;
}

/* ===================================================================== */
/* Analysis tools                                                         */
/* ===================================================================== */

static uint32_t tool_descriptive(NsBook *b, const NsJson *spec, Report *rp, char *err, size_t errlen)
{
    NsArea in;
    if (!area_of(b, nj_get_str(spec, "input", ""), &in)) { snprintf(err, errlen, "enter an input range"); return 0; }
    Groups g;
    groups_of(b, in, nj_get_bool(spec, "byRows", false), nj_get_bool(spec, "labels", false), &g);
    double cl = nj_get_num(spec, "confidence", 0.95);
    static const char *const labels[] = {"Mean", "Standard Error", "Median", "Mode", "Standard Deviation", "Sample Variance", "Kurtosis",
                                         "Skewness", "Range", "Minimum", "Maximum", "Sum", "Count"};
    for (int k = 0; k < g.n; k++) {
        char *ref = ref_text(b, &g.a[k]);
        uint32_t c = (uint32_t)k * 2;
        rheader(rp, 0, c, g.label[k]);
        rheader(rp, 0, c + 1, "");
        double vals[14] = {
            fx(b, "AVERAGE(%s)", ref), fx(b, "STDEV.S(%s)/SQRT(COUNT(%s))", ref, ref), fx(b, "MEDIAN(%s)", ref), fx(b, "MODE.SNGL(%s)", ref),
            fx(b, "STDEV.S(%s)", ref), fx(b, "VAR.S(%s)", ref), fx(b, "KURT(%s)", ref), fx(b, "SKEW(%s)", ref),
            fx(b, "MAX(%s)-MIN(%s)", ref, ref), fx(b, "MIN(%s)", ref), fx(b, "MAX(%s)", ref), fx(b, "SUM(%s)", ref), fx(b, "COUNT(%s)", ref)};
        for (int i = 0; i < 13; i++) {
            rtext(rp, (uint32_t)i + 2, c, labels[i]);
            rnum(rp, (uint32_t)i + 2, c + 1, vals[i]);
        }
        char lab[64];
        snprintf(lab, sizeof lab, "Confidence Level(%.1f%%)", cl * 100);
        rtext(rp, 15, c, lab);
        rnum(rp, 15, c + 1, fx(b, "CONFIDENCE.T(%.17g,STDEV.S(%s),COUNT(%s))", 1 - cl, ref, ref));
        free(ref);
    }
    uint32_t w = (uint32_t)g.n * 2;
    groups_free(&g);
    return w;
}

static uint32_t tool_histogram(NsBook *b, const NsJson *spec, Report *rp, char *err, size_t errlen)
{
    NsArea in, bins;
    if (!area_of(b, nj_get_str(spec, "input", ""), &in)) { snprintf(err, errlen, "enter an input range"); return 0; }
    bool labels = nj_get_bool(spec, "labels", false);
    if (labels) in.r1++;
    in = clip_area(b, in);
    NumList data = {0}, edges = {0};
    collect(b, &in, &data);
    if (!data.n) { snprintf(err, errlen, "the input range contains no numbers"); nl_free(&data); return 0; }
    if (area_of(b, nj_get_str(spec, "bins", ""), &bins)) {
        if (labels) bins.r1++;
        collect(b, &bins, &edges);
        ns_sort(edges.v, edges.n, sizeof(double), ns_cmp_double);
    } else {
        double mn = data.v[0], mx = data.v[0];
        for (size_t i = 0; i < data.n; i++) { mn = fmin(mn, data.v[i]); mx = fmax(mx, data.v[i]); }
        int k = (int)ceil(log2((double)data.n)) + 1;
        if (k < 1) k = 1;
        double w = (mx - mn) / k;
        for (int i = 0; i <= k && w > 0; i++) nl_push(&edges, mn + w * i);
        if (w <= 0) nl_push(&edges, mn);
    }
    size_t nb = edges.n + 1;
    double *cnt = ns_alloc(sizeof(double) * nb);
    for (size_t i = 0; i < data.n; i++) {
        size_t k = 0;
        while (k < edges.n && data.v[i] > edges.v[k]) k++;
        cnt[k]++;
    }
    bool cum = nj_get_bool(spec, "cumulative", false), pareto = nj_get_bool(spec, "pareto", false);
    rheader(rp, 0, 0, "Bin");
    rheader(rp, 0, 1, "Frequency");
    if (cum) rheader(rp, 0, 2, "Cumulative %");
    double run = 0;
    for (size_t k = 0; k < nb; k++) {
        if (k < edges.n) rnum(rp, (uint32_t)k + 1, 0, edges.v[k]);
        else rtext(rp, (uint32_t)k + 1, 0, "More");
        rnum(rp, (uint32_t)k + 1, 1, cnt[k]);
        run += cnt[k];
        if (cum) {
            rnum(rp, (uint32_t)k + 1, 2, run / (double)data.n);
            NsStyle st;
            ns_style_default(&st);
            st.numfmt = ns_numfmt_intern(b, "0.00%");
            rstyle(rp, (uint32_t)k + 1, 2, ns_style_intern(b, &st));
        }
    }
    uint32_t width = cum ? 3 : 2;
    if (pareto) {
        uint32_t c0 = width + 1;
        size_t *ord = ns_alloc(sizeof(size_t) * nb);
        for (size_t k = 0; k < nb; k++) ord[k] = k;
        for (size_t i = 1; i < nb; i++)
            for (size_t j = i; j > 0 && cnt[ord[j]] > cnt[ord[j - 1]]; j--) { size_t t = ord[j]; ord[j] = ord[j - 1]; ord[j - 1] = t; }
        rheader(rp, 0, c0, "Bin");
        rheader(rp, 0, c0 + 1, "Frequency");
        for (size_t k = 0; k < nb; k++) {
            if (ord[k] < edges.n) rnum(rp, (uint32_t)k + 1, c0, edges.v[ord[k]]);
            else rtext(rp, (uint32_t)k + 1, c0, "More");
            rnum(rp, (uint32_t)k + 1, c0 + 1, cnt[ord[k]]);
        }
        free(ord);
        width = c0 + 2;
    }
    if (nj_get_bool(spec, "chart", false)) {
        NsJson *obj = nj_obj();
        nj_set(obj, "type", nj_str("chart"));
        nj_set(obj, "chartType", nj_str("column"));
        NsArea src = {rp->s->id, rp->r0, rp->c0, rp->r0 + (uint32_t)nb, rp->c0 + 1};
        char *t = ns_area_to_text(b, &src, true, true);
        nj_set(obj, "range", nj_str(t));
        free(t);
        nj_set(obj, "title", nj_str("Histogram"));
        char anchor[16], col[8];
        ns_col_name(rp->c0 + width + 1, col);
        snprintf(anchor, sizeof anchor, "%s%u", col, rp->r0 + 1);
        nj_set(obj, "anchorRef", nj_str(anchor));
        nj_set(obj, "w", nj_num(480));
        nj_set(obj, "h", nj_num(288));
        nj_push(nj_ensure_arr(rp->s->meta, "objects"), obj);
    }
    free(cnt);
    nl_free(&data);
    nl_free(&edges);
    return width;
}

static uint32_t tool_matrix(NsBook *b, const NsJson *spec, Report *rp, bool cov, char *err, size_t errlen)
{
    NsArea in;
    if (!area_of(b, nj_get_str(spec, "input", ""), &in)) { snprintf(err, errlen, "enter an input range"); return 0; }
    Groups g;
    groups_of(b, in, nj_get_bool(spec, "byRows", false), nj_get_bool(spec, "labels", false), &g);
    for (int i = 0; i < g.n; i++) {
        rheader(rp, 0, (uint32_t)i + 1, g.label[i]);
        rtext(rp, (uint32_t)i + 1, 0, g.label[i]);
        rstyle(rp, (uint32_t)i + 1, 0, rp->italic_border);
        for (int j = 0; j <= i; j++) {
            char *a = ref_text(b, &g.a[i]), *z = ref_text(b, &g.a[j]);
            double v = cov ? fx(b, "COVARIANCE.P(%s,%s)", a, z) : fx(b, "CORREL(%s,%s)", a, z);
            rnum(rp, (uint32_t)i + 1, (uint32_t)j + 1, v);
            free(a);
            free(z);
        }
    }
    uint32_t w = (uint32_t)g.n + 1;
    groups_free(&g);
    return w;
}

static uint32_t tool_regression(NsBook *b, const NsJson *spec, Report *rp, char *err, size_t errlen)
{
    NsArea ya, xa;
    if (!area_of(b, nj_get_str(spec, "y", ""), &ya) || !area_of(b, nj_get_str(spec, "x", ""), &xa)) {
        snprintf(err, errlen, "enter the Y and X ranges");
        return 0;
    }
    bool labels = nj_get_bool(spec, "labels", false);
    bool zero = nj_get_bool(spec, "zeroConstant", false);
    double cl = nj_get_num(spec, "confidence", 0.95);
    NsSheet *xs = ns_book_sheet_by_id(b, xa.sheet_id);
    uint32_t k = xa.c2 - xa.c1 + 1;
    char **xnames = ns_alloc(sizeof(char *) * (k + 1));
    for (uint32_t j = 0; j < k; j++) {
        if (labels) xnames[j] = ns_cell_display(b, xs, xa.r1, xa.c1 + j, NULL);
        else {
            char buf[32];
            snprintf(buf, sizeof buf, "X Variable %u", j + 1);
            xnames[j] = ns_strdup(buf);
        }
    }
    if (labels) { ya.r1++; xa.r1++; }
    if (ya.r2 - ya.r1 != xa.r2 - xa.r1) {
        snprintf(err, errlen, "the Y and X ranges must have the same number of rows");
        for (uint32_t j = 0; j < k; j++) free(xnames[j]);
        free(xnames);
        return 0;
    }
    char *yr = ref_text(b, &ya), *xr = ref_text(b, &xa);
    NsArena a = {0};
    char f[1024];
    snprintf(f, sizeof f, "LINEST(%s,%s,%s,TRUE)", yr, xr, zero ? "FALSE" : "TRUE");
    bool ok;
    NsValue lv = ns_eval_text(b, active_sheet(b), 0, 0, f, &a, &ok);
    uint32_t width = 7;
    if (lv.t != NV_ARR || lv.a->rows < 5) {
        snprintf(err, errlen, "the regression could not be computed (%s)", lv.t == NV_ERR ? ns_err_name((NsErr)lv.err) : "invalid data");
        width = 0;
        goto out;
    }
    {
        NsArray *L = lv.a;
#define LN(r, c) (NS_AT(L, r, c).t == NV_NUM ? NS_AT(L, r, c).n : NAN)
        double r2 = LN(2, 0), se = LN(2, 1), F = LN(3, 0), df = LN(3, 1), ssreg = LN(4, 0), ssres = LN(4, 1);
        double n = df + k + (zero ? 0 : 1);
        rtext(rp, 0, 0, "SUMMARY OUTPUT");
        rstyle(rp, 0, 0, rp->bold);
        rheader(rp, 2, 0, "Regression Statistics");
        rheader(rp, 2, 1, "");
        rtext(rp, 3, 0, "Multiple R"); rnum(rp, 3, 1, sqrt(r2));
        rtext(rp, 4, 0, "R Square"); rnum(rp, 4, 1, r2);
        rtext(rp, 5, 0, "Adjusted R Square"); rnum(rp, 5, 1, 1 - (1 - r2) * (n - (zero ? 0 : 1)) / df);
        rtext(rp, 6, 0, "Standard Error"); rnum(rp, 6, 1, se);
        rtext(rp, 7, 0, "Observations"); rnum(rp, 7, 1, n);
        rtext(rp, 9, 0, "ANOVA");
        static const char *const ah[] = {"", "df", "SS", "MS", "F", "Significance F"};
        for (int i = 0; i < 6; i++) rheader(rp, 10, (uint32_t)i, ah[i]);
        rtext(rp, 11, 0, "Regression"); rnum(rp, 11, 1, k); rnum(rp, 11, 2, ssreg); rnum(rp, 11, 3, ssreg / k); rnum(rp, 11, 4, F);
        rnum(rp, 11, 5, fx(b, "F.DIST.RT(%.17g,%u,%.17g)", F, k, df));
        rtext(rp, 12, 0, "Residual"); rnum(rp, 12, 1, df); rnum(rp, 12, 2, ssres); rnum(rp, 12, 3, ssres / df);
        rtext(rp, 13, 0, "Total"); rnum(rp, 13, 1, df + k); rnum(rp, 13, 2, ssreg + ssres);
        char lo[32], hi[32];
        snprintf(lo, sizeof lo, "Lower %.1f%%", cl * 100);
        snprintf(hi, sizeof hi, "Upper %.1f%%", cl * 100);
        const char *ch[] = {"", "Coefficients", "Standard Error", "t Stat", "P-value", lo, hi};
        for (int i = 0; i < 7; i++) rheader(rp, 15, (uint32_t)i, ch[i]);
        double tcrit = fx(b, "T.INV.2T(%.17g,%.17g)", 1 - cl, df);
        for (uint32_t j = 0; j <= k; j++) {
            /* LINEST lists coefficients right to left, intercept last. */
            uint32_t col = j == 0 ? k : k - j;
            double coef = LN(0, col), sec = LN(1, col);
            uint32_t r = 16 + j;
            rtext(rp, r, 0, j == 0 ? "Intercept" : xnames[j - 1]);
            if (j == 0 && zero) { rnum(rp, r, 1, 0); for (uint32_t c = 2; c < 7; c++) rtext(rp, r, c, "#N/A"); continue; }
            rnum(rp, r, 1, coef);
            rnum(rp, r, 2, sec);
            double t = coef / sec;
            rnum(rp, r, 3, t);
            rnum(rp, r, 4, fx(b, "T.DIST.2T(%.17g,%.17g)", fabs(t), df));
            rnum(rp, r, 5, coef - tcrit * sec);
            rnum(rp, r, 6, coef + tcrit * sec);
        }
        if (nj_get_bool(spec, "residuals", false)) {
            uint32_t r = 16 + k + 3;
            rtext(rp, r++, 0, "RESIDUAL OUTPUT");
            rheader(rp, r, 0, "Observation");
            rheader(rp, r, 1, "Predicted Y");
            rheader(rp, r, 2, "Residuals");
            r++;
            NsSheet *ysh = ns_book_sheet_by_id(b, ya.sheet_id);
            for (uint32_t i = 0; i + ya.r1 <= ya.r2; i++, r++) {
                double pred = zero ? 0 : LN(0, k);
                for (uint32_t j = 0; j < k; j++) {
                    NsValue xv = ns_sheet_value(xs, xa.r1 + i, xa.c1 + j);
                    pred += LN(0, k - 1 - j) * (xv.t == NV_NUM ? xv.n : 0);
                }
                NsValue yv = ns_sheet_value(ysh, ya.r1 + i, ya.c1);
                rnum(rp, r, 0, i + 1);
                rnum(rp, r, 1, pred);
                rnum(rp, r, 2, (yv.t == NV_NUM ? yv.n : 0) - pred);
            }
        }
#undef LN
    }
out:
    ns_arena_free(&a);
    free(yr);
    free(xr);
    for (uint32_t j = 0; j < k; j++) free(xnames[j]);
    free(xnames);
    return width;
}

static void mean_var(const NumList *l, double *mean, double *var)
{
    double s = 0, q = 0;
    for (size_t i = 0; i < l->n; i++) s += l->v[i];
    *mean = l->n ? s / (double)l->n : NAN;
    for (size_t i = 0; i < l->n; i++) q += (l->v[i] - *mean) * (l->v[i] - *mean);
    *var = l->n > 1 ? q / (double)(l->n - 1) : NAN;
}

static uint32_t tool_two_sample(NsBook *b, const NsJson *spec, Report *rp, const char *tool, char *err, size_t errlen)
{
    NsArea a1, a2;
    if (!area_of(b, nj_get_str(spec, "input1", ""), &a1) || !area_of(b, nj_get_str(spec, "input2", ""), &a2)) {
        snprintf(err, errlen, "enter both variable ranges");
        return 0;
    }
    bool labels = nj_get_bool(spec, "labels", false);
    char *n1 = labels ? ns_cell_display(b, ns_book_sheet_by_id(b, a1.sheet_id), a1.r1, a1.c1, NULL) : ns_strdup("Variable 1");
    char *n2 = labels ? ns_cell_display(b, ns_book_sheet_by_id(b, a2.sheet_id), a2.r1, a2.c1, NULL) : ns_strdup("Variable 2");
    if (labels) { a1.r1++; a2.r1++; }
    a1 = clip_area(b, a1);
    a2 = clip_area(b, a2);
    NumList x = {0}, y = {0};
    collect(b, &a1, &x);
    collect(b, &a2, &y);
    double alpha = nj_get_num(spec, "alpha", 0.05), hyp = nj_get_num(spec, "hypothesis", 0);
    double m1, v1, m2, v2;
    mean_var(&x, &m1, &v1);
    mean_var(&y, &m2, &v2);
    double n1c = (double)x.n, n2c = (double)y.n;
    uint32_t r = 0;
    const char *title = !strcmp(tool, "ttestPaired") ? "t-Test: Paired Two Sample for Means"
                      : !strcmp(tool, "ttestEqual") ? "t-Test: Two-Sample Assuming Equal Variances"
                      : !strcmp(tool, "ttestUnequal") ? "t-Test: Two-Sample Assuming Unequal Variances"
                      : !strcmp(tool, "ztest") ? "z-Test: Two Sample for Means"
                      : "F-Test Two-Sample for Variances";
    rtext(rp, r, 0, title);
    rstyle(rp, r, 0, rp->bold);
    r += 2;
    rheader(rp, r, 0, "");
    rheader(rp, r, 1, n1);
    rheader(rp, r, 2, n2);
    r++;
    rtext(rp, r, 0, "Mean"); rnum(rp, r, 1, m1); rnum(rp, r, 2, m2); r++;
    if (!strcmp(tool, "ztest")) {
        double kv1 = nj_get_num(spec, "variance1", v1), kv2 = nj_get_num(spec, "variance2", v2);
        rtext(rp, r, 0, "Known Variance"); rnum(rp, r, 1, kv1); rnum(rp, r, 2, kv2); r++;
        rtext(rp, r, 0, "Observations"); rnum(rp, r, 1, n1c); rnum(rp, r, 2, n2c); r++;
        rtext(rp, r, 0, "Hypothesized Mean Difference"); rnum(rp, r, 1, hyp); r++;
        double z = (m1 - m2 - hyp) / sqrt(kv1 / n1c + kv2 / n2c);
        rtext(rp, r, 0, "z"); rnum(rp, r, 1, z); r++;
        rtext(rp, r, 0, "P(Z<=z) one-tail"); rnum(rp, r, 1, 1 - fx(b, "NORM.S.DIST(%.17g,TRUE)", fabs(z))); r++;
        rtext(rp, r, 0, "z Critical one-tail"); rnum(rp, r, 1, fx(b, "NORM.S.INV(%.17g)", 1 - alpha)); r++;
        rtext(rp, r, 0, "P(Z<=z) two-tail"); rnum(rp, r, 1, 2 * (1 - fx(b, "NORM.S.DIST(%.17g,TRUE)", fabs(z)))); r++;
        rtext(rp, r, 0, "z Critical two-tail"); rnum(rp, r, 1, fx(b, "NORM.S.INV(%.17g)", 1 - alpha / 2)); r++;
    } else if (!strcmp(tool, "ftest")) {
        rtext(rp, r, 0, "Variance"); rnum(rp, r, 1, v1); rnum(rp, r, 2, v2); r++;
        rtext(rp, r, 0, "Observations"); rnum(rp, r, 1, n1c); rnum(rp, r, 2, n2c); r++;
        double df1 = n1c - 1, df2 = n2c - 1, F = v1 / v2;
        rtext(rp, r, 0, "df"); rnum(rp, r, 1, df1); rnum(rp, r, 2, df2); r++;
        rtext(rp, r, 0, "F"); rnum(rp, r, 1, F); r++;
        double p = F >= 1 ? fx(b, "F.DIST.RT(%.17g,%.17g,%.17g)", F, df1, df2) : fx(b, "F.DIST(%.17g,%.17g,%.17g,TRUE)", F, df1, df2);
        rtext(rp, r, 0, "P(F<=f) one-tail"); rnum(rp, r, 1, p); r++;
        double crit = F >= 1 ? fx(b, "F.INV.RT(%.17g,%.17g,%.17g)", alpha, df1, df2) : fx(b, "F.INV(%.17g,%.17g,%.17g)", alpha, df1, df2);
        rtext(rp, r, 0, "F Critical one-tail"); rnum(rp, r, 1, crit); r++;
    } else {
        double t, df;
        rtext(rp, r, 0, "Variance"); rnum(rp, r, 1, v1); rnum(rp, r, 2, v2); r++;
        rtext(rp, r, 0, "Observations"); rnum(rp, r, 1, n1c); rnum(rp, r, 2, n2c); r++;
        if (!strcmp(tool, "ttestPaired")) {
            size_t n = NS_MIN(x.n, y.n);
            NumList d = {0};
            for (size_t i = 0; i < n; i++) nl_push(&d, x.v[i] - y.v[i]);
            double md, vd;
            mean_var(&d, &md, &vd);
            double sx = 0, sy = 0, sxy = 0, sxx = 0, syy = 0;
            for (size_t i = 0; i < n; i++) { sx += x.v[i]; sy += y.v[i]; }
            for (size_t i = 0; i < n; i++) {
                sxy += (x.v[i] - sx / n) * (y.v[i] - sy / n);
                sxx += (x.v[i] - sx / n) * (x.v[i] - sx / n);
                syy += (y.v[i] - sy / n) * (y.v[i] - sy / n);
            }
            rtext(rp, r, 0, "Pearson Correlation"); rnum(rp, r, 1, sxy / sqrt(sxx * syy)); r++;
            df = (double)n - 1;
            t = (md - hyp) / sqrt(vd / (double)n);
            nl_free(&d);
        } else if (!strcmp(tool, "ttestEqual")) {
            double pooled = ((n1c - 1) * v1 + (n2c - 1) * v2) / (n1c + n2c - 2);
            rtext(rp, r, 0, "Pooled Variance"); rnum(rp, r, 1, pooled); r++;
            df = n1c + n2c - 2;
            t = (m1 - m2 - hyp) / sqrt(pooled * (1 / n1c + 1 / n2c));
        } else {
            double a = v1 / n1c, c = v2 / n2c;
            df = round((a + c) * (a + c) / (a * a / (n1c - 1) + c * c / (n2c - 1)));
            t = (m1 - m2 - hyp) / sqrt(a + c);
        }
        rtext(rp, r, 0, "Hypothesized Mean Difference"); rnum(rp, r, 1, hyp); r++;
        rtext(rp, r, 0, "df"); rnum(rp, r, 1, df); r++;
        rtext(rp, r, 0, "t Stat"); rnum(rp, r, 1, t); r++;
        rtext(rp, r, 0, "P(T<=t) one-tail"); rnum(rp, r, 1, fx(b, "T.DIST.RT(%.17g,%.17g)", fabs(t), df)); r++;
        rtext(rp, r, 0, "t Critical one-tail"); rnum(rp, r, 1, fx(b, "T.INV(%.17g,%.17g)", 1 - alpha, df)); r++;
        rtext(rp, r, 0, "P(T<=t) two-tail"); rnum(rp, r, 1, fx(b, "T.DIST.2T(%.17g,%.17g)", fabs(t), df)); r++;
        rtext(rp, r, 0, "t Critical two-tail"); rnum(rp, r, 1, fx(b, "T.INV.2T(%.17g,%.17g)", alpha, df)); r++;
    }
    free(n1);
    free(n2);
    nl_free(&x);
    nl_free(&y);
    return 3;
}

static uint32_t tool_anova1(NsBook *b, const NsJson *spec, Report *rp, char *err, size_t errlen)
{
    NsArea in;
    if (!area_of(b, nj_get_str(spec, "input", ""), &in)) { snprintf(err, errlen, "enter an input range"); return 0; }
    Groups g;
    groups_of(b, in, nj_get_bool(spec, "byRows", false), nj_get_bool(spec, "labels", false), &g);
    double alpha = nj_get_num(spec, "alpha", 0.05);
    rtext(rp, 0, 0, "Anova: Single Factor");
    rstyle(rp, 0, 0, rp->bold);
    rtext(rp, 2, 0, "SUMMARY");
    static const char *const sh[] = {"Groups", "Count", "Sum", "Average", "Variance"};
    for (int i = 0; i < 5; i++) rheader(rp, 3, (uint32_t)i, sh[i]);
    double total_n = 0, total_s = 0, ssw = 0;
    double *means = ns_alloc(sizeof(double) * (size_t)(g.n + 1)), *counts = ns_alloc(sizeof(double) * (size_t)(g.n + 1));
    for (int k = 0; k < g.n; k++) {
        NumList l = {0};
        collect(b, &g.a[k], &l);
        double m, v, s = 0;
        mean_var(&l, &m, &v);
        for (size_t i = 0; i < l.n; i++) s += l.v[i];
        for (size_t i = 0; i < l.n; i++) ssw += (l.v[i] - m) * (l.v[i] - m);
        means[k] = m;
        counts[k] = (double)l.n;
        total_n += (double)l.n;
        total_s += s;
        uint32_t r = 4 + (uint32_t)k;
        rtext(rp, r, 0, g.label[k]);
        rnum(rp, r, 1, (double)l.n);
        rnum(rp, r, 2, s);
        rnum(rp, r, 3, m);
        rnum(rp, r, 4, v);
        nl_free(&l);
    }
    double gm = total_s / total_n, ssb = 0;
    for (int k = 0; k < g.n; k++) ssb += counts[k] * (means[k] - gm) * (means[k] - gm);
    double dfb = g.n - 1, dfw = total_n - g.n, F = (ssb / dfb) / (ssw / dfw);
    uint32_t r = 4 + (uint32_t)g.n + 2;
    rtext(rp, r++, 0, "ANOVA");
    static const char *const ah[] = {"Source of Variation", "SS", "df", "MS", "F", "P-value", "F crit"};
    for (int i = 0; i < 7; i++) rheader(rp, r, (uint32_t)i, ah[i]);
    r++;
    rtext(rp, r, 0, "Between Groups"); rnum(rp, r, 1, ssb); rnum(rp, r, 2, dfb); rnum(rp, r, 3, ssb / dfb); rnum(rp, r, 4, F);
    rnum(rp, r, 5, fx(b, "F.DIST.RT(%.17g,%.17g,%.17g)", F, dfb, dfw)); rnum(rp, r, 6, fx(b, "F.INV.RT(%.17g,%.17g,%.17g)", alpha, dfb, dfw)); r++;
    rtext(rp, r, 0, "Within Groups"); rnum(rp, r, 1, ssw); rnum(rp, r, 2, dfw); rnum(rp, r, 3, ssw / dfw); r++;
    r++;
    rtext(rp, r, 0, "Total"); rnum(rp, r, 1, ssb + ssw); rnum(rp, r, 2, total_n - 1);
    free(means);
    free(counts);
    groups_free(&g);
    return 7;
}

static uint32_t tool_anova2(NsBook *b, const NsJson *spec, Report *rp, char *err, size_t errlen)
{
    NsArea in;
    if (!area_of(b, nj_get_str(spec, "input", ""), &in)) { snprintf(err, errlen, "enter an input range"); return 0; }
    in = clip_area(b, in);
    bool labels = nj_get_bool(spec, "labels", false);
    double alpha = nj_get_num(spec, "alpha", 0.05);
    NsSheet *s = ns_book_sheet_by_id(b, in.sheet_id);
    uint32_t r0 = in.r1 + (labels ? 1 : 0), c0 = in.c1 + (labels ? 1 : 0);
    if (r0 > in.r2 || c0 > in.c2) { snprintf(err, errlen, "the input range is too small"); return 0; }
    uint32_t R = in.r2 - r0 + 1, C = in.c2 - c0 + 1;
    double *x = ns_alloc(sizeof(double) * R * C);
    for (uint32_t i = 0; i < R; i++)
        for (uint32_t j = 0; j < C; j++) {
            NsValue v = ns_sheet_value(s, r0 + i, c0 + j);
            if (v.t != NV_NUM) { free(x); snprintf(err, errlen, "the input range must contain only numbers"); return 0; }
            x[i * C + j] = v.n;
        }
    double gm = 0;
    for (uint32_t i = 0; i < R * C; i++) gm += x[i];
    gm /= (double)(R * C);
    rtext(rp, 0, 0, "Anova: Two-Factor Without Replication");
    rstyle(rp, 0, 0, rp->bold);
    static const char *const sh[] = {"SUMMARY", "Count", "Sum", "Average", "Variance"};
    for (int i = 0; i < 5; i++) rheader(rp, 2, (uint32_t)i, sh[i]);
    uint32_t r = 3;
    double ssr = 0, ssc = 0, sst = 0;
    for (uint32_t i = 0; i < R; i++, r++) {
        NumList l = {0};
        for (uint32_t j = 0; j < C; j++) nl_push(&l, x[i * C + j]);
        double m, v;
        mean_var(&l, &m, &v);
        ssr += C * (m - gm) * (m - gm);
        char *lab = labels ? ns_cell_display(b, s, r0 + i, in.c1, NULL) : NULL;
        char buf[32];
        snprintf(buf, sizeof buf, "Row %u", i + 1);
        rtext(rp, r, 0, lab ? lab : buf);
        free(lab);
        rnum(rp, r, 1, C); rnum(rp, r, 2, m * C); rnum(rp, r, 3, m); rnum(rp, r, 4, v);
        nl_free(&l);
    }
    r++;
    for (uint32_t j = 0; j < C; j++, r++) {
        NumList l = {0};
        for (uint32_t i = 0; i < R; i++) nl_push(&l, x[i * C + j]);
        double m, v;
        mean_var(&l, &m, &v);
        ssc += R * (m - gm) * (m - gm);
        char *lab = labels ? ns_cell_display(b, s, in.r1, c0 + j, NULL) : NULL;
        char buf[32];
        snprintf(buf, sizeof buf, "Column %u", j + 1);
        rtext(rp, r, 0, lab ? lab : buf);
        free(lab);
        rnum(rp, r, 1, R); rnum(rp, r, 2, m * R); rnum(rp, r, 3, m); rnum(rp, r, 4, v);
        nl_free(&l);
    }
    for (uint32_t i = 0; i < R * C; i++) sst += (x[i] - gm) * (x[i] - gm);
    double sse = sst - ssr - ssc, dfr = R - 1.0, dfc = C - 1.0, dfe = dfr * dfc;
    r += 2;
    rtext(rp, r++, 0, "ANOVA");
    static const char *const ah[] = {"Source of Variation", "SS", "df", "MS", "F", "P-value", "F crit"};
    for (int i = 0; i < 7; i++) rheader(rp, r, (uint32_t)i, ah[i]);
    r++;
    double Fr = (ssr / dfr) / (sse / dfe), Fc = (ssc / dfc) / (sse / dfe);
    rtext(rp, r, 0, "Rows"); rnum(rp, r, 1, ssr); rnum(rp, r, 2, dfr); rnum(rp, r, 3, ssr / dfr); rnum(rp, r, 4, Fr);
    rnum(rp, r, 5, fx(b, "F.DIST.RT(%.17g,%.17g,%.17g)", Fr, dfr, dfe)); rnum(rp, r, 6, fx(b, "F.INV.RT(%.17g,%.17g,%.17g)", alpha, dfr, dfe)); r++;
    rtext(rp, r, 0, "Columns"); rnum(rp, r, 1, ssc); rnum(rp, r, 2, dfc); rnum(rp, r, 3, ssc / dfc); rnum(rp, r, 4, Fc);
    rnum(rp, r, 5, fx(b, "F.DIST.RT(%.17g,%.17g,%.17g)", Fc, dfc, dfe)); rnum(rp, r, 6, fx(b, "F.INV.RT(%.17g,%.17g,%.17g)", alpha, dfc, dfe)); r++;
    rtext(rp, r, 0, "Error"); rnum(rp, r, 1, sse); rnum(rp, r, 2, dfe); rnum(rp, r, 3, sse / dfe); r++;
    r++;
    rtext(rp, r, 0, "Total"); rnum(rp, r, 1, sst); rnum(rp, r, 2, R * C - 1.0);
    free(x);
    return 7;
}

/* Moving average and exponential smoothing write live formulas. */
static uint32_t tool_smoothing(NsBook *b, const NsJson *spec, Report *rp, bool expo, char *err, size_t errlen)
{
    NsArea in;
    if (!area_of(b, nj_get_str(spec, "input", ""), &in)) { snprintf(err, errlen, "enter an input range"); return 0; }
    if (nj_get_bool(spec, "labels", false)) in.r1++;
    in = clip_area(b, in);
    uint32_t n = in.r2 - in.r1 + 1;
    NsSheet *s = ns_book_sheet_by_id(b, in.sheet_id);
    NsBuf f = {0};
    rheader(rp, 0, 0, expo ? "Smoothed" : "Moving Average");
    if (!expo) {
        int interval = (int)nj_get_int(spec, "interval", 3);
        if (interval < 2 || (uint32_t)interval > n) { snprintf(err, errlen, "the interval must be between 2 and the number of values"); return 0; }
        for (uint32_t i = 0; i < n; i++) {
            if (i + 1 < (uint32_t)interval) { rput(rp, i + 1, 0, nv_err(NE_NA)); continue; }
            NsArea a = {s->id, in.r1 + i + 1 - (uint32_t)interval, in.c1, in.r1 + i, in.c1};
            char *t = ref_text(b, &a);
            nsb_clear(&f);
            nsb_printf(&f, "AVERAGE(%s)", t);
            free(t);
            rformula(rp, i + 1, 0, nsb_cstr(&f));
        }
    } else {
        double damping = nj_get_num(spec, "damping", 0.3);
        if (damping < 0 || damping > 1) { snprintf(err, errlen, "the damping factor must be between 0 and 1"); return 0; }
        rput(rp, 1, 0, nv_err(NE_NA));
        for (uint32_t i = 1; i < n; i++) {
            NsArea prev = {s->id, in.r1 + i - 1, in.c1, in.r1 + i - 1, in.c1};
            char *t = ref_text(b, &prev);
            nsb_clear(&f);
            if (i == 1) nsb_printf(&f, "%s", t);
            else {
                char col[8];
                ns_col_name(rp->c0, col);
                nsb_printf(&f, "%.17g*%s+%.17g*%s%u", 1 - damping, t, damping, col, rp->r0 + i + 1);
            }
            free(t);
            rformula(rp, i + 1, 0, nsb_cstr(&f));
        }
    }
    nsb_free(&f);
    return 1;
}

static uint32_t tool_rank(NsBook *b, const NsJson *spec, Report *rp, char *err, size_t errlen)
{
    NsArea in;
    if (!area_of(b, nj_get_str(spec, "input", ""), &in)) { snprintf(err, errlen, "enter an input range"); return 0; }
    bool labels = nj_get_bool(spec, "labels", false);
    NsSheet *s = ns_book_sheet_by_id(b, in.sheet_id);
    char *name = labels ? ns_cell_display(b, s, in.r1, in.c1, NULL) : ns_strdup("Column1");
    if (labels) in.r1++;
    in = clip_area(b, in);
    typedef struct { double v; uint32_t pt; } PV;
    PV *pv = NULL;
    size_t n = 0, cap = 0;
    for (uint32_t r = in.r1; r <= in.r2; r++) {
        NsValue v = ns_sheet_value(s, r, in.c1);
        if (v.t != NV_NUM) continue;
        PV x = {v.n, r - in.r1 + 1};
        NS_PUSH(pv, n, cap, x);
    }
    for (size_t i = 1; i < n; i++)
        for (size_t j = i; j > 0 && pv[j].v > pv[j - 1].v; j--) { PV t = pv[j]; pv[j] = pv[j - 1]; pv[j - 1] = t; }
    rheader(rp, 0, 0, "Point");
    rheader(rp, 0, 1, name);
    rheader(rp, 0, 2, "Rank");
    rheader(rp, 0, 3, "Percent");
    NsStyle st;
    ns_style_default(&st);
    st.numfmt = ns_numfmt_intern(b, "0.00%");
    uint32_t pct = ns_style_intern(b, &st);
    for (size_t i = 0; i < n; i++) {
        size_t first = i;
        while (first > 0 && pv[first - 1].v == pv[i].v) first--;
        size_t below = 0;
        for (size_t k = 0; k < n; k++) if (pv[k].v < pv[i].v) below++;
        rnum(rp, (uint32_t)i + 1, 0, pv[i].pt);
        rnum(rp, (uint32_t)i + 1, 1, pv[i].v);
        rnum(rp, (uint32_t)i + 1, 2, (double)first + 1);
        rnum(rp, (uint32_t)i + 1, 3, n > 1 ? floor((double)below / (double)(n - 1) * 1000) / 1000 : 1);
        rstyle(rp, (uint32_t)i + 1, 3, pct);
    }
    free(pv);
    free(name);
    return 4;
}

static uint32_t tool_sampling(NsBook *b, const NsJson *spec, Report *rp, char *err, size_t errlen)
{
    NsArea in;
    if (!area_of(b, nj_get_str(spec, "input", ""), &in)) { snprintf(err, errlen, "enter an input range"); return 0; }
    if (nj_get_bool(spec, "labels", false)) in.r1++;
    in = clip_area(b, in);
    NumList l = {0};
    collect(b, &in, &l);
    if (!l.n) { snprintf(err, errlen, "the input range contains no numbers"); return 0; }
    bool periodic = !strcmp(nj_get_str(spec, "method", "random"), "periodic");
    long k = (long)nj_get_int(spec, periodic ? "period" : "count", periodic ? 2 : 10);
    if (k < 1) { snprintf(err, errlen, "the sample size must be at least 1"); nl_free(&l); return 0; }
    Rng rng = {(uint64_t)nj_get_int(spec, "seed", (long long)ns_random_u64())};
    uint32_t r = 0;
    if (periodic)
        for (size_t i = (size_t)k - 1; i < l.n; i += (size_t)k) rnum(rp, r++, 0, l.v[i]);
    else
        for (long i = 0; i < k; i++) rnum(rp, r++, 0, l.v[(size_t)(rng_unit(&rng) * (double)l.n)]);
    nl_free(&l);
    return 1;
}

static uint32_t tool_random(NsBook *b, const NsJson *spec, Report *rp, char *err, size_t errlen)
{
    long vars = (long)nj_get_int(spec, "variables", 1), count = (long)nj_get_int(spec, "count", 10);
    if (vars < 1 || count < 1 || vars > 1000 || count > 100000) { snprintf(err, errlen, "enter the number of variables and random numbers"); return 0; }
    const char *dist = nj_get_str(spec, "distribution", "uniform");
    double p1 = nj_get_num(spec, "p1", 0), p2 = nj_get_num(spec, "p2", 1);
    bool has_seed = nj_get(spec, "seed") != NULL;
    Rng rng = {has_seed ? (uint64_t)nj_get_int(spec, "seed", 1) : ns_random_u64()};
    NumList dv = {0}, dp = {0};
    if (!strcmp(dist, "discrete")) {
        NsArea a;
        if (!area_of(b, nj_get_str(spec, "values", ""), &a) || a.c2 != a.c1 + 1) {
            snprintf(err, errlen, "enter a two-column range of values and probabilities");
            return 0;
        }
        NsSheet *s = ns_book_sheet_by_id(b, a.sheet_id);
        double tot = 0;
        for (uint32_t r = a.r1; r <= a.r2; r++) {
            NsValue v = ns_sheet_value(s, r, a.c1), p = ns_sheet_value(s, r, a.c1 + 1);
            if (v.t != NV_NUM || p.t != NV_NUM) continue;
            nl_push(&dv, v.n);
            nl_push(&dp, p.n);
            tot += p.n;
        }
        if (fabs(tot - 1) > 1e-9) { snprintf(err, errlen, "the probabilities must add up to 1"); nl_free(&dv); nl_free(&dp); return 0; }
    }
    for (long r = 0; r < count; r++)
        for (long c = 0; c < vars; c++) {
            double x;
            if (!strcmp(dist, "normal")) x = p1 + p2 * rng_normal(&rng);
            else if (!strcmp(dist, "bernoulli")) x = rng_unit(&rng) < p1 ? 1 : 0;
            else if (!strcmp(dist, "binomial")) {
                x = 0;
                for (long t = 0; t < (long)p2; t++) if (rng_unit(&rng) < p1) x++;
            } else if (!strcmp(dist, "poisson")) {
                double L = exp(-p1), pr = 1;
                x = -1;
                do { x++; pr *= rng_unit(&rng); } while (pr > L && x < 1e6);
            } else if (!strcmp(dist, "discrete")) {
                double u = rng_unit(&rng), acc = 0;
                x = dv.n ? dv.v[dv.n - 1] : 0;
                for (size_t k = 0; k < dv.n; k++) { acc += dp.v[k]; if (u < acc) { x = dv.v[k]; break; } }
            } else x = p1 + (p2 - p1) * rng_unit(&rng);
            rnum(rp, (uint32_t)r, (uint32_t)c, x);
        }
    nl_free(&dv);
    nl_free(&dp);
    return (uint32_t)vars;
}

static bool parse_complex(const char *s, double *re, double *im)
{
    char *end;
    *re = *im = 0;
    if (!*s) return false;
    double a = strtod(s, &end);
    if (end == s) {
        if (*s == 'i' || *s == 'j') { *im = 1; return s[1] == 0; }
        if ((*s == '-' || *s == '+') && (s[1] == 'i' || s[1] == 'j')) { *im = *s == '-' ? -1 : 1; return s[2] == 0; }
        return false;
    }
    if (*end == 0) { *re = a; return true; }
    if ((*end == 'i' || *end == 'j') && end[1] == 0) { *im = a; return true; }
    *re = a;
    const char *p = end;
    if (*p != '+' && *p != '-') return false;
    char *e2;
    double bpart = strtod(p, &e2);
    if (e2 == p + 1 || e2 == p) { bpart = *p == '-' ? -1 : 1; e2 = (char *)p + 1; }
    if ((*e2 == 'i' || *e2 == 'j') && e2[1] == 0) { *im = bpart; return true; }
    return false;
}

static uint32_t tool_fourier(NsBook *b, const NsJson *spec, Report *rp, char *err, size_t errlen)
{
    NsArea in;
    if (!area_of(b, nj_get_str(spec, "input", ""), &in)) { snprintf(err, errlen, "enter an input range"); return 0; }
    if (nj_get_bool(spec, "labels", false)) in.r1++;
    in = clip_area(b, in);
    NsSheet *s = ns_book_sheet_by_id(b, in.sheet_id);
    size_t n = (size_t)(in.r2 - in.r1 + 1) * (in.c2 - in.c1 + 1);
    if (n < 2 || (n & (n - 1)) || n > 4096) { snprintf(err, errlen, "the input must have 2, 4, 8, ... up to 4096 values"); return 0; }
    double *re = ns_alloc(sizeof(double) * n), *im = ns_alloc(sizeof(double) * n);
    size_t k = 0;
    for (uint32_t r = in.r1; r <= in.r2; r++)
        for (uint32_t c = in.c1; c <= in.c2; c++, k++) {
            NsValue v = ns_sheet_value(s, r, c);
            if (v.t == NV_NUM) re[k] = v.n;
            else if (v.t == NV_STR && parse_complex(v.s->s, &re[k], &im[k])) {
            } else if (v.t != NV_BLANK) {
                snprintf(err, errlen, "the input contains a value that is not a number or complex number");
                free(re);
                free(im);
                return 0;
            }
        }
    bool inverse = nj_get_bool(spec, "inverse", false);
    /* Iterative radix-2 FFT. */
    for (size_t i = 1, j = 0; i < n; i++) {
        size_t bit = n >> 1;
        for (; j & bit; bit >>= 1) j ^= bit;
        j ^= bit;
        if (i < j) { double t = re[i]; re[i] = re[j]; re[j] = t; t = im[i]; im[i] = im[j]; im[j] = t; }
    }
    for (size_t len = 2; len <= n; len <<= 1) {
        double ang = 2 * M_PI / (double)len * (inverse ? 1 : -1);
        for (size_t i = 0; i < n; i += len)
            for (size_t j = 0; j < len / 2; j++) {
                double wr = cos(ang * (double)j), wi = sin(ang * (double)j);
                size_t u = i + j, v = i + j + len / 2;
                double xr = re[v] * wr - im[v] * wi, xi = re[v] * wi + im[v] * wr;
                re[v] = re[u] - xr;
                im[v] = im[u] - xi;
                re[u] += xr;
                im[u] += xi;
            }
    }
    for (size_t i = 0; i < n; i++) {
        if (inverse) { re[i] /= (double)n; im[i] /= (double)n; }
        char a[40], c[40], out[96];
        double rr = fabs(re[i]) < 1e-13 ? 0 : re[i], ii = fabs(im[i]) < 1e-13 ? 0 : im[i];
        ns_format_general(rr, 15, a, sizeof a);
        ns_format_general(fabs(ii), 15, c, sizeof c);
        if (ii == 0) snprintf(out, sizeof out, "%s", a);
        else if (rr == 0) snprintf(out, sizeof out, "%s%si", ii < 0 ? "-" : "", strcmp(c, "1") ? c : "");
        else snprintf(out, sizeof out, "%s%s%si", a, ii < 0 ? "-" : "+", strcmp(c, "1") ? c : "");
        rtext(rp, (uint32_t)i + 1, 0, out);
    }
    rheader(rp, 0, 0, inverse ? "Inverse Fourier" : "Fourier");
    free(re);
    free(im);
    return 1;
}

uint32_t ns_analysis_run(NsBook *b, const NsJson *spec, char *err, size_t errlen)
{
    const char *tool = nj_get_str(spec, "tool", "");
    static const struct { const char *id, *sheet; } names[] = {
        {"descriptive", "Descriptive Statistics"}, {"histogram", "Histogram"}, {"correlation", "Correlation"},
        {"covariance", "Covariance"}, {"regression", "Regression"}, {"ttestPaired", "t-Test Paired"},
        {"ttestEqual", "t-Test Equal Variances"}, {"ttestUnequal", "t-Test Unequal Variances"}, {"ztest", "z-Test"},
        {"ftest", "F-Test"}, {"anova1", "Anova Single Factor"}, {"anova2", "Anova Two-Factor"},
        {"movingAverage", "Moving Average"}, {"expSmoothing", "Exponential Smoothing"}, {"rank", "Rank and Percentile"},
        {"sampling", "Sampling"}, {"random", "Random Numbers"}, {"fourier", "Fourier Analysis"}};
    const char *sheet_name = NULL;
    for (size_t i = 0; i < sizeof names / sizeof names[0]; i++)
        if (!strcmp(names[i].id, tool)) sheet_name = names[i].sheet;
    if (!sheet_name) { snprintf(err, errlen, "unknown analysis tool \"%s\"", tool); return 0; }
    ns_recalc(b, true);
    /* Validate input before creating the output sheet. */
    const char *input = nj_get_str(spec, "input", NULL);
    NsArea probe;
    if (input && !area_of(b, input, &probe)) { snprintf(err, errlen, "the input range \"%s\" is not valid", input); return 0; }
    Report rp;
    if (!report_open(b, spec, sheet_name, &rp, err, errlen)) return 0;
    bool new_sheet = !*nj_get_str(spec, "output", "");
    uint32_t w;
    if (!strcmp(tool, "descriptive")) w = tool_descriptive(b, spec, &rp, err, errlen);
    else if (!strcmp(tool, "histogram")) w = tool_histogram(b, spec, &rp, err, errlen);
    else if (!strcmp(tool, "correlation")) w = tool_matrix(b, spec, &rp, false, err, errlen);
    else if (!strcmp(tool, "covariance")) w = tool_matrix(b, spec, &rp, true, err, errlen);
    else if (!strcmp(tool, "regression")) w = tool_regression(b, spec, &rp, err, errlen);
    else if (!strcmp(tool, "anova1")) w = tool_anova1(b, spec, &rp, err, errlen);
    else if (!strcmp(tool, "anova2")) w = tool_anova2(b, spec, &rp, err, errlen);
    else if (!strcmp(tool, "movingAverage")) w = tool_smoothing(b, spec, &rp, false, err, errlen);
    else if (!strcmp(tool, "expSmoothing")) w = tool_smoothing(b, spec, &rp, true, err, errlen);
    else if (!strcmp(tool, "rank")) w = tool_rank(b, spec, &rp, err, errlen);
    else if (!strcmp(tool, "sampling")) w = tool_sampling(b, spec, &rp, err, errlen);
    else if (!strcmp(tool, "random")) w = tool_random(b, spec, &rp, err, errlen);
    else if (!strcmp(tool, "fourier")) w = tool_fourier(b, spec, &rp, err, errlen);
    else w = tool_two_sample(b, spec, &rp, tool, err, errlen);
    if (!w) {
        if (new_sheet) ns_book_delete_sheet(b, rp.s->id);
        ns_arena_free(&rp.arena);
        return 0;
    }
    report_close(&rp, w);
    ns_recalc(b, true);
    return rp.s->id;
}

/* ===================================================================== */
/* Forecast sheet: additive Holt-Winters (level, trend, season)           */
/* ===================================================================== */

typedef struct {
    double alpha, beta, gamma;
    int    m;
    double sse;
    double level, trend;
    double *season;
} HW;

static double hw_fit(const double *y, size_t n, int m, double a, double bt, double g, double *level, double *trend, double *season, bool keep)
{
    double L = y[0], T = 0;
    if (m > 1 && n >= (size_t)(2 * m)) {
        double s1 = 0, s2 = 0;
        for (int i = 0; i < m; i++) { s1 += y[i]; s2 += y[m + i]; }
        L = s1 / m;
        T = (s2 - s1) / ((double)m * m);
    } else if (n > 1) {
        T = y[1] - y[0];
    }
    double *S = ns_alloc(sizeof(double) * (size_t)(m > 1 ? m : 1));
    if (m > 1)
        for (int i = 0; i < m; i++) S[i] = y[i] - L;
    double sse = 0;
    for (size_t t = 1; t < n; t++) {
        double s = m > 1 ? S[t % (size_t)m] : 0;
        double pred = L + T + s;
        double e = y[t] - pred;
        sse += e * e;
        double Lp = L;
        L = a * (y[t] - s) + (1 - a) * (L + T);
        T = bt * (L - Lp) + (1 - bt) * T;
        if (m > 1) S[t % (size_t)m] = g * (y[t] - L) + (1 - g) * s;
    }
    if (keep) {
        *level = L;
        *trend = T;
        if (m > 1) memcpy(season, S, sizeof(double) * (size_t)m);
    }
    free(S);
    return sse;
}

static int detect_season(const double *y, size_t n)
{
    if (n < 8) return 1;
    /* Detrend with a least-squares line, then pick the lag with the highest
     * autocorrelation that is a clear local peak. */
    double sx = 0, sy = 0, sxx = 0, sxy = 0;
    for (size_t i = 0; i < n; i++) { sx += (double)i; sy += y[i]; sxx += (double)i * (double)i; sxy += (double)i * y[i]; }
    double slope = ((double)n * sxy - sx * sy) / ((double)n * sxx - sx * sx), icpt = (sy - slope * sx) / (double)n;
    double *d = ns_alloc(sizeof(double) * n);
    double var = 0;
    for (size_t i = 0; i < n; i++) { d[i] = y[i] - (icpt + slope * (double)i); var += d[i] * d[i]; }
    int best = 1;
    double best_r = 0.3;
    double prev = 1;
    size_t maxlag = n / 2;
    double *ac = ns_alloc(sizeof(double) * (maxlag + 2));
    for (size_t lag = 1; lag <= maxlag; lag++) {
        double s = 0;
        for (size_t i = lag; i < n; i++) s += d[i] * d[i - lag];
        ac[lag] = var > 0 ? s / var : 0;
    }
    for (size_t lag = 2; lag < maxlag; lag++) {
        prev = ac[lag - 1];
        if (ac[lag] > best_r && ac[lag] >= prev && ac[lag] >= ac[lag + 1]) { best_r = ac[lag]; best = (int)lag; }
    }
    free(ac);
    free(d);
    return best;
}

uint32_t ns_forecast_sheet(NsBook *b, const NsJson *spec, char *err, size_t errlen)
{
    NsArea ta, va;
    if (!area_of(b, nj_get_str(spec, "timeline", ""), &ta) || !area_of(b, nj_get_str(spec, "values", ""), &va)) {
        snprintf(err, errlen, "select the timeline and values ranges");
        return 0;
    }
    ns_recalc(b, true);
    ta = clip_area(b, ta);
    va = clip_area(b, va);
    NsSheet *ts = ns_book_sheet_by_id(b, ta.sheet_id), *vs = ns_book_sheet_by_id(b, va.sheet_id);
    size_t n = ta.r2 - ta.r1 + 1;
    if (va.r2 - va.r1 + 1 != n || n < 3) { snprintf(err, errlen, "the timeline and values need the same number of rows (at least 3)"); return 0; }
    double *t = ns_alloc(sizeof(double) * n), *y = ns_alloc(sizeof(double) * n);
    size_t k = 0;
    bool header = ns_sheet_value(ts, ta.r1, ta.c1).t == NV_STR;
    char *tname = header ? ns_cell_display(b, ts, ta.r1, ta.c1, NULL) : ns_strdup("Timeline");
    char *vname = header ? ns_cell_display(b, vs, va.r1, va.c1, NULL) : ns_strdup("Values");
    for (size_t i = header ? 1 : 0; i < n; i++) {
        NsValue tv = ns_sheet_value(ts, ta.r1 + (uint32_t)i, ta.c1), yv = ns_sheet_value(vs, va.r1 + (uint32_t)i, va.c1);
        if (tv.t != NV_NUM) { snprintf(err, errlen, "the timeline must contain numbers or dates"); goto fail; }
        if (yv.t != NV_NUM) continue; /* missing points are skipped */
        t[k] = tv.n;
        y[k] = yv.n;
        k++;
    }
    n = k;
    if (n < 3) { snprintf(err, errlen, "at least 3 data points are needed"); goto fail; }
    for (size_t i = 1; i < n; i++)
        for (size_t j = i; j > 0 && t[j] < t[j - 1]; j--) {
            double z = t[j]; t[j] = t[j - 1]; t[j - 1] = z;
            z = y[j]; y[j] = y[j - 1]; y[j - 1] = z;
        }
    double step = t[1] - t[0];
    for (size_t i = 2; i < n; i++)
        if (fabs((t[i] - t[i - 1]) - step) > 1e-9 * fmax(1, fabs(step))) {
            snprintf(err, errlen, "the timeline needs a constant step between points");
            goto fail;
        }
    if (step <= 0) { snprintf(err, errlen, "the timeline values must be different"); goto fail; }
    {
        double end = nj_get_num(spec, "end", t[n - 1] + step * (double)(n / 3 + 1));
        long horizon = (long)floor((end - t[n - 1]) / step + 1e-9);
        if (horizon < 1) { snprintf(err, errlen, "the forecast end must be after the last timeline value"); goto fail; }
        if (horizon > 10000) horizon = 10000;
        int m = (int)nj_get_int(spec, "seasonality", 0);
        if (m <= 0) m = detect_season(y, n);
        if (m > 1 && (size_t)m * 2 > n) m = 1;
        double best = INFINITY, ba = 0.5, bb = 0.1, bg = 0.1;
        for (double a = 0.05; a < 1; a += 0.1)
            for (double bt = 0.0; bt < 1; bt += 0.1)
                for (double g = m > 1 ? 0.05 : 0; g < (m > 1 ? 1 : 0.01); g += 0.1) {
                    double sse = hw_fit(y, n, m, a, bt, g, NULL, NULL, NULL, false);
                    if (sse < best) { best = sse; ba = a; bb = bt; bg = g; }
                }
        /* Local refinement. */
        double da = 0.05, db = 0.05, dg = 0.05;
        for (int it = 0; it < 30; it++) {
            bool improved = false;
            double cand[6][3] = {{ba + da, bb, bg}, {ba - da, bb, bg}, {ba, bb + db, bg}, {ba, bb - db, bg}, {ba, bb, bg + dg}, {ba, bb, bg - dg}};
            for (int c = 0; c < 6; c++) {
                double a = cand[c][0], bt = cand[c][1], g = cand[c][2];
                if (a < 0.001 || a > 0.999 || bt < 0 || bt > 0.999 || g < 0 || g > 0.999) continue;
                double sse = hw_fit(y, n, m, a, bt, g, NULL, NULL, NULL, false);
                if (sse < best) { best = sse; ba = a; bb = bt; bg = g; improved = true; }
            }
            if (!improved) { da /= 2; db /= 2; dg /= 2; }
        }
        double L, T;
        double *S = ns_alloc(sizeof(double) * (size_t)(m > 1 ? m : 1));
        hw_fit(y, n, m, ba, bb, bg, &L, &T, S, true);
        double sigma = sqrt(best / (double)(n - 1));
        double ci = nj_get_num(spec, "confidence", 0.95);
        double z = fx(b, "NORM.S.INV(%.17g)", 0.5 + ci / 2);
        Report rp;
        NsJson *o = nj_obj();
        nj_set(o, "sheetName", nj_str("Forecast"));
        bool okr = report_open(b, o, "Forecast", &rp, err, errlen);
        nj_free(o);
        if (!okr) { free(S); goto fail; }
        rheader(&rp, 0, 0, tname);
        rheader(&rp, 0, 1, vname);
        char hdr[160];
        snprintf(hdr, sizeof hdr, "Forecast(%s)", vname);
        rheader(&rp, 0, 2, hdr);
        snprintf(hdr, sizeof hdr, "Lower Confidence Bound(%s)", vname);
        rheader(&rp, 0, 3, hdr);
        snprintf(hdr, sizeof hdr, "Upper Confidence Bound(%s)", vname);
        rheader(&rp, 0, 4, hdr);
        uint32_t tstyle = ns_cell_style(ts, ta.r1 + (header ? 1 : 0), ta.c1);
        uint32_t vstyle = ns_cell_style(vs, va.r1 + (header ? 1 : 0), va.c1);
        for (size_t i = 0; i < n; i++) {
            rnum(&rp, (uint32_t)i + 1, 0, t[i]);
            rnum(&rp, (uint32_t)i + 1, 1, y[i]);
            rstyle(&rp, (uint32_t)i + 1, 0, tstyle);
            rstyle(&rp, (uint32_t)i + 1, 1, vstyle);
        }
        /* The last actual point starts the forecast lines. */
        rnum(&rp, (uint32_t)n, 2, y[n - 1]);
        rnum(&rp, (uint32_t)n, 3, y[n - 1]);
        rnum(&rp, (uint32_t)n, 4, y[n - 1]);
        double var_acc = 0;
        for (long h = 1; h <= horizon; h++) {
            double s = m > 1 ? S[(n - 1 + (size_t)h) % (size_t)m] : 0;
            double f = L + (double)h * T + s;
            if (h > 1) {
                double cj = ba * (1 + bb * (double)(h - 1)) + (m > 1 && (h - 1) % m == 0 ? bg * (1 - ba) : 0);
                var_acc += cj * cj;
            }
            double se = sigma * sqrt(1 + var_acc);
            uint32_t r = (uint32_t)(n + (size_t)h);
            rnum(&rp, r, 0, t[n - 1] + step * (double)h);
            rstyle(&rp, r, 0, tstyle);
            rnum(&rp, r, 2, f);
            rnum(&rp, r, 3, f - z * se);
            rnum(&rp, r, 4, f + z * se);
            for (uint32_t c = 2; c <= 4; c++) rstyle(&rp, r, c, vstyle);
        }
        /* Statistics. */
        uint32_t sc = 6;
        rheader(&rp, 0, sc, "Statistic");
        rheader(&rp, 0, sc + 1, "Value");
        const char *sn[] = {"Alpha", "Beta", "Gamma", "Seasonality", "RMSE"};
        double sv[] = {ba, bb, m > 1 ? bg : 0, (double)m, sigma};
        for (int i = 0; i < 5; i++) {
            rtext(&rp, (uint32_t)i + 1, sc, sn[i]);
            rnum(&rp, (uint32_t)i + 1, sc + 1, sv[i]);
        }
        /* Line chart over the table. */
        NsJson *obj = nj_obj();
        nj_set(obj, "type", nj_str("chart"));
        nj_set(obj, "chartType", nj_str("line"));
        NsArea src = {rp.s->id, 0, 0, (uint32_t)(n + (size_t)horizon), 4};
        char *rt = ns_area_to_text(b, &src, true, true);
        nj_set(obj, "range", nj_str(rt));
        free(rt);
        nj_set(obj, "title", nj_str(vname));
        nj_set(obj, "anchorRef", nj_str("J2"));
        nj_set(obj, "w", nj_num(560));
        nj_set(obj, "h", nj_num(320));
        nj_push(nj_ensure_arr(rp.s->meta, "objects"), obj);
        report_close(&rp, 5);
        NsDim *d = ns_col_dim(rp.s, 2, true);
        if (d) d->size = 170;
        d = ns_col_dim(rp.s, 3, true);
        if (d) d->size = 230;
        d = ns_col_dim(rp.s, 4, true);
        if (d) d->size = 230;
        free(S);
        free(t);
        free(y);
        free(tname);
        free(vname);
        ns_recalc(b, true);
        return rp.s->id;
    }
fail:
    free(t);
    free(y);
    free(tname);
    free(vname);
    return 0;
}
