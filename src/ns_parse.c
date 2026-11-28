/* Formula lexer, parser, serializer and reference adjustment. */
#include "ns_core.h"

#include <ctype.h>

#define MAX_DEPTH 200

typedef enum {
    T_END, T_NUM, T_STR, T_ERR, T_WORD, T_SHEET, T_OP, T_LPAREN, T_RPAREN, T_COMMA, T_SEMI,
    T_LBRACE, T_RBRACE, T_LBRACKET, T_HASH
} TokKind;

typedef struct {
    TokKind     kind;
    const char *s;
    size_t      len;
    size_t      pos;
    char        op[3];
    double      num;
    uint8_t     err;
    bool        space_before;
    char       *text; /* T_STR, T_SHEET unescaped (arena) */
} Tok;

typedef struct {
    NsBook       *book;
    NsSheet      *home;
    uint32_t      row, col;
    const char   *src;
    size_t        len;
    size_t        pos;
    Tok           tok;
    NsArena      *arena;
    NsParseError *err;
    bool          failed;
    int           depth;
} P;

static void fail(P *p, size_t pos, const char *msg)
{
    if (p->failed) return;
    p->failed = true;
    if (p->err) {
        p->err->pos = pos;
        snprintf(p->err->msg, sizeof p->err->msg, "%s", msg);
    }
}

static bool word_char(unsigned char c)
{
    return isalnum(c) || c == '_' || c == '.' || c == '$' || c == '\\' || c == '?' || c >= 0x80;
}

static void next(P *p)
{
    Tok *t = &p->tok;
    size_t start = p->pos;
    while (p->pos < p->len && (p->src[p->pos] == ' ' || p->src[p->pos] == '\n' || p->src[p->pos] == '\r' || p->src[p->pos] == '\t')) p->pos++;
    memset(t, 0, sizeof *t);
    t->space_before = p->pos > start;
    t->pos = p->pos;
    if (p->pos >= p->len) { t->kind = T_END; return; }
    const char *s = p->src;
    size_t i = p->pos;
    unsigned char c = (unsigned char)s[i];
    t->s = s + i;

    if (isdigit(c) || (c == '.' && i + 1 < p->len && isdigit((unsigned char)s[i + 1]))) {
        /* A number unless letters follow immediately (e.g. a name like 1ABC is
         * not valid anyway, but "1:3" rows are handled by the parser). */
        size_t j = i;
        while (j < p->len && isdigit((unsigned char)s[j])) j++;
        if (j < p->len && s[j] == '.') { j++; while (j < p->len && isdigit((unsigned char)s[j])) j++; }
        if (j < p->len && (s[j] == 'e' || s[j] == 'E')) {
            size_t k = j + 1;
            if (k < p->len && (s[k] == '+' || s[k] == '-')) k++;
            if (k < p->len && isdigit((unsigned char)s[k])) {
                while (k < p->len && isdigit((unsigned char)s[k])) k++;
                j = k;
            }
        }
        if (j < p->len && (isalpha((unsigned char)s[j]) || s[j] == '_' || s[j] == '!')) goto word;
        char tmp[128];
        size_t n = j - i;
        if (n >= sizeof tmp) { fail(p, i, "number too long"); t->kind = T_END; return; }
        memcpy(tmp, s + i, n);
        tmp[n] = 0;
        t->kind = T_NUM;
        t->num = strtod(tmp, NULL);
        t->len = n;
        p->pos = j;
        return;
    }
    if (c == '"') {
        NsBuf b = {0};
        size_t j = i + 1;
        for (;;) {
            if (j >= p->len) { nsb_free(&b); fail(p, i, "unterminated string"); t->kind = T_END; return; }
            if (s[j] == '"') {
                if (j + 1 < p->len && s[j + 1] == '"') { nsb_putc(&b, '"'); j += 2; continue; }
                j++;
                break;
            }
            nsb_putc(&b, s[j++]);
        }
        t->kind = T_STR;
        t->text = ns_arena_strndup(p->arena, nsb_cstr(&b), b.len);
        t->len = b.len;
        nsb_free(&b);
        p->pos = j;
        return;
    }
    if (c == '\'') {
        NsBuf b = {0};
        size_t j = i + 1;
        for (;;) {
            if (j >= p->len) { nsb_free(&b); fail(p, i, "unterminated sheet name"); t->kind = T_END; return; }
            if (s[j] == '\'') {
                if (j + 1 < p->len && s[j + 1] == '\'') { nsb_putc(&b, '\''); j += 2; continue; }
                j++;
                break;
            }
            nsb_putc(&b, s[j++]);
        }
        if (j >= p->len || s[j] != '!') { nsb_free(&b); fail(p, j, "expected ! after quoted sheet name"); t->kind = T_END; return; }
        t->kind = T_SHEET;
        t->text = ns_arena_strndup(p->arena, nsb_cstr(&b), b.len);
        t->len = b.len;
        nsb_free(&b);
        p->pos = j + 1;
        return;
    }
    if (c == '#') {
        static const char *const errs[] = {"#NULL!", "#DIV/0!", "#VALUE!", "#REF!", "#NAME?", "#NUM!", "#N/A", "#SPILL!", "#CALC!", "#GETTING_DATA"};
        for (size_t k = 0; k < NS_COUNT(errs); k++) {
            size_t n = strlen(errs[k]);
            if (p->len - i >= n && ns_strcasecmp_n(s + i, n, errs[k], n) == 0) {
                t->kind = T_ERR;
                t->err = k < 9 ? (uint8_t)(k + 1) : NE_NA;
                t->len = n;
                p->pos = i + n;
                return;
            }
        }
        t->kind = T_HASH;
        t->len = 1;
        p->pos = i + 1;
        return;
    }
    if (word_char(c)) {
    word:;
        size_t j = i;
        while (j < p->len && word_char((unsigned char)s[j])) j++;
        if (j < p->len && s[j] == '!') {
            t->kind = T_SHEET;
            t->text = ns_arena_strndup(p->arena, s + i, j - i);
            t->len = j - i;
            p->pos = j + 1;
            return;
        }
        t->kind = T_WORD;
        t->len = j - i;
        p->pos = j;
        return;
    }
    p->pos = i + 1;
    t->len = 1;
    switch (c) {
    case '(': t->kind = T_LPAREN; return;
    case ')': t->kind = T_RPAREN; return;
    case ',': t->kind = T_COMMA; return;
    case ';': t->kind = T_SEMI; return;
    case '{': t->kind = T_LBRACE; return;
    case '}': t->kind = T_RBRACE; return;
    case '[': t->kind = T_LBRACKET; return;
    default: break;
    }
    t->kind = T_OP;
    t->op[0] = (char)c;
    if ((c == '<' || c == '>') && i + 1 < p->len && (s[i + 1] == '=' || (c == '<' && s[i + 1] == '>'))) {
        t->op[1] = s[i + 1];
        p->pos = i + 2;
        t->len = 2;
    }
    if (!strchr("+-*/^&=<>%:@", c)) fail(p, i, "unexpected character");
}

/* ---- node construction ---- */

static NsNode *node(P *p, NsNodeKind k)
{
    NsNode *n = ns_arena_alloc(p->arena, sizeof *n);
    n->kind = (uint8_t)k;
    return n;
}

static NsNode *err_node(P *p, NsErr e)
{
    NsNode *n = node(p, NN_ERR);
    n->u.err = (uint8_t)e;
    return n;
}

/* ---- reference recognition ---- */

