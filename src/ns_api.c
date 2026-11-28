/* Application state and the JSON command API used by the browser UI.
 * Every command takes a JSON object and returns one. Mutating commands
 * run inside a transaction: a snapshot is taken first, the change is
 * applied, and on failure the snapshot is restored. On success the
 * snapshot becomes the undo record. See docs/API.md. */
#ifndef _WIN32
#define _POSIX_C_SOURCE 200809L
#else
#define WIN32_LEAN_AND_MEAN
#endif
#include "ns_app.h"
#include "ns_fn.h"

#include <ctype.h>
#include <stdarg.h>

#ifdef _WIN32
#include <windows.h>
#else
#include <dirent.h>
#include <sys/stat.h>
#endif

#define UNDO_MAX_ENTRIES 100
#define UNDO_MAX_BYTES   (512u << 20)
#define CHANGES_MAX      5000
#define VERSIONS_MAX     20

enum { SC_NONE, SC_RECT, SC_SHEET, SC_BOOK };

struct NsUndo {
    char        label[64];
    int         kind;
    uint32_t    sheet;
    NsRect      rect;
    NsSnapshot *snap;
    size_t      bytes;
};

typedef struct Ctx {
    NsApp   *app;
    NsBook  *b;
    NsJson  *q;
    NsJson  *res;
    int      status;
    char     err[512];
    char     label[64]; /* undo label override */
    bool     no_undo;    /* handler made no change */
    bool     in_script;
} Ctx;

typedef bool (*Handler)(Ctx *c);

typedef struct {
    const char *name;
    Handler     fn;
    int         scope; /* SC_NONE for read-only commands */
    const char *label;
    const char *allow; /* protection option that permits it on a protected sheet, or NULL */
} Command;

/* ===================================================================== */
/* Helpers                                                                */
/* ===================================================================== */

static bool fail(Ctx *c, int status, const char *fmt, ...)
{
    va_list ap;
    va_start(ap, fmt);
    vsnprintf(c->err, sizeof c->err, fmt, ap);
    va_end(ap);
    c->status = status;
    return false;
}

static double now_s(void) { return ns_unix_time(); }

static NsSheet *active(NsBook *b) { return b->sheets[b->active < b->nsheets ? b->active : 0]; }

static NsSheet *req_sheet(Ctx *c)
{
    NsJson *j = nj_get(c->q, "sheet");
    if (!j || j->type == NJ_NULL) return active(c->b);
    NsSheet *s = ns_book_sheet_by_id(c->b, (uint32_t)nj_as_num(j, 0));
    if (!s) fail(c, 404, "the sheet does not exist");
    return s;
}

static uint32_t clamp_u(double v, uint32_t max)
{
    if (!(v >= 0)) return 0;
    if (v >= (double)max) return max - 1;
    return (uint32_t)v;
}

static bool rect_from(const NsJson *a, NsRect *r)
{
    if (!a || a->type != NJ_ARR || a->count != 4) return false;
    uint32_t r1 = clamp_u(nj_as_num(a->items[0], 0), NS_MAX_ROWS), c1 = clamp_u(nj_as_num(a->items[1], 0), NS_MAX_COLS);
    uint32_t r2 = clamp_u(nj_as_num(a->items[2], 0), NS_MAX_ROWS), c2 = clamp_u(nj_as_num(a->items[3], 0), NS_MAX_COLS);
    r->r1 = NS_MIN(r1, r2);
    r->r2 = NS_MAX(r1, r2);
    r->c1 = NS_MIN(c1, c2);
    r->c2 = NS_MAX(c1, c2);
    return true;
}

static bool req_rect(Ctx *c, const char *key, NsRect *r)
{
    if (!rect_from(nj_get(c->q, key), r)) return fail(c, 400, "\"%s\" must be [row1, col1, row2, col2]", key);
    return true;
}

static bool req_cell(Ctx *c, uint32_t *r, uint32_t *col)
{
    NsJson *jr = nj_get(c->q, "r"), *jc = nj_get(c->q, "c");
    if (!jr || !jc) return fail(c, 400, "\"r\" and \"c\" are required");
    *r = clamp_u(nj_as_num(jr, 0), NS_MAX_ROWS);
    *col = clamp_u(nj_as_num(jc, 0), NS_MAX_COLS);
    return true;
}

/* "ranges": [[r1,c1,r2,c2],...] or a single "rect". */
static size_t req_ranges(Ctx *c, NsRect **out)
{
    *out = NULL;
    NsJson *rs = nj_get(c->q, "ranges");
    size_t n = 0, cap = 0;
    if (rs && rs->type == NJ_ARR) {
        for (size_t i = 0; i < rs->count && i < 1000; i++) {
            NsRect r;
            if (rect_from(rs->items[i], &r)) NS_PUSH(*out, n, cap, r);
        }
    } else {
        NsRect r;
        if (rect_from(nj_get(c->q, "rect"), &r)) NS_PUSH(*out, n, cap, r);
    }
    if (!n) fail(c, 400, "no range given");
    return n;
}

static NsRect clip_used(NsSheet *s, NsRect r)
{
    int64_t mr, mc;
    ns_sheet_used(s, &mr, &mc);
    if ((int64_t)r.r2 > mr) r.r2 = (uint32_t)NS_MAX(mr, (int64_t)r.r1);
    if ((int64_t)r.c2 > mc) r.c2 = (uint32_t)NS_MAX(mc, (int64_t)r.c1);
    return r;
}

static NsJson *rect_json(NsRect r)
{
    NsJson *a = nj_arr();
    nj_push(a, nj_num(r.r1));
    nj_push(a, nj_num(r.c1));
    nj_push(a, nj_num(r.r2));
    nj_push(a, nj_num(r.c2));
    return a;
}

static char *a1(uint32_t r, uint32_t c)
{
    char col[8], *out = ns_alloc(24);
    ns_col_name(c, col);
    snprintf(out, 24, "%s%u", col, r + 1);
    return out;
}

static char *rect_a1(NsRect r)
{
    char *a = a1(r.r1, r.c1);
    if (r.r1 == r.r2 && r.c1 == r.c2) return a;
    char *z = a1(r.r2, r.c2), *out = ns_alloc(50);
    snprintf(out, 50, "%s:%s", a, z);
    free(a);
    free(z);
    return out;
}

static bool full_rows(NsRect r) { return r.c1 == 0 && r.c2 == NS_MAX_COLS - 1; }
static bool full_cols(NsRect r) { return r.r1 == 0 && r.r2 == NS_MAX_ROWS - 1; }

/* Finds the entry in a meta array whose "ref" is the given cell. */
static NsJson *meta_at(NsSheet *s, const char *key, uint32_t r, uint32_t c, size_t *index)
{
    NsJson *arr = nj_get(s->meta, key);
    char *ref = a1(r, c);
    NsJson *hit = NULL;
    for (size_t i = 0; arr && i < arr->count && !hit; i++)
        if (!ns_stricmp(nj_get_str(arr->items[i], "ref", ""), ref)) { hit = arr->items[i]; if (index) *index = i; }
    free(ref);
    return hit;
}

static void new_id(char *out, size_t cap)
{
    uint64_t x = ns_random_u64();
    snprintf(out, cap, "%016llx", (unsigned long long)x);
}

/* ===================================================================== */
/* Protection                                                             */
/* ===================================================================== */

static bool sheet_protected(NsSheet *s) { return nj_get_bool(nj_get(s->meta, "protection"), "enabled", false); }

/* OOXML semantics: an option set to 1 means the action is protected. */
static bool sheet_allows(NsSheet *s, const char *what)
{
    if (!sheet_protected(s)) return true;
    NsJson *opts = nj_get(nj_get(s->meta, "protection"), "options");
    bool def = strcmp(what, "selectLockedCells") && strcmp(what, "selectUnlockedCells");
    return nj_as_num(nj_get(opts, what), def ? 1 : 0) == 0;
}

static bool in_allow_range(Ctx *c, NsSheet *s, uint32_t r, uint32_t col)
{
    NsJson *ranges = nj_get(nj_get(s->meta, "protection"), "allowRanges");
    for (size_t i = 0; ranges && i < ranges->count; i++) {
        NsJson *ar = ranges->items[i];
        const char *ref = nj_get_str(ar, "ref", "");
        NsArea a;
        if (!ns_parse_area(c->b, s, ref, strlen(ref), &a)) continue;
        if (r < a.r1 || r > a.r2 || col < a.c1 || col > a.c2) continue;
        if (!nj_get(ar, "hashValue") || nj_get_bool(ar, "unlocked", false)) return true;
    }
    return false;
}

static bool check_cells_editable(Ctx *c, NsSheet *s, NsRect r)
{
    if (!sheet_protected(s)) return true;
    NsRect u = clip_used(s, r);
    /* Cells outside the used range take their row/column style. */
    uint32_t r2 = NS_MIN(r.r2, u.r2 + 1), c2 = NS_MIN(r.c2, u.c2 + 1);
    for (uint32_t row = r.r1; row <= r2; row++)
        for (uint32_t col = r.c1; col <= c2; col++)
            if (ns_style_get(c->b, ns_cell_style(s, row, col))->locked && !in_allow_range(c, s, row, col))
                return fail(c, 403, "the cell or chart is on a protected sheet; unprotect the sheet to change it");
    return true;
}

static bool book_structure_locked(NsBook *b) { return nj_get_bool(nj_get(b->meta, "protection"), "structure", false); }

/* ===================================================================== */
/* Undo                                                                   */
/* ===================================================================== */

static void undo_free(NsUndo *u)
{
    if (!u) return;
    ns_snapshot_free(u->snap);
    free(u);
}

static NsSnapshot *take(NsBook *b, int kind, uint32_t sheet, NsRect rect)
{
    NsSheet *s = ns_book_sheet_by_id(b, sheet);
    if (kind == SC_RECT && s) return ns_snapshot_rect(b, s, rect);
    if (kind == SC_SHEET && s) return ns_snapshot_sheet(b, s);
    return ns_snapshot_book(b);
}

static void stack_push(NsUndo ***st, size_t *n, size_t *cap, NsUndo *u) { NS_PUSH(*st, *n, *cap, u); }

static void trim_undo(NsApp *app)
{
    size_t total = 0;
    for (size_t i = 0; i < app->nundo; i++) total += app->undo[i]->bytes;
    for (size_t i = 0; i < app->nredo; i++) total += app->redo[i]->bytes;
    while (app->nundo && (app->nundo > UNDO_MAX_ENTRIES || total > UNDO_MAX_BYTES)) {
        total -= app->undo[0]->bytes;
        undo_free(app->undo[0]);
        memmove(app->undo, app->undo + 1, sizeof(NsUndo *) * (app->nundo - 1));
        app->nundo--;
    }
    app->undo_bytes = total;
}

static void clear_redo(NsApp *app)
{
    for (size_t i = 0; i < app->nredo; i++) undo_free(app->redo[i]);
    app->nredo = 0;
}

static void clear_undo(NsApp *app)
{
    for (size_t i = 0; i < app->nundo; i++) undo_free(app->undo[i]);
    app->nundo = 0;
    clear_redo(app);
    app->undo_bytes = 0;
}

static void after_restore(NsBook *b, int kind)
{
    if (kind != SC_RECT) ns_mark_all_dirty(b);
    ns_recalc(b, false);
}

/* Moves one record from `from` to `to`, swapping the stored state. */
static bool undo_step(NsApp *app, NsUndo ***from, size_t *nfrom, NsUndo ***to, size_t *nto, size_t *capto, char *label, size_t lcap)
{
    if (!*nfrom) return false;
    NsUndo *u = (*from)[--*nfrom];
    NsSnapshot *now = take(app->book, u->kind, u->sheet, u->rect);
    ns_snapshot_restore(app->book, u->snap);
    after_restore(app->book, u->kind);
    ns_snapshot_free(u->snap);
    u->snap = now;
    u->bytes = ns_snapshot_bytes(now);
    snprintf(label, lcap, "%s", u->label);
    stack_push(to, nto, capto, u);
    app->dirty = true;
    app->last_change = now_s();
    return true;
}

/* ===================================================================== */
/* Application lifecycle                                                  */
/* ===================================================================== */

NsApp *ns_app_new(void)
{
    NsApp *app = ns_alloc(sizeof *app);
    app->book = ns_book_new();
    app->title = ns_strdup("Book1");
    app->changes = nj_arr();
    app->recorded = nj_arr();
    app->ver_info = nj_arr();
    app->recent = nj_arr();
    snprintf(app->user, sizeof app->user, "%s", "User");
    /* The access token must be unguessable. Without operating system
     * randomness it stays empty: every API request is then refused and the
     * server does not start (see ns_main.c). */
    uint8_t rnd[32];
    if (ns_os_random_bytes(rnd, sizeof rnd)) ns_hex(rnd, sizeof rnd, app->token);
    else app->token[0] = '\0';
    app->last_save = now_s();
    app->save_version = app->book->version;
    return app;
}

static void free_versions(NsApp *app)
{
    for (size_t i = 0; i < app->nver; i++) free(app->ver_data[i]);
    free(app->ver_data);
    free(app->ver_len);
    app->ver_data = NULL;
    app->ver_len = NULL;
    app->nver = 0;
    nj_free(app->ver_info);
    app->ver_info = nj_arr();
}

void ns_app_free(NsApp *app)
{
    if (!app) return;
    clear_undo(app);
    free(app->undo);
    free(app->redo);
    ns_book_free(app->book);
    free(app->path);
    free(app->title);
    nj_free(app->changes);
    nj_free(app->recorded);
    free_versions(app);
    nj_free(app->ver_info);
    nj_free(app->recent);
    free(app->clients);
    free(app);
}

static const char *base_name(const char *path)
{
    const char *p = path, *last = path;
    for (; *p; p++)
        if (*p == '/' || *p == '\\') last = p + 1;
    return last;
}

static bool ends_with_ci(const char *s, const char *suffix)
{
    size_t a = strlen(s), b = strlen(suffix);
    return a >= b && ns_stricmp(s + a - b, suffix) == 0;
}

void ns_app_reset(NsApp *app, NsBook *book, const char *path, const char *title)
{
    clear_undo(app);
    ns_book_free(app->book);
    app->book = book;
    free(app->path);
    app->path = path ? ns_strdup(path) : NULL;
    free(app->title);
    if (title) app->title = ns_strdup(title);
    else if (path) {
        const char *bn = base_name(path);
        const char *dot = strrchr(bn, '.');
        app->title = ns_strndup(bn, dot ? (size_t)(dot - bn) : strlen(bn));
    } else app->title = ns_strdup("Book1");
    app->dirty = false;
    app->readonly = false;
    nj_free(app->changes);
    app->changes = nj_arr();
    free_versions(app);
    ns_recalc(book, true);
    app->save_version = book->version;
    app->last_save = now_s();
    if (path) {
        for (size_t i = 0; i < app->recent->count; i++)
            if (!strcmp(nj_as_str(app->recent->items[i], ""), path)) { nj_remove_at(app->recent, i); break; }
        nj_insert(app->recent, 0, nj_str(path));
        while (app->recent->count > 20) nj_remove_at(app->recent, app->recent->count - 1);
    }
}

static NsBook *load_book(const uint8_t *data, size_t len, const char *name, char *err, size_t errlen)
{
    if (len >= 4 && data[0] == 'P' && data[1] == 'K') return ns_xlsx_read(data, len, err, errlen);
    if (len >= 8 && data[0] == 0xD0 && data[1] == 0xCF) {
        snprintf(err, errlen, "this is a legacy binary .xls file; save it as .xlsx and open that");
        return NULL;
    }
    if (!ns_utf8_valid((const char *)data, len)) {
        snprintf(err, errlen, "the file is not a workbook or UTF-8 text");
        return NULL;
    }
    const char *text = (const char *)data;
    size_t off = 0;
    if (len >= 3 && data[0] == 0xEF && data[1] == 0xBB && data[2] == 0xBF) off = 3; /* BOM */
    char delim = ends_with_ci(name ? name : "", ".tsv") ? '\t' : ns_csv_detect(text + off, len - off);
    NsBook *b = ns_book_new();
    const char *bn = base_name(name ? name : "Sheet1");
    const char *dot = strrchr(bn, '.');
    char *sheet_name = ns_strndup(bn, dot ? (size_t)(dot - bn) : strlen(bn));
    char e2[100];
    if (*sheet_name && ns_sheet_name_valid(sheet_name, e2, sizeof e2)) ns_book_rename_sheet(b, b->sheets[0]->id, sheet_name, e2, sizeof e2);
    free(sheet_name);
    if (!ns_csv_import(b, b->sheets[0], text + off, len - off, delim, 0, 0, false, NULL, NULL, err, errlen)) {
        ns_book_free(b);
        return NULL;
    }
    return b;
}

bool ns_app_load_bytes(NsApp *app, const uint8_t *data, size_t len, const char *name, char *err, size_t errlen)
{
    NsBook *b = load_book(data, len, name, err, errlen);
    if (!b) return false;
    ns_app_reset(app, b, NULL, NULL);
    free(app->title);
    const char *bn = base_name(name && *name ? name : "Book1");
    const char *dot = strrchr(bn, '.');
    app->title = ns_strndup(bn, dot ? (size_t)(dot - bn) : strlen(bn));
    /* Downloaded files open read-only until editing is enabled. */
    app->readonly = true;
    return true;
}

bool ns_app_open_file(NsApp *app, const char *path, char *err, size_t errlen)
{
    size_t len;
    char *data = ns_read_file(path, &len);
    if (!data) { snprintf(err, errlen, "cannot read \"%s\"", path); return false; }
    NsBook *b = load_book((const uint8_t *)data, len, path, err, errlen);
    free(data);
    if (!b) return false;
    ns_app_reset(app, b, path, NULL);
    return true;
}

static bool serialize(NsApp *app, const char *path, NsBuf *out, char *err, size_t errlen)
{
    if (ends_with_ci(path, ".csv") || ends_with_ci(path, ".tsv") || ends_with_ci(path, ".txt")) {
        size_t len;
        char *csv = ns_csv_export(app->book, active(app->book), ends_with_ci(path, ".csv") ? ',' : '\t', &len);
        nsb_put(out, csv, len);
        free(csv);
        return true;
    }
    if (!ends_with_ci(path, ".xlsx")) { snprintf(err, errlen, "save as .xlsx, .csv, .tsv or .txt"); return false; }
    ns_recalc(app->book, true);
    return ns_xlsx_write(app->book, out, err, errlen);
}

static void remember_version(NsApp *app, const NsBuf *data, const char *label)
{
    if (app->nver == VERSIONS_MAX) {
        free(app->ver_data[0]);
        memmove(app->ver_data, app->ver_data + 1, sizeof(uint8_t *) * (app->nver - 1));
        memmove(app->ver_len, app->ver_len + 1, sizeof(size_t) * (app->nver - 1));
        nj_remove_at(app->ver_info, 0);
        app->nver--;
    }
    app->ver_data = ns_realloc(app->ver_data, sizeof(uint8_t *) * (app->nver + 1));
    app->ver_len = ns_realloc(app->ver_len, sizeof(size_t) * (app->nver + 1));
    app->ver_data[app->nver] = ns_alloc(data->len ? data->len : 1);
    memcpy(app->ver_data[app->nver], data->data, data->len);
    app->ver_len[app->nver] = data->len;
    app->nver++;
    NsJson *info = nj_obj();
    char ts[32];
    ns_iso_timestamp(ts);
    nj_set(info, "time", nj_str(ts));
    nj_set(info, "size", nj_num((double)data->len));
    nj_set(info, "label", nj_str(label));
    nj_set(info, "user", nj_str(app->user));
    nj_push(app->ver_info, info);
}

bool ns_app_save(NsApp *app, const char *path, char *err, size_t errlen)
{
    if (!path) path = app->path;
    if (!path) { snprintf(err, errlen, "choose where to save the workbook"); return false; }
    NsBuf out = {0};
    if (!serialize(app, path, &out, err, errlen)) { nsb_free(&out); return false; }
    if (!ns_write_file_atomic(path, out.data, out.len)) {
        snprintf(err, errlen, "cannot write \"%s\"", path);
        nsb_free(&out);
        return false;
    }
    if (ends_with_ci(path, ".xlsx")) {
        remember_version(app, &out, base_name(path));
        if (!app->path || strcmp(app->path, path)) {
            free(app->path);
            app->path = ns_strdup(path);
            free(app->title);
            const char *bn = base_name(path);
            const char *dot = strrchr(bn, '.');
            app->title = ns_strndup(bn, dot ? (size_t)(dot - bn) : strlen(bn));
        }
        app->dirty = false;
        app->save_version = app->book->version;
    }
    nsb_free(&out);
    app->last_save = now_s();
    return true;
}

void ns_app_tick(NsApp *app)
{
    double t = now_s();
    if (app->autosave && app->dirty && app->path && ends_with_ci(app->path, ".xlsx") && t - app->last_change > 2 && t - app->last_save > 10) {
        char err[256];
        if (!ns_app_save(app, NULL, err, sizeof err)) app->autosave = false;
    }
    for (size_t i = 0; i < app->nclients;) {
        if (t - app->clients[i].seen > 30) {
            app->clients[i] = app->clients[--app->nclients];
        } else i++;
    }
}

/* ===================================================================== */
/* Change log                                                             */
/* ===================================================================== */

static void log_change(Ctx *c, NsSheet *s, const char *range, const char *what, const char *old_text, const char *new_text)
{
    NsApp *app = c->app;
    NsJson *e = nj_obj();
    char ts[32];
    ns_iso_timestamp(ts);
    nj_set(e, "time", nj_str(ts));
    nj_set(e, "user", nj_str(app->user));
    if (s) {
        nj_set(e, "sheet", nj_num(s->id));
        nj_set(e, "sheetName", nj_str(s->name));
    }
    if (range) nj_set(e, "range", nj_str(range));
    nj_set(e, "action", nj_str(what));
    if (old_text) nj_set(e, "old", nj_str(old_text));
    if (new_text) nj_set(e, "new", nj_str(new_text));
    nj_push(app->changes, e);
    while (app->changes->count > CHANGES_MAX) nj_remove_at(app->changes, 0);
}

/* ===================================================================== */
/* Read commands                                                          */
/* ===================================================================== */

static NsJson *sanitize_protection(const NsJson *p)
{
    if (!p) return NULL;
    NsJson *o = nj_clone(p);
    static const char *const keys[] = {"hashValue", "saltValue", "spinCount", "algorithmName", "password", "workbookHashValue",
                                       "workbookSaltValue", "workbookSpinCount", "workbookAlgorithmName", "workbookPassword"};
    for (size_t i = 0; i < NS_COUNT(keys); i++) {
        if (nj_get(o, keys[i])) nj_set(o, "hasPassword", nj_bool(true));
        nj_remove_key(o, keys[i]);
    }
    NsJson *ar = nj_get(o, "allowRanges");
    for (size_t i = 0; ar && i < ar->count; i++) {
        for (size_t k = 0; k < NS_COUNT(keys); k++) {
            if (nj_get(ar->items[i], keys[k])) nj_set(ar->items[i], "hasPassword", nj_bool(true));
            nj_remove_key(ar->items[i], keys[k]);
        }
    }
    return o;
}

static bool h_state(Ctx *c)
{
    NsApp *app = c->app;
    NsBook *b = c->b;
    NsJson *r = c->res;
    nj_set(r, "title", nj_str(app->title));
    nj_set(r, "path", app->path ? nj_str(app->path) : nj_null());
    nj_set(r, "dirty", nj_bool(app->dirty));
    nj_set(r, "readonly", nj_bool(app->readonly));
    nj_set(r, "version", nj_num((double)b->version));
    nj_set(r, "active", nj_num(active(b)->id));
    NsJson *sheets = nj_arr();
    for (size_t i = 0; i < b->nsheets; i++) {
        NsSheet *s = b->sheets[i];
        NsJson *o = nj_obj();
        nj_set(o, "id", nj_num(s->id));
        nj_set(o, "name", nj_str(s->name));
        nj_set(o, "visibility", nj_num(s->visibility));
        nj_set(o, "kind", nj_str(s->kind == NS_SHEET_CHART ? "chart" : "work"));
        const char *tab = nj_get_str(nj_get(s->meta, "view"), "tabColor", NULL);
        if (tab) nj_set(o, "tabColor", nj_str(tab));
        nj_set(o, "protected", nj_bool(sheet_protected(s)));
        nj_push(sheets, o);
    }
    nj_set(r, "sheets", sheets);
    nj_set(r, "calcMode", nj_str(b->calc_mode == NS_CALC_MANUAL ? "manual" : b->calc_mode == NS_CALC_AUTO_NO_TABLES ? "autoNoTables" : "auto"));
    nj_set(r, "iterative", nj_bool(b->iterative));
    nj_set(r, "maxIter", nj_num(b->max_iter));
    nj_set(r, "maxChange", nj_num(b->max_change));
    NsJson *u = nj_arr(), *rd = nj_arr();
    for (size_t i = app->nundo; i-- > 0 && u->count < 20;) nj_push(u, nj_str(app->undo[i]->label));
    for (size_t i = app->nredo; i-- > 0 && rd->count < 20;) nj_push(rd, nj_str(app->redo[i]->label));
    nj_set(r, "undo", u);
    nj_set(r, "redo", rd);
    nj_set(r, "user", nj_str(app->user));
    nj_set(r, "autosave", nj_bool(app->autosave));
    nj_set(r, "recording", nj_bool(app->recording));
    nj_set(r, "bookProtected", nj_bool(book_structure_locked(b)));
    if (b->circular) {
        NsSheet *cs = ns_book_sheet_by_id(b, b->circ_sheet);
        if (cs) {
            NsJson *o = nj_obj();
            nj_set(o, "sheet", nj_num(cs->id));
            char *ref = a1(b->circ_row, b->circ_col);
            nj_set(o, "ref", nj_str(ref));
            nj_set(o, "sheetName", nj_str(cs->name));
            free(ref);
            nj_set(r, "circular", o);
        }
    }
    NsJson *props = nj_get(b->meta, "props");
    nj_set(r, "props", props ? nj_clone(props) : nj_obj());
    nj_set(r, "recent", nj_clone(app->recent));
    NsJson *theme = nj_get(b->meta, "theme");
    if (theme) nj_set(r, "theme", nj_clone(theme));
    return true;
}

static void put_style(NsJson *styles, NsBook *b, uint32_t id)
{
    char key[16];
    snprintf(key, sizeof key, "%u", id);
    if (nj_get(styles, key)) return;
    NsBuf t = {0};
    ns_style_to_json(b, ns_style_get(b, id), &t);
    char e2[64];
    NsJson *j = nj_parse(t.data, t.len, e2, sizeof e2);
    nsb_free(&t);
    nj_set(styles, key, j ? j : nj_obj());
}

static NsJson *dims_json(NsSheet *s, bool rows)
{
    NsJson *out = nj_arr();
    uint32_t n = rows ? s->nrowdim : s->ncoldim;
    NsDim *d = rows ? s->rowdim : s->coldim;
    for (uint32_t i = 0; i < n; i++) {
        if (!d[i].size && !d[i].hidden && !d[i].level && !d[i].filtered && !d[i].collapsed && !d[i].style) continue;
        NsJson *e = nj_arr();
        nj_push(e, nj_num(i));
        nj_push(e, nj_num(d[i].size));
        nj_push(e, nj_num(d[i].hidden || d[i].filtered ? 1 : 0));
        nj_push(e, nj_num(d[i].level));
        nj_push(e, nj_num(d[i].filtered));
        nj_push(e, nj_num(d[i].style));
        nj_push(out, e);
    }
    return out;
}

/* Sheet metadata for the client: everything except password hashes. */
static bool h_sheet(Ctx *c)
{
    NsSheet *s = req_sheet(c);
    if (!s) return false;
    NsJson *r = c->res;
    nj_set(r, "id", nj_num(s->id));
    nj_set(r, "name", nj_str(s->name));
    nj_set(r, "kind", nj_str(s->kind == NS_SHEET_CHART ? "chart" : "work"));
    nj_set(r, "defRowH", nj_num(s->def_row_h));
    nj_set(r, "defColW", nj_num(s->def_col_w));
    NsRect used;
    bool empty;
    ns_sheet_used_rect(s, &used, &empty);
    nj_set(r, "used", empty ? nj_null() : rect_json(used));
    nj_set(r, "rows", dims_json(s, true));
    nj_set(r, "cols", dims_json(s, false));
    NsJson *merges = nj_arr();
    for (size_t i = 0; i < s->nmerges; i++) nj_push(merges, rect_json(s->merges[i]));
    nj_set(r, "merges", merges);
    NsJson *meta = nj_obj();
    for (size_t i = 0; i < s->meta->count; i++) {
        if (!strcmp(s->meta->keys[i], "protection")) nj_set(meta, "protection", sanitize_protection(s->meta->items[i]));
        else nj_set(meta, s->meta->keys[i], nj_clone(s->meta->items[i]));
    }
    nj_set(r, "meta", meta);
    NsJson *styles = nj_obj();
    for (uint32_t i = 0; i < s->nrowdim; i++) if (s->rowdim[i].style) put_style(styles, c->b, s->rowdim[i].style);
    for (uint32_t i = 0; i < s->ncoldim; i++) if (s->coldim[i].style) put_style(styles, c->b, s->coldim[i].style);
    put_style(styles, c->b, 0);
    nj_set(r, "styles", styles);
    return true;
}

static void sparkline_data(NsBook *b, NsSheet *s, NsRect view, NsJson *out)
{
    NsJson *sp = nj_get(s->meta, "sparklines");
    for (size_t i = 0; sp && i < sp->count; i++) {
        NsJson *g = sp->items[i];
        const char *ref = nj_get_str(g, "ref", ""), *data = nj_get_str(g, "data", "");
        uint32_t r, col;
        NsArea a;
        if (!ns_parse_cell_ref(ref, strlen(ref), &r, &col)) continue;
        if (r < view.r1 || r > view.r2 || col < view.c1 || col > view.c2) continue;
        if (!ns_parse_area(b, s, data, strlen(data), &a)) continue;
        NsSheet *ds = ns_book_sheet_by_id(b, a.sheet_id);
        NsJson *vals = nj_arr();
        for (uint32_t rr = a.r1; rr <= a.r2 && vals->count < 1000; rr++)
            for (uint32_t cc = a.c1; cc <= a.c2 && vals->count < 1000; cc++) {
                NsValue v = ns_sheet_value(ds, rr, cc);
                nj_push(vals, v.t == NV_NUM ? nj_num(v.n) : nj_null());
            }
        NsJson *e = nj_obj();
        nj_set(e, "r", nj_num(r));
        nj_set(e, "c", nj_num(col));
        nj_set(e, "type", nj_str(nj_get_str(g, "type", "line")));
        nj_set(e, "color", nj_str(nj_get_str(g, "color", "#4472C4")));
        nj_set(e, "values", vals);
        if (nj_get(g, "markers")) nj_set(e, "markers", nj_clone(nj_get(g, "markers")));
        nj_push(out, e);
    }
}

