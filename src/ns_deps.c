/* Dependency index: for a changed area, which formulas read it.
 *
 * Every precedent area of every formula is an entry ("node") keyed by the
 * area itself, so formulas that read the same cell or range share a node and
 * each node lists its readers ("listeners"). Nodes live in a hash table keyed
 * by area.
 *
 *   - Single-cell areas are found by hashing each cell of the query (or, for
 *     a query larger than POINT_SCAN_LIMIT cells, by scanning the point
 *     nodes).
 *   - Multi-cell areas are also kept in an interval index ordered by
 *     (sheet, first row), with a segment tree of the largest last row over
 *     that order. A query visits only subtrees that can contain an area
 *     reaching its first row, so its cost grows with the number of areas it
 *     returns. New ranges wait in a short pending list until the next
 *     rebuild; removed ranges are tombstoned until then.
 *
 * Each formula records, per precedent, its node and its slot in the node's
 * listener array, so unregistering is O(1) per precedent (swap-remove),
 * even for a cell read by a million formulas. */
#include "ns_core.h"

#define POINT_SCAN_LIMIT 4096u

enum { NODE_FREE = 0, NODE_POINT, NODE_PENDING, NODE_SORTED, NODE_DEAD };

typedef struct {
    NsFormula *f;
    uint32_t   dep; /* index into f->deps */
} Listener;

typedef struct {
    NsArea   area;
    uint32_t n, cap; /* listeners; cap <= 1 means the single inline one */
    uint32_t slot;   /* position in sorted[] or pending[] */
    uint8_t  state;
    union {
        Listener  one;
        Listener *many;
    } l;
} Node;

struct NsDepIndex {
    Node     *nodes;
    uint32_t  nnodes, nodes_cap;
    uint32_t *freelist;
    size_t    nfree, free_cap;

    uint32_t *table; /* node index + 1; 0 = empty */
    uint32_t  table_cap, table_count;

    uint32_t *sorted; /* range nodes ordered by (sheet, r1) */
    uint32_t  nsorted;
    uint32_t *tree; /* max(r2 + 1) per subtree over sorted; 0 = none */
    uint32_t  tree_size;
    uint32_t  ndead;
    uint32_t *pending;
    size_t    npending, pending_cap;

    uint64_t examined;
};

typedef struct NsDepIndex Index;

static Listener *listeners(Node *n) { return n->cap <= 1 ? &n->l.one : n->l.many; }

static bool is_point(const NsArea *a) { return a->r1 == a->r2 && a->c1 == a->c2; }

static bool same_area(const NsArea *a, const NsArea *b)
{
    return a->sheet_id == b->sheet_id && a->r1 == b->r1 && a->c1 == b->c1 && a->r2 == b->r2 && a->c2 == b->c2;
}

static bool hit(const NsArea *a, const NsArea *b)
{
    return a->sheet_id == b->sheet_id && a->r1 <= b->r2 && b->r1 <= a->r2 && a->c1 <= b->c2 && b->c1 <= a->c2;
}

static uint64_t mix64(uint64_t x)
{
    x ^= x >> 30;
    x *= 0xbf58476d1ce4e5b9ull;
    x ^= x >> 27;
    x *= 0x94d049bb133111ebull;
    x ^= x >> 31;
    return x;
}

static uint32_t area_hash(const NsArea *a)
{
    uint64_t h = mix64(((uint64_t)a->sheet_id << 32) | a->r1);
    h = mix64(h ^ (((uint64_t)a->c1 << 32) | a->r2));
    h = mix64(h ^ a->c2);
    return (uint32_t)h;
}

static Index *index_of(NsBook *b)
{
    if (!b->deps) b->deps = ns_alloc(sizeof(Index));
    return b->deps;
}

/* ---- hash table (linear probing, backward-shift deletion) ---- */

static uint32_t table_find(const Index *x, const NsArea *a)
{
    if (!x->table_cap) return UINT32_MAX;
    uint32_t mask = x->table_cap - 1;
    for (uint32_t i = area_hash(a) & mask;; i = (i + 1) & mask) {
        uint32_t e = x->table[i];
        if (!e) return UINT32_MAX;
        if (same_area(&x->nodes[e - 1].area, a)) return e - 1;
    }
}