static bool parse_cell_word(const char *s, size_t len, uint32_t *row, uint32_t *col, uint8_t *absf)
{
    size_t i = 0;
    uint8_t f = 0;
    if (i < len && s[i] == '$') { f |= NS_REF_ABS_C1; i++; }
    size_t cs = i;
    while (i < len && isalpha((unsigned char)s[i])) i++;
    if (!ns_parse_col(s + cs, i - cs, col)) return false;
    if (i < len && s[i] == '$') { f |= NS_REF_ABS_R1; i++; }
    size_t rs = i;
    uint64_t r = 0;
    while (i < len && isdigit((unsigned char)s[i])) { r = r * 10 + (uint64_t)(s[i] - '0'); i++; if (r > NS_MAX_ROWS) return false; }
    if (i == rs || i != len || r == 0) return false;
    *row = (uint32_t)(r - 1);
    *absf = f;
    return true;
}

static bool parse_col_word(const char *s, size_t len, uint32_t *col, bool *abs)
{
    *abs = len > 0 && s[0] == '$';
    if (*abs) { s++; len--; }
    for (size_t i = 0; i < len; i++) if (!isalpha((unsigned char)s[i])) return false;
    return ns_parse_col(s, len, col);
}

static bool parse_row_word(const char *s, size_t len, uint32_t *row, bool *abs)
{
    *abs = len > 0 && s[0] == '$';
    if (*abs) { s++; len--; }
    if (!len || len > 7) return false;
    uint64_t r = 0;
    for (size_t i = 0; i < len; i++) {
        if (!isdigit((unsigned char)s[i])) return false;
        r = r * 10 + (uint64_t)(s[i] - '0');
    }
    if (r == 0 || r > NS_MAX_ROWS) return false;
    *row = (uint32_t)(r - 1);
    return true;
}

static bool resolve_sheet(P *p, const char *name, size_t len, uint32_t *id)
{
    NsSheet *s = ns_book_sheet_by_name(p->book, name, len);
    if (!s) return false;
    *id = s->id;
    return true;
}

static NsNode *parse_expr(P *p);

/* Peek at the raw source after the current token without consuming. */
static bool peek_colon_word(P *p, const char **ws, size_t *wl)
{
    size_t i = p->pos;
    if (i >= p->len || p->src[i] != ':') return false;
    i++;
    size_t j = i;
    if (j < p->len && p->src[j] == '$') j++;
    while (j < p->len && (isalnum((unsigned char)p->src[j]) || p->src[j] == '$')) j++;
    if (j == i) return false;
    *ws = p->src + i;
    *wl = j - i;
    return true;
}

/* Reference starting at current word token (possibly after a sheet prefix). */
static NsNode *try_reference(P *p, uint32_t sheet_id, bool explicit_sheet)
{
    const char *w = p->tok.s;
    size_t wl = p->tok.len;
    const char *w2;
    size_t wl2;
    uint32_t r1, c1, r2, c2;
    uint8_t f1, f2;
    NsNode *n;
    if (parse_cell_word(w, wl, &r1, &c1, &f1)) {
        n = node(p, NN_REF);
        n->u.ref.sheet_id = sheet_id;
        n->u.ref.r1 = n->u.ref.r2 = r1;
        n->u.ref.c1 = n->u.ref.c2 = c1;
        n->flags = f1 | (explicit_sheet ? NS_REF_SHEET : 0);
        if (peek_colon_word(p, &w2, &wl2) && parse_cell_word(w2, wl2, &r2, &c2, &f2)) {
            p->pos = (size_t)(w2 - p->src) + wl2;
            n->u.ref.r1 = NS_MIN(r1, r2);
            n->u.ref.r2 = NS_MAX(r1, r2);
            n->u.ref.c1 = NS_MIN(c1, c2);
            n->u.ref.c2 = NS_MAX(c1, c2);
            uint8_t fl = NS_REF_AREA | (explicit_sheet ? NS_REF_SHEET : 0);
            /* Keep the abs markers attached to the corner they were written on. */
            fl |= (c1 <= c2 ? (f1 & NS_REF_ABS_C1) : (f2 & NS_REF_ABS_C1));
            fl |= (r1 <= r2 ? (f1 & NS_REF_ABS_R1) : (f2 & NS_REF_ABS_R1));
            fl |= (c1 <= c2 ? ((f2 & NS_REF_ABS_C1) ? NS_REF_ABS_C2 : 0) : ((f1 & NS_REF_ABS_C1) ? NS_REF_ABS_C2 : 0));
            fl |= (r1 <= r2 ? ((f2 & NS_REF_ABS_R1) ? NS_REF_ABS_R2 : 0) : ((f1 & NS_REF_ABS_R1) ? NS_REF_ABS_R2 : 0));
            n->flags = fl;
        }
        next(p);
        return n;
    }
    bool a1, a2;
    if (parse_col_word(w, wl, &c1, &a1) && peek_colon_word(p, &w2, &wl2) && parse_col_word(w2, wl2, &c2, &a2)) {
        p->pos = (size_t)(w2 - p->src) + wl2;
        n = node(p, NN_REF);
        n->u.ref.sheet_id = sheet_id;
        n->u.ref.r1 = 0;
        n->u.ref.r2 = NS_MAX_ROWS - 1;
        n->u.ref.c1 = NS_MIN(c1, c2);
        n->u.ref.c2 = NS_MAX(c1, c2);
        n->flags = NS_REF_AREA | NS_REF_COLS | NS_REF_ABS_R1 | NS_REF_ABS_R2 | (a1 ? NS_REF_ABS_C1 : 0) | (a2 ? NS_REF_ABS_C2 : 0) |
                   (explicit_sheet ? NS_REF_SHEET : 0);
        next(p);
        return n;
    }
    if (parse_row_word(w, wl, &r1, &a1) && peek_colon_word(p, &w2, &wl2) && parse_row_word(w2, wl2, &r2, &a2)) {
        p->pos = (size_t)(w2 - p->src) + wl2;
        n = node(p, NN_REF);
        n->u.ref.sheet_id = sheet_id;
        n->u.ref.c1 = 0;
        n->u.ref.c2 = NS_MAX_COLS - 1;
        n->u.ref.r1 = NS_MIN(r1, r2);
        n->u.ref.r2 = NS_MAX(r1, r2);
        n->flags = NS_REF_AREA | NS_REF_ROWS | NS_REF_ABS_C1 | NS_REF_ABS_C2 | (a1 ? NS_REF_ABS_R1 : 0) | (a2 ? NS_REF_ABS_R2 : 0) |
                   (explicit_sheet ? NS_REF_SHEET : 0);
        next(p);
        return n;
    }
    return NULL;
}

/* ---- structured references ---- */

static char *read_bracket_name(P *p)
{
    /* At p->pos just after '['; reads up to the matching ']' with ' escapes. */
    NsBuf b = {0};
    while (p->pos < p->len) {
        char c = p->src[p->pos];
        if (c == '\'' && p->pos + 1 < p->len) { nsb_putc(&b, p->src[p->pos + 1]); p->pos += 2; continue; }
        if (c == ']') { p->pos++; break; }
        nsb_putc(&b, c);
        p->pos++;
    }
    /* trim */
    const char *s = nsb_cstr(&b);
    size_t st = 0, en = b.len;
    while (st < en && s[st] == ' ') st++;
    while (en > st && s[en - 1] == ' ') en--;
    char *out = ns_arena_strndup(p->arena, s + st, en - st);
    nsb_free(&b);
    return out;
}

static bool apply_special(const char *item, uint8_t *spec)
{
    if (ns_stricmp(item, "#All") == 0) *spec |= NS_ST_ALL;
    else if (ns_stricmp(item, "#Data") == 0) *spec |= NS_ST_DATA;
    else if (ns_stricmp(item, "#Headers") == 0) *spec |= NS_ST_HEADERS;
    else if (ns_stricmp(item, "#Totals") == 0) *spec |= NS_ST_TOTALS;
    else if (ns_stricmp(item, "#This Row") == 0) *spec |= NS_ST_THISROW;
    else return false;
    return true;
}

