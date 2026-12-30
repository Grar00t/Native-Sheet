#include "ns_json.h"

static NsJson *nj_new(NsJsonType t)
{
    NsJson *j = ns_alloc(sizeof *j);
    j->type = t;
    return j;
}

NsJson *nj_null(void) { return nj_new(NJ_NULL); }
NsJson *nj_bool(bool b) { NsJson *j = nj_new(NJ_BOOL); j->b = b; return j; }
NsJson *nj_num(double n) { NsJson *j = nj_new(NJ_NUM); j->n = isfinite(n) ? n : 0; return j; }
NsJson *nj_strn(const char *s, size_t n) { NsJson *j = nj_new(NJ_STR); j->s = ns_strndup(s ? s : "", s ? n : 0); j->slen = s ? n : 0; return j; }
NsJson *nj_str(const char *s) { return nj_strn(s, s ? strlen(s) : 0); }
NsJson *nj_arr(void) { return nj_new(NJ_ARR); }
NsJson *nj_obj(void) { return nj_new(NJ_OBJ); }

void nj_free(NsJson *j)
{
    if (!j) return;
    for (size_t i = 0; i < j->count; i++) {
        nj_free(j->items[i]);
        if (j->keys) free(j->keys[i]);
    }
    free(j->items);
    free(j->keys);
    free(j->s);
    free(j);
}

NsJson *nj_clone(const NsJson *j)
{
    if (!j) return NULL;
    NsJson *c = nj_new(j->type);
    c->b = j->b;
    c->n = j->n;
    if (j->s) { c->s = ns_strndup(j->s, j->slen); c->slen = j->slen; }
    if (j->count) {
        c->cap = j->count;
        c->count = j->count;
        c->items = ns_alloc(sizeof(NsJson *) * j->count);
        if (j->keys) c->keys = ns_alloc(sizeof(char *) * j->count);
        for (size_t i = 0; i < j->count; i++) {
            c->items[i] = nj_clone(j->items[i]);
            if (j->keys) c->keys[i] = ns_strdup(j->keys[i]);
        }
    }
    return c;
}

bool nj_equal(const NsJson *a, const NsJson *b)
{
    if (!a || !b) return a == b;
    if (a->type != b->type) return false;
    switch (a->type) {
    case NJ_NULL: return true;
    case NJ_BOOL: return a->b == b->b;
    case NJ_NUM: return a->n == b->n;
    case NJ_STR: return a->slen == b->slen && memcmp(a->s, b->s, a->slen) == 0;
    case NJ_ARR:
        if (a->count != b->count) return false;
        for (size_t i = 0; i < a->count; i++)
            if (!nj_equal(a->items[i], b->items[i])) return false;
        return true;
    case NJ_OBJ:
        if (a->count != b->count) return false;
        for (size_t i = 0; i < a->count; i++)
            if (!nj_equal(a->items[i], nj_get(b, a->keys[i]))) return false;
        return true;
    }
    return false;
}

static void nj_reserve(NsJson *j, size_t need)
{
    if (need <= j->cap) return;
    size_t c = j->cap ? j->cap * 2 : 4;
    while (c < need) c *= 2;
    j->items = ns_realloc(j->items, c * sizeof(NsJson *));
    if (j->type == NJ_OBJ) j->keys = ns_realloc(j->keys, c * sizeof(char *));
    j->cap = c;
}

NsJson *nj_get(const NsJson *obj, const char *key)
{
    if (!obj || obj->type != NJ_OBJ) return NULL;
    for (size_t i = 0; i < obj->count; i++)
        if (strcmp(obj->keys[i], key) == 0) return obj->items[i];
    return NULL;
}

NsJson *nj_at(const NsJson *arr, size_t i)
{
    if (!arr || (arr->type != NJ_ARR && arr->type != NJ_OBJ) || i >= arr->count) return NULL;
    return arr->items[i];
}

double nj_as_num(const NsJson *j, double def)
{
    if (!j) return def;
    if (j->type == NJ_NUM) return j->n;
    if (j->type == NJ_BOOL) return j->b ? 1 : 0;
    if (j->type == NJ_STR) {
        char *end;
        double v = strtod(j->s, &end);
        if (end != j->s && *end == 0) return v;
    }
    return def;
}

const char *nj_as_str(const NsJson *j, const char *def)
{
    return (j && j->type == NJ_STR) ? j->s : def;
}

double nj_get_num(const NsJson *obj, const char *key, double def) { return nj_as_num(nj_get(obj, key), def); }

