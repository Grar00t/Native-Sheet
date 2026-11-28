/* Spreadsheet engine: values, workbook model, formula AST, evaluation and
 * recalculation. See docs/ENGINE.md for the data layout and invariants. */
#ifndef NS_CORE_H
#define NS_CORE_H

#include "ns_base.h"
#include "ns_json.h"

/* ===================================================================== */
/* Values                                                                 */
/* ===================================================================== */

typedef enum {
    NV_BLANK = 0,
    NV_NUM,
    NV_STR,
    NV_BOOL,
    NV_ERR,
    NV_ARR,
    NV_REF,
    NV_LAMBDA,
    NV_MISSING /* an omitted function argument: f(1,,3) */
} NsVType;

typedef enum {
    NE_NONE = 0,
    NE_NULL,
    NE_DIV0,
    NE_VALUE,
    NE_REF,
    NE_NAME,
    NE_NUM,
    NE_NA,
    NE_SPILL,
    NE_CALC,
    NE_COUNT_
} NsErr;

typedef struct NsStr {
    uint32_t len;
    char     s[]; /* NUL terminated */
} NsStr;

typedef struct NsArray  NsArray;
typedef struct NsLambda NsLambda;

typedef struct NsRef {
    uint32_t sheet_id;
    uint32_t r1, c1, r2, c2; /* inclusive, normalised r1<=r2, c1<=c2 */
} NsRef;

typedef struct NsValue {
    uint8_t t;   /* NsVType */
    uint8_t err; /* NsErr when t == NV_ERR */
    uint8_t pad[6];
    union {
        double    n;
        bool      b;
        NsStr    *s;
        NsArray  *a;
        NsRef    *r;
        NsLambda *l;
    };
} NsValue;

struct NsArray {
    uint32_t rows, cols;
    NsValue  v[];
};

#define NS_AT(arr, r, c) ((arr)->v[(size_t)(r) * (arr)->cols + (c)])

static inline NsValue nv_blank(void) { NsValue v; memset(&v, 0, sizeof v); return v; }
static inline NsValue nv_num(double n) { NsValue v = nv_blank(); v.t = NV_NUM; v.n = n; return v; }
static inline NsValue nv_bool(bool b) { NsValue v = nv_blank(); v.t = NV_BOOL; v.b = b; return v; }
static inline NsValue nv_err(NsErr e) { NsValue v = nv_blank(); v.t = NV_ERR; v.err = (uint8_t)e; return v; }
static inline NsValue nv_missing(void) { NsValue v = nv_blank(); v.t = NV_MISSING; return v; }

/* Arena-backed constructors (evaluation temporaries). */
NsStr   *ns_str_new(NsArena *a, const char *s, size_t len);
NsValue  nv_str(NsArena *a, const char *s, size_t len);
NsValue  nv_cstr(NsArena *a, const char *s);
NsArray *ns_array_new(NsArena *a, uint32_t rows, uint32_t cols);
NsValue  nv_array(NsArray *arr);
NsValue  nv_ref(NsArena *a, uint32_t sheet_id, uint32_t r1, uint32_t c1, uint32_t r2, uint32_t c2);

/* Heap ownership for values stored in cells. persist deep-copies strings and
 * arrays to the heap; release frees what persist allocated. REF and LAMBDA
 * cannot be persisted (persist turns them into #VALUE!/#CALC!). */
NsValue nv_persist(NsValue v);
void    nv_release(NsValue *v);
NsValue nv_copy_to(NsArena *a, NsValue v); /* deep copy into arena */

const char *ns_err_name(NsErr e);           /* "#DIV/0!" */
bool        ns_err_parse(const char *s, size_t len, NsErr *e);
bool        nv_equal(NsValue a, NsValue b); /* exact, case-sensitive; for change detection */

/* Spreadsheet comparison: numbers < text < logicals; text case-insensitive.
 * Blank compares as 0 against numbers, "" against text, FALSE against bool. */
int  nv_compare(NsValue a, NsValue b);

/* Round half away from zero to d decimal places (d may be negative), after
 * removing binary noise beyond 15 significant digits. */
double ns_round_digits(double x, double d);

