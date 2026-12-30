/* XLSX (SpreadsheetML, ECMA-376) import. */
#include "ns_io.h"

#include <ctype.h>

typedef struct {
    uint32_t color; /* resolved RGB or NS_NOCOLOR */
} Col;

typedef struct {
    NsStyle style; /* only font fields used */
} Font;

typedef struct {
    uint32_t fg, bg;
    bool     solid;
} Fill;

typedef struct {
    NsBorder side[NS_BD_COUNT];
} Border;

typedef struct {
    NsZipReader zip;
    NsBook     *b;
    char      **sst;
    size_t      nsst, sst_cap;
    uint32_t   *xf_style;
    size_t      nxf, xf_cap;
    NsJson     *dxfs; /* array of style patches */
    uint32_t    theme[12];
    char       *err;
    size_t      errlen;
    NsBuf       part;
} Rd;

static void rd_fail_part(Rd *r, const char *what, const char *a)
{
    if (r->err && !r->err[0]) snprintf(r->err, r->errlen, "%s %s", what, a ? a : "");
}

/* ---- paths and relationships ---- */

static char *resolve_path(const char *base_dir, const char *target)
{
    NsBuf out = {0};
    if (target[0] == '/') {
        nsb_puts(&out, target + 1);
    } else {
        nsb_puts(&out, base_dir);
        nsb_puts(&out, target);
    }
    /* Collapse "dir/../" segments. */
    char *s = nsb_detach(&out);
    for (;;) {
        char *p = strstr(s, "/../");
        if (!p) break;
        char *q = p;
        while (q > s && q[-1] != '/') q--;
        memmove(q, p + 4, strlen(p + 4) + 1);
    }
    return s;
}

static char *dir_of(const char *path)
{
    const char *slash = strrchr(path, '/');
    return slash ? ns_strndup(path, (size_t)(slash - path + 1)) : ns_strdup("");
}

typedef struct {
    char *id, *type, *target;
    bool  external;
} Rel;

typedef struct {
    Rel   *v;
    size_t n, cap;
} Rels;

static void rels_free(Rels *r)
{
    for (size_t i = 0; i < r->n; i++) { free(r->v[i].id); free(r->v[i].type); free(r->v[i].target); }
    free(r->v);
    memset(r, 0, sizeof *r);
}

static bool read_part(Rd *r, const char *name)
{
    char err[200];
    return ns_zip_read(&r->zip, name, &r->part, err, sizeof err);
}

static void read_rels(Rd *r, const char *part_path, Rels *out)
{
    memset(out, 0, sizeof *out);
    char *dir = dir_of(part_path);
    const char *file = strrchr(part_path, '/');
    file = file ? file + 1 : part_path;
    NsBuf rp = {0};
    nsb_printf(&rp, "%s_rels/%s.rels", dir, file);
    if (read_part(r, rp.data)) {
        NsXml x;
        ns_xml_init(&x, r->part.data, r->part.len);
        NsXmlTok t;
        while ((t = ns_xml_next(&x)) != NX_EOF && t != NX_ERROR) {
            if (t != NX_START || !ns_xml_is(&x, "Relationship")) continue;
            const char *id = ns_xml_attr(&x, "Id"), *type = ns_xml_attr(&x, "Type"), *target = ns_xml_attr(&x, "Target");
            const char *mode = ns_xml_attr(&x, "TargetMode");
            if (!id || !target) continue;
            Rel rel;
            rel.id = ns_strdup(id);
            rel.type = ns_strdup(type ? type : "");
            rel.external = mode && !strcmp(mode, "External");
            rel.target = rel.external ? ns_strdup(target) : resolve_path(dir, target);
            NS_PUSH(out->v, out->n, out->cap, rel);
        }
        ns_xml_free(&x);
    }
    nsb_free(&rp);
    free(dir);
}

static const Rel *rel_by_id(const Rels *rs, const char *id)
{
    for (size_t i = 0; i < rs->n; i++) if (id && !strcmp(rs->v[i].id, id)) return &rs->v[i];
    return NULL;
}

static const Rel *rel_by_type(const Rels *rs, const char *suffix)
{
    size_t n = strlen(suffix);
    for (size_t i = 0; i < rs->n; i++) {
        size_t tl = strlen(rs->v[i].type);
        if (tl >= n && !strcmp(rs->v[i].type + tl - n, suffix)) return &rs->v[i];
    }
    return NULL;
}

/* ---- colours ---- */

static void rgb_to_hls(uint32_t rgb, double *h, double *l, double *s)
{
    double r = ((rgb >> 16) & 255) / 255.0, g = ((rgb >> 8) & 255) / 255.0, b = (rgb & 255) / 255.0;
    double mx = fmax(r, fmax(g, b)), mn = fmin(r, fmin(g, b));
    *l = (mx + mn) / 2;
    if (mx == mn) { *h = 0; *s = 0; return; }
    double d = mx - mn;
    *s = *l > 0.5 ? d / (2 - mx - mn) : d / (mx + mn);
    if (mx == r) *h = (g - b) / d + (g < b ? 6 : 0);
    else if (mx == g) *h = (b - r) / d + 2;
    else *h = (r - g) / d + 4;
    *h /= 6;
}

static double hue2rgb(double p, double q, double t)
{
    if (t < 0) t += 1;
    if (t > 1) t -= 1;
    if (t < 1.0 / 6) return p + (q - p) * 6 * t;
    if (t < 0.5) return q;
    if (t < 2.0 / 3) return p + (q - p) * (2.0 / 3 - t) * 6;
    return p;
}

static uint32_t hls_to_rgb(double h, double l, double s)
{
    double r, g, b;
    if (s == 0) r = g = b = l;
    else {
        double q = l < 0.5 ? l * (1 + s) : l + s - l * s, p = 2 * l - q;
        r = hue2rgb(p, q, h + 1.0 / 3);
        g = hue2rgb(p, q, h);
        b = hue2rgb(p, q, h - 1.0 / 3);
    }
    return (uint32_t)lround(r * 255) << 16 | (uint32_t)lround(g * 255) << 8 | (uint32_t)lround(b * 255);
}

static uint32_t apply_tint(uint32_t rgb, double tint)
{
    if (tint == 0) return rgb;
    double h, l, s;
    rgb_to_hls(rgb, &h, &l, &s);
    l = tint < 0 ? l * (1 + tint) : l * (1 - tint) + tint;
    return hls_to_rgb(h, l, s);
}

static const uint32_t legacy_palette[56] = {
    0x000000, 0xFFFFFF, 0xFF0000, 0x00FF00, 0x0000FF, 0xFFFF00, 0xFF00FF, 0x00FFFF, 0x800000, 0x008000,
    0x000080, 0x808000, 0x800080, 0x008080, 0xC0C0C0, 0x808080, 0x9999FF, 0x993366, 0xFFFFCC, 0xCCFFFF,
    0x660066, 0xFF8080, 0x0066CC, 0xCCCCFF, 0x000080, 0xFF00FF, 0xFFFF00, 0x00FFFF, 0x800080, 0x800000,
    0x008080, 0x0000FF, 0x00CCFF, 0xCCFFFF, 0xCCFFCC, 0xFFFF99, 0x99CCFF, 0xFF99CC, 0xCC99FF, 0xFFCC99,
    0x3366FF, 0x33CCCC, 0x99CC00, 0xFFCC00, 0xFF9900, 0xFF6600, 0x666699, 0x969696, 0x003366, 0x339966,
    0x003300, 0x333300, 0x993300, 0x993366, 0x333399, 0x333333};

static uint32_t read_color(Rd *r, NsXml *x)
{
    const char *rgb = ns_xml_attr(x, "rgb"), *theme = ns_xml_attr(x, "theme"), *idx = ns_xml_attr(x, "indexed");
    const char *tint = ns_xml_attr(x, "tint"), *aut = ns_xml_attr(x, "auto");
    uint32_t c = NS_NOCOLOR;
    if (aut && !strcmp(aut, "1")) return NS_NOCOLOR;
    if (rgb && strlen(rgb) >= 6) c = (uint32_t)strtoul(rgb + strlen(rgb) - 6, NULL, 16);
    else if (theme) {
        int t = atoi(theme);
        /* SpreadsheetML swaps dark/light for the first four theme slots. */
        static const int map[12] = {1, 0, 3, 2, 4, 5, 6, 7, 8, 9, 10, 11};
        if (t >= 0 && t < 12) c = r->theme[map[t]];
    } else if (idx) {
        int i = atoi(idx);
        if (i >= 8 && i < 64) c = legacy_palette[i - 8];
        else if (i >= 0 && i < 8) c = legacy_palette[i];
        else if (i == 64) return NS_NOCOLOR;
    }
    if (c != NS_NOCOLOR && tint) c = apply_tint(c, strtod(tint, NULL));
    return c;
}