/* Cells of a rectangle for rendering. */
static bool h_view(Ctx *c)
{
    NsSheet *s = req_sheet(c);
    if (!s) return false;
    NsRect r;
    if (!req_rect(c, "rect", &r)) return false;
    if ((uint64_t)(r.r2 - r.r1 + 1) * (r.c2 - r.c1 + 1) > 400000) return fail(c, 400, "the requested area is too large");
    NsBook *b = c->b;
    bool show_formulas = nj_get_bool(nj_get(s->meta, "view"), "showFormulas", false);
    bool show_zeros = nj_get_bool(nj_get(s->meta, "view"), "showZeros", true);
    NsJson *cells = nj_arr(), *styles = nj_obj();
    /* Constant and formula cells. */
    for (uint32_t row = r.r1; row <= r.r2 && row < s->nrows; row++) {
        NsRow *rw = &s->rows[row];
        for (uint32_t k = 0; k < rw->n; k++) {
            NsCell *cell = &rw->cells[k];
            if (cell->col < r.c1 || cell->col > r.c2) continue;
            NsValue v = ns_sheet_value(s, row, cell->col);
            NsJson *e = nj_obj();
            nj_set(e, "r", nj_num(row));
            nj_set(e, "c", nj_num(cell->col));
            uint32_t color = NS_NOCOLOR;
            char *disp;
            if (show_formulas && cell->f) disp = ns_cell_input(b, s, row, cell->col);
            else if (!show_zeros && v.t == NV_NUM && v.n == 0) disp = ns_strdup("");
            else disp = ns_cell_display(b, s, row, cell->col, &color);
            nj_set(e, "v", nj_str(disp));
            free(disp);
            nj_set(e, "k", nj_num(v.t == NV_NUM ? 1 : v.t == NV_STR ? 2 : v.t == NV_BOOL ? 3 : v.t == NV_ERR ? 4 : 0));
            if (cell->f) {
                nj_set(e, "f", nj_num(1));
                if (cell->f->flags & NS_F_SPILLED && (cell->f->spill_r > 1 || cell->f->spill_c > 1)) {
                    NsRect sp = {row, cell->col, row + cell->f->spill_r - 1, cell->col + cell->f->spill_c - 1};
                    nj_set(e, "spill", rect_json(sp));
                }
                if (cell->f->flags & NS_F_BLOCKED) nj_set(e, "blocked", nj_num(1));
            }
            if (color != NS_NOCOLOR) {
                char hex[8];
                snprintf(hex, sizeof hex, "#%06X", color & 0xFFFFFF);
                nj_set(e, "fc", nj_str(hex));
            }
            uint32_t st = ns_cell_style(s, row, cell->col);
            nj_set(e, "s", nj_num(st));
            put_style(styles, b, st);
            nj_push(cells, e);
        }
    }
    /* Spilled values occupy cells without a cell record. */
    for (size_t i = 0; i < s->nspills; i++) {
        NsFormula *f = s->spills[i];
        if (!(f->flags & NS_F_SPILLED)) continue;
        for (uint32_t dr = 0; dr < f->spill_r; dr++)
            for (uint32_t dc = 0; dc < f->spill_c; dc++) {
                if (!dr && !dc) continue;
                uint32_t row = f->row + dr, col = f->col + dc;
                if (row < r.r1 || row > r.r2 || col < r.c1 || col > r.c2) continue;
                NsValue v = ns_sheet_value(s, row, col);
                NsJson *e = nj_obj();
                nj_set(e, "r", nj_num(row));
                nj_set(e, "c", nj_num(col));
                uint32_t color = NS_NOCOLOR;
                char *disp = ns_cell_display(b, s, row, col, &color);
                nj_set(e, "v", nj_str(disp));
                free(disp);
                nj_set(e, "k", nj_num(v.t == NV_NUM ? 1 : v.t == NV_STR ? 2 : v.t == NV_BOOL ? 3 : v.t == NV_ERR ? 4 : 0));
                nj_set(e, "sp", nj_num(1));
                uint32_t st = ns_cell_style(s, row, col);
                nj_set(e, "s", nj_num(st));
                put_style(styles, b, st);
                if (color != NS_NOCOLOR) {
                    char hex[8];
                    snprintf(hex, sizeof hex, "#%06X", color & 0xFFFFFF);
                    nj_set(e, "fc", nj_str(hex));
                }
                nj_push(cells, e);
            }
    }
    /* Styled empty cells (fills and borders render without content). */
    nj_set(c->res, "cells", cells);
    nj_set(c->res, "styles", styles);
    nj_set(c->res, "cf", ns_cf_eval(b, s, r));
    NsJson *spark = nj_arr();
    sparkline_data(b, s, r, spark);
    nj_set(c->res, "sparklines", spark);
    nj_set(c->res, "version", nj_num((double)b->version));
    return true;
}

static NsJson *style_obj(NsBook *b, uint32_t id)
{
    NsBuf t = {0};
    ns_style_to_json(b, ns_style_get(b, id), &t);
    char e2[64];
    NsJson *j = nj_parse(t.data, t.len, e2, sizeof e2);
    nsb_free(&t);
    return j ? j : nj_obj();
}

static bool h_cell(Ctx *c)
{
    NsSheet *s = req_sheet(c);
    uint32_t r, col;
    if (!s || !req_cell(c, &r, &col)) return false;
    NsBook *b = c->b;
    NsJson *o = c->res;
    NsCell *cell = ns_cell_get(s, r, col);
    uint32_t st = ns_cell_style(s, r, col);
    const NsStyle *style = ns_style_get(b, st);
    char *in = ns_cell_input(b, s, r, col);
    /* Hidden formulas on a protected sheet are not revealed. */
    if (cell && cell->f && style->hidden && sheet_protected(s)) { free(in); in = ns_strdup(""); }
    nj_set(o, "input", nj_str(in));
    free(in);
    char *disp = ns_cell_display(b, s, r, col, NULL);
    nj_set(o, "display", nj_str(disp));
    free(disp);
    nj_set(o, "formula", nj_bool(cell && cell->f));
    nj_set(o, "style", style_obj(b, st));
    nj_set(o, "styleId", nj_num(st));
    NsValue v = ns_sheet_value(s, r, col);
    nj_set(o, "type", nj_str(v.t == NV_NUM ? "number" : v.t == NV_STR ? "text" : v.t == NV_BOOL ? "logical" : v.t == NV_ERR ? "error" : "blank"));
    if (v.t == NV_NUM) nj_set(o, "value", nj_num(v.n));
    NsFormula *owner = ns_spill_owner(s, r, col);
    if (owner && (owner->row != r || owner->col != col)) {
        char *ref = a1(owner->row, owner->col);
        nj_set(o, "spillOwner", nj_str(ref));
        free(ref);
        char *src = ns_cell_input(b, s, owner->row, owner->col);
        nj_set(o, "spillFormula", nj_str(src));
        free(src);
    }
    const NsRect *m = ns_merge_find(s, r, col);
    if (m) nj_set(o, "merge", rect_json(*m));
    const NsJson *dv = ns_validation_for(s, r, col);
    if (dv) {
        nj_set(o, "validation", nj_clone(dv));
        if (!strcmp(nj_get_str(dv, "type", ""), "list")) nj_set(o, "list", ns_validation_list(b, s, dv, r, col));
    }
    NsJson *note = meta_at(s, "notes", r, col, NULL);
    if (note) nj_set(o, "note", nj_clone(note));
    NsJson *cm = meta_at(s, "comments", r, col, NULL);
    if (cm) nj_set(o, "comment", nj_clone(cm));
    NsJson *link = meta_at(s, "links", r, col, NULL);
    if (link) nj_set(o, "link", nj_clone(link));
    nj_set(o, "locked", nj_bool(style->locked));
    nj_set(o, "editable", nj_bool(!sheet_protected(s) || !style->locked || in_allow_range(c, s, r, col)));
    return true;
}

static bool h_functions(Ctx *c)
{
    NsJson *arr = nj_arr();
    for (size_t i = 0; i < ns_func_count(); i++) {
        const NsFunc *f = ns_func_at(i);
        NsJson *o = nj_obj();
        nj_set(o, "name", nj_str(f->name));
        nj_set(o, "cat", nj_str(ns_category_name(f->cat)));
        nj_set(o, "args", nj_str(f->args ? f->args : ""));
        nj_set(o, "desc", nj_str(f->desc ? f->desc : ""));
        nj_push(arr, o);
    }
    nj_set(c->res, "functions", arr);
    return true;
}

static bool h_names(Ctx *c)
{
    NsBook *b = c->b;
    NsJson *arr = nj_arr();
    for (size_t i = 0; i < b->nnames; i++) {
        NsName *n = b->names[i];
        NsJson *o = nj_obj();
        nj_set(o, "name", nj_str(n->name));
        nj_set(o, "scope", nj_num(n->scope));
        NsSheet *ss = n->scope ? ns_book_sheet_by_id(b, n->scope) : NULL;
        nj_set(o, "scopeName", nj_str(ss ? ss->name : "Workbook"));
        nj_set(o, "formula", nj_str(n->formula));
        nj_set(o, "comment", nj_str(n->comment ? n->comment : ""));
        nj_set(o, "hidden", nj_bool(n->hidden));
        NsArena a = {0};
        bool ok;
        NsSheet *home = ss ? ss : active(b);
        NsValue v = ns_eval_text(b, home, 0, 0, n->formula, &a, &ok);
        char *d;
        if (v.t == NV_ARR) {
            char buf[64];
            snprintf(buf, sizeof buf, "{%u x %u}", v.a->rows, v.a->cols);
            d = ns_strdup(buf);
        } else d = ns_value_display(b, v, 0, NULL);
        nj_set(o, "value", nj_str(d));
        free(d);
        ns_arena_free(&a);
        nj_push(arr, o);
    }
    /* Tables are listed with names too. */
    for (size_t i = 0; i < b->nsheets; i++) {
        NsJson *tables = nj_get(b->sheets[i]->meta, "tables");
        for (size_t k = 0; tables && k < tables->count; k++) {
            NsJson *o = nj_obj();
            nj_set(o, "name", nj_str(nj_get_str(tables->items[k], "name", "")));
            nj_set(o, "table", nj_bool(true));
            NsBuf f = {0};
            ns_quote_sheet_name(&f, b->sheets[i]->name);
            nsb_printf(&f, "!%s", nj_get_str(tables->items[k], "ref", ""));
            nj_set(o, "formula", nj_str(nsb_cstr(&f)));
            nsb_free(&f);
            nj_set(o, "scopeName", nj_str("Workbook"));
            nj_push(arr, o);
        }
    }
    nj_set(c->res, "names", arr);
    return true;
}

static bool h_find(Ctx *c)
{
    NsSheet *s = req_sheet(c);
    if (!s) return false;
    NsFind f = {nj_get_str(c->q, "query", ""), nj_get_bool(c->q, "matchCase", false), nj_get_bool(c->q, "entire", false),
                !strcmp(nj_get_str(c->q, "lookIn", "values"), "formulas"), nj_get_bool(c->q, "byCols", false),
                !strcmp(nj_get_str(c->q, "within", "sheet"), "workbook")};
    nj_set(c->res, "matches", ns_find_all(c->b, s, &f, 5000));
    return true;
}

static bool h_audit(Ctx *c)
{
    NsSheet *s = req_sheet(c);
    if (!s) return false;
    const char *what = nj_get_str(c->q, "what", "precedents");
    if (!strcmp(what, "errors")) {
        nj_set(c->res, "items", ns_error_cells(c->b, nj_get_bool(c->q, "workbook", false) ? NULL : s, 1000));
        return true;
    }
    if (!strcmp(what, "invalid")) {
        nj_set(c->res, "items", ns_validation_invalid_cells(c->b, s));
        return true;
    }
    uint32_t r, col;
    if (!req_cell(c, &r, &col)) return false;
    if (!strcmp(what, "dependents")) nj_set(c->res, "items", ns_dependents(c->b, s, r, col));
    else if (!strcmp(what, "evaluate")) nj_set(c->res, "steps", ns_evaluate_steps(c->b, s, r, col));
    else nj_set(c->res, "items", ns_precedents(c->b, s, r, col));
    return true;
}

static bool h_filter_values(Ctx *c)
{
    NsSheet *s = req_sheet(c);
    if (!s) return false;
    NsJson *f = nj_get(s->meta, "filter");
    const char *ref = nj_get_str(f, "ref", nj_get_str(c->q, "ref", ""));
    NsArea a;
    if (!ns_parse_area(c->b, s, ref, strlen(ref), &a)) return fail(c, 400, "the sheet has no filter range");
    uint32_t col = clamp_u(nj_get_num(c->q, "c", a.c1), NS_MAX_COLS);
    NsRect r = {a.r1, a.c1, a.r2, a.c2};
    nj_set(c->res, "values", ns_filter_values(c->b, s, r, col));
    return true;
}

/* Status bar statistics for the selection. */
static bool h_stats(Ctx *c)
{
    NsSheet *s = req_sheet(c);
    if (!s) return false;
    NsRect *rs;
    size_t n = req_ranges(c, &rs);
    if (!n) return false;
    double sum = 0, cnt = 0, nums = 0, mn = INFINITY, mx = -INFINITY;
    for (size_t i = 0; i < n; i++) {
        NsRect r = clip_used(s, rs[i]);
        for (uint32_t row = r.r1; row <= r.r2; row++) {
            if (!ns_row_visible(s, row)) continue;
            for (uint32_t col = r.c1; col <= r.c2; col++) {
                NsValue v = ns_sheet_value(s, row, col);
                if (v.t == NV_BLANK) continue;
                cnt++;
                if (v.t == NV_NUM) {
                    nums++;
                    sum += v.n;
                    mn = fmin(mn, v.n);
                    mx = fmax(mx, v.n);
                }
            }
        }
    }
    free(rs);
    nj_set(c->res, "count", nj_num(cnt));
    nj_set(c->res, "numCount", nj_num(nums));
    nj_set(c->res, "sum", nj_num(sum));
    if (nums) {
        nj_set(c->res, "average", nj_num(sum / nums));
        nj_set(c->res, "min", nj_num(mn));
        nj_set(c->res, "max", nj_num(mx));
    }
    return true;
}

/* Chart series from a range: series by column when there are at least as
 * many rows as columns. A text first row/column holds names/categories. */
static void chart_from_area(NsBook *b, NsArea a, const char *by, NsJson *out, bool skip_totals)
{
    NsSheet *s = ns_book_sheet_by_id(b, a.sheet_id);
    NsRect r = clip_used(s, (NsRect){a.r1, a.c1, a.r2, a.c2});
    uint32_t h = r.r2 - r.r1 + 1, w = r.c2 - r.c1 + 1;
    bool cols = by && *by ? strcmp(by, "rows") != 0 : h >= w;
    NsValue tl = ns_sheet_value(s, r.r1, r.c1);
    bool head_row = false, head_col = false;
    for (uint32_t c = r.c1 + (w > 1 ? 1 : 0); c <= r.c2 && h > 1; c++) if (ns_sheet_value(s, r.r1, c).t == NV_STR) head_row = true;
    for (uint32_t rr = r.r1 + (h > 1 ? 1 : 0); rr <= r.r2 && w > 1; rr++) if (ns_sheet_value(s, rr, r.c1).t == NV_STR) head_col = true;
    if (tl.t == NV_BLANK && h > 1 && w > 1) head_row = head_col = true;
    if (tl.t == NV_STR && h > 1 && w > 1) {
        bool second_row_num = ns_sheet_value(s, r.r1 + 1, r.c1 + (w > 1 ? 1 : 0)).t == NV_NUM;
        if (second_row_num) head_row = true;
    }
    if (!cols) { bool t = head_row; head_row = head_col; head_col = t; }
    /* In "cols" orientation: categories down the first column, series across. */
    uint32_t n_items = cols ? h : w, n_series = cols ? w : h;
    uint32_t i0 = head_row ? 1 : 0, s0 = head_col ? 1 : 0;
    NsJson *cats = nj_arr(), *series = nj_arr();
    bool *skip = ns_alloc(n_items + 1);
    for (uint32_t i = i0; i < n_items; i++) {
        uint32_t rr = cols ? r.r1 + i : r.r1, cc = cols ? r.c1 : r.c1 + i;
        char *d = s0 ? ns_cell_display(b, s, rr, cc, NULL) : NULL;
        if (skip_totals && d && strstr(d, "Total")) { skip[i] = true; free(d); continue; }
        if (d) nj_push(cats, nj_str(d));
        else {
            char buf[16];
            snprintf(buf, sizeof buf, "%u", i - i0 + 1);
            nj_push(cats, nj_str(buf));
        }
        free(d);
    }
    for (uint32_t k = s0; k < n_series; k++) {
        NsJson *se = nj_obj(), *vals = nj_arr();
        uint32_t hr = cols ? r.r1 : r.r1 + k, hc = cols ? r.c1 + k : r.c1;
        char *name = i0 ? ns_cell_display(b, s, hr, hc, NULL) : NULL;
        if (skip_totals && name && strstr(name, "Total")) { free(name); nj_free(se); nj_free(vals); continue; }
        char buf[32];
        snprintf(buf, sizeof buf, "Series%u", k - s0 + 1);
        nj_set(se, "name", nj_str(name ? name : buf));
        free(name);
        for (uint32_t i = i0; i < n_items; i++) {
            if (skip[i]) continue;
            uint32_t rr = cols ? r.r1 + i : r.r1 + k, cc = cols ? r.c1 + k : r.c1 + i;
            NsValue v = ns_sheet_value(s, rr, cc);
            nj_push(vals, v.t == NV_NUM ? nj_num(v.n) : nj_null());
        }
        nj_set(se, "values", vals);
        /* Columns without any numbers (labels) are not series. */
        bool any = false;
        for (size_t q = 0; q < vals->count && !any; q++) if (vals->items[q]->type == NJ_NUM) any = true;
        if (any) nj_push(series, se);
        else nj_free(se);
    }
    free(skip);
    nj_set(out, "categories", cats);
    nj_set(out, "series", series);
    /* Number format of the first value cell, for axis labels. */
    uint32_t vr = cols ? r.r1 + i0 : r.r1 + s0, vc = cols ? r.c1 + s0 : r.c1 + i0;
    nj_set(out, "numFmt", nj_str(ns_numfmt_code(b, ns_style_get(b, ns_cell_style(s, NS_MIN(vr, r.r2), NS_MIN(vc, r.c2)))->numfmt)));
}

static NsJson *find_obj(NsSheet *s, const char *id, size_t *index)
{
    NsJson *objs = nj_get(s->meta, "objects");
    for (size_t i = 0; objs && i < objs->count; i++)
        if (!strcmp(nj_get_str(objs->items[i], "id", ""), id)) { if (index) *index = i; return objs->items[i]; }
    return NULL;
}

static NsJson *find_pivot(NsBook *b, const char *id, size_t *index)
{
    NsJson *pv = nj_get(b->meta, "pivots");
    for (size_t i = 0; pv && i < pv->count; i++)
        if (!strcmp(nj_get_str(pv->items[i], "id", ""), id) || !ns_stricmp(nj_get_str(pv->items[i], "name", ""), id)) {
            if (index) *index = i;
            return pv->items[i];
        }
    return NULL;
}

static bool h_chart_data(Ctx *c)
{
    NsSheet *s = req_sheet(c);
    if (!s) return false;
    const char *range = nj_get_str(c->q, "range", NULL);
    const char *by = nj_get_str(c->q, "by", NULL);
    const char *pivot = nj_get_str(c->q, "pivot", NULL);
    if (!range && !pivot) {
        NsJson *o = find_obj(s, nj_get_str(c->q, "id", ""), NULL);
        if (!o) return fail(c, 404, "chart not found");
        range = nj_get_str(o, "range", NULL);
        by = nj_get_str(o, "by", NULL);
        pivot = nj_get_str(o, "pivot", NULL);
    }
    NsArea a;
    bool totals = false;
    if (pivot) {
        NsJson *pv = find_pivot(c->b, pivot, NULL);
        NsJson *ext = nj_get(pv, "extent");
        if (!pv || !ext || ext->count != 4) return fail(c, 404, "the PivotTable for this chart does not exist");
        a.sheet_id = (uint32_t)nj_get_int(pv, "sheet", 0);
        a.r1 = (uint32_t)nj_as_num(ext->items[0], 0) + (uint32_t)(nj_get(pv, "pageFields") ? nj_get(pv, "pageFields")->count + 1 : 0);
        a.c1 = (uint32_t)nj_as_num(ext->items[1], 0);
        a.r2 = (uint32_t)nj_as_num(ext->items[2], 0);
        a.c2 = (uint32_t)nj_as_num(ext->items[3], 0);
        /* Skip the "Column Labels" title row when there are column fields. */
        if (nj_get(pv, "cols") && nj_get(pv, "cols")->count) a.r1++;
        totals = true;
    } else if (!range || !ns_parse_area(c->b, s, range, strlen(range), &a)) {
        return fail(c, 400, "the chart data range is not valid");
    }
    chart_from_area(c->b, a, by, c->res, totals);
    /* The raw cells too, for hierarchical and statistical chart types. */
    NsSheet *ds = ns_book_sheet_by_id(c->b, a.sheet_id);
    NsRect rr = clip_used(ds, (NsRect){a.r1, a.c1, a.r2, a.c2});
    if ((uint64_t)(rr.r2 - rr.r1 + 1) * (rr.c2 - rr.c1 + 1) <= 20000) {
        NsJson *m = nj_arr();
        for (uint32_t row = rr.r1; row <= rr.r2; row++) {
            NsJson *line = nj_arr();
            for (uint32_t col = rr.c1; col <= rr.c2; col++) {
                NsValue v = ns_sheet_value(ds, row, col);
                if (v.t == NV_NUM) nj_push(line, nj_num(v.n));
                else if (v.t == NV_BLANK) nj_push(line, nj_null());
                else {
                    char *d = ns_cell_display(c->b, ds, row, col, NULL);
                    nj_push(line, nj_str(d));
                    free(d);
                }
            }
            nj_push(m, line);
        }
        nj_set(c->res, "matrix", m);
    }
    return true;
}

static bool h_accessibility(Ctx *c)
{
    nj_set(c->res, "issues", ns_accessibility_check(c->b));
    return true;
}

static bool h_query_preview(Ctx *c)
{
    NsJson *q = nj_get(c->q, "query");
    if (!q) return fail(c, 400, "\"query\" is required");
    char err[512];
    NsJson *p = ns_query_preview(c->b, q, (size_t)NS_MAX(1, NS_MIN(1000, nj_get_int(c->q, "rows", 200))), err, sizeof err);
    if (!p) return fail(c, 400, "%s", err);
    nj_set(c->res, "preview", p);
    return true;
}

static bool h_changes(Ctx *c)
{
    nj_set(c->res, "changes", nj_clone(c->app->changes));
    return true;
}

static bool h_versions(Ctx *c)
{
    nj_set(c->res, "versions", nj_clone(c->app->ver_info));
    return true;
}

static bool h_stats_book(Ctx *c)
{
    NsBook *b = c->b;
    NsSheet *s = req_sheet(c);
    if (!s) return false;
    size_t cells = 0, formulas = 0, tables = 0, objects = 0, charts = 0, notes = 0, comments = 0, cells_s = 0, formulas_s = 0;
    for (size_t i = 0; i < b->nsheets; i++) {
        NsSheet *sh = b->sheets[i];
        for (uint32_t r = 0; r < sh->nrows; r++)
            for (uint32_t k = 0; k < sh->rows[r].n; k++) {
                NsCell *cell = &sh->rows[r].cells[k];
                if (!ns_cell_has_content(cell)) continue;
                cells++;
                if (sh == s) cells_s++;
                if (cell->f) { formulas++; if (sh == s) formulas_s++; }
            }
        NsJson *t = nj_get(sh->meta, "tables"), *o = nj_get(sh->meta, "objects"), *n = nj_get(sh->meta, "notes"), *cm = nj_get(sh->meta, "comments");
        tables += t ? t->count : 0;
        notes += n ? n->count : 0;
        comments += cm ? cm->count : 0;
        for (size_t k = 0; o && k < o->count; k++) {
            objects++;
            if (!strcmp(nj_get_str(o->items[k], "type", ""), "chart")) charts++;
        }
    }
    NsRect used;
    bool empty;
    ns_sheet_used_rect(s, &used, &empty);
    NsJson *r = c->res;
    if (!empty) {
        char *t = rect_a1(used);
        nj_set(r, "lastCell", nj_str(t));
        free(t);
    }
    nj_set(r, "sheetCells", nj_num((double)cells_s));
    nj_set(r, "sheetFormulas", nj_num((double)formulas_s));
    nj_set(r, "sheets", nj_num((double)b->nsheets));
    nj_set(r, "cells", nj_num((double)cells));
    nj_set(r, "formulas", nj_num((double)formulas));
    nj_set(r, "tables", nj_num((double)tables));
    nj_set(r, "objects", nj_num((double)objects));
    nj_set(r, "charts", nj_num((double)charts));
    nj_set(r, "notes", nj_num((double)notes));
    nj_set(r, "comments", nj_num((double)comments));
    nj_set(r, "names", nj_num((double)b->nnames));
    NsJson *pv = nj_get(b->meta, "pivots"), *qs = nj_get(b->meta, "queries");
    nj_set(r, "pivots", nj_num(pv ? (double)pv->count : 0));
    nj_set(r, "queries", nj_num(qs ? (double)qs->count : 0));
    return true;
}

/* Region of non-empty cells connected to (r, c), as Ctrl+A or Format as
 * Table find it. */
static NsRect current_region(NsSheet *s, uint32_t r, uint32_t c)
{
    NsRect reg = {r, c, r, c};
    for (int it = 0; it < 1000; it++) {
        bool grew = false;
        NsRect probe = {reg.r1 ? reg.r1 - 1 : 0, reg.c1 ? reg.c1 - 1 : 0, NS_MIN(reg.r2 + 1, NS_MAX_ROWS - 1), NS_MIN(reg.c2 + 1, NS_MAX_COLS - 1)};
        for (uint32_t col = probe.c1; col <= probe.c2; col++) {
            if (probe.r1 < reg.r1 && ns_sheet_value(s, probe.r1, col).t != NV_BLANK) { reg.r1 = probe.r1; grew = true; }
            if (probe.r2 > reg.r2 && ns_sheet_value(s, probe.r2, col).t != NV_BLANK) { reg.r2 = probe.r2; grew = true; }
        }
        for (uint32_t row = probe.r1; row <= probe.r2; row++) {
            if (probe.c1 < reg.c1 && ns_sheet_value(s, row, probe.c1).t != NV_BLANK) { reg.c1 = probe.c1; grew = true; }
            if (probe.c2 > reg.c2 && ns_sheet_value(s, row, probe.c2).t != NV_BLANK) { reg.c2 = probe.c2; grew = true; }
        }
        if (!grew) break;
    }
    return reg;
}

static bool h_region(Ctx *c)
{
    NsSheet *s = req_sheet(c);
    uint32_t r, col;
    if (!s || !req_cell(c, &r, &col)) return false;
    NsRect reg = current_region(s, r, col);
    nj_set(c->res, "rect", rect_json(reg));
    /* Does the first row look like headers (text over other values)? */
    bool header = reg.r2 > reg.r1;
    for (uint32_t cc = reg.c1; cc <= reg.c2 && header; cc++) if (ns_sheet_value(s, reg.r1, cc).t != NV_STR) header = false;
    nj_set(c->res, "header", nj_bool(header));
    return true;
}

/* Go To Special. */
static bool h_goto_special(Ctx *c)
{
    NsSheet *s = req_sheet(c);
    if (!s) return false;
    NsRect *rs;
    size_t n = req_ranges(c, &rs);
    if (!n) return false;
    const char *type = nj_get_str(c->q, "type", "constants");
    NsJson *out = nj_arr();
    if (!strcmp(type, "lastCell")) {
        NsRect u;
        bool empty;
        ns_sheet_used_rect(s, &u, &empty);
        NsRect lc = {u.r2, u.c2, u.r2, u.c2};
        nj_push(out, rect_json(empty ? (NsRect){0, 0, 0, 0} : lc));
    } else if (!strcmp(type, "currentRegion")) {
        nj_push(out, rect_json(current_region(s, rs[0].r1, rs[0].c1)));
    } else {
        NsRect area = rs[0];
        if (n == 1 && area.r1 == area.r2 && area.c1 == area.c2) {
            bool empty;
            ns_sheet_used_rect(s, &area, &empty);
            if (empty) { free(rs); nj_set(c->res, "ranges", out); return true; }
        }
        area = strcmp(type, "blanks") ? clip_used(s, area) : area;
        NsRect u;
        bool empty;
        ns_sheet_used_rect(s, &u, &empty);
        if (!strcmp(type, "blanks")) { area.r2 = NS_MIN(area.r2, u.r2); area.c2 = NS_MIN(area.c2, u.c2); }
        for (uint32_t r = area.r1; r <= area.r2 && out->count < 20000; r++)
            for (uint32_t col = area.c1; col <= area.c2 && out->count < 20000; col++) {
                NsCell *cell = ns_cell_get(s, r, col);
                bool hit = false;
                if (!strcmp(type, "blanks")) hit = ns_sheet_value(s, r, col).t == NV_BLANK;
                else if (!strcmp(type, "constants")) hit = cell && !cell->f && cell->v.t != NV_BLANK;
                else if (!strcmp(type, "formulas")) hit = cell && cell->f;
                else if (!strcmp(type, "errors")) hit = cell && cell->f && ns_sheet_value(s, r, col).t == NV_ERR;
                else if (!strcmp(type, "notes")) hit = meta_at(s, "notes", r, col, NULL) || meta_at(s, "comments", r, col, NULL);
                else if (!strcmp(type, "validation")) hit = ns_validation_for(s, r, col) != NULL;
                else if (!strcmp(type, "visible")) hit = ns_row_visible(s, r) && ns_col_visible(s, col) && cell;
                if (hit) nj_push(out, rect_json((NsRect){r, col, r, col}));
            }
        if (!strcmp(type, "cf")) {
            NsJson *cf = nj_get(s->meta, "cf");
            for (size_t i = 0; cf && i < cf->count; i++) {
                const char *sq = nj_get_str(cf->items[i], "sqref", "");
                NsArea a;
                if (ns_parse_area(c->b, s, sq, strcspn(sq, " "), &a)) nj_push(out, rect_json((NsRect){a.r1, a.c1, a.r2, a.c2}));
            }
        }
    }
    free(rs);
    nj_set(c->res, "ranges", out);
    return true;
}