/* Number formatting in General style (up to 'digits' significant digits). */
void ns_format_general(double n, int digits, char *out, size_t cap);

/* Parse text the way cell entry does. Recognises numbers with thousands
 * separators, percent, currency symbol, parentheses for negatives, dates
 * (ISO, m/d/y, d-mon-y, month name forms), times and date-times.
 * *fmt receives a suggested number format code or NULL. */
bool ns_parse_number_text(const char *s, size_t len, double *out, const char **fmt);

/* ===================================================================== */
/* Dates (1900 date system, including the 1900-02-29 compatibility day)   */
/* ===================================================================== */

double ns_date_serial(long y, long m, long d);      /* normalises overflowing m/d; NAN if out of range */
bool   ns_serial_to_ymd(double serial, int *y, int *m, int *d);
void   ns_serial_to_hms(double serial, int *h, int *mi, int *s, double *frac);
int    ns_weekday(double serial);                     /* 0 = Sunday */
bool   ns_is_leap(int y);
int    ns_days_in_month(int y, int m);

/* ===================================================================== */
/* Styles                                                                 */
/* ===================================================================== */

#define NS_NOCOLOR 0xFFFFFFFFu

enum { NS_HA_GENERAL, NS_HA_LEFT, NS_HA_CENTER, NS_HA_RIGHT, NS_HA_FILL, NS_HA_JUSTIFY, NS_HA_CENTER_CONT, NS_HA_DISTRIBUTED };
enum { NS_VA_BOTTOM, NS_VA_CENTER, NS_VA_TOP, NS_VA_JUSTIFY, NS_VA_DISTRIBUTED };
enum { NS_BD_LEFT, NS_BD_RIGHT, NS_BD_TOP, NS_BD_BOTTOM, NS_BD_DIAG_UP, NS_BD_DIAG_DOWN, NS_BD_COUNT };

typedef struct NsBorder {
    uint8_t  style; /* index into ns_border_style_names */
    uint32_t color;
} NsBorder;

typedef struct NsStyle {
    char     font[32];
    float    size;      /* points */
    uint32_t color;     /* font colour, NS_NOCOLOR = automatic */
    uint8_t  bold, italic, underline /* 0 none 1 single 2 double */, strike, vert /* 0, 1 super, 2 sub */;
    uint32_t fill;      /* solid fill colour or NS_NOCOLOR */
    NsBorder border[NS_BD_COUNT];
    uint8_t  halign, valign, wrap, shrink, indent;
    int16_t  rotation;  /* -90..90 degrees, 255 = stacked vertical text */
    uint16_t numfmt;    /* index into NsBook.numfmts */
    uint8_t  locked, hidden;
} NsStyle;

extern const char *const ns_border_style_names[14];

/* ===================================================================== */
/* Workbook model                                                         */
/* ===================================================================== */

typedef struct NsNode    NsNode;
typedef struct NsFormula NsFormula;
typedef struct NsBook    NsBook;
typedef struct NsSheet   NsSheet;

typedef struct NsRect {
    uint32_t r1, c1, r2, c2;
} NsRect;

typedef struct NsArea {
    uint32_t sheet_id;
    uint32_t r1, c1, r2, c2;
} NsArea;

typedef struct NsCell {
    uint32_t   col;
    uint32_t   style;
    NsValue    v; /* constant value (heap); unused for formula cells */
    NsFormula *f;
} NsCell;

typedef struct NsRow {
    NsCell  *cells; /* sorted by col */
    uint32_t n, cap;
} NsRow;

typedef struct NsDim {
    float    size; /* pixels at 100%; 0 = sheet default */
    uint8_t  hidden;
    uint8_t  level;    /* outline level 0..7 */
    uint8_t  collapsed;
    uint8_t  filtered; /* hidden by an AutoFilter, independent of hidden */
    uint8_t  autosize; /* size chosen automatically to fit a number; it may
                          grow again, unlike a size the user set */
    uint32_t style;
} NsDim;

enum { NS_SHEET_WORK = 0, NS_SHEET_CHART = 1 };
enum { NS_VIS_VISIBLE = 0, NS_VIS_HIDDEN = 1, NS_VIS_VERY_HIDDEN = 2 };

