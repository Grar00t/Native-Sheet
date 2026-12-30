/* Minimal XML pull tokenizer for the OOXML subset used by XLSX.
 * Handles elements, attributes, character data, CDATA, comments, processing
 * instructions and the five predefined entities plus numeric references.
 * DOCTYPE declarations are rejected so no external entity is ever resolved. */
#include "ns_io.h"

void ns_xml_init(NsXml *x, const char *s, size_t len)
{
    memset(x, 0, sizeof *x);
    x->s = s;
    x->len = len;
    /* Skip a UTF-8 byte order mark. */
    if (len >= 3 && (unsigned char)s[0] == 0xEF && (unsigned char)s[1] == 0xBB && (unsigned char)s[2] == 0xBF) x->pos = 3;
}

static void clear_attrs(NsXml *x)
{
    for (size_t i = 0; i < x->nattrs; i++) free(x->attrs[i].value);
    x->nattrs = 0;
}

void ns_xml_free(NsXml *x)
{
    clear_attrs(x);
    free(x->attrs);
    nsb_free(&x->text);
    nsb_free(&x->scratch);
}

static void decode(NsBuf *out, const char *s, size_t len)
{
    for (size_t i = 0; i < len; i++) {
        char c = s[i];
        if (c != '&') { nsb_putc(out, c); continue; }
        size_t j = i + 1;
        while (j < len && s[j] != ';' && j - i < 12) j++;
        if (j >= len || s[j] != ';') { nsb_putc(out, c); continue; }
        const char *ent = s + i + 1;
        size_t n = j - i - 1;
        if (n == 2 && !memcmp(ent, "lt", 2)) nsb_putc(out, '<');
        else if (n == 2 && !memcmp(ent, "gt", 2)) nsb_putc(out, '>');
        else if (n == 3 && !memcmp(ent, "amp", 3)) nsb_putc(out, '&');
        else if (n == 4 && !memcmp(ent, "quot", 4)) nsb_putc(out, '"');
        else if (n == 4 && !memcmp(ent, "apos", 4)) nsb_putc(out, '\'');
        else if (n > 1 && ent[0] == '#') {
            bool hex = ent[1] == 'x' || ent[1] == 'X';
            size_t start = hex ? 2 : 1;
            uint32_t cp = 0;
            bool ok = start < n;
            for (size_t k = start; k < n && ok; k++) {
                unsigned char ch = (unsigned char)ent[k];
                uint32_t d;
                if (ch >= '0' && ch <= '9') d = (uint32_t)(ch - '0');
                else if (hex && ch >= 'a' && ch <= 'f') d = (uint32_t)(ch - 'a' + 10);
                else if (hex && ch >= 'A' && ch <= 'F') d = (uint32_t)(ch - 'A' + 10);
                else { ok = false; break; }
                cp = cp * (hex ? 16u : 10u) + d;
                if (cp > 0x10FFFFu) { ok = false; break; }
            }
            bool xml_ok = ok && ((cp == 0x09u || cp == 0x0Au || cp == 0x0Du) ||
                                 (cp >= 0x20u && cp <= 0xD7FFu) ||
                                 (cp >= 0xE000u && cp <= 0x10FFFFu));
            if (xml_ok) nsb_put_utf8(out, cp);
            else nsb_put(out, s + i, j - i + 1);
        } else {
            nsb_put(out, s + i, j - i + 1);
        }
        i = j;
    }
}

static bool is_space(char c) { return c == ' ' || c == '\t' || c == '\n' || c == '\r'; }