/* Called with p->pos just after '['. */
static NsNode *parse_structured(P *p, const char *table)
{
    NsNode *n = node(p, NN_STRUCT);
    n->u.st.table = table;
    uint8_t spec = 0;
    const char *c1 = NULL, *c2 = NULL;
    if (p->pos < p->len && p->src[p->pos] == '[') {
        /* [[...],[...]] or [[a]:[b]] */
        for (;;) {
            if (p->pos >= p->len || p->src[p->pos] != '[') { fail(p, p->pos, "bad structured reference"); return n; }
            p->pos++;
            char *item = read_bracket_name(p);
            if (item[0] == '#') {
                if (!apply_special(item, &spec)) { fail(p, p->pos, "unknown structured reference item"); return n; }
            } else if (item[0] == '@') {
                spec |= NS_ST_THISROW;
                if (item[1]) c1 = item + 1;
            } else if (!c1) {
                c1 = item;
            } else {
                c2 = item;
            }
            while (p->pos < p->len && p->src[p->pos] == ' ') p->pos++;
            if (p->pos < p->len && (p->src[p->pos] == ',' || p->src[p->pos] == ':')) { p->pos++; while (p->pos < p->len && p->src[p->pos] == ' ') p->pos++; continue; }
            if (p->pos < p->len && p->src[p->pos] == ']') { p->pos++; break; }
            fail(p, p->pos, "expected ] in structured reference");
            return n;
        }
    } else if (p->pos < p->len && p->src[p->pos] == '@') {
        p->pos++;
        spec |= NS_ST_THISROW;
        if (p->pos < p->len && p->src[p->pos] == '[') {
            p->pos++;
            c1 = read_bracket_name(p);
            if (p->pos < p->len && p->src[p->pos] == ']') p->pos++;
        } else {
            c1 = read_bracket_name(p);
            if (!*c1) c1 = NULL;
        }
    } else {
        char *item = read_bracket_name(p);
        if (item[0] == '#') {
            if (!apply_special(item, &spec)) { fail(p, p->pos, "unknown structured reference item"); return n; }
        } else if (*item) {
            c1 = item;
        }
    }
    if (!spec || (spec == NS_ST_THISROW && 0)) spec |= (spec ? 0 : NS_ST_DATA);
    n->u.st.col1 = c1;
    n->u.st.col2 = c2;
    n->u.st.spec = spec;
    next(p);
    return n;
}

/* ---- expressions ---- */

static NsNode *parse_args(P *p, NsNode *n)
{
    /* current token is '(' */
    next(p);
    NsNode *args[256];
    uint32_t count = 0;
    if (p->tok.kind == T_RPAREN) {
        next(p);
        n->n = 0;
        return n;
    }
    for (;;) {
        if (count >= 255) { fail(p, p->tok.pos, "too many arguments"); return n; }
        if (p->tok.kind == T_COMMA || p->tok.kind == T_RPAREN) {
            args[count++] = node(p, NN_MISSING);
        } else {
            NsNode *a = parse_expr(p);
            if (p->failed) return n;
            args[count++] = a;
        }
        if (p->tok.kind == T_COMMA) { next(p); continue; }
        if (p->tok.kind == T_RPAREN) { next(p); break; }
        fail(p, p->tok.pos, "expected , or )");
        return n;
    }
    n->n = count;
    n->args = ns_arena_alloc(p->arena, sizeof(NsNode *) * (count ? count : 1));
    memcpy(n->args, args, sizeof(NsNode *) * count);
    return n;
}

static NsNode *parse_array(P *p)
{
    size_t open = p->tok.pos;
    next(p);
    NsNode *items[4096];
    uint32_t count = 0, cols = 0, cur = 0, rows = 1;
    for (;;) {
        NsNode *it;
        bool neg = false;
        if (p->tok.kind == T_OP && (p->tok.op[0] == '-' || p->tok.op[0] == '+') && !p->tok.op[1]) {
            neg = p->tok.op[0] == '-';
            next(p);
            if (p->tok.kind != T_NUM) { fail(p, p->tok.pos, "array constants hold numbers, text, logicals or errors"); return NULL; }
        }
        switch (p->tok.kind) {
        case T_NUM: it = node(p, NN_NUM); it->u.num = neg ? -p->tok.num : p->tok.num; break;
        case T_STR: it = node(p, NN_STR); it->u.str.s = p->tok.text; it->u.str.len = (uint32_t)p->tok.len; break;
        case T_ERR: it = err_node(p, (NsErr)p->tok.err); break;
        case T_WORD:
            if (p->tok.len == 4 && ns_strcasecmp_n(p->tok.s, 4, "TRUE", 4) == 0) { it = node(p, NN_BOOL); it->u.b = true; break; }
            if (p->tok.len == 5 && ns_strcasecmp_n(p->tok.s, 5, "FALSE", 5) == 0) { it = node(p, NN_BOOL); it->u.b = false; break; }
            /* fallthrough */
        default:
            fail(p, p->tok.pos, "array constants hold numbers, text, logicals or errors");
            return NULL;
        }
        if (count >= NS_COUNT(items)) { fail(p, open, "array constant too large"); return NULL; }
        items[count++] = it;
        cur++;
        next(p);
        if (p->tok.kind == T_COMMA) { next(p); continue; }
        if (p->tok.kind == T_SEMI) {
            if (cols && cur != cols) { fail(p, p->tok.pos, "array rows must have the same length"); return NULL; }
            cols = cur;
            cur = 0;
            rows++;
            next(p);
            continue;
        }
        if (p->tok.kind == T_RBRACE) {
            if (cols && cur != cols) { fail(p, p->tok.pos, "array rows must have the same length"); return NULL; }
            if (!cols) cols = cur;
            next(p);
            break;
        }
        fail(p, p->tok.pos, "expected , ; or } in array constant");
        return NULL;
    }
    NsNode *n = node(p, NN_ARRAY);
    n->rows = rows;
    n->cols = cols;
    n->n = count;
    n->args = ns_arena_alloc(p->arena, sizeof(NsNode *) * count);
    memcpy(n->args, items, sizeof(NsNode *) * count);
    return n;
}

static bool strip_prefix(const char **s, size_t *len, const char *prefix)
{
    size_t n = strlen(prefix);
    if (*len > n && ns_strcasecmp_n(*s, n, prefix, n) == 0) {
        *s += n;
        *len -= n;
        return true;
    }
    return false;
}

