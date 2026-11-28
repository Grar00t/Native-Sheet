/* Application layer: features built on the engine, the command API and the
 * local HTTP server. */
#ifndef NS_APP_H
#define NS_APP_H

#include "ns_io.h"

/* ---- hashing (ns_crypto.c) ---- */

void ns_sha512(const void *data, size_t len, uint8_t out[64]);
void ns_base64(const uint8_t *data, size_t len, NsBuf *out);
bool ns_base64_decode(const char *s, size_t len, NsBuf *out);
void ns_hex(const uint8_t *data, size_t len, char *out); /* 2*len+1 */
/* ECMA-376 password hash: SHA-512 over salt+UTF-16LE(password), iterated
 * spin times with a little-endian iteration counter appended. */
void ns_password_hash(const char *password, const uint8_t *salt, size_t salt_len, uint32_t spin, uint8_t out[64]);
/* Fills meta with algorithmName/hashValue/saltValue/spinCount (prefix lets the
 * workbook form use "workbookHashValue" etc). */
void ns_protect_set(NsJson *obj, const char *password, const char *prefix);
bool ns_protect_check(const NsJson *obj, const char *password, const char *prefix);

/* ---- features (ns_features.c) ---- */

/* Conditional formats for the cells of a rectangle. Returns an array of
 * [row, col, {fill,color,b,i,u,s,bar:{pct,color,neg},icon:{set,index}}]. */
NsJson *ns_cf_eval(NsBook *b, NsSheet *s, NsRect view);
/* Data validation: NULL when the input is allowed, otherwise the rule. */
const NsJson *ns_validation_for(NsSheet *s, uint32_t r, uint32_t c);
bool ns_validation_check(NsBook *b, NsSheet *s, uint32_t r, uint32_t c, const NsJson *rule, NsValue v);
NsJson *ns_validation_list(NsBook *b, NsSheet *s, const NsJson *rule, uint32_t r, uint32_t c);
NsJson *ns_validation_invalid_cells(NsBook *b, NsSheet *s); /* for "Circle Invalid Data" */

typedef struct NsSortKey {
    uint32_t col;    /* absolute column (or row when sorting left to right) */
    bool     desc;
    int      by;     /* 0 value, 1 fill colour, 2 font colour */
    uint32_t color;
    char   **custom; /* custom list order or NULL */
    size_t   ncustom;
} NsSortKey;
bool ns_sort_range(NsBook *b, NsSheet *s, NsRect r, const NsSortKey *keys, size_t nkeys, bool header, bool left_to_right,
                   bool match_case, char *err, size_t errlen);

/* AutoFilter: recomputes the filtered flag of rows in the filter range. */
void    ns_filter_apply(NsBook *b, NsSheet *s);
NsJson *ns_filter_values(NsBook *b, NsSheet *s, NsRect range, uint32_t col);
size_t  ns_remove_duplicates(NsBook *b, NsSheet *s, NsRect r, const uint32_t *cols, size_t ncols, bool header);
bool    ns_text_to_columns(NsBook *b, NsSheet *s, NsRect r, const char *delims, bool treat_consecutive, char qualifier,
                           const int *widths, size_t nwidths, char *err, size_t errlen);
/* Fills from the source block into the destination block, extending series. */
void    ns_autofill(NsBook *b, NsSheet *s, NsRect src, NsRect dst, bool copy_only);
/* Series dialog: linear/growth/date steps. */
void    ns_fill_series(NsBook *b, NsSheet *s, NsRect r, bool rows, int type, double step, double stop, bool has_stop, int date_unit);
/* Flash fill: infer from typed examples in column col next to a source block. */
bool    ns_flash_fill(NsBook *b, NsSheet *s, uint32_t row, uint32_t col, size_t *filled, char *err, size_t errlen);

typedef struct NsFind {
    const char *query;
    bool match_case, entire, in_formulas, by_cols;
    int  scope; /* 0 sheet, 1 workbook */
} NsFind;
NsJson *ns_find_all(NsBook *b, NsSheet *s, const NsFind *f, size_t limit);
size_t  ns_replace_all(NsBook *b, NsSheet *s, const NsFind *f, const char *replacement);

bool    ns_subtotal(NsBook *b, NsSheet *s, NsRect r, uint32_t group_col, int fn, const uint32_t *cols, size_t ncols, bool replace,
                    bool below, char *err, size_t errlen);
void    ns_group(NsSheet *s, bool rows, uint32_t a, uint32_t z, int delta);
void    ns_outline_show_level(NsSheet *s, bool rows, int level);
bool    ns_consolidate(NsBook *b, NsSheet *dst, uint32_t r0, uint32_t c0, char **refs, size_t nrefs, int fn, bool top_labels,
                       bool left_labels, char *err, size_t errlen);

/* What-if analysis. */
bool    ns_goal_seek(NsBook *b, NsSheet *set_sheet, uint32_t sr, uint32_t sc, double target, NsSheet *by_sheet, uint32_t br,
                     uint32_t bc, double *found, char *err, size_t errlen);