/* Print layout: splits the print area into pages. */
static bool h_print_layout(Ctx *c)
{
    NsSheet *s = req_sheet(c);
    if (!s) return false;
    NsJson *pr = nj_get(s->meta, "print");
    NsRect area;
    bool empty;
    const char *pa = nj_get_str(pr, "area", "");
    NsArea a;
    if (*pa && ns_parse_area(c->b, s, pa, strlen(pa), &a)) area = (NsRect){a.r1, a.c1, a.r2, a.c2}, empty = false;
    else ns_sheet_used_rect(s, &area, &empty);
    if (empty) { nj_set(c->res, "pages", nj_arr()); return true; }
    /* Paper sizes in inches (portrait). */
    int paper = (int)nj_get_int(pr, "paper", 1);
    double pw = 8.5, ph = 11;
    if (paper == 9) { pw = 8.27; ph = 11.69; }
    else if (paper == 5) { pw = 8.5; ph = 14; }
    else if (paper == 8) { pw = 11.69; ph = 16.54; }
    else if (paper == 11) { pw = 5.83; ph = 8.27; }
    if (!strcmp(nj_get_str(pr, "orientation", "portrait"), "landscape")) { double t = pw; pw = ph; ph = t; }
    NsJson *mg = nj_get(pr, "margins");
    double ml = nj_get_num(mg, "left", 0.7), mr = nj_get_num(mg, "right", 0.7), mt = nj_get_num(mg, "top", 0.75), mb = nj_get_num(mg, "bottom", 0.75);
    double avail_w = (pw - ml - mr) * 96, avail_h = (ph - mt - mb) * 96;
    double total_w = 0, total_h = 0;
    for (uint32_t col = area.c1; col <= area.c2; col++) total_w += ns_col_width(s, col);
    for (uint32_t r = area.r1; r <= area.r2; r++) total_h += ns_row_height(s, r);
    double scale = nj_get_num(pr, "scale", 100) / 100.0;
    long fw = (long)nj_get_int(pr, "fitWidth", 0), fh = (long)nj_get_int(pr, "fitHeight", 0);
    if (fw > 0 || fh > 0) {
        double sw = fw > 0 ? avail_w * (double)fw / total_w : 1e9, sh = fh > 0 ? avail_h * (double)fh / total_h : 1e9;
        scale = fmin(1, fmin(sw, sh));
    }
    if (scale < 0.1) scale = 0.1;
    NsJson *br = nj_get(pr, "breaks");
    NsJson *rb = nj_get(br, "rows"), *cb = nj_get(br, "cols");
    /* Column bands. */
    uint32_t *cstart = NULL, *rstart = NULL;
    size_t nc = 0, ccap = 0, nr = 0, rcap = 0;
    double acc = 0;
    NS_PUSH(cstart, nc, ccap, area.c1);
    for (uint32_t col = area.c1; col <= area.c2; col++) {
        double w = ns_col_width(s, col) * scale;
        bool manual = false;
        for (size_t k = 0; cb && k < cb->count; k++) if ((uint32_t)nj_as_num(cb->items[k], -1) == col && col != area.c1) manual = true;
        if ((acc + w > avail_w && acc > 0) || manual) { NS_PUSH(cstart, nc, ccap, col); acc = 0; }
        acc += w;
    }
    acc = 0;
    NS_PUSH(rstart, nr, rcap, area.r1);
    for (uint32_t r = area.r1; r <= area.r2; r++) {
        double h = ns_row_height(s, r) * scale;
        bool manual = false;
        for (size_t k = 0; rb && k < rb->count; k++) if ((uint32_t)nj_as_num(rb->items[k], -1) == r && r != area.r1) manual = true;
        if ((acc + h > avail_h && acc > 0) || manual) { NS_PUSH(rstart, nr, rcap, r); acc = 0; }
        acc += h;
    }
    NsJson *pages = nj_arr();
    bool over_then_down = !strcmp(nj_get_str(pr, "order", "downThenOver"), "overThenDown");
    for (size_t i = 0; i < (over_then_down ? nr : nc); i++)
        for (size_t k = 0; k < (over_then_down ? nc : nr); k++) {
            size_t ci = over_then_down ? k : i, ri = over_then_down ? i : k;
            NsRect p = {rstart[ri], cstart[ci], ri + 1 < nr ? rstart[ri + 1] - 1 : area.r2, ci + 1 < nc ? cstart[ci + 1] - 1 : area.c2};
            nj_push(pages, rect_json(p));
        }
    free(cstart);
    free(rstart);
    nj_set(c->res, "pages", pages);
    nj_set(c->res, "scale", nj_num(scale));
    nj_set(c->res, "pageW", nj_num(pw * 96));
    nj_set(c->res, "pageH", nj_num(ph * 96));
    NsJson *m = nj_obj();
    nj_set(m, "left", nj_num(ml * 96));
    nj_set(m, "right", nj_num(mr * 96));
    nj_set(m, "top", nj_num(mt * 96));
    nj_set(m, "bottom", nj_num(mb * 96));
    nj_set(c->res, "margins", m);
    nj_set(c->res, "area", rect_json(area));
    return true;
}

static bool h_list_dir(Ctx *c)
{
    const char *path = nj_get_str(c->q, "path", "");
    char buf[4096];
    if (!*path) {
        char *home = ns_getenv("HOME");
#ifdef _WIN32
        if (!home) home = ns_getenv("USERPROFILE");
#endif
        snprintf(buf, sizeof buf, "%s", home ? home : ".");
        free(home);
    } else {
        snprintf(buf, sizeof buf, "%s", path);
    }
    NsJson *entries = nj_arr();
#ifdef _WIN32
    char pat[4200];
    snprintf(pat, sizeof pat, "%s\\*", buf);
    wchar_t *wpat = ns_to_wide(pat);
    WIN32_FIND_DATAW fd;
    HANDLE h = wpat ? FindFirstFileW(wpat, &fd) : INVALID_HANDLE_VALUE;
    free(wpat);
    if (h == INVALID_HANDLE_VALUE) { nj_free(entries); return fail(c, 404, "cannot open the folder \"%s\"", buf); }
    do {
        char *nm = ns_from_wide(fd.cFileName);
        if (!nm) continue;
        bool dir = (fd.dwFileAttributes & FILE_ATTRIBUTE_DIRECTORY) != 0;
        bool hidden = (fd.dwFileAttributes & (FILE_ATTRIBUTE_HIDDEN | FILE_ATTRIBUTE_SYSTEM)) != 0;
        bool want = !hidden && nm[0] != '.' && (dir || ends_with_ci(nm, ".xlsx") || ends_with_ci(nm, ".csv") || ends_with_ci(nm, ".tsv") || ends_with_ci(nm, ".txt"));
        if (want) {
            NsJson *e = nj_obj();
            nj_set(e, "name", nj_str(nm));
            nj_set(e, "dir", nj_bool(dir));
            if (!dir) nj_set(e, "size", nj_num((double)(((uint64_t)fd.nFileSizeHigh << 32) | fd.nFileSizeLow)));
            nj_push(entries, e);
        }
        free(nm);
    } while (FindNextFileW(h, &fd) && entries->count < 5000);
    FindClose(h);
    nj_set(c->res, "sep", nj_str("\\"));
#else
    DIR *d = opendir(buf);
    if (!d) { nj_free(entries); return fail(c, 404, "cannot open the folder \"%s\"", buf); }
    struct dirent *de;
    while ((de = readdir(d)) && entries->count < 5000) {
        const char *nm = de->d_name;
        if (nm[0] == '.') continue;
        char full[8192];
        snprintf(full, sizeof full, "%s/%s", buf, nm);
        struct stat st;
        if (stat(full, &st) != 0) continue;
        bool dir = S_ISDIR(st.st_mode);
        if (!dir && !ends_with_ci(nm, ".xlsx") && !ends_with_ci(nm, ".csv") && !ends_with_ci(nm, ".tsv") && !ends_with_ci(nm, ".txt")) continue;
        NsJson *e = nj_obj();
        nj_set(e, "name", nj_str(nm));
        nj_set(e, "dir", nj_bool(dir));
        if (!dir) nj_set(e, "size", nj_num((double)st.st_size));
        nj_push(entries, e);
    }
    closedir(d);
    nj_set(c->res, "sep", nj_str("/"));
#endif
    /* Folders first, then by name. */
    for (size_t i = 1; i < entries->count; i++)
        for (size_t j = i; j > 0; j--) {
            NsJson *x = entries->items[j - 1], *y = entries->items[j];
            bool dx = nj_get_bool(x, "dir", false), dy = nj_get_bool(y, "dir", false);
            int cmp = dx != dy ? (dx ? -1 : 1) : ns_stricmp(nj_get_str(x, "name", ""), nj_get_str(y, "name", ""));
            if (cmp <= 0) break;
            entries->items[j - 1] = y;
            entries->items[j] = x;
        }
    nj_set(c->res, "path", nj_str(buf));
    nj_set(c->res, "entries", entries);
    return true;
}

static bool h_poll(Ctx *c)
{
    NsApp *app = c->app;
    NsJson *me = nj_get(c->q, "client");
    if (me) {
        const char *id = nj_get_str(me, "id", "");
        NsClient *cl = NULL;
        for (size_t i = 0; i < app->nclients; i++) if (!strcmp(app->clients[i].id, id)) cl = &app->clients[i];
        if (!cl && *id && app->nclients < 64) {
            NsClient z;
            memset(&z, 0, sizeof z);
            snprintf(z.id, sizeof z.id, "%s", id);
            static const char *const palette[] = {"#C0504D", "#4F81BD", "#9BBB59", "#8064A2", "#F79646", "#4BACC6"};
            snprintf(z.color, sizeof z.color, "%s", palette[app->nclients % 6]);
            NS_PUSH(app->clients, app->nclients, app->clients_cap, z);
            cl = &app->clients[app->nclients - 1];
        }
        if (cl) {
            snprintf(cl->name, sizeof cl->name, "%s", nj_get_str(me, "name", app->user));
            cl->sheet = (uint32_t)nj_get_int(me, "sheet", 0);
            NsRect sel;
            if (rect_from(nj_get(me, "sel"), &sel)) { cl->r1 = sel.r1; cl->c1 = sel.c1; cl->r2 = sel.r2; cl->c2 = sel.c2; }
            cl->seen = now_s();
        }
    }
    NsJson *list = nj_arr();
    for (size_t i = 0; i < app->nclients; i++) {
        NsClient *cl = &app->clients[i];
        NsJson *o = nj_obj();
        nj_set(o, "id", nj_str(cl->id));
        nj_set(o, "name", nj_str(cl->name));
        nj_set(o, "color", nj_str(cl->color));
        nj_set(o, "sheet", nj_num(cl->sheet));
        nj_set(o, "sel", rect_json((NsRect){cl->r1, cl->c1, cl->r2, cl->c2}));
        nj_push(list, o);
    }
    nj_set(c->res, "clients", list);
    nj_set(c->res, "version", nj_num((double)c->b->version));
    nj_set(c->res, "dirty", nj_bool(app->dirty));
    nj_set(c->res, "title", nj_str(app->title));
    return true;
}

/* Workbook-level metadata (pivots, queries, scripts, scenarios, theme),
 * without password hashes. */
static bool h_book_meta(Ctx *c)
{
    NsJson *m = nj_obj();
    for (size_t i = 0; i < c->b->meta->count; i++) {
        if (!strcmp(c->b->meta->keys[i], "protection")) nj_set(m, "protection", sanitize_protection(c->b->meta->items[i]));
        else nj_set(m, c->b->meta->keys[i], nj_clone(c->b->meta->items[i]));
    }
    nj_set(c->res, "meta", m);
    return true;
}

/* Evaluates formula text at a cell without storing it (F9 while editing). */
static bool h_evaluate(Ctx *c)
{
    NsSheet *s = req_sheet(c);
    uint32_t r, col;
    if (!s || !req_cell(c, &r, &col)) return false;
    const char *f = nj_get_str(c->q, "formula", "");
    NsArena a = {0};
    bool ok;
    NsValue v = ns_eval_text(c->b, s, r, col, f, &a, &ok);
    if (!ok) { ns_arena_free(&a); return fail(c, 400, "the formula cannot be evaluated"); }
    NsBuf out = {0};
    if (v.t == NV_ARR) {
        /* Array constant syntax: {1,2;3,4} */
        nsb_putc(&out, '{');
        for (uint32_t i = 0; i < v.a->rows && i < 100; i++) {
            if (i) nsb_putc(&out, ';');
            for (uint32_t k = 0; k < v.a->cols && k < 100; k++) {
                if (k) nsb_putc(&out, ',');
                NsValue x = NS_AT(v.a, i, k);
                if (x.t == NV_STR) { nsb_putc(&out, '"'); for (uint32_t q = 0; q < x.s->len; q++) { if (x.s->s[q] == '"') nsb_putc(&out, '"'); nsb_putc(&out, x.s->s[q]); } nsb_putc(&out, '"'); }
                else { char *d = ns_value_display(c->b, x, 0, NULL); nsb_puts(&out, d); free(d); }
            }
        }
        nsb_putc(&out, '}');
    } else if (v.t == NV_STR) {
        nsb_putc(&out, '"');
        for (uint32_t q = 0; q < v.s->len; q++) { if (v.s->s[q] == '"') nsb_putc(&out, '"'); nsb_putc(&out, v.s->s[q]); }
        nsb_putc(&out, '"');
    } else {
        char *d = v.t == NV_NUM ? NULL : ns_value_display(c->b, v, 0, NULL);
        if (d) { nsb_puts(&out, d); free(d); }
        else { char g[40]; ns_format_general(v.n, 15, g, sizeof g); nsb_puts(&out, g); }
    }
    nj_set(c->res, "text", nj_str(nsb_cstr(&out)));
    nsb_free(&out);
    ns_arena_free(&a);
    return true;
}

/* Number format preview for the Format Cells dialog. */
static bool h_format_value(Ctx *c)
{
    const char *code = nj_get_str(c->q, "fmt", "General");
    NsJson *v = nj_get(c->q, "value");
    NsArena a = {0};
    NsValue val = !v ? nv_num(1234.5) : v->type == NJ_NUM ? nv_num(v->n) : v->type == NJ_BOOL ? nv_bool(v->b) : nv_cstr(&a, nj_as_str(v, ""));
    NsBuf out = {0};
    uint32_t color = NS_NOCOLOR;
    ns_numfmt_render(code, val, &out, &color);
    nj_set(c->res, "text", nj_str(nsb_cstr(&out)));
    if (color != NS_NOCOLOR) {
        char hex[8];
        snprintf(hex, sizeof hex, "#%06X", color & 0xFFFFFF);
        nj_set(c->res, "color", nj_str(hex));
    }
    nsb_free(&out);
    ns_arena_free(&a);
    return true;
}

/* Ctrl+Arrow: the edge of the current data block, or the next block. */
static bool h_edge(Ctx *c)
{
    NsSheet *s = req_sheet(c);
    uint32_t r, col;
    if (!s || !req_cell(c, &r, &col)) return false;
    int dr = (int)nj_get_int(c->q, "dr", 0), dc = (int)nj_get_int(c->q, "dc", 0);
    int64_t mr, mc;
    ns_sheet_used(s, &mr, &mc);
    int64_t maxr = NS_MAX_ROWS - 1, maxc = NS_MAX_COLS - 1;
    int64_t y = r, x = col;
#define FILLED(yy, xx) (ns_sheet_value(s, (uint32_t)(yy), (uint32_t)(xx)).t != NV_BLANK)
#define VIS(yy, xx) (ns_row_visible(s, (uint32_t)(yy)) && ns_col_visible(s, (uint32_t)(xx)))
    bool here = FILLED(y, x);
    int64_t ny = y + dr, nx = x + dc;
    bool next_in = ny >= 0 && nx >= 0 && ny <= maxr && nx <= maxc;
    bool next = next_in && FILLED(ny, nx);
    if (here && next) {
        /* Run to the last filled cell of this block. */
        while (true) {
            int64_t ty = y + dr, tx = x + dc;
            if (ty < 0 || tx < 0 || ty > maxr || tx > maxc || !FILLED(ty, tx)) break;
            y = ty;
            x = tx;
        }
    } else {
        /* Skip blanks to the next filled cell, or to the sheet edge. */
        int64_t limit_y = dr > 0 ? NS_MIN(maxr, mr + 1) : 0, limit_x = dc > 0 ? NS_MIN(maxc, mc + 1) : 0;
        bool found = false;
        while (true) {
            int64_t ty = y + dr, tx = x + dc;
            if (ty < 0 || tx < 0 || ty > maxr || tx > maxc) break;
            y = ty;
            x = tx;
            if (FILLED(y, x) && VIS(y, x)) { found = true; break; }
            if ((dr > 0 && y > limit_y) || (dc > 0 && x > limit_x)) break;
        }
        if (!found) { y = dr > 0 ? maxr : dr < 0 ? 0 : y; x = dc > 0 ? maxc : dc < 0 ? 0 : x; }
    }
#undef FILLED
#undef VIS
    nj_set(c->res, "r", nj_num((double)y));
    nj_set(c->res, "c", nj_num((double)x));
    return true;
}

/* Text samples for AutoFit: the longest display strings per column/row. */
static bool h_measure(Ctx *c)
{
    NsSheet *s = req_sheet(c);
    if (!s) return false;
    bool rows = !strcmp(nj_get_str(c->q, "axis", "cols"), "rows");
    uint32_t a = (uint32_t)nj_get_int(c->q, "a", 0), z = (uint32_t)nj_get_int(c->q, "z", (long long)a);
    if (z < a) { uint32_t t = a; a = z; z = t; }
    if (z - a > 500) z = a + 500;
    NsJson *out = nj_arr();
    int64_t mr, mc;
    ns_sheet_used(s, &mr, &mc);
    for (uint32_t i = a; i <= z; i++) {
        NsJson *items = nj_arr();
        /* Keep the 3 longest texts (by bytes; the client measures them). */
        char *best[3] = {0};
        uint32_t bst[3] = {0}, bidx[3] = {0};
        size_t blen[3] = {0};
        uint32_t n = rows ? (uint32_t)NS_MAX(0, mc + 1) : (uint32_t)NS_MAX(0, mr + 1);
        for (uint32_t k = 0; k < n && k < 200000; k++) {
            uint32_t r = rows ? i : k, col = rows ? k : i;
            NsCell *cell = ns_cell_get(s, r, col);
            if (!cell || !ns_cell_has_content(cell)) continue;
            if (ns_merge_find(s, r, col)) continue;
            char *d = ns_cell_display(c->b, s, r, col, NULL);
            size_t l = strlen(d);
            int slot = -1;
            for (int q = 0; q < 3; q++) if (!best[q] || l > blen[q]) { slot = q; break; }
            if (slot < 0) { free(d); continue; }
            free(best[2]);
            for (int q = 2; q > slot; q--) { best[q] = best[q - 1]; bst[q] = bst[q - 1]; blen[q] = blen[q - 1]; bidx[q] = bidx[q - 1]; }
            best[slot] = d;
            bst[slot] = cell->style;
            blen[slot] = l;
            bidx[slot] = k;
        }
        for (int q = 0; q < 3; q++) {
            if (!best[q]) continue;
            NsJson *e = nj_arr();
            nj_push(e, nj_str(best[q]));
            nj_push(e, nj_num(bst[q]));
            nj_push(e, nj_num(bidx[q]));
            nj_push(items, e);
            free(best[q]);
        }
        nj_push(out, items);
    }
    nj_set(c->res, "items", out);
    NsJson *styles = nj_obj();
    for (size_t i = 0; i < out->count; i++)
        for (size_t k = 0; k < out->items[i]->count; k++) put_style(styles, c->b, (uint32_t)nj_as_num(out->items[i]->items[k]->items[1], 0));
    nj_set(c->res, "styles", styles);
    return true;
}

/* Display text of a range for the system clipboard (tab separated). */
static bool h_copy_text(Ctx *c)
{
    NsSheet *s = req_sheet(c);
    NsRect r;
    if (!s || !req_rect(c, "rect", &r)) return false;
    if (full_rows(r) || full_cols(r)) r = clip_used(s, r);
    if ((uint64_t)(r.r2 - r.r1 + 1) * (r.c2 - r.c1 + 1) > 2000000) return fail(c, 400, "the selection is too large to copy as text");
    NsBuf t = {0}, h = {0};
    nsb_puts(&h, "<table>");
    for (uint32_t row = r.r1; row <= r.r2; row++) {
        if (!ns_row_visible(s, row) && nj_get_bool(c->q, "visibleOnly", false)) continue;
        nsb_puts(&h, "<tr>");
        for (uint32_t col = r.c1; col <= r.c2; col++) {
            char *d = ns_cell_display(c->b, s, row, col, NULL);
            bool quote = strpbrk(d, "\t\n\"") != NULL;
            if (col > r.c1) nsb_putc(&t, '\t');
            if (quote) {
                nsb_putc(&t, '"');
                for (char *p = d; *p; p++) { if (*p == '"') nsb_putc(&t, '"'); nsb_putc(&t, *p); }
                nsb_putc(&t, '"');
            } else nsb_puts(&t, d);
            nsb_puts(&h, "<td>");
            ns_xml_escape(&h, d, strlen(d), false);
            nsb_puts(&h, "</td>");
            free(d);
        }
        nsb_puts(&t, "\r\n");
        nsb_puts(&h, "</tr>");
    }
    nsb_puts(&h, "</table>");
    nj_set(c->res, "text", nj_str(nsb_cstr(&t)));
    nj_set(c->res, "html", nj_str(nsb_cstr(&h)));
    nsb_free(&t);
    nsb_free(&h);
    return true;
}

/* ===================================================================== */
/* Cell editing                                                           */
/* ===================================================================== */

/* A number or date typed into a column of default width widens the column
 * so it does not display as ####, as other spreadsheet programs do. */
/* A number in a column whose width was never set widens the column so that
 * it is not shown as ####, as other spreadsheet programs do when a number is
 * typed or a number format is applied. Formula results count only when a
 * format is applied. Rectangle snapshots record column dimensions, so undo
 * restores the width. */
static void widen_for_number(Ctx *c, NsSheet *s, uint32_t r, uint32_t col, bool formulas)
{
    NsCell *cell = ns_cell_get(s, r, col);
    if (!cell || (cell->f && !formulas)) return;
    if ((cell->f ? ns_sheet_value(s, r, col) : cell->v).t != NV_NUM) return;
    NsDim *d = ns_col_dim(s, col, false);
    if (d && d->size > 0 && !d->autosize) return; /* the width was set explicitly */
    char *disp = ns_cell_display(c->b, s, r, col, NULL);
    float size = ns_style_get(c->b, cell->style)->size;
    float need = (float)ns_utf8_count(disp, strlen(disp)) * 7.0f * (size > 0 ? size / 11.0f : 1.0f) + 10;
    free(disp);
    if (need > (d && d->size > 0 ? d->size : s->def_col_w)) {
        NsDim *nd = ns_col_dim(s, col, true);
        if (nd) { nd->size = NS_MIN(need, 255.0f * 7 + 5); nd->autosize = 1; }
    }
}

static bool apply_input(Ctx *c, NsSheet *s, uint32_t r, uint32_t col, const char *text, bool force, bool array_formula, NsRect array_rect)
{
    NsBook *b = c->b;
    size_t len = strlen(text);
    if (len > 32767) return fail(c, 400, "a cell can hold at most 32,767 characters");
    if (array_formula && text[0] == '=') {
        /* Legacy array formula over a range (Ctrl+Shift+Enter). */
        for (uint32_t rr = array_rect.r1; rr <= array_rect.r2; rr++)
            for (uint32_t cc = array_rect.c1; cc <= array_rect.c2; cc++) ns_clear_contents(b, s, rr, cc);
        char err[200];
        if (!ns_set_formula(b, s, array_rect.r1, array_rect.c1, text + 1, len - 1, err, sizeof err)) return fail(c, 400, "%s", err);
        NsCell *cell = ns_cell_get(s, array_rect.r1, array_rect.c1);
        if (cell && cell->f) {
            cell->f->flags |= NS_F_CSE;
            cell->f->cse = array_rect;
            ns_mark_changed(b, s->id, array_rect.r1, array_rect.c1, array_rect.r2, array_rect.c2);
        }
        return true;
    }
    const NsJson *dv = ns_validation_for(s, r, col);
    if (dv && *text && text[0] != '=') {
        /* Evaluate what the input would become. */
        double x;
        const char *fmt;
        NsArena a = {0};
        NsValue v;
        if (ns_parse_number_text(text, len, &x, &fmt)) v = nv_num(x);
        else if (!ns_stricmp(text, "TRUE") || !ns_stricmp(text, "FALSE")) v = nv_bool(!ns_stricmp(text, "TRUE"));
        else v = nv_str(&a, text[0] == '\'' ? text + 1 : text, text[0] == '\'' ? len - 1 : len);
        bool okv = ns_validation_check(b, s, r, col, dv, v);
        ns_arena_free(&a);
        if (!okv) {
            const char *style = nj_get_str(dv, "errorStyle", "stop");
            const char *title = nj_get_str(dv, "errorTitle", "");
            const char *msg = nj_get_str(dv, "error", "");
            if (!*msg) msg = "This value doesn't match the data validation restrictions defined for this cell.";
            if (!strcmp(style, "stop") || !force) {
                nj_set(c->res, "validation", nj_str(style));
                nj_set(c->res, "title", nj_str(*title ? title : "Native Sheet"));
                nj_set(c->res, "message", nj_str(msg));
                return fail(c, 409, "%s", msg);
            }
        }
    }
    /* A merged area's value lives in its top-left cell. */
    const NsRect *m = ns_merge_find(s, r, col);
    if (m) { r = m->r1; col = m->c1; }
    char err[200];
    if (!ns_set_input(b, s, r, col, text, len, true, err, sizeof err)) return fail(c, 400, "%s", err);
    widen_for_number(c, s, r, col, false);
    return true;
}

static bool h_set(Ctx *c)
{
    NsSheet *s = req_sheet(c);
    uint32_t r, col;
    if (!s || !req_cell(c, &r, &col)) return false;
    const char *text = nj_get_str(c->q, "text", "");
    NsRect rect = {r, col, r, col};
    bool array = rect_from(nj_get(c->q, "arrayRect"), &rect);
    if (!check_cells_editable(c, s, rect)) return false;
    char *old = ns_cell_input(c->b, s, r, col);
    bool ok = apply_input(c, s, r, col, text, nj_get_bool(c->q, "force", false), array, rect);
    if (ok) {
        char *ref = a1(r, col);
        log_change(c, s, ref, "Edit", old, text);
        free(ref);
        /* Entering a header in a table renames the column. */
        NsJson *tables = nj_get(s->meta, "tables");
        for (size_t i = 0; tables && i < tables->count; i++) {
            const char *tr = nj_get_str(tables->items[i], "ref", "");
            NsArea a;
            if (!ns_parse_area(c->b, s, tr, strlen(tr), &a) || !nj_get_bool(tables->items[i], "header", true)) continue;
            if (r != a.r1 || col < a.c1 || col > a.c2) continue;
            NsJson *cols = nj_get(tables->items[i], "columns");
            NsJson *tc = nj_at(cols, col - a.c1);
            char *disp = ns_cell_display(c->b, s, r, col, NULL);
            if (tc && *disp) nj_set(tc, "name", nj_str(disp));
            free(disp);
            ns_book_reparse_all(c->b);
        }
    }
    free(old);
    return ok;
}

/* Several cells at once: a 2D array of input texts starting at (r, c). */
static bool h_set_range(Ctx *c)
{
    NsSheet *s = req_sheet(c);
    uint32_t r, col;
    if (!s || !req_cell(c, &r, &col)) return false;
    NsJson *vals = nj_get(c->q, "values");
    if (!vals || vals->type != NJ_ARR) return fail(c, 400, "\"values\" must be an array of rows");
    size_t w = 0;
    for (size_t i = 0; i < vals->count; i++) w = NS_MAX(w, vals->items[i]->count);
    if (!vals->count || !w) return true;
    if (r + vals->count > NS_MAX_ROWS || col + w > NS_MAX_COLS) return fail(c, 400, "the data does not fit on the sheet");
    NsRect rect = {r, col, r + (uint32_t)vals->count - 1, col + (uint32_t)w - 1};
    if (!check_cells_editable(c, s, rect)) return false;
    bool typed = nj_get_bool(c->q, "typed", true);
    for (size_t i = 0; i < vals->count; i++) {
        NsJson *row = vals->items[i];
        for (size_t k = 0; k < row->count; k++) {
            NsJson *v = row->items[k];
            uint32_t rr = r + (uint32_t)i, cc = col + (uint32_t)k;
            char err[200];
            if (v->type == NJ_NULL) continue;
            if (v->type == NJ_NUM) { ns_set_value(c->b, s, rr, cc, nv_num(v->n)); continue; }
            if (v->type == NJ_BOOL) { ns_set_value(c->b, s, rr, cc, nv_bool(v->b)); continue; }
            const char *t = nj_as_str(v, "");
            if (!*t) { ns_clear_contents(c->b, s, rr, cc); continue; }
            if (!typed) {
                NsArena a = {0};
                ns_set_value(c->b, s, rr, cc, nv_cstr(&a, t));
                ns_arena_free(&a);
                continue;
            }
            if (!ns_set_input(c->b, s, rr, cc, t, strlen(t), true, err, sizeof err)) {
                /* Invalid formulas are kept as text. */
                NsArena a = {0};
                ns_set_value(c->b, s, rr, cc, nv_cstr(&a, t));
                ns_arena_free(&a);
            } else if (i < 1000) {
                widen_for_number(c, s, rr, cc, false);
            }
        }
    }
    char *ref = rect_a1(rect);
    log_change(c, s, ref, "Paste", NULL, NULL);
    free(ref);
    return true;
}