static NsNode *parse_primary(P *p)
{
    Tok t = p->tok;
    switch (t.kind) {
    case T_NUM: {
        /* Row range "1:3" */
        if (t.num == floor(t.num) && t.num >= 1) {
            const char *w2;
            size_t wl2;
            uint32_t r1, r2;
            bool a1, a2;
            if (peek_colon_word(p, &w2, &wl2) && parse_row_word(t.s, t.len, &r1, &a1) && parse_row_word(w2, wl2, &r2, &a2)) {
                p->tok.kind = T_WORD;
                return try_reference(p, p->home->id, false);
            }
        }
        NsNode *n = node(p, NN_NUM);
        n->u.num = t.num;
        next(p);
        return n;
    }
    case T_STR: {
        NsNode *n = node(p, NN_STR);
        n->u.str.s = t.text;
        n->u.str.len = (uint32_t)t.len;
        next(p);
        return n;
    }
    case T_ERR: next(p); return err_node(p, (NsErr)t.err);
    case T_LPAREN: {
        next(p);
        NsNode *inner = parse_expr(p);
        if (p->failed) return inner;
        if (p->tok.kind != T_RPAREN) { fail(p, p->tok.pos, "expected )"); return inner; }
        next(p);
        NsNode *n = node(p, NN_PAREN);
        n->n = 1;
        n->args = ns_arena_alloc(p->arena, sizeof(NsNode *));
        n->args[0] = inner;
        return n;
    }
    case T_LBRACE: return parse_array(p);
    case T_LBRACKET: return parse_structured(p, NULL);
    case T_SHEET: {
        uint32_t id;
        bool known = resolve_sheet(p, t.text, t.len, &id);
        next(p);
        if (p->tok.kind != T_WORD && p->tok.kind != T_NUM) { fail(p, p->tok.pos, "expected a reference after the sheet name"); return NULL; }
        if (p->tok.kind == T_NUM) p->tok.kind = T_WORD;
        NsNode *r = try_reference(p, known ? id : 0, true);
        if (!r) {
            /* Sheet-scoped name: Sheet1!Name */
            if (known) {
                NsNode *n = node(p, NN_NAME);
                n->u.str.s = ns_arena_strndup(p->arena, p->tok.s, p->tok.len);
                n->u.str.len = (uint32_t)p->tok.len;
                next(p);
                return n;
            }
            fail(p, p->tok.pos, "expected a reference after the sheet name");
            return NULL;
        }
        if (!known) return err_node(p, NE_REF);
        return r;
    }
    case T_WORD: {
        const char *w = t.s;
        size_t wl = t.len;
        /* A word followed by '(' is a call even when it also spells a cell
         * address (LOG10, BIN2 ...). */
        size_t after = p->pos;
        while (after < p->len && p->src[after] == ' ') after++;
        bool call = after < p->len && p->src[after] == '(';
        if (!call) {
            NsNode *r = try_reference(p, p->home->id, false);
            if (r) return r;
        }
        bool bracket = p->pos < p->len && p->src[p->pos] == '[';
        if (bracket) {
            char *table = ns_arena_strndup(p->arena, w, wl);
            p->pos++;
            return parse_structured(p, table);
        }
        if (!call && wl == 4 && ns_strcasecmp_n(w, 4, "TRUE", 4) == 0) { next(p); NsNode *n = node(p, NN_BOOL); n->u.b = true; return n; }
        if (!call && wl == 5 && ns_strcasecmp_n(w, 5, "FALSE", 5) == 0) { next(p); NsNode *n = node(p, NN_BOOL); n->u.b = false; return n; }
        strip_prefix(&w, &wl, "_xlfn.");
        strip_prefix(&w, &wl, "_xlws.");
        strip_prefix(&w, &wl, "_xlpm.");
        if (call) {
            next(p); /* now '(' */
            if (wl == 6 && ns_strcasecmp_n(w, 6, "SINGLE", 6) == 0) {
                NsNode *n = node(p, NN_UNARY);
                n->op = '@';
                parse_args(p, n);
                if (n->n != 1) { fail(p, t.pos, "SINGLE takes one argument"); return n; }
                return n;
            }
            if (wl == 11 && ns_strcasecmp_n(w, 11, "ANCHORARRAY", 11) == 0) {
                NsNode *n = node(p, NN_SPILL);
                parse_args(p, n);
                if (n->n != 1) { fail(p, t.pos, "ANCHORARRAY takes one argument"); return n; }
                return n;
            }
            const NsFunc *fn = ns_func_find(w, wl);
            if (fn) {
                NsNode *n = node(p, NN_FUNC);
                n->u.fn = fn;
                parse_args(p, n);
                if (p->failed) return n;
                if ((int)n->n < fn->min_args || (fn->max_args >= 0 && (int)n->n > fn->max_args)) {
                    char msg[96];
                    if (fn->max_args < 0) snprintf(msg, sizeof msg, "%s needs at least %d arguments", fn->name, fn->min_args);
                    else if (fn->min_args == fn->max_args) snprintf(msg, sizeof msg, "%s takes %d argument%s", fn->name, fn->min_args, fn->min_args == 1 ? "" : "s");
                    else snprintf(msg, sizeof msg, "%s takes %d to %d arguments", fn->name, fn->min_args, fn->max_args);
                    fail(p, t.pos, msg);
                }
                return n;
            }
            NsNode *callee = node(p, NN_NAME);
            callee->u.str.s = ns_arena_strndup(p->arena, w, wl);
            callee->u.str.len = (uint32_t)wl;
            NsNode *n = node(p, NN_CALL);
            parse_args(p, n);
            /* Store callee as an extra trailing slot. */
            NsNode **args = ns_arena_alloc(p->arena, sizeof(NsNode *) * (n->n + 1));
            if (n->n) memcpy(args, n->args, sizeof(NsNode *) * n->n);
            args[n->n] = callee;
            n->args = args;
            return n;
        }
        NsNode *n = node(p, NN_NAME);
        n->u.str.s = ns_arena_strndup(p->arena, w, wl);
        n->u.str.len = (uint32_t)wl;
        next(p);
        return n;
    }
    case T_END: fail(p, t.pos, "formula is incomplete"); return NULL;
    default: fail(p, t.pos, "unexpected token"); return NULL;
    }
}

static NsNode *parse_postfix(P *p)
{
    NsNode *n = parse_primary(p);
    while (!p->failed) {
        if (p->tok.kind == T_LPAREN && !p->tok.space_before) {
            /* Calling the result of an expression: LAMBDA(x,x+1)(2). */
            NsNode *call = node(p, NN_CALL);
            parse_args(p, call);
            NsNode **args = ns_arena_alloc(p->arena, sizeof(NsNode *) * (call->n + 1));
            if (call->n) memcpy(args, call->args, sizeof(NsNode *) * call->n);
            args[call->n] = n;
            call->args = args;
            n = call;
            continue;
        }
        if (p->tok.kind == T_HASH && !p->tok.space_before) {
            NsNode *sp = node(p, NN_SPILL);
            sp->n = 1;
            sp->args = ns_arena_alloc(p->arena, sizeof(NsNode *));
            sp->args[0] = n;
            next(p);
            n = sp;
            continue;
        }
        break;
    }
    return n;
}

static NsNode *binary(P *p, char op, NsNode *a, NsNode *b)
{
    NsNode *n = node(p, NN_BINARY);
    n->op = (uint8_t)op;
    n->n = 2;
    n->args = ns_arena_alloc(p->arena, sizeof(NsNode *) * 2);
    n->args[0] = a;
    n->args[1] = b;
    return n;
}

static bool is_op(P *p, const char *op) { return p->tok.kind == T_OP && strcmp(p->tok.op, op) == 0; }

static NsNode *parse_range(P *p)
{
    NsNode *n = parse_postfix(p);
    while (!p->failed && is_op(p, ":")) {
        next(p);
        NsNode *r = parse_postfix(p);
        if (p->failed) break;
        n = binary(p, ':', n, r);
    }
    return n;
}

static NsNode *parse_unary(P *p)
{
    if (++p->depth > MAX_DEPTH) { fail(p, p->tok.pos, "formula nests too deeply"); return NULL; }
    NsNode *res;
    if (p->tok.kind == T_OP && !p->tok.op[1] && (p->tok.op[0] == '-' || p->tok.op[0] == '+' || p->tok.op[0] == '@')) {
        char op = p->tok.op[0];
        next(p);
        NsNode *a = parse_unary(p);
        res = node(p, NN_UNARY);
        res->op = (uint8_t)op;
        res->n = 1;
        res->args = ns_arena_alloc(p->arena, sizeof(NsNode *));
        res->args[0] = a;
    } else {
        res = parse_range(p);
    }
    p->depth--;
    return res;
}

static NsNode *parse_percent(P *p)
{
    NsNode *n = parse_unary(p);
    while (!p->failed && is_op(p, "%")) {
        next(p);
        NsNode *pc = node(p, NN_PERCENT);
        pc->n = 1;
        pc->args = ns_arena_alloc(p->arena, sizeof(NsNode *));
        pc->args[0] = n;
        n = pc;
    }
    return n;
}