NsXmlTok ns_xml_next(NsXml *x)
{
    if (x->pending_end) {
        x->pending_end = false;
        x->depth--;
        return NX_END;
    }
    clear_attrs(x);
    for (;;) {
        if (x->pos >= x->len) return NX_EOF;
        const char *s = x->s;
        if (s[x->pos] != '<') {
            size_t st = x->pos;
            while (x->pos < x->len && s[x->pos] != '<') x->pos++;
            nsb_clear(&x->text);
            decode(&x->text, s + st, x->pos - st);
            return NX_TEXT;
        }
        if (x->len - x->pos >= 4 && !memcmp(s + x->pos, "<!--", 4)) {
            const char *e = NULL;
            for (size_t k = x->pos + 4; k + 3 <= x->len; k++)
                if (!memcmp(s + k, "-->", 3)) { e = s + k; break; }
            if (!e) return NX_ERROR;
            x->pos = (size_t)(e - s) + 3;
            continue;
        }
        if (x->len - x->pos >= 9 && !memcmp(s + x->pos, "<![CDATA[", 9)) {
            size_t k = x->pos + 9;
            while (k + 3 <= x->len && memcmp(s + k, "]]>", 3)) k++;
            if (k + 3 > x->len) return NX_ERROR;
            nsb_clear(&x->text);
            nsb_put(&x->text, s + x->pos + 9, k - x->pos - 9);
            x->pos = k + 3;
            return NX_TEXT;
        }
        if (x->len - x->pos >= 2 && s[x->pos + 1] == '?') {
            size_t k = x->pos + 2;
            while (k + 2 <= x->len && memcmp(s + k, "?>", 2)) k++;
            if (k + 2 > x->len) return NX_ERROR;
            x->pos = k + 2;
            continue;
        }
        if (x->len - x->pos >= 2 && s[x->pos + 1] == '!') return NX_ERROR; /* DOCTYPE and friends */
        if (x->len - x->pos >= 2 && s[x->pos + 1] == '/') {
            size_t k = x->pos + 2, st = k;
            while (k < x->len && s[k] != '>' && !is_space(s[k])) k++;
            x->name = s + st;
            x->name_len = k - st;
            while (k < x->len && s[k] != '>') k++;
            if (k >= x->len) return NX_ERROR;
            x->pos = k + 1;
            x->depth--;
            return NX_END;
        }
        size_t k = x->pos + 1, st = k;
        while (k < x->len && !is_space(s[k]) && s[k] != '>' && s[k] != '/') k++;
        x->name = s + st;
        x->name_len = k - st;
        x->empty = false;
        for (;;) {
            while (k < x->len && is_space(s[k])) k++;
            if (k >= x->len) return NX_ERROR;
            if (s[k] == '>') { k++; break; }
            if (s[k] == '/' && k + 1 < x->len && s[k + 1] == '>') { x->empty = true; k += 2; break; }
            size_t an = k;
            while (k < x->len && s[k] != '=' && !is_space(s[k]) && s[k] != '>') k++;
            size_t anl = k - an;
            while (k < x->len && is_space(s[k])) k++;
            if (k >= x->len || s[k] != '=') return NX_ERROR;
            k++;
            while (k < x->len && is_space(s[k])) k++;
            if (k >= x->len || (s[k] != '"' && s[k] != '\'')) return NX_ERROR;
            char q = s[k++];
            size_t vs = k;
            while (k < x->len && s[k] != q) k++;
            if (k >= x->len) return NX_ERROR;
            NsBuf v = {0};
            decode(&v, s + vs, k - vs);
            k++;
            NsXmlAttr a = {s + an, anl, v.data ? nsb_detach(&v) : ns_strdup("")};
            NS_PUSH(x->attrs, x->nattrs, x->attrs_cap, a);
        }
        x->pos = k;
        x->depth++;
        if (x->empty) x->pending_end = true;
        return NX_START;
    }
}

static bool local_eq(const char *name, size_t len, const char *local)
{
    const char *colon = memchr(name, ':', len);
    if (colon) {
        len -= (size_t)(colon + 1 - name);
        name = colon + 1;
    }
    return strlen(local) == len && memcmp(name, local, len) == 0;
}

bool ns_xml_is(const NsXml *x, const char *local) { return local_eq(x->name, x->name_len, local); }

const char *ns_xml_attr(const NsXml *x, const char *name)
{
    size_t n = strlen(name);
    for (size_t i = 0; i < x->nattrs; i++)
        if (x->attrs[i].name_len == n && !memcmp(x->attrs[i].name, name, n)) return x->attrs[i].value;
    if (!strchr(name, ':'))
        for (size_t i = 0; i < x->nattrs; i++)
            if (local_eq(x->attrs[i].name, x->attrs[i].name_len, name)) return x->attrs[i].value;
    return NULL;
}

void ns_xml_text_until_end(NsXml *x, NsBuf *out)
{
    int depth = 1;
    for (;;) {
        NsXmlTok t = ns_xml_next(x);
        if (t == NX_EOF || t == NX_ERROR) return;
        if (t == NX_START) depth++;
        else if (t == NX_END) { if (--depth == 0) return; }
        else if (t == NX_TEXT) nsb_put(out, x->text.data, x->text.len);
    }
}

void ns_xml_skip(NsXml *x)
{
    int depth = 1;
    while (depth > 0) {
        NsXmlTok t = ns_xml_next(x);
        if (t == NX_EOF || t == NX_ERROR) return;
        if (t == NX_START) depth++;
        else if (t == NX_END) depth--;
    }
}

void ns_xml_escape(NsBuf *out, const char *s, size_t len, bool attr)
{
    for (size_t i = 0; i < len; i++) {
        unsigned char c = (unsigned char)s[i];
        switch (c) {
        case '<': nsb_puts(out, "&lt;"); break;
        case '>': nsb_puts(out, "&gt;"); break;
        case '&': nsb_puts(out, "&amp;"); break;
        case '"': if (attr) nsb_puts(out, "&quot;"); else nsb_putc(out, '"'); break;
        case '\n': if (attr) nsb_puts(out, "&#10;"); else nsb_putc(out, '\n'); break;
        case '\r': nsb_puts(out, "&#13;"); break;
        case '\t': if (attr) nsb_puts(out, "&#9;"); else nsb_putc(out, '\t'); break;
        default:
            /* Characters XML 1.0 forbids are dropped. */
            if (c < 0x20) break;
            nsb_putc(out, (char)c);
        }
    }
}