static void read_theme(Rd *r, const char *path)
{
    static const uint32_t defaults[12] = {0x000000, 0xFFFFFF, 0x44546A, 0xE7E6E6, 0x4472C4, 0xED7D31,
                                          0xA5A5A5, 0xFFC000, 0x5B9BD5, 0x70AD47, 0x0563C1, 0x954F72};
    memcpy(r->theme, defaults, sizeof defaults);
    if (!path || !read_part(r, path)) return;
    static const char *const names[12] = {"dk1", "lt1", "dk2", "lt2", "accent1", "accent2", "accent3", "accent4",
                                          "accent5", "accent6", "hlink", "folHlink"};
    NsXml x;
    ns_xml_init(&x, r->part.data, r->part.len);
    int slot = -1;
    NsXmlTok t;
    bool in_scheme = false;
    while ((t = ns_xml_next(&x)) != NX_EOF && t != NX_ERROR) {
        if (t == NX_START) {
            if (ns_xml_is(&x, "clrScheme")) in_scheme = true;
            else if (in_scheme) {
                for (int i = 0; i < 12; i++) if (ns_xml_is(&x, names[i])) slot = i;
                if (slot >= 0 && (ns_xml_is(&x, "srgbClr") || ns_xml_is(&x, "sysClr"))) {
                    const char *v = ns_xml_attr(&x, ns_xml_is(&x, "srgbClr") ? "val" : "lastClr");
                    if (v) r->theme[slot] = (uint32_t)strtoul(v, NULL, 16);
                    slot = -1;
                }
            }
        } else if (t == NX_END && ns_xml_is(&x, "clrScheme")) {
            break;
        }
    }
    ns_xml_free(&x);
}

/* ---- shared strings ---- */

static void read_sst(Rd *r, const char *path)
{
    if (!path || !read_part(r, path)) return;
    NsXml x;
    ns_xml_init(&x, r->part.data, r->part.len);
    NsXmlTok t;
    NsBuf cur = {0};
    bool in_si = false, in_t = false, in_rph = false;
    while ((t = ns_xml_next(&x)) != NX_EOF && t != NX_ERROR) {
        if (t == NX_START) {
            if (ns_xml_is(&x, "si")) { in_si = true; nsb_clear(&cur); }
            else if (ns_xml_is(&x, "rPh")) in_rph = true;
            else if (ns_xml_is(&x, "t") && in_si && !in_rph) in_t = true;
        } else if (t == NX_END) {
            if (ns_xml_is(&x, "si")) {
                char *s = ns_strndup(nsb_cstr(&cur), cur.len);
                NS_PUSH(r->sst, r->nsst, r->sst_cap, s);
                in_si = false;
            } else if (ns_xml_is(&x, "rPh")) in_rph = false;
            else if (ns_xml_is(&x, "t")) in_t = false;
        } else if (t == NX_TEXT && in_t) {
            nsb_put(&cur, x.text.data, x.text.len);
        }
    }
    nsb_free(&cur);
    ns_xml_free(&x);
}

/* ---- styles ---- */

static uint8_t border_style(const char *s)
{
    if (!s) return 0;
    for (int i = 0; i < 14; i++) if (!strcmp(ns_border_style_names[i], s)) return (uint8_t)i;
    return 1;
}

static void style_patch_color(NsJson *patch, const char *key, uint32_t c)
{
    if (c == NS_NOCOLOR) return;
    char buf[16];
    snprintf(buf, sizeof buf, "#%06X", c & 0xFFFFFF);
    nj_set(patch, key, nj_str(buf));
}