static NsNode *parse_power(P *p)
{
    NsNode *n = parse_percent(p);
    while (!p->failed && is_op(p, "^")) { next(p); n = binary(p, '^', n, parse_percent(p)); }
    return n;
}

static NsNode *parse_term(P *p)
{
    NsNode *n = parse_power(p);
    while (!p->failed && (is_op(p, "*") || is_op(p, "/"))) {
        char op = p->tok.op[0];
        next(p);
        n = binary(p, op, n, parse_power(p));
    }
    return n;
}

static NsNode *parse_additive(P *p)
{
    NsNode *n = parse_term(p);
    while (!p->failed && (is_op(p, "+") || is_op(p, "-"))) {
        char op = p->tok.op[0];
        next(p);
        n = binary(p, op, n, parse_term(p));
    }
    return n;
}

static NsNode *parse_concat(P *p)
{
    NsNode *n = parse_additive(p);
    while (!p->failed && is_op(p, "&")) { next(p); n = binary(p, '&', n, parse_additive(p)); }
    return n;
}

static NsNode *parse_expr(P *p)
{
    if (++p->depth > MAX_DEPTH) { fail(p, p->tok.pos, "formula nests too deeply"); return NULL; }
    NsNode *n = parse_concat(p);
    for (;;) {
        if (p->failed) break;
        char op = 0;
        if (is_op(p, "=")) op = '=';
        else if (is_op(p, "<>")) op = 'n';
        else if (is_op(p, "<=")) op = 'l';
        else if (is_op(p, ">=")) op = 'g';
        else if (is_op(p, "<")) op = '<';
        else if (is_op(p, ">")) op = '>';
        if (!op) break;
        next(p);
        n = binary(p, op, n, parse_concat(p));
    }
    p->depth--;
    return n;
}

NsNode *ns_parse_formula(NsBook *b, NsSheet *home, uint32_t row, uint32_t col, const char *text, size_t len,
                         NsArena *arena, NsParseError *err)
{
    P p = {0};
    p.book = b;
    p.home = home;
    p.row = row;
    p.col = col;
    p.src = text;
    p.len = len;
    p.arena = arena;
    p.err = err;
    if (len > 8192) { fail(&p, 0, "formulas are limited to 8192 characters"); return NULL; }
    if (p.len && p.src[0] == '=') p.pos = 1;
    next(&p);
    if (p.tok.kind == T_END && !p.failed) { fail(&p, 0, "empty formula"); return NULL; }
    NsNode *n = parse_expr(&p);
    if (!p.failed && p.tok.kind != T_END) fail(&p, p.tok.pos, p.tok.kind == T_RPAREN ? "unmatched )" : "unexpected text after the formula");
    if (p.failed) return NULL;
    return n;
}

/* ===================================================================== */
/* Serializer                                                             */
/* ===================================================================== */

static bool sheet_needs_quotes(const char *name)
{
    size_t len = strlen(name);
    if (!len) return true;
    if (isdigit((unsigned char)name[0])) return true;
    for (size_t i = 0; i < len; i++) {
        unsigned char c = (unsigned char)name[i];
        if (!(isalnum(c) || c == '_' || c == '.' || c >= 0x80)) return true;
    }
    uint32_t r, c;
    if (ns_parse_cell_ref(name, len, &r, &c)) return true;
    if ((name[0] == 'R' || name[0] == 'r' || name[0] == 'C' || name[0] == 'c') && len > 1 && isdigit((unsigned char)name[1])) return true;
    if (ns_stricmp(name, "TRUE") == 0 || ns_stricmp(name, "FALSE") == 0) return true;
    return false;
}

void ns_quote_sheet_name(NsBuf *out, const char *name)
{
    if (!sheet_needs_quotes(name)) { nsb_puts(out, name); return; }
    nsb_putc(out, '\'');
    for (const char *c = name; *c; c++) {
        if (*c == '\'') nsb_putc(out, '\'');
        nsb_putc(out, *c);
    }
    nsb_putc(out, '\'');
}

static void put_num(NsBuf *out, double v)
{
    char tmp[48];
    if (v == floor(v) && fabs(v) < 1e15) {
        snprintf(tmp, sizeof tmp, "%.0f", v);
    } else {
        snprintf(tmp, sizeof tmp, "%.15g", v);
        if (strtod(tmp, NULL) != v) snprintf(tmp, sizeof tmp, "%.17g", v);
    }
    for (char *c = tmp; *c; c++) if (*c == 'e') *c = 'E';
    nsb_puts(out, tmp);
}

static void put_col(NsBuf *out, uint32_t c, bool abs)
{
    char tmp[8];
    ns_col_name(c, tmp);
    if (abs) nsb_putc(out, '$');
    nsb_puts(out, tmp);
}

static void put_row(NsBuf *out, uint32_t r, bool abs)
{
    if (abs) nsb_putc(out, '$');
    nsb_printf(out, "%u", r + 1);
}

typedef struct {
    const NsBook  *book;
    const NsSheet *home;
    int64_t        dr, dc;
    bool           file;       /* file-format spelling (prefixes) */
    uint32_t       row, col;   /* home cell, for unqualified structured refs */
    const char    *params[128];
    uint32_t       plens[128];
    int            nparams;
} Ser;

static bool is_param(const Ser *s, const char *name, uint32_t len)
{
    for (int i = 0; i < s->nparams; i++)
        if (s->plens[i] == len && ns_strcasecmp_n(s->params[i], len, name, len) == 0) return true;
    return false;
}

static const char *table_at(const NsBook *b, const NsSheet *home, uint32_t row, uint32_t col);

static bool shift(int64_t v, int64_t d, bool abs, uint32_t max, uint32_t *out)
{
    int64_t r = abs ? v : v + d;
    if (r < 0 || r >= max) return false;
    *out = (uint32_t)r;
    return true;
}

static void ser(const Ser *s, NsBuf *out, const NsNode *n);

static void ser_args(const Ser *s, NsBuf *out, NsNode *const *args, uint32_t count)
{
    nsb_putc(out, '(');
    for (uint32_t i = 0; i < count; i++) {
        if (i) nsb_putc(out, ',');
        ser(s, out, args[i]);
    }
    nsb_putc(out, ')');
}

static const char *op_text(uint8_t op)
{
    switch (op) {
    case 'n': return "<>";
    case 'l': return "<=";
    case 'g': return ">=";
    case '+': return "+";
    case '-': return "-";
    case '*': return "*";
    case '/': return "/";
    case '^': return "^";
    case '&': return "&";
    case '=': return "=";
    case '<': return "<";
    case '>': return ">";
    case ':': return ":";
    case '@': return "@";
    default: return "?";
    }
}