long long nj_get_int(const NsJson *obj, const char *key, long long def)
{
    double v = nj_get_num(obj, key, (double)def);
    if (!(v >= -9.0e15 && v <= 9.0e15)) return def;
    return (long long)v;
}

bool nj_get_bool(const NsJson *obj, const char *key, bool def)
{
    NsJson *j = nj_get(obj, key);
    if (!j) return def;
    if (j->type == NJ_BOOL) return j->b;
    if (j->type == NJ_NUM) return j->n != 0;
    return def;
}

const char *nj_get_str(const NsJson *obj, const char *key, const char *def) { return nj_as_str(nj_get(obj, key), def); }

void nj_set(NsJson *obj, const char *key, NsJson *val)
{
    if (!obj || obj->type != NJ_OBJ) { nj_free(val); return; }
    for (size_t i = 0; i < obj->count; i++) {
        if (strcmp(obj->keys[i], key) == 0) {
            nj_free(obj->items[i]);
            obj->items[i] = val;
            return;
        }
    }
    nj_reserve(obj, obj->count + 1);
    obj->keys[obj->count] = ns_strdup(key);
    obj->items[obj->count++] = val;
}

void nj_push(NsJson *arr, NsJson *val)
{
    if (!arr || arr->type != NJ_ARR) { nj_free(val); return; }
    nj_reserve(arr, arr->count + 1);
    arr->items[arr->count++] = val;
}

void nj_insert(NsJson *arr, size_t index, NsJson *val)
{
    if (!arr || arr->type != NJ_ARR) { nj_free(val); return; }
    if (index > arr->count) index = arr->count;
    nj_reserve(arr, arr->count + 1);
    memmove(arr->items + index + 1, arr->items + index, (arr->count - index) * sizeof(NsJson *));
    arr->items[index] = val;
    arr->count++;
}

NsJson *nj_take_at(NsJson *arr, size_t index)
{
    if (!arr || index >= arr->count) return NULL;
    NsJson *v = arr->items[index];
    if (arr->keys) free(arr->keys[index]);
    memmove(arr->items + index, arr->items + index + 1, (arr->count - index - 1) * sizeof(NsJson *));
    if (arr->keys) memmove(arr->keys + index, arr->keys + index + 1, (arr->count - index - 1) * sizeof(char *));
    arr->count--;
    return v;
}

void nj_remove_at(NsJson *arr, size_t index) { nj_free(nj_take_at(arr, index)); }

void nj_remove_key(NsJson *obj, const char *key)
{
    if (!obj || obj->type != NJ_OBJ) return;
    for (size_t i = 0; i < obj->count; i++)
        if (strcmp(obj->keys[i], key) == 0) { nj_remove_at(obj, i); return; }
}

NsJson *nj_ensure_obj(NsJson *obj, const char *key)
{
    NsJson *j = nj_get(obj, key);
    if (j && j->type == NJ_OBJ) return j;
    j = nj_obj();
    nj_set(obj, key, j);
    return j;
}

NsJson *nj_ensure_arr(NsJson *obj, const char *key)
{
    NsJson *j = nj_get(obj, key);
    if (j && j->type == NJ_ARR) return j;
    j = nj_arr();
    nj_set(obj, key, j);
    return j;
}

/* ---- parser ---- */

typedef struct {
    const char *s;
    size_t      len;
    size_t      pos;
    const char *err;
    int         depth;
} NjParser;

static void ws(NjParser *p)
{
    while (p->pos < p->len) {
        char c = p->s[p->pos];
        if (c == ' ' || c == '\t' || c == '\n' || c == '\r') p->pos++;
        else break;
    }
}

static int hexval(char c)
{
    if (c >= '0' && c <= '9') return c - '0';
    if (c >= 'a' && c <= 'f') return c - 'a' + 10;
    if (c >= 'A' && c <= 'F') return c - 'A' + 10;
    return -1;
}

static bool parse_hex4(NjParser *p, uint32_t *out)
{
    if (p->pos + 4 > p->len) return false;
    uint32_t v = 0;
    for (int i = 0; i < 4; i++) {
        int h = hexval(p->s[p->pos + (size_t)i]);
        if (h < 0) return false;
        v = (v << 4) | (uint32_t)h;
    }
    p->pos += 4;
    *out = v;
    return true;
}