static void read_styles(Rd *r, const char *path)
{
    NsStyle *fonts = NULL; size_t nfonts = 0, cfonts = 0;
    Fill *fills = NULL; size_t nfills = 0, cfills = 0;
    Border *borders = NULL; size_t nborders = 0, cborders = 0;
    int *fmt_ids = NULL; char **fmt_codes = NULL; size_t nfmts = 0, cfmt1 = 0, cfmt2 = 0;
    r->dxfs = nj_arr();
    if (path && read_part(r, path)) {
        NsXml x;
        ns_xml_init(&x, r->part.data, r->part.len);
        NsXmlTok t;
        enum { NONE, FONTS, FILLS, BORDERS, XFS, DXFS, OTHER_XFS } sect = NONE;
        NsStyle font;
        ns_style_default(&font);
        Fill fill = {NS_NOCOLOR, NS_NOCOLOR, false};
        Border border;
        memset(&border, 0, sizeof border);
        for (int i = 0; i < NS_BD_COUNT; i++) border.side[i].color = NS_NOCOLOR;
        int bside = -1;
        NsJson *dxf = NULL;
        int dxf_part = 0; /* 1 font, 2 fill, 3 border */
        NsStyle xfst;
        ns_style_default(&xfst);
        bool in_xf = false;
        while ((t = ns_xml_next(&x)) != NX_EOF && t != NX_ERROR) {
            if (t == NX_START) {
                if (ns_xml_is(&x, "numFmt")) {
                    const char *id = ns_xml_attr(&x, "numFmtId"), *code = ns_xml_attr(&x, "formatCode");
                    if (id && code) {
                        size_t n1 = nfmts, n2 = nfmts;
                        int iv = atoi(id);
                        char *cv = ns_strdup(code);
                        NS_PUSH(fmt_ids, n1, cfmt1, iv);
                        NS_PUSH(fmt_codes, n2, cfmt2, cv);
                        nfmts = n1;
                    }
                } else if (ns_xml_is(&x, "fonts")) sect = FONTS;
                else if (ns_xml_is(&x, "fills")) sect = FILLS;
                else if (ns_xml_is(&x, "borders")) sect = BORDERS;
                else if (ns_xml_is(&x, "cellXfs")) sect = XFS;
                else if (ns_xml_is(&x, "cellStyleXfs")) sect = OTHER_XFS;
                else if (ns_xml_is(&x, "dxfs")) sect = DXFS;
                else if (sect == DXFS && ns_xml_is(&x, "dxf")) { dxf = nj_obj(); dxf_part = 0; }
                else if (sect == DXFS && dxf && ns_xml_is(&x, "font")) dxf_part = 1;
                else if (sect == DXFS && dxf && ns_xml_is(&x, "fill")) dxf_part = 2;
                else if (sect == DXFS && dxf && ns_xml_is(&x, "border")) dxf_part = 3;
                else if (sect == DXFS && dxf && dxf_part == 1) {
                    if (ns_xml_is(&x, "b")) nj_set(dxf, "b", nj_num(ns_xml_attr(&x, "val") ? atoi(ns_xml_attr(&x, "val")) : 1));
                    else if (ns_xml_is(&x, "i")) nj_set(dxf, "i", nj_num(ns_xml_attr(&x, "val") ? atoi(ns_xml_attr(&x, "val")) : 1));
                    else if (ns_xml_is(&x, "u")) nj_set(dxf, "u", nj_num(1));
                    else if (ns_xml_is(&x, "strike")) nj_set(dxf, "s", nj_num(1));
                    else if (ns_xml_is(&x, "color")) style_patch_color(dxf, "color", read_color(r, &x));
                } else if (sect == DXFS && dxf && dxf_part == 2) {
                    if (ns_xml_is(&x, "bgColor") || ns_xml_is(&x, "fgColor")) {
                        uint32_t c = read_color(r, &x);
                        if (c != NS_NOCOLOR && !nj_get(dxf, "fill")) style_patch_color(dxf, "fill", c);
                    }
                } else if (sect == DXFS && dxf && ns_xml_is(&x, "numFmt")) {
                    const char *code = ns_xml_attr(&x, "formatCode");
                    if (code) nj_set(dxf, "fmt", nj_str(code));
                } else if (sect == FONTS && ns_xml_is(&x, "font")) {
                    ns_style_default(&font);
                } else if (sect == FONTS) {
                    const char *val = ns_xml_attr(&x, "val");
                    if (ns_xml_is(&x, "b")) font.bold = !val || strcmp(val, "0") != 0;
                    else if (ns_xml_is(&x, "i")) font.italic = !val || strcmp(val, "0") != 0;
                    else if (ns_xml_is(&x, "strike")) font.strike = !val || strcmp(val, "0") != 0;
                    else if (ns_xml_is(&x, "u")) font.underline = (val && !strncmp(val, "double", 6)) ? 2 : (val && !strcmp(val, "none") ? 0 : 1);
                    else if (ns_xml_is(&x, "vertAlign")) font.vert = val && !strcmp(val, "superscript") ? 1 : (val && !strcmp(val, "subscript") ? 2 : 0);
                    else if (ns_xml_is(&x, "sz") && val) font.size = (float)strtod(val, NULL);
                    else if (ns_xml_is(&x, "name") && val) snprintf(font.font, sizeof font.font, "%s", val);
                    else if (ns_xml_is(&x, "color")) font.color = read_color(r, &x);
                } else if (sect == FILLS && ns_xml_is(&x, "fill")) {
                    fill.fg = fill.bg = NS_NOCOLOR;
                    fill.solid = false;
                } else if (sect == FILLS && ns_xml_is(&x, "patternFill")) {
                    const char *pt = ns_xml_attr(&x, "patternType");
                    fill.solid = pt && strcmp(pt, "none") != 0;
                } else if (sect == FILLS && ns_xml_is(&x, "fgColor")) fill.fg = read_color(r, &x);
                else if (sect == FILLS && ns_xml_is(&x, "bgColor")) fill.bg = read_color(r, &x);
                else if (sect == FILLS && ns_xml_is(&x, "stop") && !fill.solid) fill.solid = true; /* gradient: first stop */
                else if (sect == FILLS && ns_xml_is(&x, "color") && fill.solid && fill.fg == NS_NOCOLOR) fill.fg = read_color(r, &x);
                else if (sect == BORDERS && ns_xml_is(&x, "border")) {
                    memset(&border, 0, sizeof border);
                    for (int i = 0; i < NS_BD_COUNT; i++) border.side[i].color = NS_NOCOLOR;
                    const char *up = ns_xml_attr(&x, "diagonalUp"), *dn = ns_xml_attr(&x, "diagonalDown");
                    border.side[NS_BD_DIAG_UP].style = up && strcmp(up, "0") ? 255 : 0;
                    border.side[NS_BD_DIAG_DOWN].style = dn && strcmp(dn, "0") ? 255 : 0;
                } else if (sect == BORDERS && (ns_xml_is(&x, "left") || ns_xml_is(&x, "start"))) { bside = NS_BD_LEFT; border.side[bside].style = border_style(ns_xml_attr(&x, "style")); }
                else if (sect == BORDERS && (ns_xml_is(&x, "right") || ns_xml_is(&x, "end"))) { bside = NS_BD_RIGHT; border.side[bside].style = border_style(ns_xml_attr(&x, "style")); }
                else if (sect == BORDERS && ns_xml_is(&x, "top")) { bside = NS_BD_TOP; border.side[bside].style = border_style(ns_xml_attr(&x, "style")); }
                else if (sect == BORDERS && ns_xml_is(&x, "bottom")) { bside = NS_BD_BOTTOM; border.side[bside].style = border_style(ns_xml_attr(&x, "style")); }
                else if (sect == BORDERS && ns_xml_is(&x, "diagonal")) {
                    uint8_t st = border_style(ns_xml_attr(&x, "style"));
                    bside = NS_BD_DIAG_UP;
                    if (border.side[NS_BD_DIAG_UP].style == 255) border.side[NS_BD_DIAG_UP].style = st; else border.side[NS_BD_DIAG_UP].style = 0;
                    if (border.side[NS_BD_DIAG_DOWN].style == 255) border.side[NS_BD_DIAG_DOWN].style = st; else border.side[NS_BD_DIAG_DOWN].style = 0;
                } else if (sect == BORDERS && ns_xml_is(&x, "color") && bside >= 0) {
                    uint32_t c = read_color(r, &x);
                    border.side[bside].color = c;
                    if (bside == NS_BD_DIAG_UP) border.side[NS_BD_DIAG_DOWN].color = c;
                } else if (sect == XFS && ns_xml_is(&x, "xf")) {
                    ns_style_default(&xfst);
                    in_xf = true;
                    const char *fid = ns_xml_attr(&x, "fontId"), *flid = ns_xml_attr(&x, "fillId");
                    const char *bid = ns_xml_attr(&x, "borderId"), *nid = ns_xml_attr(&x, "numFmtId");
                    int fi = fid ? atoi(fid) : -1;
                    if (fi >= 0 && (size_t)fi < nfonts && fonts) {
                        NsStyle *f = &fonts[fi];
                        memcpy(xfst.font, f->font, sizeof xfst.font);
                        xfst.size = f->size; xfst.bold = f->bold; xfst.italic = f->italic; xfst.underline = f->underline;
                        xfst.strike = f->strike; xfst.vert = f->vert; xfst.color = f->color;
                    }
                    int fli = flid ? atoi(flid) : -1;
                    if (fli >= 0 && (size_t)fli < nfills && fills) {
                        Fill *fl = &fills[fli];
                        if (fl->solid) xfst.fill = fl->fg != NS_NOCOLOR ? fl->fg : fl->bg;
                    }
                    int bi = bid ? atoi(bid) : -1;
                    if (bi >= 0 && (size_t)bi < nborders && borders)
                        for (int i = 0; i < NS_BD_COUNT; i++) {
                            xfst.border[i] = borders[bi].side[i];
                            if (xfst.border[i].style == 255) xfst.border[i].style = 0;
                        }
                    if (nid) {
                        int id = atoi(nid);
                        const char *code = NULL;
                        for (size_t i = 0; i < nfmts; i++) if (fmt_ids[i] == id) code = fmt_codes[i];
                        if (!code) code = ns_numfmt_builtin(id);
                        if (!code) code = "General";
                        xfst.numfmt = ns_numfmt_intern(r->b, code);
                    }
                    if (x.empty) {
                        uint32_t sid = ns_style_intern(r->b, &xfst);
                        NS_PUSH(r->xf_style, r->nxf, r->xf_cap, sid);
                        in_xf = false;
                    }
                } else if (sect == XFS && in_xf && ns_xml_is(&x, "alignment")) {
                    const char *h = ns_xml_attr(&x, "horizontal"), *v = ns_xml_attr(&x, "vertical");
                    static const char *const hn[] = {"general", "left", "center", "right", "fill", "justify", "centerContinuous", "distributed"};
                    static const char *const vn[] = {"bottom", "center", "top", "justify", "distributed"};
                    if (h) for (int i = 0; i < 8; i++) if (!strcmp(h, hn[i])) xfst.halign = (uint8_t)i;
                    if (v) for (int i = 0; i < 5; i++) if (!strcmp(v, vn[i])) xfst.valign = (uint8_t)i;
                    const char *w = ns_xml_attr(&x, "wrapText"), *sh = ns_xml_attr(&x, "shrinkToFit");
                    const char *ind = ns_xml_attr(&x, "indent"), *rot = ns_xml_attr(&x, "textRotation");
                    xfst.wrap = w && strcmp(w, "0") && strcmp(w, "false");
                    xfst.shrink = sh && strcmp(sh, "0") && strcmp(sh, "false");
                    if (ind) xfst.indent = (uint8_t)atoi(ind);
                    if (rot) {
                        int rv = atoi(rot);
                        xfst.rotation = (int16_t)(rv == 255 ? 255 : (rv > 90 ? 90 - rv : rv));
                    }
                } else if (sect == XFS && in_xf && ns_xml_is(&x, "protection")) {
                    const char *l = ns_xml_attr(&x, "locked"), *hd = ns_xml_attr(&x, "hidden");
                    if (l) xfst.locked = strcmp(l, "0") && strcmp(l, "false");
                    if (hd) xfst.hidden = strcmp(hd, "0") && strcmp(hd, "false");
                }
            } else if (t == NX_END) {
                if (ns_xml_is(&x, "fonts") || ns_xml_is(&x, "fills") || ns_xml_is(&x, "borders") || ns_xml_is(&x, "cellXfs") ||
                    ns_xml_is(&x, "dxfs") || ns_xml_is(&x, "cellStyleXfs")) sect = NONE;
                else if (sect == FONTS && ns_xml_is(&x, "font")) NS_PUSH(fonts, nfonts, cfonts, font);
                else if (sect == FILLS && ns_xml_is(&x, "fill")) NS_PUSH(fills, nfills, cfills, fill);
                else if (sect == BORDERS && ns_xml_is(&x, "border")) { NS_PUSH(borders, nborders, cborders, border); bside = -1; }
                else if (sect == BORDERS && (ns_xml_is(&x, "left") || ns_xml_is(&x, "right") || ns_xml_is(&x, "top") || ns_xml_is(&x, "bottom") || ns_xml_is(&x, "diagonal") || ns_xml_is(&x, "start") || ns_xml_is(&x, "end"))) bside = -1;
                else if (sect == XFS && ns_xml_is(&x, "xf") && in_xf) {
                    uint32_t sid = ns_style_intern(r->b, &xfst);
                    NS_PUSH(r->xf_style, r->nxf, r->xf_cap, sid);
                    in_xf = false;
                } else if (sect == DXFS && ns_xml_is(&x, "dxf") && dxf) { nj_push(r->dxfs, dxf); dxf = NULL; }
                else if (sect == DXFS && (ns_xml_is(&x, "font") || ns_xml_is(&x, "fill") || ns_xml_is(&x, "border"))) dxf_part = 0;
            }
        }
        nj_free(dxf);
        ns_xml_free(&x);
    }
    free(fonts);
    free(fills);
    free(borders);
    free(fmt_ids);
    for (size_t i = 0; i < nfmts; i++) free(fmt_codes[i]);
    free(fmt_codes);
}

static uint32_t xf_style(Rd *r, const char *s)
{
    if (!s) return 0;
    size_t i = (size_t)atoi(s);
    return i < r->nxf ? r->xf_style[i] : 0;
}