static void ser_ref(const Ser *s, NsBuf *out, const NsNode *n)
{
    uint32_t r1, c1, r2, c2;
    uint8_t f = n->flags;
    const NsSheet *sheet = ns_book_sheet_by_id(s->book, n->u.ref.sheet_id);
    if (!sheet) { nsb_puts(out, "#REF!"); return; }
    bool whole_cols = f & NS_REF_COLS, whole_rows = f & NS_REF_ROWS;
    bool ok = true;
    if (!whole_rows) {
        ok &= shift(n->u.ref.c1, s->dc, f & NS_REF_ABS_C1, NS_MAX_COLS, &c1);
        ok &= shift(n->u.ref.c2, s->dc, (f & NS_REF_AREA) ? (f & NS_REF_ABS_C2) : (f & NS_REF_ABS_C1), NS_MAX_COLS, &c2);
    } else {
        c1 = 0; c2 = NS_MAX_COLS - 1;
    }
    if (!whole_cols) {
        ok &= shift(n->u.ref.r1, s->dr, f & NS_REF_ABS_R1, NS_MAX_ROWS, &r1);
        ok &= shift(n->u.ref.r2, s->dr, (f & NS_REF_AREA) ? (f & NS_REF_ABS_R2) : (f & NS_REF_ABS_R1), NS_MAX_ROWS, &r2);
    } else {
        r1 = 0; r2 = NS_MAX_ROWS - 1;
    }
    if (!ok) { nsb_puts(out, "#REF!"); return; }
    if ((f & NS_REF_SHEET) || sheet != s->home) {
        ns_quote_sheet_name(out, sheet->name);
        nsb_putc(out, '!');
    }
    if (whole_cols) {
        put_col(out, c1, f & NS_REF_ABS_C1);
        nsb_putc(out, ':');
        put_col(out, c2, f & NS_REF_ABS_C2);
    } else if (whole_rows) {
        put_row(out, r1, f & NS_REF_ABS_R1);
        nsb_putc(out, ':');
        put_row(out, r2, f & NS_REF_ABS_R2);
    } else {
        put_col(out, c1, f & NS_REF_ABS_C1);
        put_row(out, r1, f & NS_REF_ABS_R1);
        if (f & NS_REF_AREA) {
            nsb_putc(out, ':');
            put_col(out, c2, f & NS_REF_ABS_C2);
            put_row(out, r2, f & NS_REF_ABS_R2);
        }
    }
}

static void put_bracket(NsBuf *out, const char *name)
{
    nsb_putc(out, '[');
    for (const char *c = name; *c; c++) {
        if (*c == '[' || *c == ']' || *c == '#' || *c == '\'') nsb_putc(out, '\'');
        nsb_putc(out, *c);
    }
    nsb_putc(out, ']');
}

static void ser_struct(const Ser *s, NsBuf *out, const NsNode *n)
{
    const char *table = n->u.st.table;
    if (!table && s->file) table = table_at(s->book, s->home, s->row, s->col);
    if (table) nsb_puts(out, table);
    uint8_t spec = n->u.st.spec;
    const char *c1 = n->u.st.col1, *c2 = n->u.st.col2;
    if (spec == NS_ST_THISROW && c1 && !c2 && !s->file) {
        nsb_puts(out, "[@");
        bool plain = true;
        for (const char *c = c1; *c; c++) if (!(isalnum((unsigned char)*c) || *c == '_' || (unsigned char)*c >= 0x80)) plain = false;
        if (plain) { nsb_puts(out, c1); nsb_putc(out, ']'); }
        else { put_bracket(out, c1); nsb_putc(out, ']'); }
        return;
    }
    int items = 0;
    const char *specs[5];
    if (spec & NS_ST_ALL) specs[items++] = "#All";
    if ((spec & NS_ST_DATA) && (spec & ~NS_ST_DATA)) specs[items++] = "#Data";
    if (spec & NS_ST_HEADERS) specs[items++] = "#Headers";
    if (spec & NS_ST_TOTALS) specs[items++] = "#Totals";
    if (spec & NS_ST_THISROW) specs[items++] = "#This Row";
    int total = items + (c1 ? 1 : 0);
    if (total == 0) { nsb_puts(out, "[]"); return; }
    if (total == 1 && !c2) {
        if (c1) put_bracket(out, c1);
        else { nsb_putc(out, '['); nsb_puts(out, specs[0]); nsb_putc(out, ']'); }
        return;
    }
    nsb_putc(out, '[');
    for (int i = 0; i < items; i++) {
        if (i) nsb_putc(out, ',');
        nsb_putc(out, '[');
        nsb_puts(out, specs[i]);
        nsb_putc(out, ']');
    }
    if (c1) {
        if (items) nsb_putc(out, ',');
        put_bracket(out, c1);
        if (c2) { nsb_putc(out, ':'); put_bracket(out, c2); }
    }
    nsb_putc(out, ']');
}

static void ser(const Ser *s, NsBuf *out, const NsNode *n)
{
    if (!n) return;
    switch (n->kind) {
    case NN_NUM: put_num(out, n->u.num); break;
    case NN_STR:
        nsb_putc(out, '"');
        for (uint32_t i = 0; i < n->u.str.len; i++) {
            if (n->u.str.s[i] == '"') nsb_putc(out, '"');
            nsb_putc(out, n->u.str.s[i]);
        }
        nsb_putc(out, '"');
        break;
    case NN_BOOL: nsb_puts(out, n->u.b ? "TRUE" : "FALSE"); break;
    case NN_ERR: nsb_puts(out, ns_err_name((NsErr)n->u.err)); break;
    case NN_REF: ser_ref(s, out, n); break;
    case NN_NAME:
        if (s->file && is_param(s, n->u.str.s, n->u.str.len)) nsb_puts(out, "_xlpm.");
        nsb_put(out, n->u.str.s, n->u.str.len);
        break;
    case NN_FUNC: {
        if (s->file && (n->u.fn->flags & FN_XLFN)) nsb_puts(out, "_xlfn.");
        if (s->file && (n->u.fn->flags & FN_XLWS)) nsb_puts(out, "_xlws.");
        nsb_puts(out, n->u.fn->name);
        bool binds = s->file && (!strcmp(n->u.fn->name, "LET") || !strcmp(n->u.fn->name, "LAMBDA"));
        if (!binds) { ser_args(s, out, n->args, n->n); break; }
        /* LET binds every other argument; LAMBDA binds all but the last. */
        Ser inner = *s;
        bool let = !strcmp(n->u.fn->name, "LET");
        for (uint32_t i = 0; i + 1 < n->n; i += let ? 2 : 1) {
            NsNode *p = n->args[i];
            const char *nm = NULL;
            uint32_t ln = 0;
            if (p->kind == NN_NAME) { nm = p->u.str.s; ln = p->u.str.len; }
            else if (p->kind == NN_STRUCT && !p->u.st.table && p->u.st.col1) { nm = p->u.st.col1; ln = (uint32_t)strlen(nm); }
            if (nm && inner.nparams < 128) { inner.params[inner.nparams] = nm; inner.plens[inner.nparams++] = ln; }
        }
        ser_args(&inner, out, n->args, n->n);
        break;
    }
    case NN_CALL: {
        NsNode *callee = n->args[n->n];
        if (callee->kind == NN_NAME) {
            ser(s, out, callee);
        } else {
            bool wrap = callee->kind != NN_FUNC && callee->kind != NN_CALL && callee->kind != NN_PAREN;
            if (wrap) nsb_putc(out, '(');
            ser(s, out, callee);
            if (wrap) nsb_putc(out, ')');
        }
        ser_args(s, out, n->args, n->n);
        break;
    }
    case NN_UNARY:
        if (s->file && n->op == '@') {
            nsb_puts(out, "_xlfn.SINGLE(");
            ser(s, out, n->args[0]);
            nsb_putc(out, ')');
            break;
        }
        nsb_puts(out, op_text(n->op));
        ser(s, out, n->args[0]);
        break;
    case NN_BINARY:
        ser(s, out, n->args[0]);
        nsb_puts(out, op_text(n->op));
        ser(s, out, n->args[1]);
        break;
    case NN_PERCENT:
        ser(s, out, n->args[0]);
        nsb_putc(out, '%');
        break;
    case NN_PAREN:
        nsb_putc(out, '(');
        ser(s, out, n->args[0]);
        nsb_putc(out, ')');
        break;
    case NN_ARRAY:
        nsb_putc(out, '{');
        for (uint32_t i = 0; i < n->n; i++) {
            if (i) nsb_putc(out, (i % n->cols) == 0 ? ';' : ',');
            ser(s, out, n->args[i]);
        }
        nsb_putc(out, '}');
        break;
    case NN_MISSING: break;
    case NN_STRUCT: ser_struct(s, out, n); break;
    case NN_SPILL:
        if (s->file) {
            nsb_puts(out, "_xlfn.ANCHORARRAY(");
            ser(s, out, n->args[0]);
            nsb_putc(out, ')');
            break;
        }
        ser(s, out, n->args[0]);
        nsb_putc(out, '#');
        break;
    }
}