struct NsSheet {
    uint32_t    id;
    char       *name;
    uint8_t     kind;
    uint8_t     visibility;
    NsBook     *book;

    NsRow      *rows; /* indexed by row; length nrows */
    uint32_t    nrows;
    NsDim      *rowdim;
    uint32_t    nrowdim;
    NsDim      *coldim;
    uint32_t    ncoldim;
    float       def_row_h; /* pixels */
    float       def_col_w; /* pixels */

    NsRect     *merges;
    size_t      nmerges, merges_cap;

    /* Everything not hot in recalculation lives here as JSON: validations,
     * conditional formats, notes, comments, hyperlinks, tables, drawing
     * objects, print setup, filter, protection, view settings. See
     * docs/ENGINE.md for the schema. */
    NsJson     *meta;

    NsFormula **spills; /* formulas currently spilling or blocked */
    size_t      nspills, spills_cap;
    uint32_t   *colformulas; /* per-column formula count, NS_MAX_COLS entries */
    uint32_t    ndirty;
};

typedef struct NsName {
    char    *name;
    uint32_t scope; /* 0 = workbook, otherwise sheet id */
    char    *formula; /* without '=' */
    NsNode  *ast;
    NsArena  arena;
    char    *comment;
    bool     hidden;
} NsName;

enum { NS_CALC_AUTO = 0, NS_CALC_MANUAL = 1, NS_CALC_AUTO_NO_TABLES = 2 };

struct NsBook {
    NsSheet  **sheets;
    size_t     nsheets, sheets_cap;
    uint32_t   next_sheet_id;
    uint32_t   active; /* index */

    NsStyle   *styles;
    size_t     nstyles, styles_cap;
    char     **numfmts;
    size_t     nnumfmts, numfmts_cap;

    NsName   **names;
    size_t     nnames, names_cap;

    NsFormula **formulas;
    size_t     nformulas, formulas_cap;

    NsJson    *meta; /* properties, scenarios, queries, scripts, theme, ... */

    int        calc_mode;
    bool       iterative;
    int        max_iter;
    double     max_change;
    bool       needs_full_calc;

    NsArea    *changes; /* pending change set for the next recalculation */
    size_t     nchanges, changes_cap;

    /* Recalculation bookkeeping, so that an edit costs time in proportion
     * to the formulas it affects, not to the size of the workbook. */
    struct NsDepIndex *deps;  /* which formulas read which cells (ns_deps.c) */
    NsFormula **dirty;        /* every formula with NS_F_DIRTY */
    size_t     ndirty, dirty_cap;
    NsFormula **volatiles;    /* NS_F_VOLATILE or NS_F_DYNREF formulas */
    size_t     nvolatiles, volatiles_cap;

    NsArena    eval_arena;
    uint64_t   version;    /* bumps on every mutation */
    uint64_t   calc_count; /* formulas evaluated since open */

    bool       circular;
    uint32_t   circ_sheet, circ_row, circ_col;
};

NsBook  *ns_book_new(void);       /* one empty sheet named Sheet1 */
NsBook  *ns_book_new_empty(void); /* no sheets */
void     ns_book_free(NsBook *b);

NsSheet *ns_book_add_sheet(NsBook *b, const char *name, int index); /* index -1 = append */
bool     ns_book_delete_sheet(NsBook *b, uint32_t sheet_id);
bool     ns_book_move_sheet(NsBook *b, uint32_t sheet_id, int to_index);
bool     ns_book_rename_sheet(NsBook *b, uint32_t sheet_id, const char *name, char *err, size_t errlen);
NsSheet *ns_book_sheet_by_id(const NsBook *b, uint32_t id);
NsSheet *ns_book_sheet_by_name(const NsBook *b, const char *name, size_t len);
int      ns_book_sheet_index(const NsBook *b, uint32_t id);
bool     ns_sheet_name_valid(const char *name, char *err, size_t errlen);
char    *ns_book_unique_sheet_name(const NsBook *b, const char *base);