/* ---- cells ---- */

typedef struct {
    int      si;
    char    *text;
    uint32_t row, col;
} Shared;

static bool parse_a1(const char *ref, uint32_t *row, uint32_t *col)
{
    return ref && ns_parse_cell_ref(ref, strlen(ref), row, col);
}

static void set_formula(Rd *r, NsSheet *s, uint32_t row, uint32_t col, const char *text)
{
    char err[200];
    if (!ns_set_formula(r->b, s, row, col, text, strlen(text), err, sizeof err)) {
        /* Keep unparseable formulas visible instead of losing them. */
        NsArena a = {0};
        NsBuf t = {0};
        nsb_putc(&t, '=');
        nsb_puts(&t, text);
        ns_set_value(r->b, s, row, col, nv_str(&a, t.data, t.len));
        nsb_free(&t);
        ns_arena_free(&a);
    }
}

static double col_px(double width_chars) { return floor(((256.0 * width_chars + 18.0) / 256.0) * 7.0); }

static NsJson *cfvo_json(NsXml *x)
{
    NsJson *o = nj_obj();
    const char *t = ns_xml_attr(x, "type"), *v = ns_xml_attr(x, "val");
    nj_set(o, "type", nj_str(t ? t : "min"));
    if (v) nj_set(o, "val", nj_str(v));
    return o;
}