static void remove_meta_in(NsSheet *s, const char *key, NsRect r)
{
    NsJson *arr = nj_get(s->meta, key);
    for (size_t i = arr ? arr->count : 0; i-- > 0;) {
        const char *ref = nj_get_str(arr->items[i], "ref", "");
        uint32_t rr, cc;
        if (ns_parse_cell_ref(ref, strlen(ref), &rr, &cc) && rr >= r.r1 && rr <= r.r2 && cc >= r.c1 && cc <= r.c2) nj_remove_at(arr, i);
    }
}

static bool h_clear(Ctx *c)
{
    NsSheet *s = req_sheet(c);
    if (!s) return false;
    NsRect *rs;
    size_t n = req_ranges(c, &rs);
    if (!n) return false;
    const char *what = nj_get_str(c->q, "what", "contents");
    bool contents = !strcmp(what, "contents") || !strcmp(what, "all");
    bool formats = !strcmp(what, "formats") || !strcmp(what, "all");
    bool notes = !strcmp(what, "comments") || !strcmp(what, "all");
    bool links = !strcmp(what, "links") || !strcmp(what, "all");
    for (size_t i = 0; i < n; i++) {
        if (!check_cells_editable(c, s, rs[i])) { free(rs); return false; }
        if (contents) {
            /* Clearing part of a spill range is refused like other programs do. */
            NsRect u = clip_used(s, rs[i]);
            for (uint32_t r = u.r1; r <= u.r2 && r < s->nrows; r++) {
                NsRow *row = &s->rows[r];
                for (uint32_t k = row->n; k-- > 0;) {
                    uint32_t col = row->cells[k].col;
                    if (col < rs[i].c1 || col > rs[i].c2) continue;
                    ns_clear_contents(c->b, s, r, col);
                    row = &s->rows[r];
                }
            }
        }
        if (formats) {
            if (full_rows(rs[i]) || full_cols(rs[i])) {
                for (uint32_t k = rs[i].r1; full_rows(rs[i]) && k <= rs[i].r2 && k < s->nrowdim; k++) s->rowdim[k].style = 0;
                for (uint32_t k = rs[i].c1; full_cols(rs[i]) && k <= rs[i].c2 && k < s->ncoldim; k++) s->coldim[k].style = 0;
            }
            NsRect u = clip_used(s, rs[i]);
            for (uint32_t r = u.r1; r <= u.r2; r++)
                for (uint32_t col = u.c1; col <= u.c2; col++)
                    if (ns_cell_get(s, r, col)) ns_set_cell_style(s, r, col, 0);
            if (!strcmp(what, "all")) ns_merge_remove_at(s, rs[i]);
        }
        if (notes) {
            remove_meta_in(s, "notes", rs[i]);
            remove_meta_in(s, "comments", rs[i]);
        }
        if (links) remove_meta_in(s, "links", rs[i]);
    }
    char *ref = rect_a1(rs[0]);
    log_change(c, s, ref, "Clear", NULL, what);
    free(ref);
    free(rs);
    c->b->version++;
    return true;
}

static bool h_replace(Ctx *c)
{
    NsSheet *s = req_sheet(c);
    if (!s) return false;
    NsFind f = {nj_get_str(c->q, "query", ""), nj_get_bool(c->q, "matchCase", false), nj_get_bool(c->q, "entire", false), true, false,
                !strcmp(nj_get_str(c->q, "within", "sheet"), "workbook")};
    if (!*f.query) return fail(c, 400, "enter what to find");
    for (size_t i = 0; i < c->b->nsheets; i++)
        if ((f.scope == 1 || c->b->sheets[i] == s) && sheet_protected(c->b->sheets[i])) return fail(c, 403, "a protected sheet cannot be changed");
    size_t n = ns_replace_all(c->b, s, &f, nj_get_str(c->q, "replacement", ""));
    nj_set(c->res, "replaced", nj_num((double)n));
    if (!n) c->no_undo = true;
    snprintf(c->label, sizeof c->label, "Replace All");
    return true;
}

/* ===================================================================== */
/* Formatting                                                             */
/* ===================================================================== */

typedef struct {
    uint32_t *from, *to;
    size_t    n, cap;
} StyleMap;

static uint32_t restyle(NsBook *b, StyleMap *m, uint32_t old, const NsJson *patch)
{
    for (size_t i = 0; i < m->n; i++)
        if (m->from[i] == old) return m->to[i];
    NsStyle st;
    ns_style_from_json(b, ns_style_get(b, old), patch, &st);
    uint32_t id = ns_style_intern(b, &st);
    if (m->n == m->cap) {
        m->cap = m->cap ? m->cap * 2 : 16;
        m->from = ns_realloc(m->from, sizeof(uint32_t) * m->cap);
        m->to = ns_realloc(m->to, sizeof(uint32_t) * m->cap);
    }
    m->from[m->n] = old;
    m->to[m->n] = id;
    m->n++;
    return id;
}

static void stylemap_free(StyleMap *m)
{
    free(m->from);
    free(m->to);
    memset(m, 0, sizeof *m);
}

/* Border presets produce a different patch per position in the range. */
static NsJson *border_patch(const NsJson *border, bool top, bool bottom, bool left, bool right)
{
    const char *preset = nj_get_str(border, "preset", "all");
    const char *style = nj_get_str(border, "style", "thin");
    const char *color = nj_get_str(border, "color", "#000000");
    NsJson *p = nj_obj();
    NsJson *line = nj_obj();
    nj_set(line, "s", nj_str(style));
    nj_set(line, "c", nj_str(color));
#define SIDE(key, on, st)                                                         \
    do {                                                                          \
        if (on) {                                                                 \
            NsJson *l = nj_obj();                                                 \
            nj_set(l, "s", nj_str(st));                                           \
            nj_set(l, "c", nj_str(color));                                        \
            nj_set(p, key, l);                                                    \
        }                                                                         \
    } while (0)
    if (!strcmp(preset, "none")) {
        static const char *const keys[] = {"bl", "br", "bt", "bb", "bu", "bd"};
        for (int i = 0; i < 6; i++) nj_set(p, keys[i], nj_null());
    } else if (!strcmp(preset, "all")) {
        SIDE("bl", 1, style); SIDE("br", 1, style); SIDE("bt", 1, style); SIDE("bb", 1, style);
    } else if (!strcmp(preset, "outside") || !strcmp(preset, "thickOutside")) {
        const char *st = !strcmp(preset, "thickOutside") ? "thick" : style;
        SIDE("bt", top, st); SIDE("bb", bottom, st); SIDE("bl", left, st); SIDE("br", right, st);
    } else if (!strcmp(preset, "inside")) {
        SIDE("bt", !top, style); SIDE("bb", !bottom, style); SIDE("bl", !left, style); SIDE("br", !right, style);
    } else if (!strcmp(preset, "top")) { SIDE("bt", top, style); }
    else if (!strcmp(preset, "bottom")) { SIDE("bb", bottom, style); }
    else if (!strcmp(preset, "left")) { SIDE("bl", left, style); }
    else if (!strcmp(preset, "right")) { SIDE("br", right, style); }
    else if (!strcmp(preset, "thickBottom")) { SIDE("bb", bottom, "thick"); }
    else if (!strcmp(preset, "doubleBottom")) { SIDE("bb", bottom, "double"); }
    else if (!strcmp(preset, "topBottom")) { SIDE("bt", top, style); SIDE("bb", bottom, style); }
    else if (!strcmp(preset, "topThickBottom")) { SIDE("bt", top, style); SIDE("bb", bottom, "thick"); }
    else if (!strcmp(preset, "topDoubleBottom")) { SIDE("bt", top, style); SIDE("bb", bottom, "double"); }
    else if (!strcmp(preset, "diagUp")) { SIDE("bu", 1, style); }
    else if (!strcmp(preset, "diagDown")) { SIDE("bd", 1, style); }
#undef SIDE
    nj_free(line);
    return p;
}

static bool h_format(Ctx *c)
{
    NsSheet *s = req_sheet(c);
    if (!s) return false;
    NsRect *rs;
    size_t n = req_ranges(c, &rs);
    if (!n) return false;
    if (sheet_protected(s) && !sheet_allows(s, "formatCells")) { free(rs); return fail(c, 403, "formatting cells is not allowed on this protected sheet"); }
    NsJson *patch = nj_get(c->q, "patch"), *border = nj_get(c->q, "border");
    if (!patch && !border) { free(rs); return fail(c, 400, "nothing to format"); }
    NsBook *b = c->b;
    StyleMap maps[17];
    NsJson *bp[16];
    memset(maps, 0, sizeof maps);
    memset(bp, 0, sizeof bp);
    for (size_t i = 0; i < n; i++) {
        NsRect r = rs[i];
        bool fr = full_rows(r), fc = full_cols(r);
        if (!fr && !fc && (uint64_t)(r.r2 - r.r1 + 1) * (r.c2 - r.c1 + 1) > 4000000) {
            free(rs);
            return fail(c, 400, "the selection is too large to format cell by cell; select whole rows or columns");
        }
        if (patch) {
            if (fc)
                for (uint32_t col = r.c1; col <= r.c2; col++) {
                    NsDim *d = ns_col_dim(s, col, true);
                    if (d) d->style = restyle(b, &maps[16], d->style, patch);
                }
            if (fr && !fc)
                for (uint32_t row = r.r1; row <= r.r2; row++) {
                    NsDim *d = ns_row_dim(s, row, true);
                    if (d) d->style = restyle(b, &maps[16], d->style, patch);
                }
            if (fr || fc) {
                /* Existing cells inside whole rows/columns. */
                NsRect u = clip_used(s, r);
                for (uint32_t row = u.r1; row <= u.r2 && row < s->nrows; row++) {
                    NsRow *rw = &s->rows[row];
                    for (uint32_t k = 0; k < rw->n; k++) {
                        NsCell *cell = &rw->cells[k];
                        if (cell->col < r.c1 || cell->col > r.c2) continue;
                        cell->style = restyle(b, &maps[16], cell->style, patch);
                    }
                }
            } else {
                for (uint32_t row = r.r1; row <= r.r2; row++)
                    for (uint32_t col = r.c1; col <= r.c2; col++)
                        ns_set_cell_style(s, row, col, restyle(b, &maps[16], ns_cell_style(s, row, col), patch));
            }
        }
        if (border) {
            NsRect u = fr || fc ? clip_used(s, r) : r;
            for (uint32_t row = u.r1; row <= u.r2; row++)
                for (uint32_t col = u.c1; col <= u.c2; col++) {
                    int key = (row == r.r1) | (row == r.r2) << 1 | (col == r.c1) << 2 | (col == r.c2) << 3;
                    if (!bp[key]) bp[key] = border_patch(border, key & 1, key & 2, key & 4, key & 8);
                    ns_set_cell_style(s, row, col, restyle(b, &maps[key], ns_cell_style(s, row, col), bp[key]));
                }
        }
    }
    for (int i = 0; i < 17; i++) stylemap_free(&maps[i]);
    for (int i = 0; i < 16; i++) nj_free(bp[i]);
    const char *nf = patch ? nj_get_str(patch, "fmt", NULL) : NULL;
    if (nf && strcmp(nf, "General") != 0) {
        for (size_t i = 0; i < n; i++) {
            NsRect u = clip_used(s, rs[i]);
            for (uint32_t row = u.r1; row <= u.r2 && row < s->nrows; row++) {
                NsRow *rw = &s->rows[row];
                for (uint32_t k = 0; k < rw->n; k++)
                    if (rw->cells[k].col >= u.c1 && rw->cells[k].col <= u.c2) widen_for_number(c, s, row, rw->cells[k].col, true);
            }
        }
    }
    char *ref = rect_a1(rs[0]);
    log_change(c, s, ref, "Format", NULL, NULL);
    free(ref);
    free(rs);
    b->version++;
    return true;
}

static bool h_merge(Ctx *c)
{
    NsSheet *s = req_sheet(c);
    if (!s) return false;
    NsRect *rs;
    size_t n = req_ranges(c, &rs);
    if (!n) return false;
    const char *mode = nj_get_str(c->q, "mode", "merge");
    if (sheet_protected(s) && !sheet_allows(s, "formatCells")) { free(rs); return fail(c, 403, "merging is not allowed on this protected sheet"); }
    for (size_t i = 0; i < n; i++) {
        NsRect r = rs[i];
        ns_merge_remove_at(s, r);
        if (!strcmp(mode, "unmerge")) continue;
        NsRect parts[1024];
        size_t np = 0;
        if (!strcmp(mode, "across"))
            for (uint32_t row = r.r1; row <= r.r2 && np < 1024; row++) parts[np++] = (NsRect){row, r.c1, row, r.c2};
        else parts[np++] = r;
        for (size_t k = 0; k < np; k++) {
            NsRect p = parts[k];
            if (p.r1 == p.r2 && p.c1 == p.c2) continue;
            /* Only the upper-left value is kept. */
            NsRect u = clip_used(s, p);
            for (uint32_t row = u.r1; row <= u.r2; row++)
                for (uint32_t col = u.c1; col <= u.c2; col++)
                    if (row != p.r1 || col != p.c1) ns_clear_contents(c->b, s, row, col);
            char err[200];
            if (!ns_merge_add(s, p, err, sizeof err)) { free(rs); return fail(c, 400, "%s", err); }
            if (!strcmp(mode, "center")) {
                NsJson *patch = nj_obj();
                nj_set(patch, "ha", nj_str("center"));
                NsStyle st;
                ns_style_from_json(c->b, ns_style_get(c->b, ns_cell_style(s, p.r1, p.c1)), patch, &st);
                ns_set_cell_style(s, p.r1, p.c1, ns_style_intern(c->b, &st));
                nj_free(patch);
            }
        }
    }
    free(rs);
    c->b->version++;
    return true;
}

/* ===================================================================== */
/* Structure                                                              */
/* ===================================================================== */

static bool h_insert_delete(Ctx *c)
{
    NsSheet *s = req_sheet(c);
    if (!s) return false;
    const char *what = nj_get_str(c->q, "what", "rows");
    bool del = nj_get_bool(c->q, "delete", false);
    NsBook *b = c->b;
    bool ok;
    if (!strcmp(what, "rows") || !strcmp(what, "cols")) {
        bool rows = !strcmp(what, "rows");
        const char *opt = rows ? (del ? "deleteRows" : "insertRows") : (del ? "deleteColumns" : "insertColumns");
        if (!sheet_allows(s, opt)) return fail(c, 403, "this protected sheet does not allow that");
        uint32_t at = clamp_u(nj_get_num(c->q, "at", 0), rows ? NS_MAX_ROWS : NS_MAX_COLS);
        uint32_t cnt = (uint32_t)NS_MAX(1, NS_MIN(nj_get_int(c->q, "n", 1), (long long)(rows ? NS_MAX_ROWS : NS_MAX_COLS)));
        if (!del) {
            /* Data pushed off the end of the sheet would be lost. */
            int64_t mr, mc;
            ns_sheet_used(s, &mr, &mc);
            if (rows ? (mr >= 0 && (uint64_t)mr + cnt >= NS_MAX_ROWS && (uint32_t)mr >= at) : (mc >= 0 && (uint64_t)mc + cnt >= NS_MAX_COLS && (uint32_t)mc >= at))
                return fail(c, 400, "cannot shift non-blank cells off the sheet");
        }
        ok = rows ? (del ? ns_delete_rows(b, s, at, cnt) : ns_insert_rows(b, s, at, cnt)) : (del ? ns_delete_cols(b, s, at, cnt) : ns_insert_cols(b, s, at, cnt));
        snprintf(c->label, sizeof c->label, "%s %s", del ? "Delete" : "Insert", rows ? "Rows" : "Columns");
        log_change(c, s, NULL, c->label, NULL, NULL);
    } else {
        NsRect r;
        if (!req_rect(c, "rect", &r)) return false;
        if (sheet_protected(s)) return fail(c, 403, "this protected sheet does not allow inserting or deleting cells");
        const char *shift = nj_get_str(c->q, "shift", del ? "up" : "down");
        if (!strcmp(shift, "down")) ok = ns_shift_cells_down(b, s, r);
        else if (!strcmp(shift, "right")) ok = ns_shift_cells_right(b, s, r);
        else if (!strcmp(shift, "up")) ok = ns_shift_cells_up(b, s, r);
        else ok = ns_shift_cells_left(b, s, r);
        snprintf(c->label, sizeof c->label, "%s Cells", del ? "Delete" : "Insert");
    }
    if (!ok) return fail(c, 400, "that change cannot be made here (it would split a merged cell, a table or an array)");
    return true;
}

static bool h_dims(Ctx *c)
{
    NsSheet *s = req_sheet(c);
    if (!s) return false;
    bool rows = !strcmp(nj_get_str(c->q, "axis", "rows"), "rows");
    if (sheet_protected(s) && !sheet_allows(s, rows ? "formatRows" : "formatColumns")) return fail(c, 403, "this protected sheet does not allow resizing or hiding");
    uint32_t max = rows ? NS_MAX_ROWS : NS_MAX_COLS;
    uint32_t a = clamp_u(nj_get_num(c->q, "a", 0), max), z = clamp_u(nj_get_num(c->q, "z", nj_get_num(c->q, "a", 0)), max);
    if (z < a) { uint32_t t = a; a = z; z = t; }
    if (z - a > 100000 && !nj_get(c->q, "hidden")) z = a + 100000;
    NsJson *size = nj_get(c->q, "size"), *hidden = nj_get(c->q, "hidden"), *sizes = nj_get(c->q, "sizes");
    for (uint32_t i = a; i <= z; i++) {
        NsDim *d = rows ? ns_row_dim(s, i, true) : ns_col_dim(s, i, true);
        if (!d) break;
        if (size) {
            double v = nj_as_num(size, 0);
            d->size = (float)NS_MAX(0, NS_MIN(v, rows ? 546.0 * 4 / 3 : 255.0 * 7 + 5));
            d->autosize = 0;
            if (v <= 0) d->hidden = 1;
            else if (!hidden) d->hidden = 0;
        }
        if (sizes && i - a < sizes->count) {
            double v = nj_as_num(sizes->items[i - a], 0);
            if (v > 0) { d->size = (float)NS_MIN(v, rows ? 728.0 : 1790.0); d->autosize = 0; }
        }
        if (hidden) d->hidden = nj_as_num(hidden, 0) != 0;
    }
    if (nj_get(c->q, "default")) {
        double v = nj_get_num(c->q, "default", 0);
        if (v > 0) { if (rows) s->def_row_h = (float)v; else s->def_col_w = (float)v; }
    }
    snprintf(c->label, sizeof c->label, "%s", hidden ? (nj_as_num(hidden, 0) ? "Hide" : "Unhide") : rows ? "Row Height" : "Column Width");
    c->b->version++;
    return true;
}

/* ===================================================================== */
/* Clipboard                                                              */
/* ===================================================================== */

static void copy_rules(NsBook *b, NsSheet *ss, NsRect src, NsSheet *ds, uint32_t dr0, uint32_t dc0, const char *key)
{
    NsJson *arr = nj_get(ss->meta, key);
    if (!arr) return;
    size_t n = arr->count;
    int64_t dr = (int64_t)dr0 - src.r1, dc = (int64_t)dc0 - src.c1;
    for (size_t i = 0; i < n; i++) {
        NsJson *rule = arr->items[i];
        const char *sq = nj_get_str(rule, "sqref", "");
        NsArea a;
        if (!ns_parse_area(b, ss, sq, strcspn(sq, " "), &a)) continue;
        NsRect x = {NS_MAX(a.r1, src.r1), NS_MAX(a.c1, src.c1), NS_MIN(a.r2, src.r2), NS_MIN(a.c2, src.c2)};
        if (x.r1 > x.r2 || x.c1 > x.c2) continue;
        NsRect y = {(uint32_t)(x.r1 + dr), (uint32_t)(x.c1 + dc), (uint32_t)(x.r2 + dr), (uint32_t)(x.c2 + dc)};
        if (ds == ss && y.r1 == x.r1 && y.c1 == x.c1) continue;
        NsJson *copy = nj_clone(rule);
        char *t = rect_a1(y);
        nj_set(copy, "sqref", nj_str(t));
        free(t);
        static const char *const fk[] = {"formula1", "formula2"};
        for (int k = 0; k < 2; k++) {
            const char *f = nj_get_str(rule, fk[k], NULL);
            if (!f || f[0] == '"') continue;
            char *sh = ns_formula_shift_text(b, ss, a.r1, a.c1, f[0] == '=' ? f + 1 : f, (int64_t)y.r1 - a.r1, (int64_t)y.c1 - a.c1);
            nj_set(copy, fk[k], nj_str(sh));
            free(sh);
        }
        nj_push(nj_ensure_arr(ds->meta, key), copy);
    }
}

static void copy_cell_meta(NsSheet *ss, NsRect src, NsSheet *ds, uint32_t dr0, uint32_t dc0, const char *key)
{
    NsJson *arr = nj_get(ss->meta, key);
    if (!arr) return;
    size_t n = arr->count;
    for (size_t i = 0; i < n; i++) {
        const char *ref = nj_get_str(arr->items[i], "ref", "");
        uint32_t r, c;
        if (!ns_parse_cell_ref(ref, strlen(ref), &r, &c) || r < src.r1 || r > src.r2 || c < src.c1 || c > src.c2) continue;
        uint32_t nr = dr0 + (r - src.r1), nc = dc0 + (c - src.c1);
        size_t idx;
        if (meta_at(ds, key, nr, nc, &idx)) nj_remove_at(nj_get(ds->meta, key), idx);
        NsJson *copy = nj_clone(arr->items[i]);
        char *t = a1(nr, nc);
        nj_set(copy, "ref", nj_str(t));
        free(t);
        if (!strcmp(key, "comments")) {
            char id[20];
            new_id(id, sizeof id);
            nj_set(copy, "id", nj_str(id));
        }
        nj_push(nj_ensure_arr(ds->meta, key), copy);
        arr = nj_get(ss->meta, key);
    }
}

static bool h_paste(Ctx *c)
{
    NsSheet *ds = req_sheet(c);
    if (!ds) return false;
    NsJson *src = nj_get(c->q, "src");
    NsSheet *ss = ns_book_sheet_by_id(c->b, (uint32_t)nj_get_int(src, "sheet", ds->id));
    NsRect from, dst;
    if (!ss || !rect_from(nj_get(src, "rect"), &from)) return fail(c, 400, "the copied range no longer exists");
    if (!req_rect(c, "rect", &dst)) return false;
    const char *what = nj_get_str(c->q, "what", "all");
    bool transpose = nj_get_bool(c->q, "transpose", false), skip = nj_get_bool(c->q, "skipBlanks", false), cut = nj_get_bool(c->q, "cut", false);
    const char *ops = nj_get_str(c->q, "op", "none");
    int op = !strcmp(ops, "add") ? 1 : !strcmp(ops, "sub") ? 2 : !strcmp(ops, "mul") ? 3 : !strcmp(ops, "div") ? 4 : 0;
    uint32_t h = from.r2 - from.r1 + 1, w = from.c2 - from.c1 + 1;
    if (transpose) { uint32_t t = h; h = w; w = t; }
    /* The destination repeats the source when it is a multiple of its size. */
    uint32_t th = dst.r2 - dst.r1 + 1, tw = dst.c2 - dst.c1 + 1;
    uint32_t rep_r = th % h == 0 ? th / h : 1, rep_c = tw % w == 0 ? tw / w : 1;
    if (cut) rep_r = rep_c = 1;
    if ((uint64_t)rep_r * rep_c > 10000) rep_r = rep_c = 1;
    if (dst.r1 + h * rep_r > NS_MAX_ROWS || dst.c1 + w * rep_c > NS_MAX_COLS) return fail(c, 400, "the paste area extends beyond the sheet");
    NsRect total = {dst.r1, dst.c1, dst.r1 + h * rep_r - 1, dst.c1 + w * rep_c - 1};
    if (!check_cells_editable(c, ds, total)) return false;
    /* Pasting over part of a merged cell is refused. */
    for (size_t i = 0; i < ds->nmerges; i++) {
        NsRect m = ds->merges[i];
        bool inter = m.r1 <= total.r2 && m.r2 >= total.r1 && m.c1 <= total.c2 && m.c2 >= total.c1;
        bool inside = m.r1 >= total.r1 && m.r2 <= total.r2 && m.c1 >= total.c1 && m.c2 <= total.c2;
        if (inter && !inside) return fail(c, 400, "cannot change part of a merged cell");
    }
    if (cut) {
        ns_move_range(c->b, ss, from, ds, dst.r1, dst.c1);
        snprintf(c->label, sizeof c->label, "Cut and Paste");
        return true;
    }
    int flags = 0;
    if (!strcmp(what, "all") || !strcmp(what, "allNoBorders")) flags = NS_COPY_CONTENT | NS_COPY_STYLE;
    else if (!strcmp(what, "formulas")) flags = NS_COPY_CONTENT;
    else if (!strcmp(what, "values")) flags = NS_COPY_VALUES;
    else if (!strcmp(what, "formats")) flags = NS_COPY_STYLE;
    else if (!strcmp(what, "valuesFormats")) flags = NS_COPY_VALUES | NS_COPY_STYLE;
    else if (!strcmp(what, "formulasFormats")) flags = NS_COPY_CONTENT | NS_COPY_STYLE;
    if (!strcmp(what, "colWidths")) {
        for (uint32_t k = 0; k < (transpose ? h : w); k++) {
            NsDim *sd = ns_col_dim(ss, from.c1 + k, false);
            for (uint32_t rc = 0; rc < rep_c; rc++) {
                NsDim *dd = ns_col_dim(ds, dst.c1 + rc * w + k, true);
                if (dd) { dd->size = sd ? sd->size : 0; dd->autosize = 0; }
            }
        }
        c->b->version++;
        return true;
    }
    if (!strcmp(what, "link")) {
        for (uint32_t rr = 0; rr < from.r2 - from.r1 + 1; rr++)
            for (uint32_t cc = 0; cc < from.c2 - from.c1 + 1; cc++) {
                NsArea a = {ss->id, from.r1 + rr, from.c1 + cc, from.r1 + rr, from.c1 + cc};
                char *t = ns_area_to_text(c->b, &a, ss != ds, true);
                char err[100];
                ns_set_formula(c->b, ds, dst.r1 + rr, dst.c1 + cc, t, strlen(t), err, sizeof err);
                free(t);
            }
        return true;
    }
    if (flags) {
        /* Copy through a scratch snapshot so overlapping ranges work. */
        for (uint32_t i = 0; i < rep_r; i++)
            for (uint32_t k = 0; k < rep_c; k++)
                ns_copy_range(c->b, ss, from, ds, dst.r1 + i * h, dst.c1 + k * w, flags, transpose, skip, op);
    }
    bool styles = (flags & NS_COPY_STYLE) != 0;
    if (styles && !transpose) {
        for (size_t i = 0; i < ss->nmerges; i++) {
            NsRect m = ss->merges[i];
            if (m.r1 < from.r1 || m.r2 > from.r2 || m.c1 < from.c1 || m.c2 > from.c2) continue;
            for (uint32_t ri = 0; ri < rep_r; ri++)
                for (uint32_t ci = 0; ci < rep_c; ci++) {
                    NsRect nm = {dst.r1 + ri * h + (m.r1 - from.r1), dst.c1 + ci * w + (m.c1 - from.c1), 0, 0};
                    nm.r2 = nm.r1 + (m.r2 - m.r1);
                    nm.c2 = nm.c1 + (m.c2 - m.c1);
                    char err[100];
                    ns_merge_remove_at(ds, nm);
                    ns_merge_add(ds, nm, err, sizeof err);
                }
        }
    }
    if (!strcmp(what, "allNoBorders")) {
        NsJson *bp = nj_obj();
        static const char *const keys[] = {"bl", "br", "bt", "bb", "bu", "bd"};
        for (int i = 0; i < 6; i++) nj_set(bp, keys[i], nj_null());
        StyleMap m = {0};
        for (uint32_t r = total.r1; r <= total.r2; r++)
            for (uint32_t col = total.c1; col <= total.c2; col++)
                if (ns_cell_get(ds, r, col)) ns_set_cell_style(ds, r, col, restyle(c->b, &m, ns_cell_style(ds, r, col), bp));
        stylemap_free(&m);
        nj_free(bp);
    }
    if (!transpose && (!strcmp(what, "all") || !strcmp(what, "allNoBorders") || !strcmp(what, "comments") || !strcmp(what, "formats") || !strcmp(what, "validation"))) {
        for (uint32_t ri = 0; ri < rep_r; ri++)
            for (uint32_t ci = 0; ci < rep_c; ci++) {
                uint32_t r0 = dst.r1 + ri * h, c0 = dst.c1 + ci * w;
                if (!strcmp(what, "all") || !strcmp(what, "allNoBorders") || !strcmp(what, "comments")) {
                    copy_cell_meta(ss, from, ds, r0, c0, "notes");
                    copy_cell_meta(ss, from, ds, r0, c0, "comments");
                }
                if (!strcmp(what, "all") || !strcmp(what, "allNoBorders")) copy_cell_meta(ss, from, ds, r0, c0, "links");
                if (!strcmp(what, "all") || !strcmp(what, "allNoBorders") || !strcmp(what, "validation")) copy_rules(c->b, ss, from, ds, r0, c0, "validations");
                if (!strcmp(what, "all") || !strcmp(what, "allNoBorders") || !strcmp(what, "formats")) copy_rules(c->b, ss, from, ds, r0, c0, "cf");
            }
    }
    char *ref = rect_a1(total);
    log_change(c, ds, ref, "Paste", NULL, what);
    free(ref);
    nj_set(c->res, "rect", rect_json(total));
    c->b->version++;
    return true;
}

/* ===================================================================== */
/* Fill                                                                   */
/* ===================================================================== */