/* Cells. Get returns NULL for coordinates without a stored cell. */
NsCell  *ns_cell_get(const NsSheet *s, uint32_t r, uint32_t c);
NsCell  *ns_cell_touch(NsSheet *s, uint32_t r, uint32_t c);
void     ns_cell_remove(NsSheet *s, uint32_t r, uint32_t c);
bool     ns_cell_has_content(const NsCell *cell);

/* Value visible at a coordinate, including spilled array elements. The
 * returned value is borrowed from the cell or formula. */
NsValue  ns_sheet_value(const NsSheet *s, uint32_t r, uint32_t c);
NsFormula *ns_spill_owner(const NsSheet *s, uint32_t r, uint32_t c);

/* Content edits. These do not record undo history and do not recalculate;
 * they register the change for the next ns_recalc. */
bool ns_set_input(NsBook *b, NsSheet *s, uint32_t r, uint32_t c, const char *text, size_t len,
                  bool auto_format, char *err, size_t errlen);
void ns_set_value(NsBook *b, NsSheet *s, uint32_t r, uint32_t c, NsValue v);   /* v is copied */
bool ns_set_formula(NsBook *b, NsSheet *s, uint32_t r, uint32_t c, const char *text, size_t len,
                    char *err, size_t errlen);
void ns_clear_contents(NsBook *b, NsSheet *s, uint32_t r, uint32_t c);
void ns_set_cell_style(NsSheet *s, uint32_t r, uint32_t c, uint32_t style);
uint32_t ns_cell_style(const NsSheet *s, uint32_t r, uint32_t c); /* falls back to row/col style */

/* Text the user would edit: "=SUM(A1:A3)", "12.5", "2024-01-31", "'007". */
char *ns_cell_input(const NsBook *b, const NsSheet *s, uint32_t r, uint32_t c);
/* Display text after number formatting; colour from [Red] etc via *color. */
char *ns_cell_display(const NsBook *b, const NsSheet *s, uint32_t r, uint32_t c, uint32_t *color);
char *ns_value_display(const NsBook *b, NsValue v, uint32_t style, uint32_t *color);

/* Extent of stored content (rows/cols with cells, spills); -1 when empty. */
void ns_sheet_used(const NsSheet *s, int64_t *max_row, int64_t *max_col);
void ns_sheet_used_rect(const NsSheet *s, NsRect *rect, bool *empty);

/* Dimensions. */
NsDim  *ns_row_dim(NsSheet *s, uint32_t r, bool create);
NsDim  *ns_col_dim(NsSheet *s, uint32_t c, bool create);
float   ns_row_height(const NsSheet *s, uint32_t r); /* 0 when hidden or filtered */
float   ns_col_width(const NsSheet *s, uint32_t c);
bool    ns_row_visible(const NsSheet *s, uint32_t r);
bool    ns_col_visible(const NsSheet *s, uint32_t c);

/* Merges. */
bool    ns_merge_add(NsSheet *s, NsRect r, char *err, size_t errlen);
bool    ns_merge_remove_at(NsSheet *s, NsRect r); /* removes merges intersecting r */
const NsRect *ns_merge_find(const NsSheet *s, uint32_t r, uint32_t c);

/* Styles and number formats. Interning returns a stable index. */
uint32_t ns_style_intern(NsBook *b, const NsStyle *st);
const NsStyle *ns_style_get(const NsBook *b, uint32_t id);
void     ns_style_default(NsStyle *st);
uint16_t ns_numfmt_intern(NsBook *b, const char *code);
const char *ns_numfmt_code(const NsBook *b, uint16_t id);
bool     ns_style_from_json(NsBook *b, const NsStyle *base, const NsJson *patch, NsStyle *out);
void     ns_style_to_json(const NsBook *b, const NsStyle *st, NsBuf *out);
uint32_t ns_color_parse(const char *s); /* "#RRGGBB" -> 0xRRGGBB, else NS_NOCOLOR */

/* Names. */
NsName  *ns_name_find(const NsBook *b, const char *name, size_t len, uint32_t scope_sheet);
bool     ns_name_set(NsBook *b, const char *name, uint32_t scope, const char *formula,
                     const char *comment, char *err, size_t errlen);
bool     ns_name_delete(NsBook *b, const char *name, uint32_t scope);
bool     ns_name_valid(const char *name, size_t len);