static void read_sheet(Rd *r, NsSheet *s, const char *path)
{
    /* Relationships first: read_part reuses r->part. */
    Rels rels;
    read_rels(r, path, &rels);
    if (!read_part(r, path)) { rd_fail_part(r, "missing worksheet", path); rels_free(&rels); return; }
    NsBuf xml = r->part;
    memset(&r->part, 0, sizeof r->part);
    NsXml x;
    ns_xml_init(&x, xml.data, xml.len);
    NsXmlTok t;
    Shared *shared = NULL;
    size_t nshared = 0, cshared = 0;
    NsRect *arrays = NULL; /* array-formula result ranges; their cached cells are not constants */
    size_t narrays = 0, carrays = 0;
    uint32_t row = 0, col = 0, next_row = 0, next_col = 0;
    const char *ctype = NULL;
    char ctype_buf[16];
    uint32_t cstyle = 0;
    bool in_c = false;
    NsBuf vbuf = {0}, fbuf = {0};
    bool have_v = false, have_f = false, in_is = false;
    char ftype[16] = "", fref[64] = "";
    int fsi = -1;
    NsJson *view = nj_obj();
    NsJson *cf_block = NULL;
    NsJson *cf_rule = NULL;
    NsJson *dv = NULL;
    NsJson *filter = NULL, *fcol = NULL;
    NsJson *print = nj_obj();
    bool fit_to_page = false;
    while ((t = ns_xml_next(&x)) != NX_EOF && t != NX_ERROR) {
        if (t == NX_START) {
            if (in_c) {
                if (ns_xml_is(&x, "v")) { nsb_clear(&vbuf); ns_xml_text_until_end(&x, &vbuf); have_v = true; }
                else if (ns_xml_is(&x, "f")) {
                    const char *ft = ns_xml_attr(&x, "t"), *fr = ns_xml_attr(&x, "ref"), *si = ns_xml_attr(&x, "si");
                    snprintf(ftype, sizeof ftype, "%s", ft ? ft : "");
                    snprintf(fref, sizeof fref, "%s", fr ? fr : "");
                    fsi = si ? atoi(si) : -1;
                    nsb_clear(&fbuf);
                    ns_xml_text_until_end(&x, &fbuf);
                    have_f = true;
                } else if (ns_xml_is(&x, "is")) { in_is = true; nsb_clear(&vbuf); have_v = true; }
                else if (in_is && ns_xml_is(&x, "t")) ns_xml_text_until_end(&x, &vbuf);
                continue;
            }
            if (ns_xml_is(&x, "c")) {
                in_c = true;
                have_v = have_f = in_is = false;
                ftype[0] = 0;
                const char *ref = ns_xml_attr(&x, "r");
                if (!parse_a1(ref, &row, &col)) { row = next_row; col = next_col; }
                next_col = col + 1;
                const char *ty = ns_xml_attr(&x, "t");
                snprintf(ctype_buf, sizeof ctype_buf, "%s", ty ? ty : "n");
                ctype = ctype_buf;
                cstyle = xf_style(r, ns_xml_attr(&x, "s"));
                if (x.empty) goto end_cell;
            } else if (ns_xml_is(&x, "row")) {
                const char *rr = ns_xml_attr(&x, "r");
                next_row = rr ? (uint32_t)atoi(rr) - 1 : next_row;
                next_col = 0;
                NsDim *d = NULL;
                const char *ht = ns_xml_attr(&x, "ht"), *custom = ns_xml_attr(&x, "customHeight"), *hidden = ns_xml_attr(&x, "hidden");
                const char *sty = ns_xml_attr(&x, "s"), *cfmt = ns_xml_attr(&x, "customFormat"), *ol = ns_xml_attr(&x, "outlineLevel");
                const char *coll = ns_xml_attr(&x, "collapsed");
                if ((ht && custom && strcmp(custom, "0")) || (hidden && strcmp(hidden, "0")) || (cfmt && strcmp(cfmt, "0") && sty) || ol || coll) {
                    d = ns_row_dim(s, next_row, true);
                    if (d) {
                        if (ht && custom && strcmp(custom, "0")) d->size = (float)(strtod(ht, NULL) * 4.0 / 3.0);
                        if (hidden && strcmp(hidden, "0")) d->hidden = 1;
                        if (cfmt && strcmp(cfmt, "0") && sty) d->style = xf_style(r, sty);
                        if (ol) d->level = (uint8_t)atoi(ol);
                        if (coll && strcmp(coll, "0")) d->collapsed = 1;
                    }
                }
                row = next_row;
                next_row++;
            } else if (ns_xml_is(&x, "col")) {
                const char *mn = ns_xml_attr(&x, "min"), *mx = ns_xml_attr(&x, "max"), *w = ns_xml_attr(&x, "width");
                const char *hidden = ns_xml_attr(&x, "hidden"), *sty = ns_xml_attr(&x, "style"), *ol = ns_xml_attr(&x, "outlineLevel");
                if (mn && mx) {
                    uint32_t a = (uint32_t)atoi(mn) - 1, z = (uint32_t)atoi(mx) - 1;
                    if (z >= NS_MAX_COLS) z = NS_MAX_COLS - 1;
                    uint32_t st = sty ? xf_style(r, sty) : 0;
                    /* Wide ranges of default styling are common; only materialise
                     * columns with real settings. */
                    bool meaningful = (w != NULL) || (hidden && strcmp(hidden, "0")) || st || ol;
                    for (uint32_t c = a; meaningful && c <= z && z - a < 16384; c++) {
                        NsDim *d = ns_col_dim(s, c, true);
                        if (!d) break;
                        if (w) d->size = (float)col_px(strtod(w, NULL));
                        if (hidden && strcmp(hidden, "0")) d->hidden = 1;
                        if (st) d->style = st;
                        if (ol) d->level = (uint8_t)atoi(ol);
                    }
                }
            } else if (ns_xml_is(&x, "sheetFormatPr")) {
                const char *h = ns_xml_attr(&x, "defaultRowHeight"), *w = ns_xml_attr(&x, "defaultColWidth");
                if (h) s->def_row_h = (float)(strtod(h, NULL) * 4.0 / 3.0);
                if (w) s->def_col_w = (float)col_px(strtod(w, NULL));
            } else if (ns_xml_is(&x, "sheetView")) {
                const char *g = ns_xml_attr(&x, "showGridLines"), *z = ns_xml_attr(&x, "zoomScale");
                const char *h = ns_xml_attr(&x, "showRowColHeaders"), *f = ns_xml_attr(&x, "showFormulas"), *rtl = ns_xml_attr(&x, "rightToLeft");
                const char *zero = ns_xml_attr(&x, "showZeros"), *vw = ns_xml_attr(&x, "view");
                if (g) nj_set(view, "gridlines", nj_bool(strcmp(g, "0") != 0));
                if (h) nj_set(view, "headings", nj_bool(strcmp(h, "0") != 0));
                if (f) nj_set(view, "showFormulas", nj_bool(strcmp(f, "0") != 0));
                if (rtl) nj_set(view, "rtl", nj_bool(strcmp(rtl, "0") != 0));
                if (zero) nj_set(view, "showZeros", nj_bool(strcmp(zero, "0") != 0));
                if (z) nj_set(view, "zoom", nj_num(atoi(z)));
                if (vw) nj_set(view, "mode", nj_str(!strcmp(vw, "pageBreakPreview") ? "pageBreak" : (!strcmp(vw, "pageLayout") ? "pageLayout" : "normal")));
            } else if (ns_xml_is(&x, "pane")) {
                const char *st = ns_xml_attr(&x, "state"), *xs = ns_xml_attr(&x, "xSplit"), *ys = ns_xml_attr(&x, "ySplit");
                if (st && (!strcmp(st, "frozen") || !strcmp(st, "frozenSplit"))) {
                    NsJson *fz = nj_obj();
                    nj_set(fz, "rows", nj_num(ys ? atoi(ys) : 0));
                    nj_set(fz, "cols", nj_num(xs ? atoi(xs) : 0));
                    nj_set(view, "freeze", fz);
                }
            } else if (ns_xml_is(&x, "selection")) {
                const char *ac = ns_xml_attr(&x, "activeCell");
                if (ac) nj_set(view, "active", nj_str(ac));
            } else if (ns_xml_is(&x, "tabColor")) {
                uint32_t c = read_color(r, &x);
                if (c != NS_NOCOLOR) style_patch_color(view, "tabColor", c);
            } else if (ns_xml_is(&x, "outlinePr")) {
                const char *sb = ns_xml_attr(&x, "summaryBelow"), *sr = ns_xml_attr(&x, "summaryRight");
                NsJson *o = nj_ensure_obj(s->meta, "outline");
                if (sb) nj_set(o, "summaryBelow", nj_bool(strcmp(sb, "0") != 0));
                if (sr) nj_set(o, "summaryRight", nj_bool(strcmp(sr, "0") != 0));
            } else if (ns_xml_is(&x, "pageSetUpPr")) {
                const char *f = ns_xml_attr(&x, "fitToPage");
                fit_to_page = f && strcmp(f, "0") != 0;
            } else if (ns_xml_is(&x, "mergeCell")) {
                const char *ref = ns_xml_attr(&x, "ref");
                NsArea a;
                if (ref && ns_parse_area(r->b, s, ref, strlen(ref), &a)) {
                    char err[80];
                    ns_merge_add(s, (NsRect){a.r1, a.c1, a.r2, a.c2}, err, sizeof err);
                }
            } else if (ns_xml_is(&x, "hyperlink")) {
                const char *ref = ns_xml_attr(&x, "ref"), *rid = ns_xml_attr(&x, "r:id"), *loc = ns_xml_attr(&x, "location");
                const char *tip = ns_xml_attr(&x, "tooltip");
                if (!rid) rid = ns_xml_attr(&x, "id");
                if (ref) {
                    NsJson *l = nj_obj();
                    nj_set(l, "ref", nj_str(ref));
                    const Rel *rel = rel_by_id(&rels, rid);
                    if (rel && rel->external) nj_set(l, "url", nj_str(rel->target));
                    if (loc) nj_set(l, "location", nj_str(loc));
                    if (tip) nj_set(l, "tip", nj_str(tip));
                    nj_push(nj_ensure_arr(s->meta, "links"), l);
                }
            } else if (ns_xml_is(&x, "conditionalFormatting")) {
                const char *sq = ns_xml_attr(&x, "sqref");
                cf_block = nj_obj();
                nj_set(cf_block, "sqref", nj_str(sq ? sq : ""));
            } else if (cf_block && ns_xml_is(&x, "cfRule")) {
                cf_rule = nj_obj();
                nj_set(cf_rule, "sqref", nj_str(nj_get_str(cf_block, "sqref", "")));
                static const char *const keys[] = {"type", "operator", "text", "timePeriod"};
                for (size_t k = 0; k < NS_COUNT(keys); k++) {
                    const char *v = ns_xml_attr(&x, keys[k]);
                    if (v) nj_set(cf_rule, keys[k], nj_str(v));
                }
                const char *v;
                if ((v = ns_xml_attr(&x, "priority"))) nj_set(cf_rule, "priority", nj_num(atoi(v)));
                if ((v = ns_xml_attr(&x, "rank"))) nj_set(cf_rule, "rank", nj_num(atoi(v)));
                if ((v = ns_xml_attr(&x, "percent"))) nj_set(cf_rule, "percent", nj_bool(strcmp(v, "0") != 0));
                if ((v = ns_xml_attr(&x, "bottom"))) nj_set(cf_rule, "bottom", nj_bool(strcmp(v, "0") != 0));
                if ((v = ns_xml_attr(&x, "aboveAverage"))) nj_set(cf_rule, "above", nj_bool(strcmp(v, "0") != 0));
                if ((v = ns_xml_attr(&x, "equalAverage"))) nj_set(cf_rule, "equal", nj_bool(strcmp(v, "0") != 0));
                if ((v = ns_xml_attr(&x, "stopIfTrue"))) nj_set(cf_rule, "stopIfTrue", nj_bool(strcmp(v, "0") != 0));
                if ((v = ns_xml_attr(&x, "dxfId"))) {
                    NsJson *d = nj_at(r->dxfs, (size_t)atoi(v));
                    if (d) nj_set(cf_rule, "style", nj_clone(d));
                }
            } else if (cf_rule && ns_xml_is(&x, "formula")) {
                NsBuf f = {0};
                ns_xml_text_until_end(&x, &f);
                const char *key = nj_get(cf_rule, "formula1") ? "formula2" : "formula1";
                nj_set(cf_rule, key, nj_str(nsb_cstr(&f)));
                nsb_free(&f);
            } else if (cf_rule && ns_xml_is(&x, "cfvo")) {
                nj_push(nj_ensure_arr(cf_rule, "cfvo"), cfvo_json(&x));
            } else if (cf_rule && ns_xml_is(&x, "color")) {
                uint32_t c = read_color(r, &x);
                char buf[16];
                snprintf(buf, sizeof buf, "#%06X", c == NS_NOCOLOR ? 0 : c);
                nj_push(nj_ensure_arr(cf_rule, "colors"), nj_str(buf));
            } else if (cf_rule && ns_xml_is(&x, "iconSet")) {
                const char *is = ns_xml_attr(&x, "iconSet"), *rev = ns_xml_attr(&x, "reverse"), *sv = ns_xml_attr(&x, "showValue");
                nj_set(cf_rule, "iconSet", nj_str(is ? is : "3TrafficLights1"));
                if (rev) nj_set(cf_rule, "reverse", nj_bool(strcmp(rev, "0") != 0));
                if (sv) nj_set(cf_rule, "showValue", nj_bool(strcmp(sv, "0") != 0));
            } else if (ns_xml_is(&x, "dataValidation")) {
                dv = nj_obj();
                static const char *const keys[] = {"type", "operator", "errorStyle", "errorTitle", "error", "promptTitle", "prompt", "sqref"};
                for (size_t k = 0; k < NS_COUNT(keys); k++) {
                    const char *v = ns_xml_attr(&x, keys[k]);
                    if (v) nj_set(dv, keys[k], nj_str(v));
                }
                const char *ab = ns_xml_attr(&x, "allowBlank"), *sd = ns_xml_attr(&x, "showDropDown");
                const char *se = ns_xml_attr(&x, "showErrorMessage"), *si = ns_xml_attr(&x, "showInputMessage");
                nj_set(dv, "allowBlank", nj_bool(ab && strcmp(ab, "0")));
                /* The attribute is inverted in the file format: 1 hides the list. */
                nj_set(dv, "showDropdown", nj_bool(!(sd && strcmp(sd, "0"))));
                nj_set(dv, "showError", nj_bool(se && strcmp(se, "0")));
                nj_set(dv, "showPrompt", nj_bool(si && strcmp(si, "0")));
                if (!nj_get(dv, "type")) nj_set(dv, "type", nj_str("any"));
            } else if (dv && (ns_xml_is(&x, "formula1") || ns_xml_is(&x, "formula2"))) {
                char key[16];
                snprintf(key, sizeof key, "%.*s", (int)NS_MIN(x.name_len, 15), x.name);
                const char *k = strstr(key, "formula1") ? "formula1" : "formula2";
                NsBuf f = {0};
                ns_xml_text_until_end(&x, &f);
                nj_set(dv, k, nj_str(nsb_cstr(&f)));
                nsb_free(&f);
            } else if (ns_xml_is(&x, "autoFilter")) {
                filter = nj_obj();
                const char *ref = ns_xml_attr(&x, "ref");
                nj_set(filter, "ref", nj_str(ref ? ref : ""));
                nj_set(filter, "columns", nj_arr());
            } else if (filter && ns_xml_is(&x, "filterColumn")) {
                fcol = nj_obj();
                const char *id = ns_xml_attr(&x, "colId");
                nj_set(fcol, "col", nj_num(id ? atoi(id) : 0));
            } else if (fcol && ns_xml_is(&x, "filters")) {
                const char *bl = ns_xml_attr(&x, "blank");
                nj_set(fcol, "values", nj_arr());
                nj_set(fcol, "blanks", nj_bool(bl && strcmp(bl, "0")));
            } else if (fcol && ns_xml_is(&x, "filter")) {
                const char *v = ns_xml_attr(&x, "val");
                if (v) nj_push(nj_ensure_arr(fcol, "values"), nj_str(v));
            } else if (fcol && ns_xml_is(&x, "customFilters")) {
                const char *a = ns_xml_attr(&x, "and");
                nj_set(fcol, "and", nj_bool(a && strcmp(a, "0")));
            } else if (fcol && ns_xml_is(&x, "customFilter")) {
                NsJson *cf = nj_obj();
                const char *op = ns_xml_attr(&x, "operator"), *v = ns_xml_attr(&x, "val");
                nj_set(cf, "op", nj_str(op ? op : "equal"));
                nj_set(cf, "val", nj_str(v ? v : ""));
                nj_push(nj_ensure_arr(fcol, "custom"), cf);
            } else if (fcol && ns_xml_is(&x, "top10")) {
                NsJson *tp = nj_obj();
                const char *v = ns_xml_attr(&x, "val"), *top = ns_xml_attr(&x, "top"), *pc = ns_xml_attr(&x, "percent");
                nj_set(tp, "n", nj_num(v ? strtod(v, NULL) : 10));
                nj_set(tp, "bottom", nj_bool(top && !strcmp(top, "0")));
                nj_set(tp, "percent", nj_bool(pc && strcmp(pc, "0")));
                nj_set(fcol, "top", tp);
            } else if (ns_xml_is(&x, "printOptions")) {
                const char *g = ns_xml_attr(&x, "gridLines"), *h = ns_xml_attr(&x, "headings");
                const char *hc = ns_xml_attr(&x, "horizontalCentered"), *vc = ns_xml_attr(&x, "verticalCentered");
                nj_set(print, "gridlines", nj_bool(g && strcmp(g, "0")));
                nj_set(print, "headings", nj_bool(h && strcmp(h, "0")));
                nj_set(print, "centerH", nj_bool(hc && strcmp(hc, "0")));
                nj_set(print, "centerV", nj_bool(vc && strcmp(vc, "0")));
            } else if (ns_xml_is(&x, "pageMargins")) {
                NsJson *m = nj_obj();
                static const char *const keys[] = {"left", "right", "top", "bottom", "header", "footer"};
                for (size_t k = 0; k < NS_COUNT(keys); k++) {
                    const char *v = ns_xml_attr(&x, keys[k]);
                    if (v) nj_set(m, keys[k], nj_num(strtod(v, NULL)));
                }
                nj_set(print, "margins", m);
            } else if (ns_xml_is(&x, "pageSetup")) {
                const char *o = ns_xml_attr(&x, "orientation"), *ps = ns_xml_attr(&x, "paperSize"), *sc = ns_xml_attr(&x, "scale");
                const char *fw = ns_xml_attr(&x, "fitToWidth"), *fh = ns_xml_attr(&x, "fitToHeight");
                if (o) nj_set(print, "orientation", nj_str(o));
                if (ps) nj_set(print, "paper", nj_num(atoi(ps)));
                if (sc) nj_set(print, "scale", nj_num(atoi(sc)));
                if (fit_to_page) {
                    nj_set(print, "fitWidth", nj_num(fw ? atoi(fw) : 1));
                    nj_set(print, "fitHeight", nj_num(fh ? atoi(fh) : 1));
                }
            } else if (ns_xml_is(&x, "oddHeader") || ns_xml_is(&x, "oddFooter")) {
                bool header = ns_xml_is(&x, "oddHeader");
                NsBuf f = {0};
                ns_xml_text_until_end(&x, &f);
                nj_set(print, header ? "header" : "footer", nj_str(nsb_cstr(&f)));
                nsb_free(&f);
            } else if (ns_xml_is(&x, "brk")) {
                const char *id = ns_xml_attr(&x, "id");
                if (id) {
                    /* Which list depends on the enclosing element; rowBreaks
                     * come first in the schema order. */
                    NsJson *br = nj_ensure_obj(print, "breaks");
                    nj_push(nj_ensure_arr(br, nj_get(br, "inCols") ? "cols" : "rows"), nj_num(atoi(id)));
                }
            } else if (ns_xml_is(&x, "colBreaks")) {
                nj_set(nj_ensure_obj(print, "breaks"), "inCols", nj_bool(true));
            } else if (ns_xml_is(&x, "sheetProtection")) {
                NsJson *p = nj_obj();
                const char *sh = ns_xml_attr(&x, "sheet");
                nj_set(p, "enabled", nj_bool(sh && strcmp(sh, "0")));
                static const char *const keys[] = {"algorithmName", "hashValue", "saltValue", "spinCount", "password"};
                for (size_t k = 0; k < NS_COUNT(keys); k++) {
                    const char *v = ns_xml_attr(&x, keys[k]);
                    if (v) nj_set(p, keys[k], nj_str(v));
                }
                static const char *const opts[] = {"formatCells", "formatColumns", "formatRows", "insertColumns", "insertRows",
                                                   "insertHyperlinks", "deleteColumns", "deleteRows", "selectLockedCells",
                                                   "sort", "autoFilter", "pivotTables", "selectUnlockedCells", "objects"};
                NsJson *o = nj_obj();
                for (size_t k = 0; k < NS_COUNT(opts); k++) {
                    const char *v = ns_xml_attr(&x, opts[k]);
                    if (v) nj_set(o, opts[k], nj_bool(strcmp(v, "0") != 0));
                }
                nj_set(p, "options", o);
                nj_set(s->meta, "protection", p);
            } else if (ns_xml_is(&x, "tablePart")) {
                const char *rid = ns_xml_attr(&x, "r:id");
                if (!rid) rid = ns_xml_attr(&x, "id");
                const Rel *rel = rel_by_id(&rels, rid);
                if (rel && read_part(r, rel->target)) {
                    NsXml tx;
                    ns_xml_init(&tx, r->part.data, r->part.len);
                    NsXmlTok tt;
                    NsJson *tab = NULL;
                    while ((tt = ns_xml_next(&tx)) != NX_EOF && tt != NX_ERROR) {
                        if (tt != NX_START) continue;
                        if (ns_xml_is(&tx, "table")) {
                            tab = nj_obj();
                            const char *nm = ns_xml_attr(&tx, "displayName"), *ref = ns_xml_attr(&tx, "ref");
                            const char *hr = ns_xml_attr(&tx, "headerRowCount"), *tr = ns_xml_attr(&tx, "totalsRowCount");
                            if (!nm) nm = ns_xml_attr(&tx, "name");
                            nj_set(tab, "name", nj_str(nm ? nm : "Table"));
                            nj_set(tab, "ref", nj_str(ref ? ref : "A1"));
                            nj_set(tab, "header", nj_bool(!hr || strcmp(hr, "0")));
                            nj_set(tab, "totals", nj_bool(tr && strcmp(tr, "0")));
                            nj_set(tab, "columns", nj_arr());
                        } else if (tab && ns_xml_is(&tx, "tableColumn")) {
                            NsJson *c = nj_obj();
                            const char *nm = ns_xml_attr(&tx, "name"), *fn = ns_xml_attr(&tx, "totalsRowFunction");
                            const char *lbl = ns_xml_attr(&tx, "totalsRowLabel");
                            nj_set(c, "name", nj_str(nm ? nm : ""));
                            if (fn) nj_set(c, "totalsFn", nj_str(fn));
                            if (lbl) nj_set(c, "totalsLabel", nj_str(lbl));
                            nj_push(nj_get(tab, "columns"), c);
                        } else if (tab && ns_xml_is(&tx, "tableStyleInfo")) {
                            const char *nm = ns_xml_attr(&tx, "name");
                            nj_set(tab, "style", nj_str(nm ? nm : "TableStyleMedium2"));
                            const char *v;
                            if ((v = ns_xml_attr(&tx, "showRowStripes"))) nj_set(tab, "bandedRows", nj_bool(strcmp(v, "0") != 0));
                            if ((v = ns_xml_attr(&tx, "showColumnStripes"))) nj_set(tab, "bandedCols", nj_bool(strcmp(v, "0") != 0));
                            if ((v = ns_xml_attr(&tx, "showFirstColumn"))) nj_set(tab, "firstCol", nj_bool(strcmp(v, "0") != 0));
                            if ((v = ns_xml_attr(&tx, "showLastColumn"))) nj_set(tab, "lastCol", nj_bool(strcmp(v, "0") != 0));
                        } else if (tab && ns_xml_is(&tx, "autoFilter")) {
                            nj_set(tab, "filterButton", nj_bool(true));
                        }
                    }
                    if (tab) nj_push(nj_ensure_arr(s->meta, "tables"), tab);
                    ns_xml_free(&tx);
                }
            }
        } else if (t == NX_END) {
            if (in_c && ns_xml_is(&x, "is")) { in_is = false; continue; }
            if (in_c && ns_xml_is(&x, "c")) {
            end_cell:
                in_c = false;
                NsCell *cell = NULL;
                if (have_f && (ftype[0] == 0 || !strcmp(ftype, "array") || !strcmp(ftype, "shared"))) {
                    const char *text = nsb_cstr(&fbuf);
                    if (!strcmp(ftype, "shared")) {
                        if (fbuf.len && fsi >= 0) {
                            Shared sh = {fsi, ns_strdup(text), row, col};
                            NS_PUSH(shared, nshared, cshared, sh);
                            set_formula(r, s, row, col, text);
                        } else if (fsi >= 0) {
                            for (size_t k = 0; k < nshared; k++) {
                                if (shared[k].si != fsi) continue;
                                char *shifted = ns_formula_shift_text(r->b, s, shared[k].row, shared[k].col, shared[k].text,
                                                                      (int64_t)row - shared[k].row, (int64_t)col - shared[k].col);
                                set_formula(r, s, row, col, shifted);
                                free(shifted);
                                break;
                            }
                        }
                    } else if (fbuf.len) {
                        set_formula(r, s, row, col, text);
                        NsArea area;
                        if (!strcmp(ftype, "array") && fref[0] && ns_parse_area(r->b, s, fref, strlen(fref), &area) &&
                            (area.r2 > area.r1 || area.c2 > area.c1)) {
                            NsRect ar = {area.r1, area.c1, area.r2, area.c2};
                            NS_PUSH(arrays, narrays, carrays, ar);
                        }
                    }
                } else if (have_v) {
                    bool inside = false;
                    for (size_t k = 0; k < narrays && !inside; k++)
                        inside = row >= arrays[k].r1 && row <= arrays[k].r2 && col >= arrays[k].c1 && col <= arrays[k].c2;
                    if (inside) have_v = false;
                }
                if (have_v && !have_f) {
                    const char *v = nsb_cstr(&vbuf);
                    NsArena a = {0};
                    if (!strcmp(ctype, "s")) {
                        size_t idx = (size_t)atol(v);
                        if (idx < r->nsst) ns_set_value(r->b, s, row, col, nv_cstr(&a, r->sst[idx]));
                    } else if (!strcmp(ctype, "inlineStr") || !strcmp(ctype, "str")) {
                        ns_set_value(r->b, s, row, col, nv_str(&a, v, vbuf.len));
                    } else if (!strcmp(ctype, "b")) {
                        ns_set_value(r->b, s, row, col, nv_bool(strcmp(v, "0") != 0));
                    } else if (!strcmp(ctype, "e")) {
                        NsErr e;
                        ns_set_value(r->b, s, row, col, ns_err_parse(v, vbuf.len, &e) ? nv_err(e) : nv_err(NE_VALUE));
                    } else if (!strcmp(ctype, "d")) {
                        double d;
                        if (ns_parse_number_text(v, vbuf.len, &d, NULL)) ns_set_value(r->b, s, row, col, nv_num(d));
                    } else if (vbuf.len) {
                        char *end;
                        double d = strtod(v, &end);
                        if (end != v) ns_set_value(r->b, s, row, col, nv_num(d));
                    }
                    ns_arena_free(&a);
                }
                if (cstyle) {
                    cell = ns_cell_touch(s, row, col);
                    if (cell) cell->style = cstyle;
                }
                continue;
            }
            if (ns_xml_is(&x, "cfRule") && cf_rule) {
                nj_push(nj_ensure_arr(s->meta, "cf"), cf_rule);
                cf_rule = NULL;
            } else if (ns_xml_is(&x, "conditionalFormatting")) {
                nj_free(cf_block);
                cf_block = NULL;
            } else if (ns_xml_is(&x, "dataValidation") && dv) {
                nj_push(nj_ensure_arr(s->meta, "validations"), dv);
                dv = NULL;
            } else if (ns_xml_is(&x, "filterColumn") && fcol) {
                nj_push(nj_get(filter, "columns"), fcol);
                fcol = NULL;
            } else if (ns_xml_is(&x, "autoFilter") && filter) {
                nj_set(s->meta, "filter", filter);
                filter = NULL;
            } else if (ns_xml_is(&x, "legacyDrawing")) {
            }
        }
    }
    ns_xml_free(&x);
    nj_free(cf_rule);
    nj_free(cf_block);
    nj_free(dv);
    nj_free(fcol);
    nj_free(filter);
    NsJson *br = nj_get(print, "breaks");
    if (br) nj_remove_key(br, "inCols");
    if (print->count) nj_set(s->meta, "print", print);
    else nj_free(print);
    if (view->count) nj_set(s->meta, "view", view);
    else nj_free(view);
    for (size_t k = 0; k < nshared; k++) free(shared[k].text);
    free(shared);
    free(arrays);
    nsb_free(&vbuf);
    nsb_free(&fbuf);
    nsb_free(&xml);

    /* Notes (legacy comments). */
    const Rel *cm = rel_by_type(&rels, "/comments");
    if (cm && read_part(r, cm->target)) {
        NsXml cx;
        ns_xml_init(&cx, r->part.data, r->part.len);
        NsXmlTok ct;
        char **authors = NULL;
        size_t nauth = 0, cauth = 0;
        NsJson *note = NULL;
        NsBuf text = {0};
        bool in_t = false;
        while ((ct = ns_xml_next(&cx)) != NX_EOF && ct != NX_ERROR) {
            if (ct == NX_START) {
                if (ns_xml_is(&cx, "author")) {
                    NsBuf a = {0};
                    ns_xml_text_until_end(&cx, &a);
                    char *an = a.data ? nsb_detach(&a) : ns_strdup("");
                    NS_PUSH(authors, nauth, cauth, an);
                } else if (ns_xml_is(&cx, "comment")) {
                    note = nj_obj();
                    const char *ref = ns_xml_attr(&cx, "ref"), *aid = ns_xml_attr(&cx, "authorId");
                    nj_set(note, "ref", nj_str(ref ? ref : "A1"));
                    int ai_s = aid ? atoi(aid) : 0;
                    if (ai_s >= 0 && (size_t)ai_s < nauth && authors) nj_set(note, "author", nj_str(authors[ai_s]));
                    nsb_clear(&text);
                } else if (note && ns_xml_is(&cx, "t")) {
                    in_t = true;
                } else if (note && ns_xml_is(&cx, "rPh")) {
                    ns_xml_skip(&cx);
                }
            } else if (ct == NX_END) {
                if (ns_xml_is(&cx, "t")) in_t = false;
                else if (ns_xml_is(&cx, "comment") && note) {
                    nj_set(note, "text", nj_str(nsb_cstr(&text)));
                    nj_push(nj_ensure_arr(s->meta, "notes"), note);
                    note = NULL;
                }
            } else if (ct == NX_TEXT && in_t && note) {
                nsb_put(&text, cx.text.data, cx.text.len);
            }
        }
        nj_free(note);
        nsb_free(&text);
        for (size_t i = 0; i < nauth; i++) free(authors[i]);
        free(authors);
        ns_xml_free(&cx);
    }
    rels_free(&rels);
}