static bool h_fill(Ctx *c)
{
    NsSheet *s = req_sheet(c);
    if (!s) return false;
    NsRect src, dst;
    if (!req_rect(c, "src", &src) || !req_rect(c, "dst", &dst)) return false;
    if (!check_cells_editable(c, s, dst)) return false;
    bool vertical = dst.c1 == src.c1 && dst.c2 == src.c2;
    bool horizontal = dst.r1 == src.r1 && dst.r2 == src.r2;
    if (!vertical && !horizontal) return fail(c, 400, "the fill range must extend the selection in one direction");
    if (dst.r1 > src.r1 || dst.c1 > src.c1 || dst.r2 < src.r2 || dst.c2 < src.c2) {
        /* Shrinking the selection clears the cells left behind. */
        NsRect clr = src;
        if (vertical) { if (dst.r2 < src.r2) clr.r1 = dst.r2 + 1; else clr.r2 = dst.r1 - 1; }
        else { if (dst.c2 < src.c2) clr.c1 = dst.c2 + 1; else clr.c2 = dst.c1 - 1; }
        for (uint32_t r = clr.r1; r <= clr.r2; r++)
            for (uint32_t col = clr.c1; col <= clr.c2; col++) ns_clear_contents(c->b, s, r, col);
        return true;
    }
    if ((uint64_t)(dst.r2 - dst.r1 + 1) * (dst.c2 - dst.c1 + 1) > 2000000) return fail(c, 400, "the fill range is too large");
    const char *mode = nj_get_str(c->q, "mode", "series");
    if (!strcmp(mode, "formats")) {
        uint32_t h = src.r2 - src.r1 + 1, w = src.c2 - src.c1 + 1;
        for (uint32_t r = dst.r1; r <= dst.r2; r++)
            for (uint32_t col = dst.c1; col <= dst.c2; col++)
                ns_set_cell_style(s, r, col, ns_cell_style(s, src.r1 + (r - dst.r1) % h, src.c1 + (col - dst.c1) % w));
    } else {
        ns_autofill(c->b, s, src, dst, !strcmp(mode, "copy"));
        if (!strcmp(mode, "values")) {
            /* Fill without formatting: restore the original styles. */
        }
    }
    snprintf(c->label, sizeof c->label, "AutoFill");
    return true;
}

/* Fill Down/Right/Up/Left within a selection. */
static bool h_fill_dir(Ctx *c)
{
    NsSheet *s = req_sheet(c);
    NsRect r;
    if (!s || !req_rect(c, "rect", &r)) return false;
    if (!check_cells_editable(c, s, r)) return false;
    const char *dir = nj_get_str(c->q, "dir", "down");
    NsRect u = r;
    if (full_cols(r) || full_rows(r)) u = clip_used(s, r);
    if (!strcmp(dir, "down") || !strcmp(dir, "up")) {
        uint32_t srcr = !strcmp(dir, "down") ? u.r1 : u.r2;
        if (u.r1 == u.r2 && !strcmp(dir, "down") && u.r1 > 0) { srcr = u.r1 - 1; }
        NsRect from = {srcr, u.c1, srcr, u.c2};
        for (uint32_t row = u.r1; row <= u.r2; row++)
            if (row != srcr) ns_copy_range(c->b, s, from, s, row, u.c1, NS_COPY_CONTENT | NS_COPY_STYLE, false, false, 0);
    } else {
        uint32_t srcc = !strcmp(dir, "right") ? u.c1 : u.c2;
        if (u.c1 == u.c2 && !strcmp(dir, "right") && u.c1 > 0) srcc = u.c1 - 1;
        NsRect from = {u.r1, srcc, u.r2, srcc};
        for (uint32_t col = u.c1; col <= u.c2; col++)
            if (col != srcc) ns_copy_range(c->b, s, from, s, u.r1, col, NS_COPY_CONTENT | NS_COPY_STYLE, false, false, 0);
    }
    snprintf(c->label, sizeof c->label, "Fill %s", dir);
    return true;
}

static bool h_series(Ctx *c)
{
    NsSheet *s = req_sheet(c);
    NsRect r;
    if (!s || !req_rect(c, "rect", &r)) return false;
    if (!check_cells_editable(c, s, r)) return false;
    const char *type = nj_get_str(c->q, "type", "linear"), *unit = nj_get_str(c->q, "unit", "day");
    bool rows = !strcmp(nj_get_str(c->q, "in", "columns"), "rows");
    if (!strcmp(type, "autofill")) {
        NsRect src = r;
        if (rows) src.c2 = src.c1; else src.r2 = src.r1;
        ns_autofill(c->b, s, src, r, false);
        return true;
    }
    int t = !strcmp(type, "growth") ? 1 : !strcmp(type, "date") ? 2 : 0;
    int du = !strcmp(unit, "weekday") ? 1 : !strcmp(unit, "month") ? 2 : !strcmp(unit, "year") ? 3 : 0;
    NsJson *stop = nj_get(c->q, "stop");
    ns_fill_series(c->b, s, r, rows, t, nj_get_num(c->q, "step", 1), stop ? nj_as_num(stop, 0) : 0, stop && stop->type == NJ_NUM, du);
    snprintf(c->label, sizeof c->label, "Series");
    return true;
}

static bool h_flash_fill(Ctx *c)
{
    NsSheet *s = req_sheet(c);
    uint32_t r, col;
    if (!s || !req_cell(c, &r, &col)) return false;
    size_t filled = 0;
    char err[256];
    if (!ns_flash_fill(c->b, s, r, col, &filled, err, sizeof err)) return fail(c, 400, "%s", err);
    nj_set(c->res, "filled", nj_num((double)filled));
    if (!filled) c->no_undo = true;
    return true;
}

/* ===================================================================== */
/* Data tab                                                               */
/* ===================================================================== */

static bool h_sort(Ctx *c)
{
    NsSheet *s = req_sheet(c);
    NsRect r;
    if (!s || !req_rect(c, "rect", &r)) return false;
    if (sheet_protected(s) && !sheet_allows(s, "sort")) return fail(c, 403, "sorting is not allowed on this protected sheet");
    r = clip_used(s, r);
    NsJson *keys = nj_get(c->q, "keys");
    if (!keys || !keys->count) return fail(c, 400, "add at least one sort level");
    NsSortKey k[64];
    size_t nk = NS_MIN(keys->count, 64);
    char **customs[64];
    memset(customs, 0, sizeof customs);
    for (size_t i = 0; i < nk; i++) {
        NsJson *kj = keys->items[i];
        memset(&k[i], 0, sizeof k[i]);
        k[i].col = (uint32_t)nj_get_int(kj, "col", r.c1);
        k[i].desc = nj_get_bool(kj, "desc", false);
        const char *by = nj_get_str(kj, "by", "value");
        k[i].by = !strcmp(by, "fill") ? 1 : !strcmp(by, "font") ? 2 : 0;
        k[i].color = ns_color_parse(nj_get_str(kj, "color", ""));
        NsJson *cl = nj_get(kj, "custom");
        if (cl && cl->count) {
            customs[i] = ns_alloc(sizeof(char *) * cl->count);
            for (size_t m = 0; m < cl->count; m++) customs[i][m] = ns_strdup(nj_as_str(cl->items[m], ""));
            k[i].custom = customs[i];
            k[i].ncustom = cl->count;
        }
    }
    char err[256];
    bool ok = ns_sort_range(c->b, s, r, k, nk, nj_get_bool(c->q, "header", false), nj_get_bool(c->q, "leftToRight", false),
                            nj_get_bool(c->q, "matchCase", false), err, sizeof err);
    for (size_t i = 0; i < nk; i++) {
        for (size_t m = 0; customs[i] && m < k[i].ncustom; m++) free(customs[i][m]);
        free(customs[i]);
    }
    if (!ok) return fail(c, 400, "%s", err);
    /* Remember the sort for Reapply. */
    NsJson *f = nj_get(s->meta, "filter");
    if (f) nj_set(f, "sort", nj_clone(c->q));
    snprintf(c->label, sizeof c->label, "Sort");
    return true;
}

static bool h_filter(Ctx *c)
{
    NsSheet *s = req_sheet(c);
    if (!s) return false;
    if (sheet_protected(s) && !sheet_allows(s, "autoFilter")) return fail(c, 403, "filtering is not allowed on this protected sheet");
    const char *action = nj_get_str(c->q, "action", "toggle");
    NsJson *f = nj_get(s->meta, "filter");
    if (!strcmp(action, "toggle")) {
        if (f) {
            nj_remove_key(s->meta, "filter");
            ns_filter_apply(c->b, s);
            snprintf(c->label, sizeof c->label, "Remove Filter");
            return true;
        }
        NsRect r;
        if (!req_rect(c, "rect", &r)) return false;
        if (r.r1 == r.r2 && r.c1 == r.c2) r = current_region(s, r.r1, r.c1);
        NsJson *nf = nj_obj();
        char *t = rect_a1(r);
        nj_set(nf, "ref", nj_str(t));
        free(t);
        nj_set(nf, "columns", nj_arr());
        nj_set(s->meta, "filter", nf);
        snprintf(c->label, sizeof c->label, "Filter");
        return true;
    }
    if (!f) return fail(c, 400, "the sheet has no filter");
    if (!strcmp(action, "column")) {
        uint32_t col = (uint32_t)nj_get_int(c->q, "col", 0);
        NsJson *cols = nj_ensure_arr(f, "columns");
        for (size_t i = 0; i < cols->count; i++)
            if ((uint32_t)nj_get_int(cols->items[i], "col", -1) == col) { nj_remove_at(cols, i); break; }
        NsJson *spec = nj_get(c->q, "spec");
        if (spec && spec->type == NJ_OBJ) {
            NsJson *e = nj_clone(spec);
            nj_set(e, "col", nj_num(col));
            nj_push(cols, e);
        }
    } else if (!strcmp(action, "clear")) {
        nj_set(f, "columns", nj_arr());
    }
    /* "reapply" falls through to apply. */
    ns_filter_apply(c->b, s);
    snprintf(c->label, sizeof c->label, "Filter");
    return true;
}

static bool h_remove_duplicates(Ctx *c)
{
    NsSheet *s = req_sheet(c);
    NsRect r;
    if (!s || !req_rect(c, "rect", &r)) return false;
    if (!check_cells_editable(c, s, r)) return false;
    r = clip_used(s, r);
    NsJson *cols = nj_get(c->q, "cols");
    uint32_t cl[512];
    size_t n = 0;
    for (size_t i = 0; cols && i < cols->count && n < 512; i++) cl[n++] = (uint32_t)nj_as_num(cols->items[i], 0);
    size_t removed = ns_remove_duplicates(c->b, s, r, cl, n, nj_get_bool(c->q, "header", true));
    nj_set(c->res, "removed", nj_num((double)removed));
    uint32_t total = r.r2 - r.r1 + 1 - (nj_get_bool(c->q, "header", true) ? 1 : 0);
    nj_set(c->res, "remaining", nj_num((double)total - (double)removed));
    if (!removed) c->no_undo = true;
    return true;
}

static bool h_text_to_columns(Ctx *c)
{
    NsSheet *s = req_sheet(c);
    NsRect r;
    if (!s || !req_rect(c, "rect", &r)) return false;
    r = clip_used(s, r);
    r.c2 = r.c1;
    NsJson *widths = nj_get(c->q, "widths");
    int w[256];
    size_t nw = 0;
    for (size_t i = 0; widths && i < widths->count && nw < 256; i++) w[nw++] = (int)nj_as_num(widths->items[i], 1);
    const char *q = nj_get_str(c->q, "qualifier", "\"");
    char err[256];
    if (!ns_text_to_columns(c->b, s, r, nj_get_str(c->q, "delimiters", "\t"), nj_get_bool(c->q, "consecutive", false), q[0], w, nw, err, sizeof err))
        return fail(c, 400, "%s", err);
    return true;
}

static bool h_subtotal(Ctx *c)
{
    NsSheet *s = req_sheet(c);
    NsRect r;
    if (!s || !req_rect(c, "rect", &r)) return false;
    r = clip_used(s, r);
    if (nj_get_bool(c->q, "remove", false)) {
        for (uint32_t row = r.r2; row > r.r1; row--) {
            bool sub = false;
            for (uint32_t col = r.c1; col <= r.c2 && !sub; col++) {
                NsCell *cell = ns_cell_get(s, row, col);
                if (cell && cell->f && !strncmp(cell->f->text, "SUBTOTAL(", 9)) sub = true;
            }
            if (sub) ns_delete_rows(c->b, s, row, 1);
        }
        for (uint32_t row = r.r1; row < s->nrowdim; row++) { s->rowdim[row].level = 0; s->rowdim[row].hidden = 0; }
        snprintf(c->label, sizeof c->label, "Remove Subtotals");
        return true;
    }
    NsJson *cols = nj_get(c->q, "cols");
    uint32_t cl[512];
    size_t n = 0;
    for (size_t i = 0; cols && i < cols->count && n < 512; i++) cl[n++] = (uint32_t)nj_as_num(cols->items[i], 0);
    if (!n) return fail(c, 400, "choose at least one column to subtotal");
    char err[256];
    if (!ns_subtotal(c->b, s, r, (uint32_t)nj_get_int(c->q, "groupCol", r.c1), (int)nj_get_int(c->q, "fn", 9), cl, n,
                     nj_get_bool(c->q, "replace", true), nj_get_bool(c->q, "below", true), err, sizeof err))
        return fail(c, 400, "%s", err);
    snprintf(c->label, sizeof c->label, "Subtotal");
    return true;
}

static bool h_group(Ctx *c)
{
    NsSheet *s = req_sheet(c);
    if (!s) return false;
    bool rows = !strcmp(nj_get_str(c->q, "axis", "rows"), "rows");
    const char *action = nj_get_str(c->q, "action", "group");
    if (!strcmp(action, "level")) {
        ns_outline_show_level(s, rows, (int)nj_get_int(c->q, "level", 1));
        return true;
    }
    uint32_t max = rows ? NS_MAX_ROWS : NS_MAX_COLS;
    uint32_t a = clamp_u(nj_get_num(c->q, "a", 0), max), z = clamp_u(nj_get_num(c->q, "z", 0), max);
    if (z < a) { uint32_t t = a; a = z; z = t; }
    if (!strcmp(action, "group")) ns_group(s, rows, a, z, 1);
    else if (!strcmp(action, "ungroup")) ns_group(s, rows, a, z, -1);
    else if (!strcmp(action, "clear")) {
        NsDim *d = rows ? s->rowdim : s->coldim;
        uint32_t n = rows ? s->nrowdim : s->ncoldim;
        for (uint32_t i = 0; i < n; i++) if (d[i].level) { d[i].level = 0; d[i].hidden = 0; }
        c->b->version++;
    } else {
        bool show = !strcmp(action, "show");
        /* Hide/show the detail group containing a..z. */
        NsDim *d = rows ? s->rowdim : s->coldim;
        uint32_t n = rows ? s->nrowdim : s->ncoldim;
        if (a >= n) return true;
        uint8_t lv = d[a].level;
        if (!lv) return fail(c, 400, "the selection is not part of a group");
        uint32_t lo = a, hi = a;
        while (lo > 0 && d[lo - 1].level >= lv) lo--;
        while (hi + 1 < n && d[hi + 1].level >= lv) hi++;
        for (uint32_t i = lo; i <= hi; i++) {
            if (show) { if (d[i].level <= lv) d[i].hidden = 0; }
            else d[i].hidden = 1;
        }
        c->b->version++;
    }
    snprintf(c->label, sizeof c->label, "Outline");
    return true;
}

static bool h_consolidate(Ctx *c)
{
    NsSheet *s = req_sheet(c);
    uint32_t r, col;
    if (!s || !req_cell(c, &r, &col)) return false;
    NsJson *refs = nj_get(c->q, "refs");
    if (!refs || !refs->count) return fail(c, 400, "add at least one reference");
    char *list[256];
    size_t n = 0;
    for (size_t i = 0; i < refs->count && n < 256; i++) list[n++] = (char *)nj_as_str(refs->items[i], "");
    char err[256];
    if (!ns_consolidate(c->b, s, r, col, list, n, (int)nj_get_int(c->q, "fn", 9), nj_get_bool(c->q, "top", false), nj_get_bool(c->q, "left", false), err, sizeof err))
        return fail(c, 400, "%s", err);
    return true;
}

static bool parse_cell_ref(Ctx *c, const char *text, NsSheet **s, uint32_t *r, uint32_t *col)
{
    NsArea a;
    if (!text || !ns_parse_area(c->b, active(c->b), text, strlen(text), &a) || a.r1 != a.r2 || a.c1 != a.c2)
        return fail(c, 400, "\"%s\" must be a single cell reference", text ? text : "");
    *s = ns_book_sheet_by_id(c->b, a.sheet_id);
    *r = a.r1;
    *col = a.c1;
    return true;
}

static bool h_goal_seek(Ctx *c)
{
    NsSheet *ss, *bs;
    uint32_t sr, sc, br, bc;
    if (!parse_cell_ref(c, nj_get_str(c->q, "set", NULL), &ss, &sr, &sc)) return false;
    if (!parse_cell_ref(c, nj_get_str(c->q, "by", NULL), &bs, &br, &bc)) return false;
    double found;
    char err[256];
    if (!ns_goal_seek(c->b, ss, sr, sc, nj_get_num(c->q, "value", 0), bs, br, bc, &found, err, sizeof err)) return fail(c, 400, "%s", err);
    nj_set(c->res, "value", nj_num(found));
    NsValue v = ns_sheet_value(ss, sr, sc);
    if (v.t == NV_NUM) nj_set(c->res, "result", nj_num(v.n));
    snprintf(c->label, sizeof c->label, "Goal Seek");
    return true;
}

static bool h_data_table(Ctx *c)
{
    NsSheet *s = req_sheet(c);
    NsRect r;
    if (!s || !req_rect(c, "rect", &r)) return false;
    char err[256];
    if (!ns_data_table(c->b, s, r, nj_get_str(c->q, "rowInput", ""), nj_get_str(c->q, "colInput", ""), err, sizeof err)) return fail(c, 400, "%s", err);
    snprintf(c->label, sizeof c->label, "Data Table");
    return true;
}

static bool h_solver(Ctx *c)
{
    NsJson *spec = nj_get(c->q, "spec");
    if (!spec) return fail(c, 400, "\"spec\" is required");
    char err[256];
    NsJson *res = ns_solver(c->b, active(c->b), spec, err, sizeof err);
    if (!res) return fail(c, 400, "%s", err);
    nj_set(c->res, "result", res);
    /* Remember the model with the workbook. */
    nj_set(c->b->meta, "solver", nj_clone(spec));
    snprintf(c->label, sizeof c->label, "Solver");
    return true;
}

static bool h_analysis(Ctx *c)
{
    NsJson *spec = nj_get(c->q, "spec");
    char err[256];
    uint32_t id = !strcmp(nj_get_str(c->q, "kind", "tool"), "forecast") ? ns_forecast_sheet(c->b, spec, err, sizeof err) : ns_analysis_run(c->b, spec, err, sizeof err);
    if (!id) return fail(c, 400, "%s", err);
    nj_set(c->res, "sheet", nj_num(id));
    int idx = ns_book_sheet_index(c->b, id);
    if (idx >= 0) c->b->active = (uint32_t)idx;
    snprintf(c->label, sizeof c->label, "Analysis");
    return true;
}

/* Scenario Manager: book meta "scenarios". */
static bool h_scenario(Ctx *c)
{
    NsBook *b = c->b;
    const char *action = nj_get_str(c->q, "action", "add");
    NsJson *list = nj_ensure_arr(b->meta, "scenarios");
    const char *name = nj_get_str(c->q, "name", "");
    size_t idx = SIZE_MAX;
    for (size_t i = 0; i < list->count; i++) if (!ns_stricmp(nj_get_str(list->items[i], "name", ""), name)) idx = i;
    if (!strcmp(action, "add") || !strcmp(action, "update")) {
        const char *cells = nj_get_str(c->q, "cells", "");
        NsArea a;
        if (!*name) return fail(c, 400, "enter a scenario name");
        if (!ns_parse_area(b, active(b), cells, strlen(cells), &a)) return fail(c, 400, "the changing cells are not a valid reference");
        if ((uint64_t)(a.r2 - a.r1 + 1) * (a.c2 - a.c1 + 1) > 32) return fail(c, 400, "a scenario can change at most 32 cells");
        NsJson *vals = nj_get(c->q, "values");
        NsJson *sc = nj_obj();
        nj_set(sc, "name", nj_str(name));
        NsArea abs_a = a;
        char *t = ns_area_to_text(b, &abs_a, true, true);
        nj_set(sc, "cells", nj_str(t));
        free(t);
        NsJson *v = nj_arr();
        NsSheet *s = ns_book_sheet_by_id(b, a.sheet_id);
        size_t k = 0;
        for (uint32_t r = a.r1; r <= a.r2; r++)
            for (uint32_t col = a.c1; col <= a.c2; col++, k++) {
                if (vals && k < vals->count) nj_push(v, nj_clone(vals->items[k]));
                else {
                    char *in = ns_cell_input(b, s, r, col);
                    nj_push(v, nj_str(in));
                    free(in);
                }
            }
        nj_set(sc, "values", v);
        nj_set(sc, "comment", nj_str(nj_get_str(c->q, "comment", "")));
        if (idx != SIZE_MAX) { nj_free(list->items[idx]); list->items[idx] = sc; }
        else nj_push(list, sc);
        snprintf(c->label, sizeof c->label, "Scenario");
        return true;
    }
    if (!strcmp(action, "delete")) {
        if (idx == SIZE_MAX) return fail(c, 404, "scenario not found");
        nj_remove_at(list, idx);
        return true;
    }
    if (!strcmp(action, "show")) {
        if (idx == SIZE_MAX) return fail(c, 404, "scenario not found");
        NsJson *sc = list->items[idx];
        const char *cells = nj_get_str(sc, "cells", "");
        NsArea a;
        if (!ns_parse_area(b, active(b), cells, strlen(cells), &a)) return fail(c, 400, "the scenario cells no longer exist");
        NsSheet *s = ns_book_sheet_by_id(b, a.sheet_id);
        NsJson *vals = nj_get(sc, "values");
        size_t k = 0;
        for (uint32_t r = a.r1; r <= a.r2; r++)
            for (uint32_t col = a.c1; col <= a.c2; col++, k++) {
                const char *t = nj_as_str(nj_at(vals, k), "");
                char err[100];
                if (!*t) ns_clear_contents(b, s, r, col);
                else ns_set_input(b, s, r, col, t, strlen(t), false, err, sizeof err);
            }
        snprintf(c->label, sizeof c->label, "Show Scenario");
        return true;
    }
    if (!strcmp(action, "summary")) {
        const char *result = nj_get_str(c->q, "result", "");
        NsArea ra;
        bool has_result = *result && ns_parse_area(b, active(b), result, strlen(result), &ra);
        if (!list->count) return fail(c, 400, "there are no scenarios");
        /* Evaluate each scenario, then restore the current values. */
        char *uname = ns_book_unique_sheet_name(b, "Scenario Summary");
        NsSheet *out = ns_book_add_sheet(b, uname, (int)b->active + 1);
        free(uname);
        NsArena ar = {0};
        ns_set_value(b, out, 0, 0, nv_cstr(&ar, "Scenario Summary"));
        ns_set_value(b, out, 2, 1, nv_cstr(&ar, "Current Values:"));
        for (size_t i = 0; i < list->count; i++) ns_set_value(b, out, 2, 2 + (uint32_t)i, nv_cstr(&ar, nj_get_str(list->items[i], "name", "")));
        NsJson *first = list->items[0];
        const char *cells = nj_get_str(first, "cells", "");
        NsArea a;
        if (!ns_parse_area(b, active(b), cells, strlen(cells), &a)) { ns_arena_free(&ar); return fail(c, 400, "scenario cells are invalid"); }
        NsSheet *cs = ns_book_sheet_by_id(b, a.sheet_id);
        uint32_t row = 3;
        ns_set_value(b, out, row++, 0, nv_cstr(&ar, "Changing Cells:"));
        NsValue *saved = ns_alloc(sizeof(NsValue) * 64);
        size_t nsaved = 0;
        for (uint32_t r = a.r1; r <= a.r2; r++)
            for (uint32_t col = a.c1; col <= a.c2 && nsaved < 64; col++) {
                saved[nsaved++] = nv_copy_to(&ar, ns_sheet_value(cs, r, col));
                char *t = a1(r, col);
                ns_set_value(b, out, row, 1, nv_cstr(&ar, t));
                free(t);
                ns_set_value(b, out, row, 2 + (uint32_t)list->count, nv_blank());
                ns_set_value(b, out, row, 2, saved[nsaved - 1]);
                row++;
            }
        uint32_t result_row = row;
        if (has_result) ns_set_value(b, out, row++, 0, nv_cstr(&ar, "Result Cells:"));
        NsSheet *rsh = has_result ? ns_book_sheet_by_id(b, ra.sheet_id) : NULL;
        if (has_result) {
            uint32_t rr = result_row + 1;
            for (uint32_t r = ra.r1; r <= ra.r2; r++)
                for (uint32_t col = ra.c1; col <= ra.c2; col++, rr++) {
                    char *t = a1(r, col);
                    ns_set_value(b, out, rr, 1, nv_cstr(&ar, t));
                    free(t);
                    ns_set_value(b, out, rr, 2, nv_copy_to(&ar, ns_sheet_value(rsh, r, col)));
                }
        }
        for (size_t i = 0; i < list->count; i++) {
            NsJson *vals = nj_get(list->items[i], "values");
            size_t k = 0;
            for (uint32_t r = a.r1; r <= a.r2; r++)
                for (uint32_t col = a.c1; col <= a.c2; col++, k++) {
                    const char *t = nj_as_str(nj_at(vals, k), "");
                    char err[100];
                    ns_set_input(b, cs, r, col, t, strlen(t), false, err, sizeof err);
                    ns_set_value(b, out, 4 + (uint32_t)k, 3 + (uint32_t)i, ns_sheet_value(cs, r, col));
                }
            ns_recalc(b, true);
            if (has_result) {
                uint32_t rr = result_row + 1;
                for (uint32_t r = ra.r1; r <= ra.r2; r++)
                    for (uint32_t col = ra.c1; col <= ra.c2; col++, rr++)
                        ns_set_value(b, out, rr, 3 + (uint32_t)i, nv_copy_to(&ar, ns_sheet_value(rsh, r, col)));
            }
        }
        size_t k = 0;
        for (uint32_t r = a.r1; r <= a.r2; r++)
            for (uint32_t col = a.c1; col <= a.c2 && k < nsaved; col++, k++) ns_set_value(b, cs, r, col, saved[k]);
        free(saved);
        ns_arena_free(&ar);
        for (uint32_t col = 0; col < 3 + list->count; col++) { NsDim *d = ns_col_dim(out, col, true); if (d) d->size = 110; }
        nj_set(c->res, "sheet", nj_num(out->id));
        snprintf(c->label, sizeof c->label, "Scenario Summary");
        return true;
    }
    return fail(c, 400, "unknown scenario action");
}

/* ===================================================================== */
/* PivotTables and queries                                                */
/* ===================================================================== */

static bool h_pivot(Ctx *c)
{
    NsBook *b = c->b;
    const char *action = nj_get_str(c->q, "action", "create");
    NsJson *list = nj_ensure_arr(b->meta, "pivots");
    char err[512];
    if (!strcmp(action, "create")) {
        NsJson *spec = nj_clone(nj_get(c->q, "spec"));
        if (!spec || spec->type != NJ_OBJ) { nj_free(spec); return fail(c, 400, "\"spec\" is required"); }
        char id[20];
        new_id(id, sizeof id);
        nj_set(spec, "id", nj_str(id));
        if (!nj_get(spec, "name")) {
            char nm[32];
            snprintf(nm, sizeof nm, "PivotTable%zu", list->count + 1);
            nj_set(spec, "name", nj_str(nm));
        }
        if (!nj_get(spec, "sheet")) {
            char *nm = ns_book_unique_sheet_name(b, "Pivot");
            NsSheet *ns = ns_book_add_sheet(b, nm, (int)b->active);
            free(nm);
            if (!ns) { nj_free(spec); return fail(c, 400, "could not add a sheet"); }
            nj_set(spec, "sheet", nj_num(ns->id));
            nj_set(spec, "r", nj_num(2));
            nj_set(spec, "c", nj_num(0));
            b->active = (uint32_t)ns_book_sheet_index(b, ns->id);
        }
        if (!ns_pivot_refresh(b, spec, err, sizeof err)) { nj_free(spec); return fail(c, 400, "%s", err); }
        nj_push(list, spec);
        nj_set(c->res, "pivot", nj_clone(spec));
        snprintf(c->label, sizeof c->label, "Insert PivotTable");
        return true;
    }
    if (!strcmp(action, "refreshAll")) {
        for (size_t i = 0; i < list->count; i++)
            if (!ns_pivot_refresh(b, list->items[i], err, sizeof err)) return fail(c, 400, "%s: %s", nj_get_str(list->items[i], "name", ""), err);
        snprintf(c->label, sizeof c->label, "Refresh");
        return true;
    }
    size_t idx;
    NsJson *pv = find_pivot(b, nj_get_str(c->q, "id", ""), &idx);
    if (!pv) return fail(c, 404, "the PivotTable does not exist");
    NsSheet *dst = ns_book_sheet_by_id(b, (uint32_t)nj_get_int(pv, "sheet", 0));
    if (dst && sheet_protected(dst) && !sheet_allows(dst, "pivotTables")) return fail(c, 403, "PivotTables cannot be changed on this protected sheet");
    if (!strcmp(action, "update")) {
        NsJson *patch = nj_get(c->q, "patch");
        NsJson *backup = nj_clone(pv);
        for (size_t i = 0; patch && i < patch->count; i++) {
            if (!strcmp(patch->keys[i], "id") || !strcmp(patch->keys[i], "extent")) continue;
            if (patch->items[i]->type == NJ_NULL) nj_remove_key(pv, patch->keys[i]);
            else nj_set(pv, patch->keys[i], nj_clone(patch->items[i]));
        }
        if (!ns_pivot_refresh(b, pv, err, sizeof err)) {
            nj_free(list->items[idx]);
            list->items[idx] = backup;
            return fail(c, 400, "%s", err);
        }
        nj_free(backup);
        nj_set(c->res, "pivot", nj_clone(pv));
        snprintf(c->label, sizeof c->label, "PivotTable");
        return true;
    }
    if (!strcmp(action, "refresh")) {
        if (!ns_pivot_refresh(b, pv, err, sizeof err)) return fail(c, 400, "%s", err);
        nj_set(c->res, "pivot", nj_clone(pv));
        snprintf(c->label, sizeof c->label, "Refresh");
        return true;
    }
    if (!strcmp(action, "delete")) {
        NsJson *ext = nj_get(pv, "extent");
        if (dst && ext && ext->count == 4) {
            NsRect r = {(uint32_t)nj_as_num(ext->items[0], 0), (uint32_t)nj_as_num(ext->items[1], 0), (uint32_t)nj_as_num(ext->items[2], 0), (uint32_t)nj_as_num(ext->items[3], 0)};
            for (uint32_t row = r.r1; row <= r.r2; row++)
                for (uint32_t col = r.c1; col <= r.c2; col++) { ns_clear_contents(b, dst, row, col); ns_set_cell_style(dst, row, col, 0); }
        }
        /* Slicers and charts bound to it go too. */
        char pid[64];
        snprintf(pid, sizeof pid, "%s", nj_get_str(pv, "id", ""));
        for (size_t i = 0; i < b->nsheets; i++) {
            NsJson *objs = nj_get(b->sheets[i]->meta, "objects");
            for (size_t k = objs ? objs->count : 0; k-- > 0;)
                if (!strcmp(nj_get_str(objs->items[k], "pivot", ""), pid)) nj_remove_at(objs, k);
        }
        nj_remove_at(list, idx);
        snprintf(c->label, sizeof c->label, "Delete PivotTable");
        return true;
    }
    return fail(c, 400, "unknown PivotTable action");
}