/* Structural edits; adjust formulas, names, merges, dimensions and JSON
 * metadata, then schedule full recalculation. */
bool ns_insert_rows(NsBook *b, NsSheet *s, uint32_t at, uint32_t n);
bool ns_delete_rows(NsBook *b, NsSheet *s, uint32_t at, uint32_t n);
bool ns_insert_cols(NsBook *b, NsSheet *s, uint32_t at, uint32_t n);
bool ns_delete_cols(NsBook *b, NsSheet *s, uint32_t at, uint32_t n);
/* Shift cells inside columns c1..c2 down (insert) or up (delete) starting at
 * row r, or right/left inside rows r1..r2. */
bool ns_shift_cells_down(NsBook *b, NsSheet *s, NsRect rect);
bool ns_shift_cells_up(NsBook *b, NsSheet *s, NsRect rect);
bool ns_shift_cells_right(NsBook *b, NsSheet *s, NsRect rect);
bool ns_shift_cells_left(NsBook *b, NsSheet *s, NsRect rect);

/* Copy: formulas get relative references shifted. what: bit 1 contents,
 * bit 2 styles. transpose swaps axes. skip_blanks leaves destination
 * cells untouched where the source is empty. */
enum { NS_COPY_CONTENT = 1, NS_COPY_STYLE = 2, NS_COPY_VALUES = 4 };
void ns_copy_range(NsBook *b, NsSheet *src, NsRect from, NsSheet *dst, uint32_t r, uint32_t c,
                   int what, bool transpose, bool skip_blanks, int op /* 0 none, 1 add, 2 sub, 3 mul, 4 div */);
/* Cut and paste: moves cells and re-targets references to them. */
void ns_move_range(NsBook *b, NsSheet *src, NsRect from, NsSheet *dst, uint32_t r, uint32_t c);

/* Snapshots for undo. */
typedef struct NsSnapshot NsSnapshot;
NsSnapshot *ns_snapshot_rect(NsBook *b, NsSheet *s, NsRect rect);
NsSnapshot *ns_snapshot_sheet(NsBook *b, NsSheet *s);
NsSnapshot *ns_snapshot_book(NsBook *b);
void        ns_snapshot_restore(NsBook *b, const NsSnapshot *snap);
size_t      ns_snapshot_bytes(const NsSnapshot *snap);
void        ns_snapshot_free(NsSnapshot *snap);

/* Re-parse every formula and name (after sheet rename, name changes, load). */
void ns_book_reparse_all(NsBook *b);

/* ===================================================================== */
/* Formulas                                                               */
/* ===================================================================== */

typedef enum {
    NN_NUM, NN_STR, NN_BOOL, NN_ERR, NN_REF, NN_NAME, NN_FUNC, NN_CALL,
    NN_UNARY, NN_BINARY, NN_PERCENT, NN_ARRAY, NN_MISSING, NN_STRUCT, NN_SPILL, NN_PAREN
} NsNodeKind;

/* Reference flags */
#define NS_REF_ABS_C1   0x01
#define NS_REF_ABS_R1   0x02
#define NS_REF_ABS_C2   0x04
#define NS_REF_ABS_R2   0x08
#define NS_REF_AREA     0x10 /* written with two corners */
#define NS_REF_COLS     0x20 /* A:C */
#define NS_REF_ROWS     0x40 /* 1:3 */
#define NS_REF_SHEET    0x80 /* explicit sheet prefix */

/* Structured reference specifiers */
#define NS_ST_DATA    0x01
#define NS_ST_HEADERS 0x02
#define NS_ST_TOTALS  0x04
#define NS_ST_ALL     0x08
#define NS_ST_THISROW 0x10

struct NsNode {
    uint8_t  kind;
    uint8_t  op;    /* operator character for UNARY/BINARY: + - * / ^ & = < > ':' and 'l' <=, 'g' >=, 'n' <>, '@' */
    uint8_t  flags; /* NS_REF_* for refs */
    uint32_t n;     /* argument count / array element count */
    uint32_t rows, cols; /* NN_ARRAY */
    union {
        double num;
        bool   b;
        uint8_t err;
        struct { const char *s; uint32_t len; } str; /* NN_STR, NN_NAME */
        struct { uint32_t sheet_id; uint32_t r1, c1, r2, c2; } ref;
        const struct NsFunc *fn;                      /* NN_FUNC */
        struct { const char *table; const char *col1; const char *col2; uint8_t spec; } st;
    } u;
    NsNode **args;
};