static void table_put(Index *x, uint32_t node)
{
    uint32_t mask = x->table_cap - 1;
    uint32_t i = area_hash(&x->nodes[node].area) & mask;
    while (x->table[i]) i = (i + 1) & mask;
    x->table[i] = node + 1;
    x->table_count++;
}

static void table_grow(Index *x)
{
    if ((uint64_t)(x->table_count + 1) * 2 <= x->table_cap) return;
    uint32_t *old = x->table, old_cap = x->table_cap;
    x->table_cap = old_cap ? old_cap * 2 : 1024;
    x->table = ns_alloc(sizeof(uint32_t) * x->table_cap);
    x->table_count = 0;
    for (uint32_t i = 0; i < old_cap; i++)
        if (old[i]) table_put(x, old[i] - 1);
    free(old);
}

static void table_remove(Index *x, uint32_t node)
{
    uint32_t mask = x->table_cap - 1;
    uint32_t i = area_hash(&x->nodes[node].area) & mask;
    while (x->table[i] != node + 1) i = (i + 1) & mask;
    for (uint32_t j = i;;) {
        j = (j + 1) & mask;
        uint32_t e = x->table[j];
        if (!e) break;
        uint32_t k = area_hash(&x->nodes[e - 1].area) & mask;
        /* Leave e where it is when its home slot lies cyclically in (i, j]. */
        bool stays = i <= j ? (i < k && k <= j) : (i < k || k <= j);
        if (stays) continue;
        x->table[i] = e;
        i = j;
    }
    x->table[i] = 0;
    x->table_count--;
}

/* ---- interval index over range nodes ---- */

static void tree_set(Index *x, uint32_t pos, uint32_t value)
{
    uint32_t i = x->tree_size + pos;
    x->tree[i] = value;
    for (i >>= 1; i; i >>= 1) x->tree[i] = NS_MAX(x->tree[2 * i], x->tree[2 * i + 1]);
}

typedef struct {
    uint32_t sheet, r1, node;
} SortKey;

static int cmp_key(const void *pa, const void *pb)
{
    const SortKey *a = pa, *b = pb;
    if (a->sheet != b->sheet) return a->sheet < b->sheet ? -1 : 1;
    if (a->r1 != b->r1) return a->r1 < b->r1 ? -1 : 1;
    return (a->node > b->node) - (a->node < b->node);
}

static void free_node(Index *x, uint32_t node)
{
    x->nodes[node].state = NODE_FREE;
    NS_PUSH(x->freelist, x->nfree, x->free_cap, node);
}

static void rebuild(Index *x)
{
    size_t n = 0;
    SortKey *keys = ns_alloc(sizeof(SortKey) * ((size_t)x->nsorted + x->npending + 1));
    for (uint32_t i = 0; i < x->nsorted; i++) {
        uint32_t node = x->sorted[i];
        Node *nd = &x->nodes[node];
        if (nd->state == NODE_DEAD) free_node(x, node);
        else keys[n++] = (SortKey){nd->area.sheet_id, nd->area.r1, node};
    }
    for (size_t i = 0; i < x->npending; i++) {
        uint32_t node = x->pending[i];
        Node *nd = &x->nodes[node];
        keys[n++] = (SortKey){nd->area.sheet_id, nd->area.r1, node};
    }
    qsort(keys, n, sizeof *keys, cmp_key);
    free(x->sorted);
    free(x->tree);
    x->sorted = ns_alloc(sizeof(uint32_t) * (n + 1));
    x->tree_size = 1;
    while (x->tree_size < n) x->tree_size *= 2;
    x->tree = ns_alloc(sizeof(uint32_t) * 2 * x->tree_size);
    for (size_t i = 0; i < n; i++) {
        uint32_t node = keys[i].node;
        x->sorted[i] = node;
        x->nodes[node].state = NODE_SORTED;
        x->nodes[node].slot = (uint32_t)i;
        x->tree[x->tree_size + i] = x->nodes[node].area.r2 + 1;
    }
    for (uint32_t i = x->tree_size - 1; i >= 1; i--) x->tree[i] = NS_MAX(x->tree[2 * i], x->tree[2 * i + 1]);
    x->nsorted = (uint32_t)n;
    x->npending = 0;
    x->ndead = 0;
    free(keys);
}

static bool needs_rebuild(const Index *x)
{
    return x->npending > 8 + x->nsorted / 8 || x->ndead > 8 + x->nsorted / 2;
}

/* ---- nodes ---- */