bool    ns_data_table(NsBook *b, NsSheet *s, NsRect r, const char *row_input, const char *col_input, char *err, size_t errlen);
NsJson *ns_solver(NsBook *b, NsSheet *s, const NsJson *spec, char *err, size_t errlen);

/* Analysis tools write a report to a new sheet and return its id. */
uint32_t ns_analysis_run(NsBook *b, const NsJson *spec, char *err, size_t errlen);
uint32_t ns_forecast_sheet(NsBook *b, const NsJson *spec, char *err, size_t errlen);

/* Pivot tables: computes and writes the pivot described by spec. */
bool    ns_pivot_refresh(NsBook *b, NsJson *spec, char *err, size_t errlen);
/* Queries: executes the steps and writes the result table. */
bool    ns_query_run(NsBook *b, NsJson *query, char *err, size_t errlen);
NsJson *ns_query_preview(NsBook *b, const NsJson *query, size_t max_rows, char *err, size_t errlen);

/* Auditing. */
NsJson *ns_precedents(NsBook *b, NsSheet *s, uint32_t r, uint32_t c);
NsJson *ns_dependents(NsBook *b, NsSheet *s, uint32_t r, uint32_t c);
NsJson *ns_error_cells(NsBook *b, NsSheet *s, size_t limit);
NsJson *ns_evaluate_steps(NsBook *b, NsSheet *s, uint32_t r, uint32_t c);
NsJson *ns_accessibility_check(NsBook *b);

/* ---- application state and command API (ns_api.c) ---- */

typedef struct NsUndo NsUndo;

typedef struct NsClient {
    char     id[40];
    char     name[64];
    char     color[8];
    uint32_t sheet;
    uint32_t r1, c1, r2, c2;
    double   seen;
} NsClient;

typedef struct NsApp {
    NsBook   *book;
    char     *path;       /* file the workbook was opened from or saved to */
    char     *title;      /* display name */
    bool      dirty;
    bool      readonly;   /* protected view until editing is enabled */
    NsUndo  **undo;
    size_t    nundo, undo_cap;
    NsUndo  **redo;
    size_t    nredo, redo_cap;
    size_t    undo_bytes;
    NsJson   *changes;    /* change log for Track Changes */
    NsClient *clients;
    size_t    nclients, clients_cap;
    bool      autosave;
    double    last_change;
    double    last_save;
    char      user[64];
    char      token[65];
    uint64_t  save_version; /* book->version at the last save or load */
    /* Macro recording: mutating commands are appended while recording. */
    bool      recording;
    NsJson   *recorded;
    char      record_name[64];
    /* Version history: the saved bytes of earlier saves (newest last). */
    uint8_t **ver_data;
    size_t   *ver_len;
    NsJson   *ver_info; /* [{time, size, label}] */
    size_t    nver;
    NsJson   *recent;   /* recently opened paths */
} NsApp;

NsApp *ns_app_new(void);
void   ns_app_free(NsApp *app);
bool   ns_app_open_file(NsApp *app, const char *path, char *err, size_t errlen);
bool   ns_app_load_bytes(NsApp *app, const uint8_t *data, size_t len, const char *name, char *err, size_t errlen);
bool   ns_app_save(NsApp *app, const char *path, char *err, size_t errlen);
void   ns_app_tick(NsApp *app); /* autosave and presence expiry */
void   ns_app_reset(NsApp *app, NsBook *book, const char *path, const char *title);

typedef struct NsResponse {
    int         status;
    const char *ctype;
    NsBuf       body;
    char        disposition[256];
} NsResponse;

/* Executes one command. body is the request body (JSON, or raw bytes for
 * uploads); query is the URL query string. */
void ns_api_call(NsApp *app, const char *cmd, const char *query, const char *body, size_t len, NsResponse *out);

/* ---- HTTP (ns_http.c) ---- */

typedef struct NsHttpRequest {
    char        method[8];
    char        path[512];
    char        query[2048];
    char        host[256];
    char        origin[256];
    char        token[80];
    char        ctype[128];
    const char *body;
    size_t      body_len;
} NsHttpRequest;

typedef void (*NsHttpHandler)(void *ctx, const NsHttpRequest *req, NsResponse *resp);
typedef void (*NsHttpIdle)(void *ctx);

/* Binds host:port (port 0 picks a free one) and serves until *stop. */
int  ns_http_listen(const char *host, int port, int *bound_port, char *err, size_t errlen);
void ns_http_serve(int fd, NsHttpHandler handler, NsHttpIdle idle, void *ctx, volatile int *stop);

/* Request handler of the local server (ns_server.c). ctx is an NsServer. */
typedef struct NsServer {
    NsApp        *app;
    int           port;   /* bound port: Host and Origin must name it */
    const char   *ui_dir; /* serve the UI from this folder instead of the embedded copy */
    volatile int *stop;   /* set by /api/quit */
} NsServer;
void ns_server_handle(void *ctx, const NsHttpRequest *req, NsResponse *resp);

/* Embedded user interface (generated at build time). */
typedef struct NsAsset {
    const char          *path;
    const char          *mime;
    const unsigned char *data;
    size_t               len;
} NsAsset;
const NsAsset *ns_asset_find(const char *path);

#endif