enum {
    NS_F_DIRTY    = 0x01,
    NS_F_VOLATILE = 0x02,
    NS_F_SPILLED  = 0x04, /* result occupies spill_r x spill_c */
    NS_F_BLOCKED  = 0x08, /* wanted to spill, could not */
    NS_F_ACTIVE   = 0x10, /* on the evaluation stack */
    NS_F_DYNREF   = 0x20, /* uses INDIRECT/OFFSET; precedents unknown statically */
    NS_F_CSE      = 0x40, /* legacy array formula over a fixed range */
    NS_F_CYCLE    = 0x80, /* member of a circular reference found this pass */
    NS_F_SPILLCYCLE = 0x100 /* would spill over cells its own result depends on: shows
                               0 and keeps watching its wanted area (want_r x want_c) */
};

struct NsFormula {
    NsArena  arena;
    NsNode  *ast;
    char    *text; /* canonical text without leading '=' */
    NsValue  result;
    uint32_t flags;
    NsSheet *sheet;
    uint32_t row, col;
    size_t   index; /* in book->formulas */
    NsArea  *deps;
    uint32_t ndeps;
    uint32_t *dep_reg;   /* per dep: index entry and listener slot (ns_deps.c) */
    uint32_t dirty_slot; /* position in book->dirty + 1; 0 when clean */
    uint32_t vol_slot;   /* position in book->volatiles + 1; 0 when not volatile */
    uint32_t spill_r, spill_c; /* current spill extent (rows, cols) */
    uint32_t want_r, want_c;   /* extent requested by the last result */
    NsRect   cse;              /* NS_F_CSE target range */
};

typedef struct NsParseError {
    size_t pos;
    char   msg[96];
} NsParseError;

/* Parse formula text (leading '=' optional) relative to a home cell. The
 * tree lives in arena. Unknown sheet names yield #REF! nodes. */
NsNode *ns_parse_formula(NsBook *b, NsSheet *home, uint32_t row, uint32_t col, const char *text,
                         size_t len, NsArena *arena, NsParseError *err);
/* Canonical text. Relative references are shifted by (dr, dc); a reference
 * pushed off the grid becomes #REF!. */
char   *ns_formula_to_text(const NsBook *b, const NsSheet *home, const NsNode *node, int64_t dr, int64_t dc);
/* Text of formula rewritten for a copy from (r,c) to (r+dr, c+dc). */
char   *ns_formula_shift_text(NsBook *b, NsSheet *home, uint32_t row, uint32_t col, const char *text,
                              int64_t dr, int64_t dc);
const char *ns_parse_function_name(const char *s, size_t len, size_t *consumed);

/* Reference adjustment for structural edits and moves. */
enum {
    NS_ADJ_INS_ROWS, NS_ADJ_DEL_ROWS, NS_ADJ_INS_COLS, NS_ADJ_DEL_COLS,
    NS_ADJ_SHIFT_DOWN, NS_ADJ_SHIFT_UP, NS_ADJ_SHIFT_RIGHT, NS_ADJ_SHIFT_LEFT, NS_ADJ_MOVE
};
typedef struct NsAdjust {
    int      kind;
    uint32_t sheet_id;     /* sheet whose cells move */
    uint32_t at, n;        /* first row/col and count */
    uint32_t band1, band2; /* other-axis limits for SHIFT_* */
    NsRect   src;          /* MOVE source */
    uint32_t dst_sheet_id; /* MOVE destination sheet */
    int64_t  dr, dc;       /* MOVE offset */
} NsAdjust;
/* Rewrites references in place; returns true when anything changed. */
bool  ns_adjust_tree(NsBook *b, NsNode *node, const NsAdjust *adj);
/* Space-separated reference list ("A1:B2 D4", "Sheet2!$A$1"). Returns new
 * heap text, or NULL when unchanged. Fully deleted pieces are dropped. */