static uint32_t node_get(Index *x, const NsArea *a)
{
    uint32_t node = table_find(x, a);
    if (node != UINT32_MAX) return node;
    if (x->nfree) {
        node = x->freelist[--x->nfree];
    } else {
        if (x->nnodes == x->nodes_cap) {
            x->nodes_cap = x->nodes_cap ? x->nodes_cap * 2 : 1024;
            x->nodes = ns_realloc(x->nodes, sizeof(Node) * x->nodes_cap);
        }
        node = x->nnodes++;
    }
    Node *nd = &x->nodes[node];
    memset(nd, 0, sizeof *nd);
    nd->area = *a;
    if (is_point(a)) {
        nd->state = NODE_POINT;
    } else {
        nd->state = NODE_PENDING;
        nd->slot = (uint32_t)x->npending;
        NS_PUSH(x->pending, x->npending, x->pending_cap, node);
    }
    table_grow(x);
    table_put(x, node);
    return node;
}

static void node_release(Index *x, uint32_t node)
{
    Node *nd = &x->nodes[node];
    table_remove(x, node);
    if (nd->cap > 1) free(nd->l.many);
    nd->cap = 0;
    if (nd->state == NODE_PENDING) {
        uint32_t last = x->pending[--x->npending];
        if (last != node) {
            x->pending[nd->slot] = last;
            x->nodes[last].slot = nd->slot;
        }
        free_node(x, node);
    } else if (nd->state == NODE_SORTED) {
        nd->state = NODE_DEAD; /* its index is reused after the next rebuild */
        tree_set(x, nd->slot, 0);
        x->ndead++;
    } else {
        free_node(x, node);
    }
}

static uint32_t listener_add(Node *nd, NsFormula *f, uint32_t dep)
{
    if (nd->n == 0 && nd->cap <= 1) {
        nd->cap = 1;
        nd->l.one = (Listener){f, dep};
        return nd->n++;
    }
    if (nd->n == nd->cap) {
        uint32_t cap = nd->cap < 4 ? 4 : nd->cap * 2;
        Listener *m = ns_alloc(sizeof(Listener) * cap);
        memcpy(m, listeners(nd), sizeof(Listener) * nd->n);
        if (nd->cap > 1) free(nd->l.many);
        nd->l.many = m;
        nd->cap = cap;
    }
    nd->l.many[nd->n] = (Listener){f, dep};
    return nd->n++;
}

/* ---- public ---- */

void ns_deps_register(NsBook *b, NsFormula *f)
{
    if (!f->ndeps) return;
    Index *x = index_of(b);
    f->dep_reg = ns_alloc(sizeof(uint32_t) * 2 * f->ndeps);
    for (uint32_t d = 0; d < f->ndeps; d++) {
        NsArea a = f->deps[d];
        if (a.r1 > a.r2) { uint32_t t = a.r1; a.r1 = a.r2; a.r2 = t; }
        if (a.c1 > a.c2) { uint32_t t = a.c1; a.c1 = a.c2; a.c2 = t; }
        uint32_t node = node_get(x, &a);
        f->dep_reg[2 * d] = node;
        f->dep_reg[2 * d + 1] = listener_add(&x->nodes[node], f, d);
    }
}

void ns_deps_unregister(NsBook *b, NsFormula *f)
{
    Index *x = b->deps;
    if (x && f->dep_reg) {
        for (uint32_t d = 0; d < f->ndeps; d++) {
            uint32_t node = f->dep_reg[2 * d], pos = f->dep_reg[2 * d + 1];
            Node *nd = &x->nodes[node];
            Listener *ls = listeners(nd);
            uint32_t last = nd->n - 1;
            if (pos != last) {
                ls[pos] = ls[last];
                ls[pos].f->dep_reg[2 * ls[pos].dep + 1] = pos;
            }
            nd->n--;
            if (nd->n == 0) node_release(x, node);
        }
    }
    free(f->dep_reg);
    f->dep_reg = NULL;
}

typedef void (*Visit)(NsBook *, NsFormula *, void *);

static void report(Index *x, NsBook *b, Node *nd, Visit fn, void *ctx)
{
    /* The callback must not change the index; copy the count first anyway. */
    uint32_t n = nd->n;
    Listener *ls = listeners(nd);
    x->examined += n;
    for (uint32_t i = 0; i < n; i++) fn(b, ls[i].f, ctx);
}

/* Visits sorted[lo, hi) leaves under tree node t (covering [tl, tr)) whose
 * value is at least min_end. */