static bool parse_string(NjParser *p, NsBuf *out)
{
    p->pos++; /* opening quote */
    while (p->pos < p->len) {
        unsigned char c = (unsigned char)p->s[p->pos];
        if (c == '"') { p->pos++; return true; }
        if (c < 0x20) { p->err = "control character in string"; return false; }
        if (c != '\\') { nsb_putc(out, (char)c); p->pos++; continue; }
        p->pos++;
        if (p->pos >= p->len) break;
        char e = p->s[p->pos++];
        switch (e) {
        case '"': nsb_putc(out, '"'); break;
        case '\\': nsb_putc(out, '\\'); break;
        case '/': nsb_putc(out, '/'); break;
        case 'b': nsb_putc(out, '\b'); break;
        case 'f': nsb_putc(out, '\f'); break;
        case 'n': nsb_putc(out, '\n'); break;
        case 'r': nsb_putc(out, '\r'); break;
        case 't': nsb_putc(out, '\t'); break;
        case 'u': {
            uint32_t cp;
            if (!parse_hex4(p, &cp)) { p->err = "bad \\u escape"; return false; }
            if (cp >= 0xD800 && cp <= 0xDBFF) {
                uint32_t lo;
                if (p->pos + 6 <= p->len && p->s[p->pos] == '\\' && p->s[p->pos + 1] == 'u') {
                    p->pos += 2;
                    if (!parse_hex4(p, &lo) || lo < 0xDC00 || lo > 0xDFFF) { p->err = "bad surrogate"; return false; }
                    cp = 0x10000 + ((cp - 0xD800) << 10) + (lo - 0xDC00);
                } else {
                    cp = 0xFFFD;
                }
            } else if (cp >= 0xDC00 && cp <= 0xDFFF) {
                cp = 0xFFFD;
            }
            nsb_put_utf8(out, cp);
            break;
        }
        default: p->err = "bad escape"; return false;
        }
    }
    p->err = "unterminated string";
    return false;
}

static NsJson *parse_value(NjParser *p);

static NsJson *parse_value(NjParser *p)
{
    ws(p);
    if (p->pos >= p->len) { p->err = "unexpected end"; return NULL; }
    if (++p->depth > 256) { p->err = "nesting too deep"; return NULL; }
    char c = p->s[p->pos];
    NsJson *result = NULL;
    if (c == '{') {
        p->pos++;
        result = nj_obj();
        ws(p);
        if (p->pos < p->len && p->s[p->pos] == '}') { p->pos++; goto done; }
        for (;;) {
            ws(p);
            if (p->pos >= p->len || p->s[p->pos] != '"') { p->err = "expected key"; goto fail; }
            NsBuf key = {0};
            if (!parse_string(p, &key)) { nsb_free(&key); goto fail; }
            ws(p);
            if (p->pos >= p->len || p->s[p->pos] != ':') { nsb_free(&key); p->err = "expected ':'"; goto fail; }
            p->pos++;
            NsJson *v = parse_value(p);
            if (!v) { nsb_free(&key); goto fail; }
            nj_set(result, nsb_cstr(&key), v);
            nsb_free(&key);
            ws(p);
            if (p->pos < p->len && p->s[p->pos] == ',') { p->pos++; continue; }
            if (p->pos < p->len && p->s[p->pos] == '}') { p->pos++; break; }
            p->err = "expected ',' or '}'";
            goto fail;
        }
    } else if (c == '[') {
        p->pos++;
        result = nj_arr();
        ws(p);
        if (p->pos < p->len && p->s[p->pos] == ']') { p->pos++; goto done; }
        for (;;) {
            NsJson *v = parse_value(p);
            if (!v) goto fail;
            nj_push(result, v);
            ws(p);
            if (p->pos < p->len && p->s[p->pos] == ',') { p->pos++; continue; }
            if (p->pos < p->len && p->s[p->pos] == ']') { p->pos++; break; }
            p->err = "expected ',' or ']'";
            goto fail;
        }
    } else if (c == '"') {
        NsBuf s = {0};
        if (!parse_string(p, &s)) { nsb_free(&s); goto fail; }
        result = nj_new(NJ_STR);
        result->slen = s.len;
        result->s = s.data ? nsb_detach(&s) : ns_strdup("");
    } else if (c == 't' && p->len - p->pos >= 4 && memcmp(p->s + p->pos, "true", 4) == 0) {
        p->pos += 4;
        result = nj_bool(true);
    } else if (c == 'f' && p->len - p->pos >= 5 && memcmp(p->s + p->pos, "false", 5) == 0) {
        p->pos += 5;
        result = nj_bool(false);
    } else if (c == 'n' && p->len - p->pos >= 4 && memcmp(p->s + p->pos, "null", 4) == 0) {
        p->pos += 4;
        result = nj_null();
    } else if (c == '-' || (c >= '0' && c <= '9')) {
        size_t start = p->pos;
        if (p->s[p->pos] == '-') p->pos++;
        while (p->pos < p->len) {
            char nc = p->s[p->pos];
            if ((nc >= '0' && nc <= '9') || nc == '.' || nc == 'e' || nc == 'E' || nc == '+' || nc == '-') p->pos++;
            else break;
        }
        char tmp[64];
        size_t n = p->pos - start;
        if (n >= sizeof tmp) { p->err = "number too long"; return NULL; }
        memcpy(tmp, p->s + start, n);
        tmp[n] = 0;
        char *end;
        double v = strtod(tmp, &end);
        if (end == tmp || *end) { p->err = "bad number"; return NULL; }
        result = nj_num(v);
    } else {
        p->err = "unexpected character";
        return NULL;
    }
done:
    p->depth--;
    return result;
fail:
    nj_free(result);
    return NULL;
}