char *ns_adjust_ref_text(NsBook *b, NsSheet *home, const char *text, const NsAdjust *adj);
char *ns_adjust_formula_text(NsBook *b, NsSheet *home, const char *text, const NsAdjust *adj);
void  ns_adjust_json(NsBook *b, NsSheet *home, NsJson *j, const NsAdjust *adj);

/* Parses "A1", "A1:B2", "Sheet1!A1:B2", "A:A", "1:3" into an area. */
bool  ns_parse_area(NsBook *b, NsSheet *home, const char *text, size_t len, NsArea *out);
/* Area of a structured reference node (NN_STRUCT) evaluated at (row, col). */
bool  ns_table_area(NsBook *b, NsSheet *home, uint32_t row, uint32_t col, const NsNode *st, NsArea *out);
/* Formats an area; with_sheet adds the (quoted if needed) sheet name. */
char *ns_area_to_text(const NsBook *b, const NsArea *a, bool with_sheet, bool absolute);
void  ns_quote_sheet_name(NsBuf *out, const char *name);

/* Static precedents of a tree (references, names, structured refs). */
void ns_collect_deps(NsBook *b, NsSheet *home, uint32_t row, uint32_t col, const NsNode *node, NsArea **out,
                     uint32_t *n, size_t *cap, uint32_t *flags);

/* ===================================================================== */
/* Evaluation                                                             */
/* ===================================================================== */

typedef struct NsScope {
    struct NsScope *parent;
    const char     *name;
    uint32_t        len;
    NsValue         v;
} NsScope;

struct NsLambda {
    uint32_t     nparams;
    const char **params;
    uint32_t    *plens;
    NsNode      *body;
    NsScope     *closure;
};

typedef struct NsEval {
    NsBook   *book;
    NsSheet  *sheet;
    uint32_t  row, col;   /* home cell */
    int64_t   dr, dc;     /* offset applied to relative references */
    NsArena  *arena;
    NsScope  *scope;
    int       depth;
    int       calls;      /* lambda call depth */
    NsFormula *self;
    bool      volatile_hit;
    bool      dynref_hit;
} NsEval;

typedef NsValue (*NsFnImpl)(NsEval *e, int argc, NsValue *argv);
typedef NsValue (*NsFnLazy)(NsEval *e, int argc, NsNode **args);

enum {
    NS_CAT_FIN = 0, NS_CAT_LOGIC, NS_CAT_TEXT, NS_CAT_DATE, NS_CAT_LOOKUP, NS_CAT_MATH, NS_CAT_STAT,
    NS_CAT_ENG, NS_CAT_INFO, NS_CAT_COMPAT, NS_CAT_WEB, NS_CAT_DB, NS_CAT_COUNT
};

#define FN_VOLATILE 0x01
#define FN_XLFN     0x02 /* stored with _xlfn. prefix in XLSX */
#define FN_XLWS     0x04 /* stored with _xlfn._xlws. prefix */
#define FN_DYNREF   0x08 /* result is a reference computed at run time */
#define FN_ERRARGS  0x100 /* do not short-circuit error arguments */
#define FN_ALL      0xFFFFFFFFu

typedef struct NsFunc {
    const char *name;
    int8_t      min_args;
    int16_t     max_args;  /* -1 = up to 255 */
    uint8_t     cat;
    uint32_t    flags;
    uint32_t    scalar;    /* bit i: argument i is scalar (arrays are lifted); bit 31 covers i >= 31 */
    uint32_t    refs;      /* bit i: argument i is passed as NV_REF when given a reference */
    NsFnImpl    fn;
    NsFnLazy    lazy;
    const char *args;
    const char *desc;
} NsFunc;

const NsFunc *ns_func_find(const char *name, size_t len);
size_t        ns_func_count(void);
const NsFunc *ns_func_at(size_t i); /* sorted by name */
const char   *ns_category_name(int cat);

NsValue ns_eval_node(NsEval *e, NsNode *node);
/* Evaluate formula text at a cell without storing it (used by validation,
 * conditional formats, goal seek, the formula evaluator). */
NsValue ns_eval_text(NsBook *b, NsSheet *s, uint32_t row, uint32_t col, const char *text, NsArena *arena,
                     bool *ok);