static void tree_visit(Index *x, NsBook *b, uint32_t t, uint32_t tl, uint32_t tr, uint32_t lo, uint32_t hi, uint32_t min_end,
                       const NsArea *q, Visit fn, void *ctx)
{
    if (tr <= lo || tl >= hi || x->tree[t] < min_end) return;
    if (tr - tl == 1) {
        Node *nd = &x->nodes[x->sorted[tl]];
        if (nd->state == NODE_SORTED && nd->area.c1 <= q->c2 && q->c1 <= nd->area.c2) report(x, b, nd, fn, ctx);
        return;
    }
    uint32_t mid = tl + (tr - tl) / 2;
    tree_visit(x, b, 2 * t, tl, mid, lo, hi, min_end, q, fn, ctx);
    tree_visit(x, b, 2 * t + 1, mid, tr, lo, hi, min_end, q, fn, ctx);
}

/* First position in sorted[] whose (sheet, r1) is greater than (sheet, r1)
 * given; r1 = UINT32_MAX selects the end of the sheet. */
static uint32_t upper(const Index *x, uint32_t sheet, uint32_t r1, bool or_equal)
{
    uint32_t lo = 0, hi = x->nsorted;
    while (lo < hi) {
        uint32_t mid = lo + (hi - lo) / 2;
        const NsArea *a = &x->nodes[x->sorted[mid]].area;
        bool before = a->sheet_id < sheet || (a->sheet_id == sheet && (or_equal ? a->r1 <= r1 : a->r1 < r1));
        if (before) lo = mid + 1;
        else hi = mid;
    }
    return lo;
}

void ns_deps_query(NsBook *b, const NsArea *area, Visit fn, void *ctx)
{
    Index *x = b->deps;
    if (!x) return;
    NsArea q = *area;
    if (q.r1 > q.r2) { uint32_t t = q.r1; q.r1 = q.r2; q.r2 = t; }
    if (q.c1 > q.c2) { uint32_t t = q.c1; q.c1 = q.c2; q.c2 = t; }

    /* Single-cell precedents. */
    uint64_t cells = (uint64_t)(q.r2 - q.r1 + 1) * (q.c2 - q.c1 + 1);
    if (cells <= POINT_SCAN_LIMIT) {
        for (uint32_t r = q.r1; r <= q.r2; r++)
            for (uint32_t c = q.c1; c <= q.c2; c++) {
                NsArea p = {q.sheet_id, r, c, r, c};
                uint32_t node = table_find(x, &p);
                if (node != UINT32_MAX) report(x, b, &x->nodes[node], fn, ctx);
            }
    } else {
        for (uint32_t i = 0; i < x->nnodes; i++) {
            Node *nd = &x->nodes[i];
            if (nd->state == NODE_POINT && hit(&nd->area, &q)) report(x, b, nd, fn, ctx);
        }
    }

    /* Range precedents. */
    if (needs_rebuild(x)) rebuild(x);
    for (size_t i = 0; i < x->npending; i++) {
        Node *nd = &x->nodes[x->pending[i]];
        if (hit(&nd->area, &q)) report(x, b, nd, fn, ctx);
    }
    if (x->nsorted) {
        uint32_t lo = upper(x, q.sheet_id, 0, false);
        uint32_t hi = upper(x, q.sheet_id, q.r2, true);
        if (lo < hi) tree_visit(x, b, 1, 0, x->tree_size, lo, hi, q.r1 + 1, &q, fn, ctx);
    }
}

/* Sort ranges registered since the last rebuild now, while a recalculation
 * is already paying for a pass over the book, rather than in the next edit. */
void ns_deps_settle(NsBook *b)
{
    if (b->deps && needs_rebuild(b->deps)) rebuild(b->deps);
}

uint64_t ns_deps_examined(const NsBook *b) { return b->deps ? b->deps->examined : 0; }

void ns_deps_free(NsBook *b)
{
    Index *x = b->deps;
    if (!x) return;
    for (uint32_t i = 0; i < x->nnodes; i++)
        if (x->nodes[i].state != NODE_FREE && x->nodes[i].cap > 1) free(x->nodes[i].l.many);
    free(x->nodes);
    free(x->freelist);
    free(x->table);
    free(x->sorted);
    free(x->tree);
    free(x->pending);
    free(x);
    b->deps = NULL;
}