NsJson *nj_parse(const char *s, size_t len, char *err, size_t errlen)
{
    NjParser p = {s, len, 0, NULL, 0};
    NsJson *j = parse_value(&p);
    if (j) {
        ws(&p);
        if (p.pos != p.len) { nj_free(j); j = NULL; p.err = "trailing data"; }
    }
    if (!j && err && errlen) snprintf(err, errlen, "%s at byte %zu", p.err ? p.err : "parse error", p.pos);
    return j;
}

/* ---- writer ---- */

void nj_write_str(NsBuf *b, const char *s, size_t len)
{
    static const char hex[] = "0123456789abcdef";
    nsb_reserve(b, len + 2);
    nsb_putc(b, '"');
    for (size_t i = 0; i < len; i++) {
        unsigned char c = (unsigned char)s[i];
        switch (c) {
        case '"': nsb_put(b, "\\\"", 2); break;
        case '\\': nsb_put(b, "\\\\", 2); break;
        case '\n': nsb_put(b, "\\n", 2); break;
        case '\r': nsb_put(b, "\\r", 2); break;
        case '\t': nsb_put(b, "\\t", 2); break;
        default:
            if (c < 0x20 || c == 0x7f) {
                char e[6] = {'\\', 'u', '0', '0', hex[c >> 4], hex[c & 15]};
                nsb_put(b, e, 6);
            } else if (c == '<') {
                /* Keeps JSON safe to embed in HTML script blocks. */
                nsb_put(b, "\\u003c", 6);
            } else {
                nsb_putc(b, (char)c);
            }
        }
    }
    nsb_putc(b, '"');
}

void nj_write_cstr(NsBuf *b, const char *s) { nj_write_str(b, s ? s : "", s ? strlen(s) : 0); }

void nj_write_num(NsBuf *b, double n)
{
    if (!isfinite(n)) { nsb_puts(b, "0"); return; }
    if (n == floor(n) && fabs(n) < 1e15) { nsb_printf(b, "%.0f", n); return; }
    char tmp[40];
    snprintf(tmp, sizeof tmp, "%.15g", n);
    if (strtod(tmp, NULL) != n) snprintf(tmp, sizeof tmp, "%.17g", n);
    nsb_puts(b, tmp);
}

void nj_write(NsBuf *b, const NsJson *j)
{
    if (!j) { nsb_puts(b, "null"); return; }
    switch (j->type) {
    case NJ_NULL: nsb_puts(b, "null"); break;
    case NJ_BOOL: nsb_puts(b, j->b ? "true" : "false"); break;
    case NJ_NUM: nj_write_num(b, j->n); break;
    case NJ_STR: nj_write_str(b, j->s, j->slen); break;
    case NJ_ARR:
        nsb_putc(b, '[');
        for (size_t i = 0; i < j->count; i++) {
            if (i) nsb_putc(b, ',');
            nj_write(b, j->items[i]);
        }
        nsb_putc(b, ']');
        break;
    case NJ_OBJ:
        nsb_putc(b, '{');
        for (size_t i = 0; i < j->count; i++) {
            if (i) nsb_putc(b, ',');
            nj_write_cstr(b, j->keys[i]);
            nsb_putc(b, ':');
            nj_write(b, j->items[i]);
        }
        nsb_putc(b, '}');
        break;
    }
}

char *nj_to_string(const NsJson *j)
{
    NsBuf b = {0};
    nj_write(&b, j);
    return nsb_detach(&b);
}