/* ---- workbook ---- */

static void read_core_props(Rd *r)
{
    if (!read_part(r, "docProps/core.xml")) return;
    NsXml x;
    ns_xml_init(&x, r->part.data, r->part.len);
    NsXmlTok t;
    NsJson *props = nj_ensure_obj(r->b->meta, "props");
    static const struct { const char *tag, *key; } map[] = {
        {"title", "title"}, {"subject", "subject"}, {"creator", "author"}, {"keywords", "keywords"},
        {"description", "description"}, {"created", "created"}, {"modified", "modified"}, {"category", "category"}};
    while ((t = ns_xml_next(&x)) != NX_EOF && t != NX_ERROR) {
        if (t != NX_START) continue;
        for (size_t i = 0; i < NS_COUNT(map); i++) {
            if (ns_xml_is(&x, map[i].tag)) {
                NsBuf v = {0};
                ns_xml_text_until_end(&x, &v);
                if (v.len) nj_set(props, map[i].key, nj_str(nsb_cstr(&v)));
                nsb_free(&v);
                break;
            }
        }
    }
    ns_xml_free(&x);
}

/* Native extension part: JSON metadata that the standard parts cannot
 * carry (drawing objects, pivots, queries, scripts and the like). */
static void read_native_part(Rd *r)
{
    if (!read_part(r, "xl/nativesheet.json")) return;
    NsJson *j = nj_parse(r->part.data, r->part.len, NULL, 0);
    if (!j) return;
    NsJson *book = nj_get(j, "book");
    if (book && book->type == NJ_OBJ)
        for (size_t i = 0; i < book->count; i++) nj_set(r->b->meta, book->keys[i], nj_clone(book->items[i]));
    NsJson *sheets = nj_get(j, "sheets");
    for (size_t i = 0; sheets && i < sheets->count; i++) {
        NsJson *sj = sheets->items[i];
        const char *name = nj_get_str(sj, "name", "");
        NsSheet *s = ns_book_sheet_by_name(r->b, name, strlen(name));
        NsJson *meta = nj_get(sj, "meta");
        if (!s || !meta || meta->type != NJ_OBJ) continue;
        for (size_t k = 0; k < meta->count; k++) nj_set(s->meta, meta->keys[k], nj_clone(meta->items[k]));
        const char *kind = nj_get_str(sj, "kind", NULL);
        if (kind && !strcmp(kind, "chart")) s->kind = NS_SHEET_CHART;
    }
    nj_free(j);
}