static NsJson *find_query_spec(NsBook *b, const char *name, size_t *index)
{
    NsJson *qs = nj_get(b->meta, "queries");
    for (size_t i = 0; qs && i < qs->count; i++)
        if (!ns_stricmp(nj_get_str(qs->items[i], "name", ""), name)) { if (index) *index = i; return qs->items[i]; }
    return NULL;
}

static bool h_query(Ctx *c)
{
    NsBook *b = c->b;
    const char *action = nj_get_str(c->q, "action", "add");
    NsJson *list = nj_ensure_arr(b->meta, "queries");
    char err[512];
    if (!strcmp(action, "add")) {
        NsJson *q = nj_clone(nj_get(c->q, "query"));
        if (!q || q->type != NJ_OBJ) { nj_free(q); return fail(c, 400, "\"query\" is required"); }
        const char *nm = nj_get_str(q, "name", "Query");
        char unique[128];
        snprintf(unique, sizeof unique, "%s", nm);
        for (int k = 2; find_query_spec(b, unique, NULL) && k < 1000; k++) snprintf(unique, sizeof unique, "%s (%d)", nm, k);
        nj_set(q, "name", nj_str(unique));
        nj_push(list, q);
        if (!ns_query_run(b, q, err, sizeof err)) {
            nj_remove_at(list, list->count - 1);
            return fail(c, 400, "%s", err);
        }
        nj_set(c->res, "query", nj_clone(q));
        snprintf(c->label, sizeof c->label, "Load Query");
        return true;
    }
    if (!strcmp(action, "refreshAll")) {
        for (size_t i = 0; i < list->count; i++)
            if (!ns_query_run(b, list->items[i], err, sizeof err)) return fail(c, 400, "%s: %s", nj_get_str(list->items[i], "name", ""), err);
        NsJson *pv = nj_get(b->meta, "pivots");
        for (size_t i = 0; pv && i < pv->count; i++)
            if (!ns_pivot_refresh(b, pv->items[i], err, sizeof err)) return fail(c, 400, "%s: %s", nj_get_str(pv->items[i], "name", ""), err);
        snprintf(c->label, sizeof c->label, "Refresh All");
        return true;
    }
    size_t idx;
    NsJson *q = find_query_spec(b, nj_get_str(c->q, "name", ""), &idx);
    if (!q) return fail(c, 404, "the query does not exist");
    if (!strcmp(action, "update")) {
        NsJson *nq = nj_clone(nj_get(c->q, "query"));
        if (!nq || nq->type != NJ_OBJ) { nj_free(nq); return fail(c, 400, "\"query\" is required"); }
        nj_set(nq, "name", nj_str(nj_get_str(q, "name", "")));
        if (nj_get(q, "load") && !nj_get(nq, "load")) nj_set(nq, "load", nj_clone(nj_get(q, "load")));
        else if (nj_get(q, "load") && nj_get(nq, "load")) {
            NsJson *ol = nj_get(q, "load"), *nl = nj_get(nq, "load");
            if (!nj_get(nl, "table") && nj_get(ol, "table")) nj_set(nl, "table", nj_clone(nj_get(ol, "table")));
            if (!nj_get(nl, "sheet") && nj_get(ol, "sheet")) nj_set(nl, "sheet", nj_clone(nj_get(ol, "sheet")));
        }
        NsJson *old = list->items[idx];
        list->items[idx] = nq;
        if (!ns_query_run(b, nq, err, sizeof err)) {
            list->items[idx] = old;
            nj_free(nq);
            return fail(c, 400, "%s", err);
        }
        nj_free(old);
        nj_set(c->res, "query", nj_clone(nq));
        snprintf(c->label, sizeof c->label, "Edit Query");
        return true;
    }
    if (!strcmp(action, "refresh")) {
        if (!ns_query_run(b, q, err, sizeof err)) return fail(c, 400, "%s", err);
        snprintf(c->label, sizeof c->label, "Refresh");
        return true;
    }
    if (!strcmp(action, "delete")) {
        nj_remove_at(list, idx);
        snprintf(c->label, sizeof c->label, "Delete Query");
        return true;
    }
    return fail(c, 400, "unknown query action");
}

/* ===================================================================== */
/* Tables                                                                 */
/* ===================================================================== */

static NsJson *find_table(NsBook *b, const char *name, NsSheet **owner, size_t *index)
{
    for (size_t i = 0; i < b->nsheets; i++) {
        NsJson *t = nj_get(b->sheets[i]->meta, "tables");
        for (size_t k = 0; t && k < t->count; k++)
            if (!ns_stricmp(nj_get_str(t->items[k], "name", ""), name)) {
                if (owner) *owner = b->sheets[i];
                if (index) *index = k;
                return t->items[k];
            }
    }
    return NULL;
}

static bool name_taken(NsBook *b, const char *name)
{
    return find_table(b, name, NULL, NULL) || ns_name_find(b, name, strlen(name), 0);
}

static bool table_rect(NsBook *b, NsSheet *s, NsJson *t, NsRect *r)
{
    const char *ref = nj_get_str(t, "ref", "");
    NsArea a;
    if (!ns_parse_area(b, s, ref, strlen(ref), &a)) return false;
    *r = (NsRect){a.r1, a.c1, a.r2, a.c2};
    return true;
}

/* Rewrites formula text that names a table: "Old[" -> "New[". */
static void rename_in_formulas(NsBook *b, const char *old, const char *nw)
{
    size_t ol = strlen(old);
    for (size_t i = 0; i < b->nformulas; i++) {
        NsFormula *f = b->formulas[i];
        const char *t = f->text;
        bool hit = false;
        for (const char *p = t; *p && !hit; p++)
            if (!ns_strcasecmp_n(p, NS_MIN(ol, strlen(p)), old, ol) && p[ol] == '[') hit = true;
        if (!hit) continue;
        NsBuf o = {0};
        bool instr = false;
        for (const char *p = t; *p;) {
            if (*p == '"') instr = !instr;
            if (!instr && !ns_strcasecmp_n(p, NS_MIN(ol, strlen(p)), old, ol) && p[ol] == '[' && (p == t || !(isalnum((unsigned char)p[-1]) || p[-1] == '_'))) {
                nsb_puts(&o, nw);
                p += ol;
            } else nsb_putc(&o, *p++);
        }
        char err[100];
        NsSheet *s = f->sheet;
        uint32_t r = f->row, col = f->col;
        char *text = nsb_detach(&o);
        ns_set_formula(b, s, r, col, text, strlen(text), err, sizeof err);
        free(text);
        i = 0; /* the formula list was modified */
        if (b->nformulas == 0) break;
    }
}

/* Replaces structured references to a table with A1 references. */
static void struct_to_a1(NsBook *b, NsNode *n, NsSheet *home, uint32_t row, uint32_t col, const char *table, bool *changed)
{
    if (!n) return;
    if (n->kind == NN_STRUCT && n->u.st.table && !ns_stricmp(n->u.st.table, table)) {
        NsArea a;
        if (ns_table_area(b, home, row, col, n, &a)) {
            n->kind = NN_REF;
            n->flags = NS_REF_ABS_C1 | NS_REF_ABS_R1 | NS_REF_ABS_C2 | NS_REF_ABS_R2;
            if (a.r1 != a.r2 || a.c1 != a.c2) n->flags |= NS_REF_AREA;
            if (a.sheet_id != home->id) n->flags |= NS_REF_SHEET;
            n->u.ref.sheet_id = a.sheet_id;
            n->u.ref.r1 = a.r1;
            n->u.ref.c1 = a.c1;
            n->u.ref.r2 = a.r2;
            n->u.ref.c2 = a.c2;
            *changed = true;
        }
        return;
    }
    uint32_t count = n->kind == NN_CALL ? n->n + 1 : n->n;
    if (n->kind == NN_NUM || n->kind == NN_STR || n->kind == NN_BOOL || n->kind == NN_ERR || n->kind == NN_REF || n->kind == NN_NAME || n->kind == NN_MISSING) return;
    for (uint32_t i = 0; n->args && i < count; i++) struct_to_a1(b, n->args[i], home, row, col, table, changed);
}

static void convert_struct_refs(NsBook *b, const char *table)
{
    size_t n = b->nformulas;
    NsFormula **list = ns_alloc(sizeof(NsFormula *) * (n + 1));
    memcpy(list, b->formulas, sizeof(NsFormula *) * n);
    typedef struct { NsSheet *s; uint32_t r, c; char *text; } Pending;
    Pending *pend = ns_alloc(sizeof(Pending) * (n + 1));
    size_t np = 0;
    for (size_t i = 0; i < n; i++) {
        NsFormula *f = list[i];
        NsArena a = {0};
        NsParseError pe;
        NsNode *root = ns_parse_formula(b, f->sheet, f->row, f->col, f->text, strlen(f->text), &a, &pe);
        bool changed = false;
        if (root) struct_to_a1(b, root, f->sheet, f->row, f->col, table, &changed);
        if (changed) {
            pend[np].s = f->sheet;
            pend[np].r = f->row;
            pend[np].c = f->col;
            pend[np].text = ns_formula_to_text(b, f->sheet, root, 0, 0);
            np++;
        }
        ns_arena_free(&a);
    }
    for (size_t i = 0; i < np; i++) {
        char err[100];
        ns_set_formula(b, pend[i].s, pend[i].r, pend[i].c, pend[i].text, strlen(pend[i].text), err, sizeof err);
        free(pend[i].text);
    }
    free(pend);
    free(list);
}

static const char *totals_formula_fn(const char *fn)
{
    if (!strcmp(fn, "sum")) return "109";
    if (!strcmp(fn, "average")) return "101";
    if (!strcmp(fn, "count")) return "103";
    if (!strcmp(fn, "countNums")) return "102";
    if (!strcmp(fn, "max")) return "104";
    if (!strcmp(fn, "min")) return "105";
    if (!strcmp(fn, "stdDev")) return "107";
    if (!strcmp(fn, "var")) return "110";
    return NULL;
}

static void write_totals(NsBook *b, NsSheet *s, NsJson *t, NsRect r)
{
    NsJson *cols = nj_get(t, "columns");
    const char *tname = nj_get_str(t, "name", "");
    NsArena a = {0};
    for (uint32_t col = r.c1; col <= r.c2; col++) {
        NsJson *tc = nj_at(cols, col - r.c1);
        const char *fn = nj_get_str(tc, "totalsFn", col == r.c2 ? "sum" : "none");
        const char *lbl = nj_get_str(tc, "totalsLabel", NULL);
        ns_clear_contents(b, s, r.r2, col);
        if (col == r.c1 && !strcmp(fn, "none")) { ns_set_value(b, s, r.r2, col, nv_cstr(&a, lbl ? lbl : "Total")); continue; }
        if (lbl) { ns_set_value(b, s, r.r2, col, nv_cstr(&a, lbl)); continue; }
        const char *code = totals_formula_fn(fn);
        if (!code) continue;
        NsBuf f = {0};
        nsb_printf(&f, "SUBTOTAL(%s,%s[%s])", code, tname, nj_get_str(tc, "name", ""));
        char err[100];
        ns_set_formula(b, s, r.r2, col, f.data, f.len, err, sizeof err);
        nsb_free(&f);
        if (tc) nj_set(tc, "totalsFn", nj_str(fn));
    }
    ns_arena_free(&a);
}

static bool h_table(Ctx *c)
{
    NsBook *b = c->b;
    const char *action = nj_get_str(c->q, "action", "create");
    if (!strcmp(action, "create")) {
        NsSheet *s = req_sheet(c);
        NsRect r;
        if (!s || !req_rect(c, "rect", &r)) return false;
        if (r.r1 == r.r2 && r.c1 == r.c2) r = current_region(s, r.r1, r.c1);
        r = full_cols(r) || full_rows(r) ? clip_used(s, r) : r;
        if (r.c2 - r.c1 >= 16384) return fail(c, 400, "the table is too wide");
        /* No overlap with other tables, merges or spills. */
        NsJson *tables = nj_ensure_arr(s->meta, "tables");
        for (size_t i = 0; i < tables->count; i++) {
            NsRect t;
            if (table_rect(b, s, tables->items[i], &t) && t.r1 <= r.r2 && t.r2 >= r.r1 && t.c1 <= r.c2 && t.c2 >= r.c1)
                return fail(c, 400, "a table cannot overlap another table");
        }
        for (size_t i = 0; i < s->nmerges; i++) {
            NsRect m = s->merges[i];
            if (m.r1 <= r.r2 && m.r2 >= r.r1 && m.c1 <= r.c2 && m.c2 >= r.c1) return fail(c, 400, "a table cannot contain merged cells");
        }
        bool header = nj_get_bool(c->q, "header", true);
        NsArena a = {0};
        if (!header) {
            NsRect shift = {r.r1, r.c1, r.r1, r.c2};
            if (!ns_shift_cells_down(b, s, shift)) { ns_arena_free(&a); return fail(c, 400, "cannot insert a header row here"); }
            r.r2++;
            for (uint32_t col = r.c1; col <= r.c2; col++) {
                char buf[32];
                snprintf(buf, sizeof buf, "Column%u", col - r.c1 + 1);
                ns_set_value(b, s, r.r1, col, nv_cstr(&a, buf));
            }
        }
        if (r.r2 == r.r1) r.r2++; /* at least one data row */
        NsJson *cols = nj_arr();
        for (uint32_t col = r.c1; col <= r.c2; col++) {
            char *h = ns_cell_display(b, s, r.r1, col, NULL);
            char name[300];
            snprintf(name, sizeof name, "%.255s", *h ? h : "Column");
            if (!*h) snprintf(name, sizeof name, "Column%u", col - r.c1 + 1);
            /* Column names are unique within a table. */
            char base[256];
            snprintf(base, sizeof base, "%.255s", name);
            for (int k = 2; k < 10000; k++) {
                bool dup = false;
                for (size_t i = 0; i < cols->count; i++) if (!ns_stricmp(nj_get_str(cols->items[i], "name", ""), name)) dup = true;
                if (!dup) break;
                snprintf(name, sizeof name, "%.255s%d", base, k);
            }
            /* Headers are always text. */
            ns_set_value(b, s, r.r1, col, nv_cstr(&a, name));
            free(h);
            NsJson *tc = nj_obj();
            nj_set(tc, "name", nj_str(name));
            nj_push(cols, tc);
        }
        ns_arena_free(&a);
        char tname[64];
        const char *want = nj_get_str(c->q, "name", NULL);
        if (want && *want) {
            if (!ns_name_valid(want, strlen(want)) || name_taken(b, want)) { nj_free(cols); return fail(c, 400, "the table name is not valid or already used"); }
            snprintf(tname, sizeof tname, "%s", want);
        } else {
            for (int k = 1; k < 100000; k++) {
                snprintf(tname, sizeof tname, "Table%d", k);
                if (!name_taken(b, tname)) break;
            }
        }
        NsJson *t = nj_obj();
        nj_set(t, "name", nj_str(tname));
        char *ref = rect_a1(r);
        nj_set(t, "ref", nj_str(ref));
        free(ref);
        nj_set(t, "header", nj_bool(true));
        nj_set(t, "totals", nj_bool(false));
        nj_set(t, "columns", cols);
        nj_set(t, "style", nj_str(nj_get_str(c->q, "style", "TableStyleMedium2")));
        nj_set(t, "bandedRows", nj_bool(true));
        nj_set(t, "filterButton", nj_bool(true));
        nj_push(tables, t);
        if (!nj_get(s->meta, "filter")) {
            NsJson *f = nj_obj();
            char *fr = rect_a1(r);
            nj_set(f, "ref", nj_str(fr));
            free(fr);
            nj_set(f, "columns", nj_arr());
            nj_set(f, "table", nj_str(tname));
            nj_set(s->meta, "filter", f);
        }
        ns_book_reparse_all(b);
        nj_set(c->res, "name", nj_str(tname));
        nj_set(c->res, "rect", rect_json(r));
        snprintf(c->label, sizeof c->label, "Format as Table");
        return true;
    }
    NsSheet *s;
    size_t idx;
    NsJson *t = find_table(b, nj_get_str(c->q, "name", ""), &s, &idx);
    if (!t) return fail(c, 404, "the table does not exist");
    NsRect r;
    if (!table_rect(b, s, t, &r)) return fail(c, 400, "the table range is invalid");
    if (!strcmp(action, "update")) {
        NsJson *patch = nj_get(c->q, "patch");
        const char *nn = nj_get_str(patch, "name", NULL);
        if (nn && ns_stricmp(nn, nj_get_str(t, "name", ""))) {
            if (!ns_name_valid(nn, strlen(nn)) || name_taken(b, nn)) return fail(c, 400, "the table name is not valid or already used");
            char old[256];
            snprintf(old, sizeof old, "%s", nj_get_str(t, "name", ""));
            nj_set(t, "name", nj_str(nn));
            ns_book_reparse_all(b);
            rename_in_formulas(b, old, nn);
            NsJson *f = nj_get(s->meta, "filter");
            if (f && !ns_stricmp(nj_get_str(f, "table", ""), old)) nj_set(f, "table", nj_str(nn));
        }
        static const char *const flags[] = {"bandedRows", "bandedCols", "firstCol", "lastCol", "filterButton", "style"};
        for (size_t i = 0; i < NS_COUNT(flags); i++)
            if (nj_get(patch, flags[i])) nj_set(t, flags[i], nj_clone(nj_get(patch, flags[i])));
        NsJson *pcols = nj_get(patch, "columns");
        NsJson *cols = nj_get(t, "columns");
        for (size_t i = 0; pcols && i < pcols->count && cols && i < cols->count; i++) {
            NsJson *pc = pcols->items[i];
            if (pc->type != NJ_OBJ) continue;
            if (nj_get(pc, "totalsFn")) nj_set(cols->items[i], "totalsFn", nj_clone(nj_get(pc, "totalsFn")));
        }
        NsJson *totals = nj_get(patch, "totals");
        bool had = nj_get_bool(t, "totals", false);
        if (totals) {
            bool want = nj_as_num(totals, 0) != 0 || (totals->type == NJ_BOOL && totals->b);
            if (want && !had) {
                if (r.r2 + 1 >= NS_MAX_ROWS) return fail(c, 400, "no room for a totals row");
                for (uint32_t col = r.c1; col <= r.c2; col++) {
                    NsCell *cell = ns_cell_get(s, r.r2 + 1, col);
                    if (cell && ns_cell_has_content(cell)) {
                        /* Make room like other programs do. */
                        NsRect sh = {r.r2 + 1, r.c1, r.r2 + 1, r.c2};
                        if (!ns_shift_cells_down(b, s, sh)) return fail(c, 400, "the row below the table is not empty");
                        break;
                    }
                }
                r.r2++;
                char *ref = rect_a1(r);
                nj_set(t, "ref", nj_str(ref));
                free(ref);
                nj_set(t, "totals", nj_bool(true));
                ns_book_reparse_all(b);
                write_totals(b, s, t, r);
            } else if (!want && had) {
                for (uint32_t col = r.c1; col <= r.c2; col++) ns_clear_contents(b, s, r.r2, col);
                r.r2--;
                char *ref = rect_a1(r);
                nj_set(t, "ref", nj_str(ref));
                free(ref);
                nj_set(t, "totals", nj_bool(false));
                ns_book_reparse_all(b);
            }
        } else if (had && pcols) {
            write_totals(b, s, t, r);
        }
        snprintf(c->label, sizeof c->label, "Table");
        return true;
    }
    if (!strcmp(action, "resize")) {
        NsRect nr;
        if (!req_rect(c, "rect", &nr)) return false;
        if (nr.r1 != r.r1 || nr.c1 > r.c2) return fail(c, 400, "the header row must stay in the same row and overlap the table");
        NsJson *cols = nj_get(t, "columns");
        NsArena a = {0};
        NsJson *ncols = nj_arr();
        for (uint32_t col = nr.c1; col <= nr.c2; col++) {
            if (col >= r.c1 && col <= r.c2 && nj_at(cols, col - r.c1)) nj_push(ncols, nj_clone(nj_at(cols, col - r.c1)));
            else {
                char *h = ns_cell_display(b, s, nr.r1, col, NULL);
                char name[256];
                if (*h) snprintf(name, sizeof name, "%s", h);
                else snprintf(name, sizeof name, "Column%u", col - nr.c1 + 1);
                free(h);
                ns_set_value(b, s, nr.r1, col, nv_cstr(&a, name));
                NsJson *tc = nj_obj();
                nj_set(tc, "name", nj_str(name));
                nj_push(ncols, tc);
            }
        }
        ns_arena_free(&a);
        nj_set(t, "columns", ncols);
        char *ref = rect_a1(nr);
        nj_set(t, "ref", nj_str(ref));
        free(ref);
        ns_book_reparse_all(b);
        snprintf(c->label, sizeof c->label, "Resize Table");
        return true;
    }
    if (!strcmp(action, "convert") || !strcmp(action, "delete")) {
        char name[256];
        snprintf(name, sizeof name, "%s", nj_get_str(t, "name", ""));
        convert_struct_refs(b, name);
        if (!strcmp(action, "delete"))
            for (uint32_t row = r.r1; row <= r.r2; row++)
                for (uint32_t col = r.c1; col <= r.c2; col++) ns_clear_contents(b, s, row, col);
        nj_remove_at(nj_get(s->meta, "tables"), idx);
        NsJson *f = nj_get(s->meta, "filter");
        if (f && !ns_stricmp(nj_get_str(f, "table", ""), name)) {
            nj_remove_key(s->meta, "filter");
            ns_filter_apply(b, s);
        }
        ns_book_reparse_all(b);
        snprintf(c->label, sizeof c->label, "Convert to Range");
        return true;
    }
    return fail(c, 400, "unknown table action");
}

/* ===================================================================== */
/* Names                                                                  */
/* ===================================================================== */

static bool h_name(Ctx *c)
{
    NsBook *b = c->b;
    const char *action = nj_get_str(c->q, "action", "set");
    char err[256];
    if (!strcmp(action, "set")) {
        const char *name = nj_get_str(c->q, "name", "");
        const char *formula = nj_get_str(c->q, "formula", "");
        uint32_t scope = (uint32_t)nj_get_int(c->q, "scope", 0);
        if (!ns_name_valid(name, strlen(name))) return fail(c, 400, "\"%s\" is not a valid name", name);
        if (find_table(b, name, NULL, NULL)) return fail(c, 400, "a table already uses the name \"%s\"", name);
        NsJson *old = nj_get(c->q, "old");
        if (old) {
            const char *on = nj_get_str(old, "name", "");
            uint32_t os = (uint32_t)nj_get_int(old, "scope", 0);
            if (ns_stricmp(on, name) || os != scope) {
                if (ns_name_find(b, name, strlen(name), scope) && ns_name_find(b, name, strlen(name), scope)->scope == scope)
                    return fail(c, 400, "the name \"%s\" already exists", name);
                ns_name_delete(b, on, os);
            }
        }
        if (formula[0] == '=') formula++;
        if (!ns_name_set(b, name, scope, formula, nj_get_str(c->q, "comment", NULL), err, sizeof err)) return fail(c, 400, "%s", err);
        ns_book_reparse_all(b);
        snprintf(c->label, sizeof c->label, "Define Name");
        return true;
    }
    if (!strcmp(action, "delete")) {
        if (!ns_name_delete(b, nj_get_str(c->q, "name", ""), (uint32_t)nj_get_int(c->q, "scope", 0))) return fail(c, 404, "the name does not exist");
        ns_book_reparse_all(b);
        snprintf(c->label, sizeof c->label, "Delete Name");
        return true;
    }
    if (!strcmp(action, "fromSelection")) {
        NsSheet *s = req_sheet(c);
        NsRect r;
        if (!s || !req_rect(c, "rect", &r)) return false;
        bool top = nj_get_bool(c->q, "top", false), left = nj_get_bool(c->q, "left", false), bottom = nj_get_bool(c->q, "bottom", false), right = nj_get_bool(c->q, "right", false);
        size_t made = 0;
        for (int pass = 0; pass < 4; pass++) {
            bool on = pass == 0 ? top : pass == 1 ? left : pass == 2 ? bottom : right;
            if (!on) continue;
            bool by_col = pass == 0 || pass == 2;
            uint32_t n = by_col ? r.c2 - r.c1 + 1 : r.r2 - r.r1 + 1;
            for (uint32_t i = 0; i < n; i++) {
                uint32_t lr = by_col ? (pass == 0 ? r.r1 : r.r2) : r.r1 + i, lc = by_col ? r.c1 + i : (pass == 1 ? r.c1 : r.c2);
                char *label = ns_cell_display(b, s, lr, lc, NULL);
                /* Labels become names: spaces turn into underscores. */
                for (char *p = label; *p; p++) if (*p == ' ' || *p == '-') *p = '_';
                if (*label && isdigit((unsigned char)label[0])) { char *t = ns_alloc(strlen(label) + 2); t[0] = '_'; strcpy(t + 1, label); free(label); label = t; }
                if (*label && ns_name_valid(label, strlen(label))) {
                    NsArea a = {s->id, by_col ? r.r1 + (pass == 0 ? 1 : 0) : r.r1 + i, by_col ? r.c1 + i : r.c1 + (pass == 1 ? 1 : 0),
                                by_col ? r.r2 - (pass == 2 ? 1 : 0) : r.r1 + i, by_col ? r.c1 + i : r.c2 - (pass == 3 ? 1 : 0)};
                    char *ref = ns_area_to_text(b, &a, true, true);
                    if (ns_name_set(b, label, 0, ref, NULL, err, sizeof err)) made++;
                    free(ref);
                }
                free(label);
            }
        }
        ns_book_reparse_all(b);
        nj_set(c->res, "created", nj_num((double)made));
        snprintf(c->label, sizeof c->label, "Create Names");
        return true;
    }
    return fail(c, 400, "unknown name action");
}

/* ===================================================================== */
/* Conditional formatting and validation                                  */
/* ===================================================================== */

static bool sqref_intersects(NsBook *b, NsSheet *s, const char *sq, const NsRect *rs, size_t n)
{
    size_t i = 0, len = strlen(sq);
    while (i < len) {
        while (i < len && sq[i] == ' ') i++;
        size_t st = i;
        while (i < len && sq[i] != ' ') i++;
        NsArea a;
        if (i > st && ns_parse_area(b, s, sq + st, i - st, &a))
            for (size_t k = 0; k < n; k++)
                if (a.r1 <= rs[k].r2 && a.r2 >= rs[k].r1 && a.c1 <= rs[k].c2 && a.c2 >= rs[k].c1) return true;
    }
    return false;
}

static char *ranges_text(const NsRect *rs, size_t n)
{
    NsBuf o = {0};
    for (size_t i = 0; i < n; i++) {
        char *t;
        if (full_cols(rs[i])) {
            char a[8], z[8];
            ns_col_name(rs[i].c1, a);
            ns_col_name(rs[i].c2, z);
            nsb_printf(&o, "%s%s:%s", i ? " " : "", a, z);
            continue;
        }
        if (full_rows(rs[i])) { nsb_printf(&o, "%s%u:%u", i ? " " : "", rs[i].r1 + 1, rs[i].r2 + 1); continue; }
        t = rect_a1(rs[i]);
        nsb_printf(&o, "%s%s", i ? " " : "", t);
        free(t);
    }
    return nsb_detach(&o);
}

static bool h_cf(Ctx *c)
{
    NsSheet *s = req_sheet(c);
    if (!s) return false;
    if (sheet_protected(s) && !sheet_allows(s, "formatCells")) return fail(c, 403, "this protected sheet does not allow formatting");
    const char *action = nj_get_str(c->q, "action", "add");
    NsJson *list = nj_ensure_arr(s->meta, "cf");
    if (!strcmp(action, "add")) {
        NsJson *rule = nj_clone(nj_get(c->q, "rule"));
        if (!rule || rule->type != NJ_OBJ) { nj_free(rule); return fail(c, 400, "\"rule\" is required"); }
        if (!nj_get(rule, "sqref")) {
            NsRect *rs;
            size_t n = req_ranges(c, &rs);
            if (!n) { nj_free(rule); return false; }
            char *t = ranges_text(rs, n);
            nj_set(rule, "sqref", nj_str(t));
            free(t);
            free(rs);
        }
        /* New rules take precedence. */
        for (size_t i = 0; i < list->count; i++) nj_set(list->items[i], "priority", nj_num(nj_get_num(list->items[i], "priority", 1) + 1));
        nj_set(rule, "priority", nj_num(1));
        nj_push(list, rule);
        snprintf(c->label, sizeof c->label, "Conditional Formatting");
        c->b->version++;
        return true;
    }
    if (!strcmp(action, "update")) {
        size_t i = (size_t)nj_get_int(c->q, "index", -1);
        if (i >= list->count) return fail(c, 404, "the rule does not exist");
        NsJson *rule = nj_clone(nj_get(c->q, "rule"));
        if (!rule || rule->type != NJ_OBJ) { nj_free(rule); return fail(c, 400, "\"rule\" is required"); }
        if (!nj_get(rule, "priority")) nj_set(rule, "priority", nj_num(nj_get_num(list->items[i], "priority", 1)));
        nj_free(list->items[i]);
        list->items[i] = rule;
        snprintf(c->label, sizeof c->label, "Conditional Formatting");
        c->b->version++;
        return true;
    }
    if (!strcmp(action, "delete")) {
        size_t i = (size_t)nj_get_int(c->q, "index", -1);
        if (i >= list->count) return fail(c, 404, "the rule does not exist");
        nj_remove_at(list, i);
        c->b->version++;
        return true;
    }
    if (!strcmp(action, "move")) {
        size_t i = (size_t)nj_get_int(c->q, "index", -1);
        if (i >= list->count) return fail(c, 404, "the rule does not exist");
        int dir = (int)nj_get_int(c->q, "dir", -1);
        /* Swap priority with the neighbour in priority order. */
        double p = nj_get_num(list->items[i], "priority", 1);
        size_t best = SIZE_MAX;
        double bp = 0;
        for (size_t k = 0; k < list->count; k++) {
            double q = nj_get_num(list->items[k], "priority", 1);
            if (k == i) continue;
            if (dir < 0 ? q < p && (best == SIZE_MAX || q > bp) : q > p && (best == SIZE_MAX || q < bp)) { best = k; bp = q; }
        }
        if (best != SIZE_MAX) {
            nj_set(list->items[i], "priority", nj_num(bp));
            nj_set(list->items[best], "priority", nj_num(p));
        }
        c->b->version++;
        return true;
    }
    if (!strcmp(action, "clear")) {
        if (nj_get_bool(c->q, "all", false)) nj_set(s->meta, "cf", nj_arr());
        else {
            NsRect *rs;
            size_t n = req_ranges(c, &rs);
            if (!n) return false;
            for (size_t i = list->count; i-- > 0;)
                if (sqref_intersects(c->b, s, nj_get_str(list->items[i], "sqref", ""), rs, n)) nj_remove_at(list, i);
            free(rs);
        }
        snprintf(c->label, sizeof c->label, "Clear Rules");
        c->b->version++;
        return true;
    }
    return fail(c, 400, "unknown rule action");
}