char *ns_formula_to_text(const NsBook *b, const NsSheet *home, const NsNode *node, int64_t dr, int64_t dc)
{
    Ser s;
    memset(&s, 0, sizeof s);
    s.book = b;
    s.home = home;
    s.dr = dr;
    s.dc = dc;
    NsBuf out = {0};
    ser(&s, &out, node);
    return nsb_detach(&out);
}

char *ns_formula_to_file_text_at(const NsBook *b, const NsSheet *home, uint32_t row, uint32_t col, const NsNode *node);
char *ns_formula_to_file_text_at(const NsBook *b, const NsSheet *home, uint32_t row, uint32_t col, const NsNode *node)
{
    Ser s;
    memset(&s, 0, sizeof s);
    s.book = b;
    s.home = home;
    s.file = true;
    s.row = row;
    s.col = col;
    NsBuf out = {0};
    ser(&s, &out, node);
    return nsb_detach(&out);
}

static const char *table_at(const NsBook *b, const NsSheet *home, uint32_t row, uint32_t col)
{
    NsJson *tables = nj_get(home->meta, "tables");
    for (size_t i = 0; tables && i < tables->count; i++) {
        const char *ref = nj_get_str(tables->items[i], "ref", "");
        NsArea a;
        if (ns_parse_area((NsBook *)b, (NsSheet *)home, ref, strlen(ref), &a) && row >= a.r1 && row <= a.r2 && col >= a.c1 &&
            col <= a.c2)
            return nj_get_str(tables->items[i], "name", NULL);
    }
    return NULL;
}

char *ns_formula_shift_text(NsBook *b, NsSheet *home, uint32_t row, uint32_t col, const char *text, int64_t dr, int64_t dc)
{
    NsArena a = {0};
    NsParseError pe;
    NsNode *n = ns_parse_formula(b, home, row, col, text, strlen(text), &a, &pe);
    char *out = n ? ns_formula_to_text(b, home, n, dr, dc) : ns_strdup(text);
    ns_arena_free(&a);
    return out;
}

/* ===================================================================== */
/* Areas                                                                  */
/* ===================================================================== */

bool ns_parse_area(NsBook *b, NsSheet *home, const char *text, size_t len, NsArea *out)
{
    NsArena a = {0};
    NsParseError pe;
    NsNode *n = ns_parse_formula(b, home, 0, 0, text, len, &a, &pe);
    bool ok = n && n->kind == NN_REF;
    if (ok) {
        out->sheet_id = n->u.ref.sheet_id;
        out->r1 = n->u.ref.r1;
        out->c1 = n->u.ref.c1;
        out->r2 = n->u.ref.r2;
        out->c2 = n->u.ref.c2;
    }
    ns_arena_free(&a);
    return ok;
}

char *ns_area_to_text(const NsBook *b, const NsArea *a, bool with_sheet, bool absolute)
{
    NsBuf out = {0};
    const NsSheet *s = ns_book_sheet_by_id(b, a->sheet_id);
    if (with_sheet && s) {
        ns_quote_sheet_name(&out, s->name);
        nsb_putc(&out, '!');
    }
    if (a->r1 == 0 && a->r2 == NS_MAX_ROWS - 1) {
        put_col(&out, a->c1, absolute);
        nsb_putc(&out, ':');
        put_col(&out, a->c2, absolute);
    } else if (a->c1 == 0 && a->c2 == NS_MAX_COLS - 1) {
        put_row(&out, a->r1, absolute);
        nsb_putc(&out, ':');
        put_row(&out, a->r2, absolute);
    } else {
        put_col(&out, a->c1, absolute);
        put_row(&out, a->r1, absolute);
        if (a->r1 != a->r2 || a->c1 != a->c2) {
            nsb_putc(&out, ':');
            put_col(&out, a->c2, absolute);
            put_row(&out, a->r2, absolute);
        }
    }
    return nsb_detach(&out);
}

/* ===================================================================== */
/* Reference adjustment                                                   */
/* ===================================================================== */

/* Adjusts [a1,a2] along one axis; returns false when fully deleted. */
static bool adj_axis(bool insert, uint32_t at, uint32_t n, uint32_t max, bool single, uint32_t *a1, uint32_t *a2, bool *changed)
{
    uint32_t o1 = *a1, o2 = *a2;
    if (insert) {
        if (*a1 >= at) {
            if ((uint64_t)*a1 + n >= max) return false;
            *a1 += n;
        }
        if (*a2 >= at) *a2 = (uint64_t)*a2 + n >= max ? max - 1 : *a2 + n;
    } else {
        uint32_t end = at + n; /* exclusive */
        bool d1 = *a1 >= at && *a1 < end, d2 = *a2 >= at && *a2 < end;
        if (single && d1) return false;
        if (d1 && d2) return false;
        uint32_t n1 = *a1 < at ? *a1 : (*a1 >= end ? *a1 - n : at);
        uint32_t n2;
        if (*a2 < at) n2 = *a2;
        else if (*a2 >= end) n2 = *a2 - n;
        else { if (at == 0) return false; n2 = at - 1; }
        if (n2 < n1) return false;
        *a1 = n1;
        *a2 = n2;
    }
    if (*a1 != o1 || *a2 != o2) *changed = true;
    return true;
}

static void to_ref_error(NsNode *n)
{
    n->kind = NN_ERR;
    n->u.err = NE_REF;
    n->n = 0;
}

static bool adjust_ref(NsNode *n, const NsAdjust *adj)
{
    uint32_t *r1 = &n->u.ref.r1, *r2 = &n->u.ref.r2, *c1 = &n->u.ref.c1, *c2 = &n->u.ref.c2;
    bool single = !(n->flags & NS_REF_AREA);
    bool changed = false;
    bool wc = n->flags & NS_REF_COLS, wr = n->flags & NS_REF_ROWS;
    if (adj->kind == NS_ADJ_MOVE) {
        if (n->u.ref.sheet_id != adj->sheet_id || wc || wr) return false;
        const NsRect *s = &adj->src;
        if (*r1 >= s->r1 && *r2 <= s->r2 && *c1 >= s->c1 && *c2 <= s->c2) {
            *r1 = (uint32_t)(*r1 + adj->dr);
            *r2 = (uint32_t)(*r2 + adj->dr);
            *c1 = (uint32_t)(*c1 + adj->dc);
            *c2 = (uint32_t)(*c2 + adj->dc);
            n->u.ref.sheet_id = adj->dst_sheet_id;
            return true;
        }
        return false;
    }
    if (n->u.ref.sheet_id != adj->sheet_id) return false;
    bool ok = true;
    switch (adj->kind) {
    case NS_ADJ_INS_ROWS: if (!wc) ok = adj_axis(true, adj->at, adj->n, NS_MAX_ROWS, single, r1, r2, &changed); break;
    case NS_ADJ_DEL_ROWS: if (!wc) ok = adj_axis(false, adj->at, adj->n, NS_MAX_ROWS, single, r1, r2, &changed); break;
    case NS_ADJ_INS_COLS: if (!wr) ok = adj_axis(true, adj->at, adj->n, NS_MAX_COLS, single, c1, c2, &changed); break;
    case NS_ADJ_DEL_COLS: if (!wr) ok = adj_axis(false, adj->at, adj->n, NS_MAX_COLS, single, c1, c2, &changed); break;
    case NS_ADJ_SHIFT_DOWN:
    case NS_ADJ_SHIFT_UP:
        if (!wc && !wr && *c1 >= adj->band1 && *c2 <= adj->band2)
            ok = adj_axis(adj->kind == NS_ADJ_SHIFT_DOWN, adj->at, adj->n, NS_MAX_ROWS, single, r1, r2, &changed);
        break;
    case NS_ADJ_SHIFT_RIGHT:
    case NS_ADJ_SHIFT_LEFT:
        if (!wc && !wr && *r1 >= adj->band1 && *r2 <= adj->band2)
            ok = adj_axis(adj->kind == NS_ADJ_SHIFT_RIGHT, adj->at, adj->n, NS_MAX_COLS, single, c1, c2, &changed);
        break;
    }
    if (!ok) { to_ref_error(n); return true; }
    return changed;
}