NsBook *ns_xlsx_read(const uint8_t *data, size_t len, char *err, size_t errlen)
{
    if (err && errlen) err[0] = 0;
    Rd r;
    memset(&r, 0, sizeof r);
    r.err = err;
    r.errlen = errlen;
    if (!ns_zip_open(&r.zip, data, len, err, errlen)) return NULL;
    r.b = ns_book_new_empty();
    char *wb_path = NULL;
    if (read_part(&r, "_rels/.rels")) {
        NsXml x;
        ns_xml_init(&x, r.part.data, r.part.len);
        NsXmlTok t;
        while ((t = ns_xml_next(&x)) != NX_EOF && t != NX_ERROR) {
            if (t != NX_START || !ns_xml_is(&x, "Relationship")) continue;
            const char *type = ns_xml_attr(&x, "Type"), *target = ns_xml_attr(&x, "Target");
            size_t tl = type ? strlen(type) : 0;
            if (type && target && tl >= 15 && !strcmp(type + tl - 15, "/officeDocument")) {
                free(wb_path);
                wb_path = ns_strdup(target[0] == '/' ? target + 1 : target);
            }
        }
        ns_xml_free(&x);
    }
    if (!wb_path) wb_path = ns_strdup("xl/workbook.xml");
    Rels wrels;
    read_rels(&r, wb_path, &wrels);
    const Rel *rel;
    read_theme(&r, (rel = rel_by_type(&wrels, "/theme")) ? rel->target : NULL);
    read_sst(&r, (rel = rel_by_type(&wrels, "/sharedStrings")) ? rel->target : NULL);
    read_styles(&r, (rel = rel_by_type(&wrels, "/styles")) ? rel->target : NULL);

    typedef struct { char *name; char *target; int state; } SheetRef;
    SheetRef *refs = NULL;
    size_t nrefs = 0, crefs = 0;
    typedef struct { char *name; char *text; int local; bool hidden; } DefName;
    DefName *names = NULL;
    size_t nnames = 0, cnames = 0;
    if (!read_part(&r, wb_path)) {
        snprintf(err, errlen, "this file is not a spreadsheet (no workbook part)");
        goto fail;
    }
    {
        NsXml x;
        ns_xml_init(&x, r.part.data, r.part.len);
        NsXmlTok t;
        while ((t = ns_xml_next(&x)) != NX_EOF && t != NX_ERROR) {
            if (t != NX_START) continue;
            if (ns_xml_is(&x, "sheet")) {
                const char *name = ns_xml_attr(&x, "name"), *rid = ns_xml_attr(&x, "r:id"), *state = ns_xml_attr(&x, "state");
                if (!rid) rid = ns_xml_attr(&x, "id");
                const Rel *sr = rel_by_id(&wrels, rid);
                if (!name || !sr) continue;
                SheetRef ref = {ns_strdup(name), ns_strdup(sr->target),
                                state && !strcmp(state, "hidden") ? 1 : (state && !strcmp(state, "veryHidden") ? 2 : 0)};
                if (strstr(sr->type, "/chartsheet")) ref.state |= 0x10;
                NS_PUSH(refs, nrefs, crefs, ref);
            } else if (ns_xml_is(&x, "definedName")) {
                const char *name = ns_xml_attr(&x, "name"), *local = ns_xml_attr(&x, "localSheetId"), *hid = ns_xml_attr(&x, "hidden");
                NsBuf text = {0};
                char *nm = ns_strdup(name ? name : "");
                bool hidden = hid && strcmp(hid, "0");
                int loc = local ? atoi(local) : -1;
                ns_xml_text_until_end(&x, &text);
                DefName d = {nm, text.data ? nsb_detach(&text) : ns_strdup(""), loc, hidden};
                NS_PUSH(names, nnames, cnames, d);
            } else if (ns_xml_is(&x, "calcPr")) {
                const char *mode = ns_xml_attr(&x, "calcMode"), *it = ns_xml_attr(&x, "iterate");
                const char *ic = ns_xml_attr(&x, "iterateCount"), *id = ns_xml_attr(&x, "iterateDelta");
                if (mode && !strcmp(mode, "manual")) r.b->calc_mode = NS_CALC_MANUAL;
                else if (mode && !strcmp(mode, "autoNoTable")) r.b->calc_mode = NS_CALC_AUTO_NO_TABLES;
                if (it && strcmp(it, "0")) r.b->iterative = true;
                if (ic) r.b->max_iter = atoi(ic);
                if (id) r.b->max_change = strtod(id, NULL);
            } else if (ns_xml_is(&x, "workbookProtection")) {
                NsJson *p = nj_obj();
                const char *ls = ns_xml_attr(&x, "lockStructure");
                nj_set(p, "structure", nj_bool(ls && strcmp(ls, "0")));
                static const char *const keys[] = {"workbookAlgorithmName", "workbookHashValue", "workbookSaltValue", "workbookSpinCount", "workbookPassword"};
                for (size_t k = 0; k < NS_COUNT(keys); k++) {
                    const char *v = ns_xml_attr(&x, keys[k]);
                    if (v) nj_set(p, keys[k], nj_str(v));
                }
                nj_set(r.b->meta, "protection", p);
            } else if (ns_xml_is(&x, "workbookView")) {
                const char *at = ns_xml_attr(&x, "activeTab");
                if (at) r.b->active = (uint32_t)atoi(at);
            }
        }
        ns_xml_free(&x);
    }
    if (!nrefs) { snprintf(err, errlen, "the workbook has no sheets"); goto fail; }
    for (size_t i = 0; i < nrefs; i++) {
        NsSheet *s = ns_book_add_sheet(r.b, refs[i].name, -1);
        if (strcmp(s->name, refs[i].name) != 0 && ns_sheet_name_valid(refs[i].name, NULL, 0)) {
            free(s->name);
            s->name = ns_strdup(refs[i].name);
        }
        s->visibility = (uint8_t)(refs[i].state & 3);
        if (refs[i].state & 0x10) s->kind = NS_SHEET_CHART;
    }
    for (size_t i = 0; i < nrefs; i++) {
        if (r.b->sheets[i]->kind == NS_SHEET_CHART) continue;
        read_sheet(&r, r.b->sheets[i], refs[i].target);
        if (err && err[0]) goto fail;
    }
    for (size_t i = 0; i < nnames; i++) {
        DefName *d = &names[i];
        uint32_t scope = (d->local >= 0 && (size_t)d->local < r.b->nsheets) ? r.b->sheets[d->local]->id : 0;
        if (!strcmp(d->name, "_xlnm.Print_Area") && scope) {
            NsJson *pr = nj_ensure_obj(ns_book_sheet_by_id(r.b, scope)->meta, "print");
            nj_set(pr, "area", nj_str(d->text));
            continue;
        }
        if (!strcmp(d->name, "_xlnm.Print_Titles") && scope) {
            NsJson *pr = nj_ensure_obj(ns_book_sheet_by_id(r.b, scope)->meta, "print");
            nj_set(pr, "titles", nj_str(d->text));
            continue;
        }
        if (!strncmp(d->name, "_xlnm.", 6)) continue;
        char e2[200];
        const char *nm = d->name;
        if (!strncmp(nm, "_xlfn.", 6)) nm += 6;
        if (ns_name_set(r.b, nm, scope, d->text, NULL, e2, sizeof e2)) {
            NsName *n = ns_name_find(r.b, nm, strlen(nm), scope);
            if (n) n->hidden = d->hidden;
        }
    }
    read_core_props(&r);
    read_native_part(&r);
    if (r.b->active >= r.b->nsheets) r.b->active = 0;
    ns_book_reparse_all(r.b);
    for (size_t i = 0; i < nrefs; i++) { free(refs[i].name); free(refs[i].target); }
    free(refs);
    for (size_t i = 0; i < nnames; i++) { free(names[i].name); free(names[i].text); }
    free(names);
    rels_free(&wrels);
    free(wb_path);
    for (size_t i = 0; i < r.nsst; i++) free(r.sst[i]);
    free(r.sst);
    free(r.xf_style);
    nj_free(r.dxfs);
    nsb_free(&r.part);
    ns_zip_close(&r.zip);
    return r.b;
fail:
    for (size_t i = 0; i < nrefs; i++) { free(refs[i].name); free(refs[i].target); }
    free(refs);
    for (size_t i = 0; i < nnames; i++) { free(names[i].name); free(names[i].text); }
    free(names);
    rels_free(&wrels);
    free(wb_path);
    for (size_t i = 0; i < r.nsst; i++) free(r.sst[i]);
    free(r.sst);
    free(r.xf_style);
    nj_free(r.dxfs);
    nsb_free(&r.part);
    ns_zip_close(&r.zip);
    ns_book_free(r.b);
    return NULL;
}