static bool h_validation(Ctx *c)
{
    NsSheet *s = req_sheet(c);
    if (!s) return false;
    NsRect *rs;
    size_t n = req_ranges(c, &rs);
    if (!n) return false;
    if (!check_cells_editable(c, s, rs[0])) { free(rs); return false; }
    NsJson *list = nj_ensure_arr(s->meta, "validations");
    for (size_t i = list->count; i-- > 0;)
        if (sqref_intersects(c->b, s, nj_get_str(list->items[i], "sqref", ""), rs, n)) nj_remove_at(list, i);
    NsJson *rule = nj_get(c->q, "rule");
    if (rule && rule->type == NJ_OBJ && strcmp(nj_get_str(rule, "type", "any"), "any")) {
        NsJson *copy = nj_clone(rule);
        char *t = ranges_text(rs, n);
        nj_set(copy, "sqref", nj_str(t));
        free(t);
        nj_push(list, copy);
    }
    free(rs);
    snprintf(c->label, sizeof c->label, "Data Validation");
    c->b->version++;
    return true;
}

/* ===================================================================== */
/* Notes, comments, links                                                 */
/* ===================================================================== */

static NsJson *mentions_of(const char *text)
{
    NsJson *m = nj_arr();
    for (const char *p = text; *p; p++) {
        if (*p != '@' || (p > text && isalnum((unsigned char)p[-1]))) continue;
        const char *st = ++p;
        while (*p && (isalnum((unsigned char)*p) || *p == '.' || *p == '_' || *p == '-' || (unsigned char)*p >= 0x80)) p++;
        if (p > st) nj_push(m, nj_strn(st, (size_t)(p - st)));
        if (!*p) break;
    }
    return m;
}

static NsJson *find_comment(NsSheet *s, const char *id, size_t *index)
{
    NsJson *arr = nj_get(s->meta, "comments");
    for (size_t i = 0; arr && i < arr->count; i++)
        if (!strcmp(nj_get_str(arr->items[i], "id", ""), id)) { if (index) *index = i; return arr->items[i]; }
    return NULL;
}

static bool h_note(Ctx *c)
{
    NsSheet *s = req_sheet(c);
    uint32_t r, col;
    if (!s || !req_cell(c, &r, &col)) return false;
    if (sheet_protected(s) && !sheet_allows(s, "objects")) {
        if (!check_cells_editable(c, s, (NsRect){r, col, r, col})) return false;
    }
    NsJson *text = nj_get(c->q, "text");
    size_t idx;
    NsJson *note = meta_at(s, "notes", r, col, &idx);
    if (!text || text->type == NJ_NULL) {
        if (!note) return fail(c, 404, "the cell has no note");
        nj_remove_at(nj_get(s->meta, "notes"), idx);
        snprintf(c->label, sizeof c->label, "Delete Note");
    } else {
        if (!note) {
            note = nj_obj();
            char *ref = a1(r, col);
            nj_set(note, "ref", nj_str(ref));
            free(ref);
            nj_push(nj_ensure_arr(s->meta, "notes"), note);
        }
        nj_set(note, "text", nj_str(nj_as_str(text, "")));
        if (!nj_get(note, "author")) nj_set(note, "author", nj_str(c->app->user));
        NsJson *vis = nj_get(c->q, "visible");
        if (vis) nj_set(note, "visible", nj_bool(nj_as_num(vis, 0) != 0 || (vis->type == NJ_BOOL && vis->b)));
        snprintf(c->label, sizeof c->label, "Edit Note");
    }
    c->b->version++;
    return true;
}

static bool h_comment(Ctx *c)
{
    NsSheet *s = req_sheet(c);
    if (!s) return false;
    const char *action = nj_get_str(c->q, "action", "add");
    char ts[32], id[20];
    ns_iso_timestamp(ts);
    new_id(id, sizeof id);
    if (!strcmp(action, "add")) {
        uint32_t r, col;
        if (!req_cell(c, &r, &col)) return false;
        const char *text = nj_get_str(c->q, "text", "");
        if (!*text) return fail(c, 400, "the comment is empty");
        NsJson *existing = meta_at(s, "comments", r, col, NULL);
        NsJson *msg = nj_obj();
        char mid[20];
        new_id(mid, sizeof mid);
        nj_set(msg, "id", nj_str(mid));
        nj_set(msg, "author", nj_str(c->app->user));
        nj_set(msg, "text", nj_str(text));
        nj_set(msg, "time", nj_str(ts));
        nj_set(msg, "mentions", mentions_of(text));
        if (existing) {
            nj_push(nj_ensure_arr(existing, "thread"), msg);
        } else {
            NsJson *cm = nj_obj();
            nj_set(cm, "id", nj_str(id));
            char *ref = a1(r, col);
            nj_set(cm, "ref", nj_str(ref));
            free(ref);
            nj_set(cm, "resolved", nj_bool(false));
            NsJson *thread = nj_arr();
            nj_push(thread, msg);
            nj_set(cm, "thread", thread);
            nj_push(nj_ensure_arr(s->meta, "comments"), cm);
        }
        snprintf(c->label, sizeof c->label, "New Comment");
        c->b->version++;
        return true;
    }
    size_t idx;
    NsJson *cm = find_comment(s, nj_get_str(c->q, "id", ""), &idx);
    if (!cm) return fail(c, 404, "the comment does not exist");
    NsJson *thread = nj_ensure_arr(cm, "thread");
    if (!strcmp(action, "reply")) {
        const char *text = nj_get_str(c->q, "text", "");
        if (!*text) return fail(c, 400, "the reply is empty");
        NsJson *msg = nj_obj();
        nj_set(msg, "id", nj_str(id));
        nj_set(msg, "author", nj_str(c->app->user));
        nj_set(msg, "text", nj_str(text));
        nj_set(msg, "time", nj_str(ts));
        nj_set(msg, "mentions", mentions_of(text));
        nj_push(thread, msg);
        nj_set(cm, "resolved", nj_bool(false));
        snprintf(c->label, sizeof c->label, "Reply");
    } else if (!strcmp(action, "edit")) {
        const char *mid = nj_get_str(c->q, "msg", "");
        bool found = false;
        for (size_t i = 0; i < thread->count; i++)
            if (!strcmp(nj_get_str(thread->items[i], "id", ""), mid)) {
                const char *text = nj_get_str(c->q, "text", "");
                nj_set(thread->items[i], "text", nj_str(text));
                nj_set(thread->items[i], "edited", nj_str(ts));
                nj_set(thread->items[i], "mentions", mentions_of(text));
                found = true;
            }
        if (!found) return fail(c, 404, "the message does not exist");
        snprintf(c->label, sizeof c->label, "Edit Comment");
    } else if (!strcmp(action, "deleteMsg")) {
        const char *mid = nj_get_str(c->q, "msg", "");
        for (size_t i = 0; i < thread->count; i++)
            if (!strcmp(nj_get_str(thread->items[i], "id", ""), mid)) { nj_remove_at(thread, i); break; }
        if (!thread->count) nj_remove_at(nj_get(s->meta, "comments"), idx);
        snprintf(c->label, sizeof c->label, "Delete Comment");
    } else if (!strcmp(action, "delete")) {
        nj_remove_at(nj_get(s->meta, "comments"), idx);
        snprintf(c->label, sizeof c->label, "Delete Comment");
    } else if (!strcmp(action, "resolve")) {
        nj_set(cm, "resolved", nj_bool(nj_get_bool(c->q, "resolved", true)));
        snprintf(c->label, sizeof c->label, "Resolve Thread");
    } else return fail(c, 400, "unknown comment action");
    c->b->version++;
    return true;
}

static bool h_link(Ctx *c)
{
    NsSheet *s = req_sheet(c);
    uint32_t r, col;
    if (!s || !req_cell(c, &r, &col)) return false;
    if (sheet_protected(s) && !sheet_allows(s, "insertHyperlinks")) return fail(c, 403, "this protected sheet does not allow hyperlinks");
    size_t idx;
    NsJson *link = meta_at(s, "links", r, col, &idx);
    if (nj_get_bool(c->q, "remove", false)) {
        if (link) nj_remove_at(nj_get(s->meta, "links"), idx);
        snprintf(c->label, sizeof c->label, "Remove Hyperlink");
        c->b->version++;
        return true;
    }
    const char *url = nj_get_str(c->q, "url", NULL), *loc = nj_get_str(c->q, "location", NULL);
    if (!url && !loc) return fail(c, 400, "enter an address or a place in this workbook");
    if (url && !(strncmp(url, "http://", 7) == 0 || strncmp(url, "https://", 8) == 0 || strncmp(url, "mailto:", 7) == 0 || strncmp(url, "file:", 5) == 0))
        return fail(c, 400, "links must start with http://, https://, mailto: or file:");
    if (!link) {
        link = nj_obj();
        char *ref = a1(r, col);
        nj_set(link, "ref", nj_str(ref));
        free(ref);
        nj_push(nj_ensure_arr(s->meta, "links"), link);
    }
    nj_remove_key(link, "url");
    nj_remove_key(link, "location");
    if (url) nj_set(link, "url", nj_str(url));
    if (loc) nj_set(link, "location", nj_str(loc));
    const char *tip = nj_get_str(c->q, "tip", NULL);
    if (tip) nj_set(link, "tip", nj_str(tip));
    const char *text = nj_get_str(c->q, "text", NULL);
    if (text && *text) {
        NsArena a = {0};
        ns_set_value(c->b, s, r, col, nv_cstr(&a, text));
        ns_arena_free(&a);
    } else if (ns_sheet_value(s, r, col).t == NV_BLANK) {
        NsArena a = {0};
        ns_set_value(c->b, s, r, col, nv_cstr(&a, url ? url : loc));
        ns_arena_free(&a);
    }
    /* Hyperlink style: blue underlined. */
    NsJson *patch = nj_obj();
    nj_set(patch, "color", nj_str("#0563C1"));
    nj_set(patch, "u", nj_num(1));
    NsStyle st;
    ns_style_from_json(c->b, ns_style_get(c->b, ns_cell_style(s, r, col)), patch, &st);
    ns_set_cell_style(s, r, col, ns_style_intern(c->b, &st));
    nj_free(patch);
    snprintf(c->label, sizeof c->label, "Hyperlink");
    return true;
}

/* ===================================================================== */
/* Sheets                                                                 */
/* ===================================================================== */

static bool h_sheet_op(Ctx *c)
{
    NsBook *b = c->b;
    const char *action = nj_get_str(c->q, "action", "add");
    char err[256];
    bool structural = strcmp(action, "activate") && strcmp(action, "tabColor");
    if (structural && book_structure_locked(b)) return fail(c, 403, "the workbook structure is protected");
    if (!strcmp(action, "add")) {
        const char *nm = nj_get_str(c->q, "name", NULL);
        char *name = nm && *nm ? ns_strdup(nm) : NULL;
        if (!name) {
            for (int k = (int)b->nsheets + 1; k < 100000; k++) {
                char buf[32];
                snprintf(buf, sizeof buf, "Sheet%d", k);
                if (!ns_book_sheet_by_name(b, buf, strlen(buf))) { name = ns_strdup(buf); break; }
            }
        }
        if (!ns_sheet_name_valid(name, err, sizeof err)) { free(name); return fail(c, 400, "%s", err); }
        if (ns_book_sheet_by_name(b, name, strlen(name))) { free(name); return fail(c, 400, "that name is already taken"); }
        int index = (int)nj_get_int(c->q, "index", (long long)b->active + 1);
        NsSheet *s = ns_book_add_sheet(b, name, index);
        free(name);
        if (!s) return fail(c, 400, "could not add a sheet");
        if (!strcmp(nj_get_str(c->q, "kind", "work"), "chart")) s->kind = NS_SHEET_CHART;
        b->active = (uint32_t)ns_book_sheet_index(b, s->id);
        nj_set(c->res, "sheet", nj_num(s->id));
        snprintf(c->label, sizeof c->label, "Insert Sheet");
        return true;
    }
    NsSheet *s = req_sheet(c);
    if (!s) return false;
    if (!strcmp(action, "activate")) {
        int idx = ns_book_sheet_index(b, s->id);
        if (idx >= 0) b->active = (uint32_t)idx;
        c->no_undo = true;
        return true;
    }
    if (!strcmp(action, "delete")) {
        size_t visible = 0;
        for (size_t i = 0; i < b->nsheets; i++) if (b->sheets[i]->visibility == NS_VIS_VISIBLE) visible++;
        if (b->nsheets <= 1 || (visible <= 1 && s->visibility == NS_VIS_VISIBLE)) return fail(c, 400, "a workbook must contain at least one visible sheet");
        /* Pivots and queries that write to the sheet stop doing so. */
        NsJson *pv = nj_get(b->meta, "pivots");
        for (size_t i = pv ? pv->count : 0; i-- > 0;) if ((uint32_t)nj_get_int(pv->items[i], "sheet", 0) == s->id) nj_remove_at(pv, i);
        if (!ns_book_delete_sheet(b, s->id)) return fail(c, 400, "the sheet cannot be deleted");
        if (b->active >= b->nsheets) b->active = (uint32_t)b->nsheets - 1;
        while (b->sheets[b->active]->visibility != NS_VIS_VISIBLE && b->active > 0) b->active--;
        snprintf(c->label, sizeof c->label, "Delete Sheet");
        return true;
    }
    if (!strcmp(action, "rename")) {
        const char *name = nj_get_str(c->q, "name", "");
        if (!ns_book_rename_sheet(b, s->id, name, err, sizeof err)) return fail(c, 400, "%s", err);
        snprintf(c->label, sizeof c->label, "Rename Sheet");
        return true;
    }
    if (!strcmp(action, "move")) {
        int to = (int)nj_get_int(c->q, "index", 0);
        uint32_t act_id = active(b)->id;
        if (!ns_book_move_sheet(b, s->id, to)) return fail(c, 400, "the sheet cannot be moved there");
        b->active = (uint32_t)ns_book_sheet_index(b, act_id);
        snprintf(c->label, sizeof c->label, "Move Sheet");
        return true;
    }
    if (!strcmp(action, "copy")) {
        char base[300];
        snprintf(base, sizeof base, "%s (2)", s->name);
        char *name = ns_book_unique_sheet_name(b, base);
        int index = (int)nj_get_int(c->q, "index", ns_book_sheet_index(b, s->id) + 1);
        NsSheet *ns = ns_book_add_sheet(b, name, index);
        free(name);
        if (!ns) return fail(c, 400, "could not copy the sheet");
        s = ns_book_sheet_by_id(b, (uint32_t)nj_get_int(c->q, "sheet", 0) ? (uint32_t)nj_get_int(c->q, "sheet", 0) : s->id);
        NsRect used;
        bool empty;
        ns_sheet_used_rect(s, &used, &empty);
        if (!empty) ns_copy_range(b, s, (NsRect){0, 0, used.r2, used.c2}, ns, 0, 0, NS_COPY_CONTENT | NS_COPY_STYLE, false, false, 0);
        for (uint32_t i = 0; i < s->nrowdim; i++) { NsDim *d = ns_row_dim(ns, i, true); if (d) *d = s->rowdim[i]; }
        for (uint32_t i = 0; i < s->ncoldim; i++) { NsDim *d = ns_col_dim(ns, i, true); if (d) *d = s->coldim[i]; }
        ns->def_row_h = s->def_row_h;
        ns->def_col_w = s->def_col_w;
        ns->kind = s->kind;
        for (size_t i = 0; i < s->nmerges; i++) ns_merge_add(ns, s->merges[i], err, sizeof err);
        nj_free(ns->meta);
        ns->meta = nj_clone(s->meta);
        /* Copied tables need their own names. */
        NsJson *tables = nj_get(ns->meta, "tables");
        for (size_t i = 0; tables && i < tables->count; i++) {
            const char *old = nj_get_str(tables->items[i], "name", "Table");
            char nm[300];
            for (int k = 2; k < 100000; k++) {
                snprintf(nm, sizeof nm, "%s%d", old, k);
                if (!name_taken(b, nm)) break;
            }
            nj_set(tables->items[i], "name", nj_str(nm));
        }
        NsJson *objs = nj_get(ns->meta, "objects");
        for (size_t i = 0; objs && i < objs->count; i++) {
            char id[20];
            new_id(id, sizeof id);
            nj_set(objs->items[i], "id", nj_str(id));
        }
        ns_book_reparse_all(b);
        ns_mark_all_dirty(b);
        b->active = (uint32_t)ns_book_sheet_index(b, ns->id);
        nj_set(c->res, "sheet", nj_num(ns->id));
        snprintf(c->label, sizeof c->label, "Copy Sheet");
        return true;
    }
    if (!strcmp(action, "hide") || !strcmp(action, "unhide")) {
        if (!strcmp(action, "hide")) {
            size_t visible = 0;
            for (size_t i = 0; i < b->nsheets; i++) if (b->sheets[i]->visibility == NS_VIS_VISIBLE) visible++;
            if (visible <= 1) return fail(c, 400, "a workbook must contain at least one visible sheet");
            s->visibility = nj_get_bool(c->q, "very", false) ? NS_VIS_VERY_HIDDEN : NS_VIS_HIDDEN;
            if (active(b) == s)
                for (size_t i = 0; i < b->nsheets; i++) if (b->sheets[i]->visibility == NS_VIS_VISIBLE) { b->active = (uint32_t)i; break; }
        } else {
            s->visibility = NS_VIS_VISIBLE;
            b->active = (uint32_t)ns_book_sheet_index(b, s->id);
        }
        b->version++;
        snprintf(c->label, sizeof c->label, "%s Sheet", !strcmp(action, "hide") ? "Hide" : "Unhide");
        return true;
    }
    if (!strcmp(action, "tabColor")) {
        NsJson *view = nj_ensure_obj(s->meta, "view");
        const char *col = nj_get_str(c->q, "color", NULL);
        if (col && ns_color_parse(col) != NS_NOCOLOR) nj_set(view, "tabColor", nj_str(col));
        else nj_remove_key(view, "tabColor");
        b->version++;
        snprintf(c->label, sizeof c->label, "Tab Color");
        return true;
    }
    return fail(c, 400, "unknown sheet action");
}

/* View settings are saved with the file but are not undone. */
static bool h_sheet_view(Ctx *c)
{
    NsSheet *s = req_sheet(c);
    if (!s) return false;
    NsJson *patch = nj_get(c->q, "patch");
    if (!patch || patch->type != NJ_OBJ) return fail(c, 400, "\"patch\" is required");
    NsJson *view = nj_ensure_obj(s->meta, "view");
    static const char *const allowed[] = {"freeze", "zoom", "gridlines", "headings", "showFormulas", "showZeros", "rtl", "mode", "active", "split", "top", "left", "selection", "formulaBar", "rulers"};
    for (size_t i = 0; i < patch->count; i++) {
        bool ok = false;
        for (size_t k = 0; k < NS_COUNT(allowed); k++) if (!strcmp(patch->keys[i], allowed[k])) ok = true;
        if (!ok) continue;
        if (patch->items[i]->type == NJ_NULL) nj_remove_key(view, patch->keys[i]);
        else nj_set(view, patch->keys[i], nj_clone(patch->items[i]));
    }
    long long z = nj_get_int(view, "zoom", 100);
    if (z < 10 || z > 400) nj_set(view, "zoom", nj_num(z < 10 ? 10 : 400));
    c->b->version++;
    c->no_undo = true;
    return true;
}

static bool h_sheet_meta(Ctx *c)
{
    NsSheet *s = req_sheet(c);
    if (!s) return false;
    const char *key = nj_get_str(c->q, "key", "");
    static const char *const allowed[] = {"print", "outline", "background"};
    bool ok = false;
    for (size_t k = 0; k < NS_COUNT(allowed); k++) if (!strcmp(key, allowed[k])) ok = true;
    if (!ok) return fail(c, 400, "\"%s\" cannot be set this way", key);
    NsJson *patch = nj_get(c->q, "patch");
    if (!patch) return fail(c, 400, "\"patch\" is required");
    if (patch->type != NJ_OBJ) {
        nj_set(s->meta, key, nj_clone(patch));
    } else {
        NsJson *obj = nj_ensure_obj(s->meta, key);
        for (size_t i = 0; i < patch->count; i++) {
            if (patch->items[i]->type == NJ_NULL) nj_remove_key(obj, patch->keys[i]);
            else nj_set(obj, patch->keys[i], nj_clone(patch->items[i]));
        }
    }
    snprintf(c->label, sizeof c->label, "Page Setup");
    c->b->version++;
    return true;
}

/* ===================================================================== */
/* Protection                                                             */
/* ===================================================================== */

static bool h_protect(Ctx *c)
{
    NsBook *b = c->b;
    const char *action = nj_get_str(c->q, "action", "sheet");
    const char *pw = nj_get_str(c->q, "password", "");
    if (!strcmp(action, "sheet")) {
        NsSheet *s = req_sheet(c);
        if (!s) return false;
        if (sheet_protected(s)) return fail(c, 400, "the sheet is already protected");
        NsJson *old = nj_get(s->meta, "protection");
        NsJson *p = nj_obj();
        nj_set(p, "enabled", nj_bool(true));
        if (*pw) ns_protect_set(p, pw, "");
        NsJson *opts = nj_obj();
        static const char *const keys[] = {"formatCells", "formatColumns", "formatRows", "insertColumns", "insertRows", "insertHyperlinks",
                                           "deleteColumns", "deleteRows", "selectLockedCells", "selectUnlockedCells", "sort", "autoFilter", "pivotTables", "objects"};
        NsJson *allow = nj_get(c->q, "allow");
        for (size_t k = 0; k < NS_COUNT(keys); k++) {
            bool allowed = nj_get_bool(allow, keys[k], !strcmp(keys[k], "selectLockedCells") || !strcmp(keys[k], "selectUnlockedCells"));
            nj_set(opts, keys[k], nj_num(allowed ? 0 : 1));
        }
        nj_set(p, "options", opts);
        if (old && nj_get(old, "allowRanges")) nj_set(p, "allowRanges", nj_clone(nj_get(old, "allowRanges")));
        nj_set(s->meta, "protection", p);
        snprintf(c->label, sizeof c->label, "Protect Sheet");
        b->version++;
        return true;
    }
    if (!strcmp(action, "unsheet")) {
        NsSheet *s = req_sheet(c);
        if (!s) return false;
        NsJson *p = nj_get(s->meta, "protection");
        if (!sheet_protected(s)) return true;
        if (!ns_protect_check(p, pw, "")) return fail(c, 403, "the password you supplied is not correct");
        NsJson *keep = nj_get(p, "allowRanges") ? nj_clone(nj_get(p, "allowRanges")) : NULL;
        nj_remove_key(s->meta, "protection");
        if (keep) {
            NsJson *np = nj_obj();
            nj_set(np, "allowRanges", keep);
            nj_set(s->meta, "protection", np);
        }
        snprintf(c->label, sizeof c->label, "Unprotect Sheet");
        b->version++;
        return true;
    }
    if (!strcmp(action, "book")) {
        if (book_structure_locked(b)) return fail(c, 400, "the workbook is already protected");
        NsJson *p = nj_obj();
        nj_set(p, "structure", nj_bool(true));
        if (*pw) ns_protect_set(p, pw, "workbook");
        nj_set(b->meta, "protection", p);
        snprintf(c->label, sizeof c->label, "Protect Workbook");
        b->version++;
        return true;
    }
    if (!strcmp(action, "unbook")) {
        NsJson *p = nj_get(b->meta, "protection");
        if (!book_structure_locked(b)) return true;
        if (!ns_protect_check(p, pw, "workbook")) return fail(c, 403, "the password you supplied is not correct");
        nj_remove_key(b->meta, "protection");
        snprintf(c->label, sizeof c->label, "Unprotect Workbook");
        b->version++;
        return true;
    }
    if (!strcmp(action, "allowRange")) {
        NsSheet *s = req_sheet(c);
        if (!s) return false;
        if (sheet_protected(s)) return fail(c, 400, "unprotect the sheet to change edit ranges");
        NsJson *p = nj_ensure_obj(s->meta, "protection");
        NsJson *list = nj_ensure_arr(p, "allowRanges");
        if (nj_get_bool(c->q, "remove", false)) {
            size_t i = (size_t)nj_get_int(c->q, "index", -1);
            if (i < list->count) nj_remove_at(list, i);
        } else {
            NsJson *ar = nj_obj();
            nj_set(ar, "title", nj_str(nj_get_str(c->q, "title", "Range1")));
            nj_set(ar, "ref", nj_str(nj_get_str(c->q, "ref", "A1")));
            if (*pw) ns_protect_set(ar, pw, "");
            nj_push(list, ar);
        }
        snprintf(c->label, sizeof c->label, "Allow Edit Ranges");
        b->version++;
        return true;
    }
    if (!strcmp(action, "unlockRange")) {
        NsSheet *s = req_sheet(c);
        if (!s) return false;
        NsJson *list = nj_get(nj_get(s->meta, "protection"), "allowRanges");
        size_t i = (size_t)nj_get_int(c->q, "index", -1);
        if (!list || i >= list->count) return fail(c, 404, "the range does not exist");
        if (!ns_protect_check(list->items[i], pw, "")) return fail(c, 403, "the password you supplied is not correct");
        nj_set(list->items[i], "unlocked", nj_bool(true));
        c->no_undo = true;
        return true;
    }
    return fail(c, 400, "unknown protection action");
}

/* ===================================================================== */
/* Drawing objects, sparklines                                            */
/* ===================================================================== */

static bool valid_image(const char *src)
{
    static const char *const ok[] = {"data:image/png;base64,", "data:image/jpeg;base64,", "data:image/gif;base64,", "data:image/webp;base64,",
                                     "data:image/bmp;base64,", "data:image/svg+xml;base64,"};
    for (size_t i = 0; i < NS_COUNT(ok); i++) if (!strncmp(src, ok[i], strlen(ok[i]))) return true;
    return false;
}

static bool h_object(Ctx *c)
{
    NsSheet *s = req_sheet(c);
    if (!s) return false;
    if (sheet_protected(s) && !sheet_allows(s, "objects")) return fail(c, 403, "objects on this protected sheet cannot be changed");
    const char *action = nj_get_str(c->q, "action", "add");
    NsJson *objs = nj_ensure_arr(s->meta, "objects");
    if (!strcmp(action, "add")) {
        NsJson *o = nj_clone(nj_get(c->q, "obj"));
        if (!o || o->type != NJ_OBJ) { nj_free(o); return fail(c, 400, "\"obj\" is required"); }
        const char *src = nj_get_str(o, "src", NULL);
        if (src && (!valid_image(src) || strlen(src) > (16u << 20))) { nj_free(o); return fail(c, 400, "pictures must be PNG, JPEG, GIF, WebP, BMP or SVG under 12 MB"); }
        char id[20];
        new_id(id, sizeof id);
        nj_set(o, "id", nj_str(id));
        if (!nj_get(o, "anchorRef")) nj_set(o, "anchorRef", nj_str("B2"));
        if (!nj_get(o, "w")) nj_set(o, "w", nj_num(480));
        if (!nj_get(o, "h")) nj_set(o, "h", nj_num(288));
        if (!nj_get(o, "name")) {
            const char *type = nj_get_str(o, "type", "Object");
            char nm[64];
            size_t same = 0;
            for (size_t i = 0; i < objs->count; i++) if (!strcmp(nj_get_str(objs->items[i], "type", ""), type)) same++;
            snprintf(nm, sizeof nm, "%c%s %zu", toupper((unsigned char)type[0]), type + 1, same + 1);
            nj_set(o, "name", nj_str(nm));
        }
        nj_push(objs, o);
        nj_set(c->res, "id", nj_str(id));
        snprintf(c->label, sizeof c->label, "Insert %s", nj_get_str(o, "type", "Object"));
        c->b->version++;
        return true;
    }
    if (!strcmp(action, "delete")) {
        NsJson *ids = nj_get(c->q, "ids");
        for (size_t k = 0; ids && k < ids->count; k++) {
            size_t idx;
            if (find_obj(s, nj_as_str(ids->items[k], ""), &idx)) nj_remove_at(objs, idx);
        }
        snprintf(c->label, sizeof c->label, "Delete");
        c->b->version++;
        return true;
    }
    size_t idx;
    NsJson *o = find_obj(s, nj_get_str(c->q, "id", ""), &idx);
    if (!o) return fail(c, 404, "the object does not exist");
    if (!strcmp(action, "update")) {
        NsJson *patch = nj_get(c->q, "patch");
        const char *src = nj_get_str(patch, "src", NULL);
        if (src && !valid_image(src)) return fail(c, 400, "pictures must be PNG, JPEG, GIF, WebP, BMP or SVG");
        for (size_t i = 0; patch && i < patch->count; i++) {
            if (!strcmp(patch->keys[i], "id")) continue;
            if (patch->items[i]->type == NJ_NULL) nj_remove_key(o, patch->keys[i]);
            else nj_set(o, patch->keys[i], nj_clone(patch->items[i]));
        }
        snprintf(c->label, sizeof c->label, "Format %s", nj_get_str(o, "type", "Object"));
        if (nj_get_bool(c->q, "transient", false)) c->no_undo = true;
        c->b->version++;
        return true;
    }
    if (!strcmp(action, "order")) {
        const char *to = nj_get_str(c->q, "to", "front");
        NsJson *item = nj_take_at(objs, idx);
        size_t pos = !strcmp(to, "front") ? objs->count : !strcmp(to, "back") ? 0 : !strcmp(to, "forward") ? NS_MIN(idx + 1, objs->count) : (idx ? idx - 1 : 0);
        nj_insert(objs, pos, item);
        snprintf(c->label, sizeof c->label, "Arrange");
        c->b->version++;
        return true;
    }
    return fail(c, 400, "unknown object action");
}