bool ns_adjust_tree(NsBook *b, NsNode *node, const NsAdjust *adj)
{
    if (!node) return false;
    bool changed = false;
    if (node->kind == NN_REF) return adjust_ref(node, adj);
    uint32_t count = node->n;
    if (node->kind == NN_CALL) count++;
    if (node->kind == NN_ARRAY) return false;
    for (uint32_t i = 0; i < count; i++)
        if (node->args && node->args[i]) changed |= ns_adjust_tree(b, node->args[i], adj);
    return changed;
}

char *ns_adjust_formula_text(NsBook *b, NsSheet *home, const char *text, const NsAdjust *adj)
{
    NsArena a = {0};
    NsParseError pe;
    const char *src = text[0] == '=' ? text + 1 : text;
    NsNode *n = ns_parse_formula(b, home, 0, 0, src, strlen(src), &a, &pe);
    char *out = NULL;
    if (n && ns_adjust_tree(b, n, adj)) {
        char *t = ns_formula_to_text(b, home, n, 0, 0);
        if (text[0] == '=') {
            NsBuf buf = {0};
            nsb_putc(&buf, '=');
            nsb_puts(&buf, t);
            free(t);
            out = nsb_detach(&buf);
        } else {
            out = t;
        }
    }
    ns_arena_free(&a);
    return out;
}

char *ns_adjust_ref_text(NsBook *b, NsSheet *home, const char *text, const NsAdjust *adj)
{
    NsBuf out = {0};
    bool changed = false;
    size_t i = 0, len = strlen(text);
    while (i < len) {
        while (i < len && text[i] == ' ') i++;
        if (i >= len) break;
        size_t st = i;
        bool q = false;
        while (i < len && (q || text[i] != ' ')) {
            if (text[i] == '\'') q = !q;
            i++;
        }
        NsArena a = {0};
        NsParseError pe;
        NsNode *n = ns_parse_formula(b, home, 0, 0, text + st, i - st, &a, &pe);
        if (n && ns_adjust_tree(b, n, adj)) {
            changed = true;
            if (n->kind != NN_ERR) {
                char *t = ns_formula_to_text(b, home, n, 0, 0);
                if (out.len) nsb_putc(&out, ' ');
                nsb_puts(&out, t);
                free(t);
            }
        } else {
            if (out.len) nsb_putc(&out, ' ');
            nsb_put(&out, text + st, i - st);
        }
        ns_arena_free(&a);
    }
    if (!changed) { nsb_free(&out); return NULL; }
    if (!out.data) return ns_strdup("");
    return nsb_detach(&out);
}

static bool key_is_ref(const char *k)
{
    size_t n = strlen(k);
    if (strcmp(k, "ref") == 0 || strcmp(k, "sqref") == 0 || strcmp(k, "range") == 0) return true;
    if (n > 3 && strcmp(k + n - 3, "Ref") == 0) return true;
    if (n > 5 && strcmp(k + n - 5, "Range") == 0) return true;
    return false;
}

static void adjust_json_key(NsBook *b, NsSheet *home, NsJson *j, const NsAdjust *adj, const char *key)
{
    if (!j) return;
    if (j->type == NJ_STR && key) {
        char *nt = NULL;
        if (key_is_ref(key)) nt = ns_adjust_ref_text(b, home, j->s, adj);
        else if (strncmp(key, "formula", 7) == 0 && j->slen) nt = ns_adjust_formula_text(b, home, j->s, adj);
        if (nt) {
            free(j->s);
            j->s = nt;
            j->slen = strlen(nt);
        }
        return;
    }
    if (j->type == NJ_ARR) {
        for (size_t i = 0; i < j->count; i++) adjust_json_key(b, home, j->items[i], adj, key);
    } else if (j->type == NJ_OBJ) {
        for (size_t i = 0; i < j->count; i++) adjust_json_key(b, home, j->items[i], adj, j->keys[i]);
    }
}

void ns_adjust_json(NsBook *b, NsSheet *home, NsJson *j, const NsAdjust *adj)
{
    adjust_json_key(b, home, j, adj, NULL);
}

/* ===================================================================== */
/* Dependencies                                                           */
/* ===================================================================== */

static void push_area(NsArea **out, uint32_t *n, size_t *cap, NsArea a)
{
    size_t count = *n;
    NS_PUSH(*out, count, *cap, a);
    *n = (uint32_t)count;
}

bool ns_table_area(NsBook *b, NsSheet *home, uint32_t row, uint32_t col, const NsNode *st, NsArea *out);

static void collect(NsBook *b, NsSheet *home, uint32_t row, uint32_t col, const NsNode *n, NsArea **out, uint32_t *cnt,
                    size_t *cap, uint32_t *flags, int depth)
{
    if (!n || depth > 64) return;
    switch (n->kind) {
    case NN_REF: {
        NsArea a = {n->u.ref.sheet_id, n->u.ref.r1, n->u.ref.c1, n->u.ref.r2, n->u.ref.c2};
        push_area(out, cnt, cap, a);
        return;
    }
    case NN_NAME: {
        NsName *nm = ns_name_find(b, n->u.str.s, n->u.str.len, home->id);
        if (nm && nm->ast) {
            NsSheet *nh = nm->scope ? ns_book_sheet_by_id(b, nm->scope) : home;
            collect(b, nh ? nh : home, row, col, nm->ast, out, cnt, cap, flags, depth + 1);
        } else if (!nm) {
            /* A table name used alone. */
            NsNode tmp = {0};
            tmp.kind = NN_STRUCT;
            char *name = ns_strndup(n->u.str.s, n->u.str.len);
            tmp.u.st.table = name;
            tmp.u.st.spec = NS_ST_DATA;
            NsArea a;
            if (ns_table_area(b, home, 0, 0, &tmp, &a)) push_area(out, cnt, cap, a);
            free(name);
        }
        return;
    }
    case NN_STRUCT: {
        /* The resolved area; table edits re-run dependency collection. */
        NsArea a;
        if (ns_table_area(b, home, row, col, n, &a)) push_area(out, cnt, cap, a);
        return;
    }
    case NN_FUNC:
        if (n->u.fn->flags & FN_VOLATILE) *flags |= NS_F_VOLATILE;
        if (n->u.fn->flags & FN_DYNREF) *flags |= NS_F_DYNREF;
        break;
    case NN_CALL:
        /* Named lambdas: their bodies may read cells. */
        collect(b, home, row, col, n->args[n->n], out, cnt, cap, flags, depth + 1);
        break;
    case NN_ARRAY:
        return;
    default:
        break;
    }
    for (uint32_t i = 0; i < n->n; i++) collect(b, home, row, col, n->args[i], out, cnt, cap, flags, depth + 1);
}

void ns_collect_deps(NsBook *b, NsSheet *home, uint32_t row, uint32_t col, const NsNode *node, NsArea **out, uint32_t *n,
                     size_t *cap, uint32_t *flags)
{
    collect(b, home, row, col, node, out, n, cap, flags, 0);
}