void    ns_eval_init(NsEval *e, NsBook *b, NsSheet *s, uint32_t row, uint32_t col, NsArena *arena);

/* Dereference: refs become a scalar (1x1) or array; spill refs resolved. */
NsValue ns_deref(NsEval *e, NsValue v);
NsValue ns_cell_value_eval(NsEval *e, NsSheet *s, uint32_t r, uint32_t c); /* recalcs dirty precedent */
NsValue ns_call_lambda(NsEval *e, NsLambda *l, int argc, NsValue *argv);

/* Coercions used by functions. Each returns false and sets *err on failure. */
bool ns_to_num(NsEval *e, NsValue v, double *out, NsErr *err);
bool ns_to_bool(NsEval *e, NsValue v, bool *out, NsErr *err);
NsStr *ns_to_str(NsEval *e, NsValue v, NsErr *err); /* NULL with *err on error */
bool ns_to_int(NsEval *e, NsValue v, long long *out, NsErr *err); /* truncates */
NsValue ns_scalar(NsEval *e, NsValue v); /* top-left of arrays/refs */

/* Iterate every value of a value (scalar, array, or reference area). For
 * references only stored cells are visited unless visit_blank is set. */
typedef bool (*NsVisit)(void *ctx, NsValue v, bool from_ref, uint32_t r, uint32_t c);
bool ns_foreach(NsEval *e, NsValue v, bool visit_blank, NsVisit fn, void *ctx);

/* Materialise a value as an array (scalars become 1x1). References are
 * clipped to the sheet's used range when large. */
NsArray *ns_to_array(NsEval *e, NsValue v, NsErr *err);
/* The sheet and last cell of a reference, clipped as ns_to_array clips it.
 * Fails with #REF! for a missing sheet and #NUM! for an oversized area. */
bool     ns_ref_extent(NsEval *e, const NsRef *r, NsSheet **s, uint32_t *r2, uint32_t *c2, NsErr *err);

/* ===================================================================== */
/* Recalculation                                                          */
/* ===================================================================== */

NsFormula *ns_formula_new(NsBook *b, NsSheet *s, uint32_t r, uint32_t c);
void       ns_formula_free(NsBook *b, NsFormula *f);
/* Re-collects f's precedents from its tree and re-indexes them. Call after
 * the tree or the formula's position changes. */
void       ns_formula_update_deps(NsBook *b, NsFormula *f);
void       ns_formula_mark_dirty(NsBook *b, NsFormula *f);
void       ns_formula_set_sheet(NsFormula *f, NsSheet *to); /* cell moved to another sheet */

/* Dependency index (ns_deps.c): for any area, the formulas whose precedents
 * intersect it, in time proportional to the answer rather than to the
 * number of formulas in the book. */
void     ns_deps_register(NsBook *b, NsFormula *f);   /* f->deps must be set */
void     ns_deps_unregister(NsBook *b, NsFormula *f);
void     ns_deps_query(NsBook *b, const NsArea *area, void (*fn)(NsBook *, NsFormula *, void *), void *ctx);
void     ns_deps_free(NsBook *b);
void     ns_deps_settle(NsBook *b);  /* sort pending ranges if enough have built up */
uint64_t ns_deps_examined(const NsBook *b); /* listeners visited by queries since open */

void ns_mark_changed(NsBook *b, uint32_t sheet_id, uint32_t r1, uint32_t c1, uint32_t r2, uint32_t c2);
void ns_mark_all_dirty(NsBook *b);
/* Evaluates pending work. force ignores manual calculation mode. Returns the
 * number of formulas evaluated. */
size_t ns_recalc(NsBook *b, bool force);
void   ns_recalc_sheet(NsBook *b, NsSheet *s);

/* Number formats (ns_numfmt.c). */
void ns_numfmt_render(const char *code, NsValue v, NsBuf *out, uint32_t *color);
bool ns_numfmt_is_date(const char *code);
bool ns_numfmt_is_percent(const char *code);
const char *ns_numfmt_builtin(int id); /* XLSX built-in ids 0..49, NULL if none */
int  ns_numfmt_builtin_id(const char *code);

#endif