static bool h_sparkline(Ctx *c)
{
    NsSheet *s = req_sheet(c);
    if (!s) return false;
    const char *action = nj_get_str(c->q, "action", "add");
    NsJson *list = nj_ensure_arr(s->meta, "sparklines");
    if (!strcmp(action, "add")) {
        const char *data = nj_get_str(c->q, "data", ""), *loc = nj_get_str(c->q, "location", "");
        NsArea da, la;
        if (!ns_parse_area(c->b, s, data, strlen(data), &da)) return fail(c, 400, "the data range is not valid");
        if (!ns_parse_area(c->b, s, loc, strlen(loc), &la) || la.sheet_id != s->id) return fail(c, 400, "the location range is not valid");
        uint32_t ln = (la.r2 - la.r1 + 1) * (la.c2 - la.c1 + 1);
        bool loc_col = la.c1 == la.c2;
        uint32_t dh = da.r2 - da.r1 + 1, dw = da.c2 - da.c1 + 1;
        /* One sparkline per location cell, each over one row (or column) of data. */
        bool by_rows = loc_col ? dh == ln : !(dw == ln);
        if ((by_rows ? dh : dw) != ln && ln != 1) return fail(c, 400, "the location range must match the number of data rows or columns");
        char gid[20];
        new_id(gid, sizeof gid);
        for (uint32_t i = 0; i < ln; i++) {
            uint32_t r = loc_col ? la.r1 + i : la.r1, col = loc_col ? la.c1 : la.c1 + i;
            NsArea one = da;
            if (ln > 1) {
                if (by_rows) one.r1 = one.r2 = da.r1 + i;
                else one.c1 = one.c2 = da.c1 + i;
            }
            char *dt = ns_area_to_text(c->b, &one, one.sheet_id != s->id, false);
            NsJson *e = nj_obj();
            char *ref = a1(r, col);
            nj_set(e, "ref", nj_str(ref));
            free(ref);
            nj_set(e, "dataRef", nj_str(dt));
            nj_set(e, "data", nj_str(dt));
            free(dt);
            nj_set(e, "type", nj_str(nj_get_str(c->q, "type", "line")));
            nj_set(e, "color", nj_str(nj_get_str(c->q, "color", "#4472C4")));
            nj_set(e, "group", nj_str(gid));
            for (size_t k = list->count; k-- > 0;) if (!ns_stricmp(nj_get_str(list->items[k], "ref", ""), nj_get_str(e, "ref", ""))) nj_remove_at(list, k);
            nj_push(list, e);
        }
        snprintf(c->label, sizeof c->label, "Insert Sparklines");
        c->b->version++;
        return true;
    }
    NsRect *rs;
    size_t n = req_ranges(c, &rs);
    if (!n) return false;
    for (size_t k = list->count; k-- > 0;) {
        const char *ref = nj_get_str(list->items[k], "ref", "");
        uint32_t r, col;
        if (!ns_parse_cell_ref(ref, strlen(ref), &r, &col)) continue;
        bool hit = false;
        for (size_t i = 0; i < n; i++) if (r >= rs[i].r1 && r <= rs[i].r2 && col >= rs[i].c1 && col <= rs[i].c2) hit = true;
        if (!hit) continue;
        if (!strcmp(action, "delete")) nj_remove_at(list, k);
        else {
            NsJson *patch = nj_get(c->q, "patch");
            for (size_t i = 0; patch && i < patch->count; i++) nj_set(list->items[k], patch->keys[i], nj_clone(patch->items[i]));
        }
    }
    free(rs);
    snprintf(c->label, sizeof c->label, "Sparklines");
    c->b->version++;
    return true;
}

/* ===================================================================== */
/* Calculation, properties                                                */
/* ===================================================================== */

static bool h_calc(Ctx *c)
{
    NsBook *b = c->b;
    const char *action = nj_get_str(c->q, "action", "now");
    c->no_undo = true;
    if (!strcmp(action, "settings")) {
        const char *mode = nj_get_str(c->q, "mode", NULL);
        if (mode) b->calc_mode = !strcmp(mode, "manual") ? NS_CALC_MANUAL : !strcmp(mode, "autoNoTables") ? NS_CALC_AUTO_NO_TABLES : NS_CALC_AUTO;
        if (nj_get(c->q, "iterative")) b->iterative = nj_get_bool(c->q, "iterative", false);
        if (nj_get(c->q, "maxIter")) b->max_iter = (int)NS_MAX(1, NS_MIN(32767, nj_get_int(c->q, "maxIter", 100)));
        if (nj_get(c->q, "maxChange")) b->max_change = fmax(0, nj_get_num(c->q, "maxChange", 0.001));
        b->version++;
        if (b->calc_mode != NS_CALC_MANUAL) { ns_mark_all_dirty(b); ns_recalc(b, true); }
        c->app->dirty = true;
        return true;
    }
    if (!strcmp(action, "sheet")) {
        NsSheet *s = req_sheet(c);
        if (!s) return false;
        ns_recalc_sheet(b, s);
    } else {
        if (!strcmp(action, "full")) ns_mark_all_dirty(b);
        ns_recalc(b, true);
    }
    b->version++;
    nj_set(c->res, "evaluated", nj_num((double)b->calc_count));
    return true;
}

static bool h_props(Ctx *c)
{
    NsJson *patch = nj_get(c->q, "patch");
    if (!patch || patch->type != NJ_OBJ) return fail(c, 400, "\"patch\" is required");
    const char *key = nj_get_str(c->q, "key", "props");
    if (strcmp(key, "props") && strcmp(key, "theme")) return fail(c, 400, "unknown property group");
    NsJson *props = nj_ensure_obj(c->b->meta, key);
    for (size_t i = 0; i < patch->count; i++) {
        if (patch->items[i]->type == NJ_NULL) nj_remove_key(props, patch->keys[i]);
        else nj_set(props, patch->keys[i], nj_clone(patch->items[i]));
    }
    snprintf(c->label, sizeof c->label, "%s", !strcmp(key, "theme") ? "Theme" : "Properties");
    c->b->version++;
    return true;
}

/* AutoSum over a multi-cell selection writes totals below/right of numbers. */
static bool h_autosum(Ctx *c)
{
    NsSheet *s = req_sheet(c);
    NsRect r;
    if (!s || !req_rect(c, "rect", &r)) return false;
    const char *fn = nj_get_str(c->q, "fn", "SUM");
    static const char *const fns[] = {"SUM", "AVERAGE", "COUNT", "MAX", "MIN"};
    bool ok = false;
    for (size_t i = 0; i < NS_COUNT(fns); i++) if (!strcmp(fn, fns[i])) ok = true;
    if (!ok) return fail(c, 400, "unsupported AutoSum function");
    if (r.r1 == r.r2 && r.c1 == r.c2) {
        /* Single cell: suggest a range; the client opens the editor. */
        uint32_t row = r.r1, col = r.c1, top = row, left = col;
        while (top > 0 && ns_sheet_value(s, top - 1, col).t == NV_BLANK && top == row) { if (top - 1 == 0) break; top--; break; }
        top = row;
        while (top > 0 && ns_sheet_value(s, top - 1, col).t == NV_NUM) top--;
        NsBuf f = {0};
        if (top < row) {
            char *ref = rect_a1((NsRect){top, col, row - 1, col});
            nsb_printf(&f, "=%s(%s)", fn, ref);
            free(ref);
        } else {
            while (left > 0 && ns_sheet_value(s, row, left - 1).t == NV_NUM) left--;
            if (left < col) {
                char *ref = rect_a1((NsRect){row, left, row, col - 1});
                nsb_printf(&f, "=%s(%s)", fn, ref);
                free(ref);
            } else nsb_printf(&f, "=%s()", fn);
        }
        nj_set(c->res, "formula", nj_str(nsb_cstr(&f)));
        nsb_free(&f);
        c->no_undo = true;
        return true;
    }
    if (!check_cells_editable(c, s, r)) return false;
    /* Totals go in the last row when it is empty, else in the row below. */
    bool last_empty = true;
    for (uint32_t col = r.c1; col <= r.c2; col++) if (ns_sheet_value(s, r.r2, col).t != NV_BLANK) last_empty = false;
    uint32_t out_r = last_empty ? r.r2 : r.r2 + 1, data_end = last_empty ? r.r2 - 1 : r.r2;
    if (out_r >= NS_MAX_ROWS || data_end < r.r1) return fail(c, 400, "select the numbers to total");
    for (uint32_t col = r.c1; col <= r.c2; col++) {
        bool any = false;
        for (uint32_t row = r.r1; row <= data_end && !any; row++) if (ns_sheet_value(s, row, col).t == NV_NUM) any = true;
        if (!any) continue;
        char *ref = rect_a1((NsRect){r.r1, col, data_end, col});
        char f[128], err[100];
        snprintf(f, sizeof f, "%s(%s)", fn, ref);
        free(ref);
        ns_set_formula(c->b, s, out_r, col, f, strlen(f), err, sizeof err);
    }
    snprintf(c->label, sizeof c->label, "AutoSum");
    return true;
}

/* ===================================================================== */
/* Undo, files, macros                                                    */
/* ===================================================================== */

static bool h_undo(Ctx *c)
{
    NsApp *app = c->app;
    char label[64];
    bool redo = nj_get_bool(c->q, "redo", false);
    long steps = (long)NS_MAX(1, NS_MIN(100, nj_get_int(c->q, "steps", 1)));
    c->no_undo = true;
    for (long i = 0; i < steps; i++) {
        bool ok = redo ? undo_step(app, &app->redo, &app->nredo, &app->undo, &app->nundo, &app->undo_cap, label, sizeof label)
                       : undo_step(app, &app->undo, &app->nundo, &app->redo, &app->nredo, &app->redo_cap, label, sizeof label);
        if (!ok) { if (!i) return fail(c, 400, "nothing to %s", redo ? "redo" : "undo"); break; }
        nj_set(c->res, "label", nj_str(label));
    }
    if (c->b->active >= c->b->nsheets) c->b->active = 0;
    return true;
}

static bool h_file(Ctx *c)
{
    NsApp *app = c->app;
    const char *action = nj_get_str(c->q, "action", "save");
    char err[512];
    c->no_undo = true;
    if (!strcmp(action, "new")) {
        ns_app_reset(app, ns_book_new(), NULL, NULL);
        c->b = app->book;
        return true;
    }
    if (!strcmp(action, "open")) {
        const char *path = nj_get_str(c->q, "path", "");
        if (!*path) return fail(c, 400, "enter a file path");
        if (!ns_app_open_file(app, path, err, sizeof err)) return fail(c, 400, "%s", err);
        c->b = app->book;
        return true;
    }
    if (!strcmp(action, "save") || !strcmp(action, "saveAs") || !strcmp(action, "saveCopy")) {
        const char *path = nj_get_str(c->q, "path", NULL);
        if (path && !*path) path = NULL;
        if (!strcmp(action, "saveCopy")) {
            if (!path) return fail(c, 400, "enter a file path");
            NsBuf out = {0};
            if (!serialize(app, path, &out, err, sizeof err)) { nsb_free(&out); return fail(c, 400, "%s", err); }
            bool w = ns_write_file_atomic(path, out.data, out.len);
            nsb_free(&out);
            if (!w) return fail(c, 400, "cannot write \"%s\"", path);
            return true;
        }
        if (!ns_app_save(app, path, err, sizeof err)) return fail(c, 400, "%s", err);
        nj_set(c->res, "path", nj_str(app->path ? app->path : path));
        return true;
    }
    if (!strcmp(action, "autosave")) {
        app->autosave = nj_get_bool(c->q, "on", false);
        if (app->autosave && !app->path) { app->autosave = false; return fail(c, 400, "save the workbook to a file first to turn on AutoSave"); }
        return true;
    }
    if (!strcmp(action, "user")) {
        const char *name = nj_get_str(c->q, "name", "");
        if (!*name || strlen(name) >= sizeof app->user) return fail(c, 400, "enter a name up to 63 characters");
        snprintf(app->user, sizeof app->user, "%s", name);
        return true;
    }
    if (!strcmp(action, "enableEditing")) {
        app->readonly = false;
        return true;
    }
    if (!strcmp(action, "restoreVersion")) {
        size_t i = (size_t)nj_get_int(c->q, "index", -1);
        if (i >= app->nver) return fail(c, 404, "that version does not exist");
        NsBook *b = ns_xlsx_read(app->ver_data[i], app->ver_len[i], err, sizeof err);
        if (!b) return fail(c, 400, "%s", err);
        /* Keep the history and path; the restored state is unsaved. */
        uint8_t **vd = app->ver_data;
        size_t *vl = app->ver_len, nv = app->nver;
        NsJson *vi = app->ver_info;
        app->ver_data = NULL;
        app->ver_len = NULL;
        app->nver = 0;
        app->ver_info = nj_arr();
        char *path = app->path ? ns_strdup(app->path) : NULL, *title = ns_strdup(app->title);
        ns_app_reset(app, b, path, title);
        free(path);
        free(title);
        free_versions(app);
        app->ver_data = vd;
        app->ver_len = vl;
        app->nver = nv;
        nj_free(app->ver_info);
        app->ver_info = vi;
        app->dirty = true;
        c->b = app->book;
        return true;
    }
    return fail(c, 400, "unknown file action");
}

static NsJson *find_script(NsBook *b, const char *name, size_t *index)
{
    NsJson *list = nj_get(b->meta, "scripts");
    for (size_t i = 0; list && i < list->count; i++)
        if (!ns_stricmp(nj_get_str(list->items[i], "name", ""), name)) { if (index) *index = i; return list->items[i]; }
    return NULL;
}

static bool dispatch(Ctx *c, const char *cmd, bool top_level);

static bool h_script(Ctx *c)
{
    NsApp *app = c->app;
    NsBook *b = c->b;
    const char *action = nj_get_str(c->q, "action", "run");
    NsJson *list = nj_ensure_arr(b->meta, "scripts");
    if (!strcmp(action, "record")) {
        const char *name = nj_get_str(c->q, "name", "Macro1");
        if (!ns_name_valid(name, strlen(name))) return fail(c, 400, "the macro name must start with a letter and contain no spaces");
        app->recording = true;
        snprintf(app->record_name, sizeof app->record_name, "%s", name);
        nj_free(app->recorded);
        app->recorded = nj_arr();
        c->no_undo = true;
        return true;
    }
    if (!strcmp(action, "stop")) {
        if (!app->recording) return fail(c, 400, "no macro is being recorded");
        app->recording = false;
        NsJson *sc = nj_obj();
        nj_set(sc, "name", nj_str(app->record_name));
        nj_set(sc, "steps", app->recorded);
        app->recorded = nj_arr();
        char ts[32];
        ns_iso_timestamp(ts);
        nj_set(sc, "description", nj_str(ts));
        size_t idx;
        if (find_script(b, app->record_name, &idx)) { nj_free(list->items[idx]); list->items[idx] = sc; }
        else nj_push(list, sc);
        snprintf(c->label, sizeof c->label, "Record Macro");
        return true;
    }
    if (!strcmp(action, "save")) {
        NsJson *sc = nj_get(c->q, "script");
        const char *name = nj_get_str(sc, "name", "");
        if (!ns_name_valid(name, strlen(name))) return fail(c, 400, "the script name must start with a letter and contain no spaces");
        NsJson *steps = nj_get(sc, "steps");
        if (!steps || steps->type != NJ_ARR) return fail(c, 400, "a script is a list of steps");
        for (size_t i = 0; i < steps->count; i++)
            if (steps->items[i]->type != NJ_OBJ || !nj_get_str(steps->items[i], "cmd", NULL)) return fail(c, 400, "step %zu needs a \"cmd\"", i + 1);
        size_t idx;
        const char *old = nj_get_str(c->q, "old", name);
        if (find_script(b, old, &idx)) { nj_free(list->items[idx]); list->items[idx] = nj_clone(sc); }
        else nj_push(list, nj_clone(sc));
        snprintf(c->label, sizeof c->label, "Save Script");
        return true;
    }
    size_t idx;
    NsJson *sc = find_script(b, nj_get_str(c->q, "name", ""), &idx);
    if (!sc) return fail(c, 404, "the script does not exist");
    if (!strcmp(action, "delete")) {
        nj_remove_at(list, idx);
        snprintf(c->label, sizeof c->label, "Delete Script");
        return true;
    }
    if (!strcmp(action, "run")) {
        if (c->in_script) return fail(c, 400, "scripts cannot run other scripts");
        NsJson *steps = nj_clone(nj_get(sc, "steps"));
        NsJson *log = nj_arr();
        bool ok = true;
        for (size_t i = 0; steps && i < steps->count && ok; i++) {
            NsJson *st = steps->items[i];
            Ctx sub;
            memset(&sub, 0, sizeof sub);
            sub.app = app;
            sub.b = app->book;
            sub.q = nj_get(st, "args") ? nj_get(st, "args") : nj_obj();
            bool owned = !nj_get(st, "args");
            sub.res = nj_obj();
            sub.in_script = true;
            ok = dispatch(&sub, nj_get_str(st, "cmd", ""), false);
            if (!ok) {
                snprintf(c->err, sizeof c->err, "step %zu (%.40s): %.400s", i + 1, nj_get_str(st, "cmd", ""), sub.err);
                c->status = sub.status ? sub.status : 400;
            }
            nj_push(log, sub.res);
            if (owned) nj_free(sub.q);
            c->b = app->book;
        }
        nj_free(steps);
        nj_set(c->res, "results", log);
        snprintf(c->label, sizeof c->label, "Run %s", nj_get_str(sc, "name", "Script"));
        return ok;
    }
    return fail(c, 400, "unknown script action");
}

/* ===================================================================== */
/* Dispatch                                                               */
/* ===================================================================== */

static const Command kCommands[] = {
    /* read-only */
    {"state", h_state, SC_NONE, NULL, NULL},
    {"sheet", h_sheet, SC_NONE, NULL, NULL},
    {"view", h_view, SC_NONE, NULL, NULL},
    {"cell", h_cell, SC_NONE, NULL, NULL},
    {"functions", h_functions, SC_NONE, NULL, NULL},
    {"names", h_names, SC_NONE, NULL, NULL},
    {"find", h_find, SC_NONE, NULL, NULL},
    {"audit", h_audit, SC_NONE, NULL, NULL},
    {"filterValues", h_filter_values, SC_NONE, NULL, NULL},
    {"stats", h_stats, SC_NONE, NULL, NULL},
    {"chartData", h_chart_data, SC_NONE, NULL, NULL},
    {"accessibility", h_accessibility, SC_NONE, NULL, NULL},
    {"queryPreview", h_query_preview, SC_NONE, NULL, NULL},
    {"changes", h_changes, SC_NONE, NULL, NULL},
    {"versions", h_versions, SC_NONE, NULL, NULL},
    {"bookStats", h_stats_book, SC_NONE, NULL, NULL},
    {"region", h_region, SC_NONE, NULL, NULL},
    {"gotoSpecial", h_goto_special, SC_NONE, NULL, NULL},
    {"printLayout", h_print_layout, SC_NONE, NULL, NULL},
    {"listDir", h_list_dir, SC_NONE, NULL, NULL},
    {"poll", h_poll, SC_NONE, NULL, NULL},
    {"edge", h_edge, SC_NONE, NULL, NULL},
    {"bookMeta", h_book_meta, SC_NONE, NULL, NULL},
    {"evaluate", h_evaluate, SC_NONE, NULL, NULL},
    {"formatValue", h_format_value, SC_NONE, NULL, NULL},
    {"measure", h_measure, SC_NONE, NULL, NULL},
    {"copyText", h_copy_text, SC_NONE, NULL, NULL},
    /* cell edits */
    {"set", h_set, SC_RECT, "Typing", NULL},
    {"setRange", h_set_range, SC_RECT, "Paste", NULL},
    {"clear", h_clear, SC_RECT, "Clear", NULL},
    {"format", h_format, SC_RECT, "Format Cells", NULL},
    {"merge", h_merge, SC_SHEET, "Merge Cells", NULL},
    {"insertDelete", h_insert_delete, SC_BOOK, "Insert", NULL},
    {"dims", h_dims, SC_SHEET, "Size", NULL},
    {"paste", h_paste, SC_BOOK, "Paste", NULL},
    {"fill", h_fill, SC_RECT, "AutoFill", NULL},
    {"fillDir", h_fill_dir, SC_RECT, "Fill", NULL},
    {"series", h_series, SC_RECT, "Series", NULL},
    {"flashFill", h_flash_fill, SC_SHEET, "Flash Fill", NULL},
    {"autoSum", h_autosum, SC_SHEET, "AutoSum", NULL},
    {"replace", h_replace, SC_BOOK, "Replace", NULL},
    /* data */
    {"sort", h_sort, SC_SHEET, "Sort", NULL},
    {"filter", h_filter, SC_SHEET, "Filter", NULL},
    {"removeDuplicates", h_remove_duplicates, SC_SHEET, "Remove Duplicates", NULL},
    {"textToColumns", h_text_to_columns, SC_SHEET, "Text to Columns", NULL},
    {"subtotal", h_subtotal, SC_BOOK, "Subtotal", NULL},
    {"group", h_group, SC_SHEET, "Group", NULL},
    {"consolidate", h_consolidate, SC_SHEET, "Consolidate", NULL},
    {"goalSeek", h_goal_seek, SC_BOOK, "Goal Seek", NULL},
    {"dataTable", h_data_table, SC_BOOK, "Data Table", NULL},
    {"solver", h_solver, SC_BOOK, "Solver", NULL},
    {"analysis", h_analysis, SC_BOOK, "Analysis", NULL},
    {"scenario", h_scenario, SC_BOOK, "Scenario", NULL},
    {"pivot", h_pivot, SC_BOOK, "PivotTable", NULL},
    {"query", h_query, SC_BOOK, "Query", NULL},
    {"table", h_table, SC_BOOK, "Table", NULL},
    {"name", h_name, SC_BOOK, "Name", NULL},
    {"cf", h_cf, SC_SHEET, "Conditional Formatting", NULL},
    {"validation", h_validation, SC_SHEET, "Data Validation", NULL},
    /* review */
    {"note", h_note, SC_SHEET, "Note", NULL},
    {"comment", h_comment, SC_SHEET, "Comment", NULL},
    {"link", h_link, SC_SHEET, "Hyperlink", NULL},
    {"protect", h_protect, SC_BOOK, "Protection", NULL},
    /* sheets and objects */
    {"sheetOp", h_sheet_op, SC_BOOK, "Sheet", NULL},
    {"sheetView", h_sheet_view, SC_NONE, NULL, "view"},
    {"sheetMeta", h_sheet_meta, SC_SHEET, "Page Setup", NULL},
    {"object", h_object, SC_SHEET, "Object", NULL},
    {"sparkline", h_sparkline, SC_SHEET, "Sparklines", NULL},
    {"calc", h_calc, SC_NONE, NULL, "calc"},
    {"props", h_props, SC_BOOK, "Properties", NULL},
    {"undo", h_undo, SC_NONE, NULL, "undo"},
    {"file", h_file, SC_NONE, NULL, "file"},
    {"script", h_script, SC_BOOK, "Script", NULL},
};

static const Command *find_command(const char *name)
{
    for (size_t i = 0; i < NS_COUNT(kCommands); i++)
        if (!strcmp(kCommands[i].name, name)) return &kCommands[i];
    return NULL;
}

/* Snapshot extent for SC_RECT commands, widened to SC_SHEET when the
 * command touches whole rows or columns. */
static int scope_for(Ctx *c, const Command *cmd, uint32_t *sheet, NsRect *rect)
{
    NsSheet *s = NULL;
    NsJson *sj = nj_get(c->q, "sheet");
    s = sj ? ns_book_sheet_by_id(c->b, (uint32_t)nj_as_num(sj, 0)) : active(c->b);
    if (!s) s = active(c->b);
    *sheet = s->id;
    if (cmd->scope != SC_RECT) return cmd->scope;
    NsRect r;
    bool have = false;
    NsJson *ranges = nj_get(c->q, "ranges");
    for (size_t i = 0; ranges && i < ranges->count; i++) {
        NsRect x;
        if (!rect_from(ranges->items[i], &x)) continue;
        if (!have) { r = x; have = true; }
        else { r.r1 = NS_MIN(r.r1, x.r1); r.c1 = NS_MIN(r.c1, x.c1); r.r2 = NS_MAX(r.r2, x.r2); r.c2 = NS_MAX(r.c2, x.c2); }
    }
    static const char *const keys[] = {"rect", "dst", "arrayRect"};
    for (size_t k = 0; k < NS_COUNT(keys) && !have; k++) if (rect_from(nj_get(c->q, keys[k]), &r)) have = true;
    if (!have && nj_get(c->q, "r") && nj_get(c->q, "c")) {
        r.r1 = r.r2 = clamp_u(nj_get_num(c->q, "r", 0), NS_MAX_ROWS);
        r.c1 = r.c2 = clamp_u(nj_get_num(c->q, "c", 0), NS_MAX_COLS);
        NsJson *vals = nj_get(c->q, "values");
        if (vals && vals->type == NJ_ARR && vals->count) {
            size_t w = 0;
            for (size_t i = 0; i < vals->count; i++) w = NS_MAX(w, vals->items[i]->count);
            r.r2 = (uint32_t)NS_MIN((size_t)NS_MAX_ROWS - 1, r.r1 + vals->count - 1);
            r.c2 = (uint32_t)NS_MIN((size_t)NS_MAX_COLS - 1, r.c1 + (w ? w - 1 : 0));
        }
        /* A merged cell edit lands in the merge's top-left. */
        const NsRect *m = ns_merge_find(s, r.r1, r.c1);
        if (m) { r.r1 = NS_MIN(r.r1, m->r1); r.c1 = NS_MIN(r.c1, m->c1); }
        have = true;
    }
    NsRect src;
    if (rect_from(nj_get(c->q, "src"), &src) && have) {
        r.r1 = NS_MIN(r.r1, src.r1); r.c1 = NS_MIN(r.c1, src.c1); r.r2 = NS_MAX(r.r2, src.r2); r.c2 = NS_MAX(r.c2, src.c2);
    }
    if (!have || full_rows(r) || full_cols(r)) return SC_SHEET;
    /* Writes to a table header can rename columns (book meta + formulas). */
    if (nj_get(s->meta, "tables")) return SC_SHEET;
    *rect = r;
    return SC_RECT;
}

static bool is_view_only(const char *cmd)
{
    return !strcmp(cmd, "sheetView") || !strcmp(cmd, "calc") || !strcmp(cmd, "undo") || !strcmp(cmd, "file") || !strcmp(cmd, "poll");
}

static bool dispatch(Ctx *c, const char *name, bool top_level)
{
    const Command *cmd = find_command(name);
    if (!cmd) return fail(c, 404, "unknown command \"%s\"", name);
    NsApp *app = c->app;
    bool mutating = cmd->scope != SC_NONE;
    if (mutating && app->readonly) return fail(c, 423, "this workbook is open in Protected View; enable editing to make changes");
    if (!mutating) {
        uint64_t v0 = c->b->version;
        bool ok = cmd->fn(c);
        if (ok && !c->no_undo && is_view_only(name) && strcmp(name, "poll") && strcmp(name, "undo") && strcmp(name, "file")) {
            if (c->b->version != v0) { app->dirty = true; app->last_change = now_s(); }
        }
        if (ok && (!strcmp(name, "undo") || !strcmp(name, "sheetView"))) { app->dirty = true; app->last_change = now_s(); }
        return ok;
    }
    uint32_t sheet;
    NsRect rect = {0, 0, 0, 0};
    int kind = scope_for(c, cmd, &sheet, &rect);
    NsSnapshot *snap = top_level ? take(c->b, kind, sheet, rect) : NULL;
    uint64_t v0 = c->b->version;
    bool ok = cmd->fn(c);
    NsBook *b = app->book;
    c->b = b;
    if (!ok) {
        if (snap) {
            ns_snapshot_restore(b, snap);
            after_restore(b, kind);
            ns_snapshot_free(snap);
        }
        return false;
    }
    ns_recalc(b, false);
    if (c->no_undo) {
        ns_snapshot_free(snap);
        if (b->version != v0) { app->dirty = true; app->last_change = now_s(); }
        return true;
    }
    /* Metadata-only changes (rules, filters, comments...) count as edits too. */
    if (b->version == v0) b->version++;
    if (snap) {
        NsUndo *u = ns_alloc(sizeof *u);
        snprintf(u->label, sizeof u->label, "%s", c->label[0] ? c->label : cmd->label);
        u->kind = kind;
        u->sheet = sheet;
        u->rect = rect;
        u->snap = snap;
        u->bytes = ns_snapshot_bytes(snap);
        stack_push(&app->undo, &app->nundo, &app->undo_cap, u);
        clear_redo(app);
        trim_undo(app);
    }
    app->dirty = true;
    app->last_change = now_s();
    if (app->recording && top_level && strcmp(name, "script")) {
        NsJson *step = nj_obj();
        nj_set(step, "cmd", nj_str(name));
        nj_set(step, "args", nj_clone(c->q));
        nj_push(app->recorded, step);
    }
    return true;
}

void ns_api_call(NsApp *app, const char *cmd, const char *query, const char *body, size_t len, NsResponse *out)
{
    (void)query;
    memset(out, 0, sizeof *out);
    out->ctype = "application/json; charset=utf-8";
    Ctx c;
    memset(&c, 0, sizeof c);
    c.app = app;
    c.b = app->book;
    char perr[128];
    c.q = len ? nj_parse(body, len, perr, sizeof perr) : nj_obj();
    if (!c.q || c.q->type != NJ_OBJ) {
        nj_free(c.q);
        out->status = 400;
        nsb_puts(&out->body, "{\"ok\":false,\"error\":\"the request body must be a JSON object\"}");
        return;
    }
    c.res = nj_obj();
    bool ok = dispatch(&c, cmd, true);
    if (ok) {
        nj_set(c.res, "ok", nj_bool(true));
        out->status = 200;
    } else {
        nj_set(c.res, "ok", nj_bool(false));
        nj_set(c.res, "error", nj_str(c.err));
        out->status = c.status ? c.status : 400;
    }
    nj_set(c.res, "version", nj_num((double)app->book->version));
    nj_set(c.res, "dirty", nj_bool(app->dirty));
    nj_write(&out->body, c.res);
    nj_free(c.res);
    nj_free(c.q);
}
