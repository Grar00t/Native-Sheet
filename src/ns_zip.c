/* ZIP container: reading via the central directory, writing with DEFLATE. */
#include "ns_io.h"

static uint16_t rd16(const uint8_t *p) { return (uint16_t)(p[0] | p[1] << 8); }
static uint32_t rd32(const uint8_t *p) { return (uint32_t)p[0] | (uint32_t)p[1] << 8 | (uint32_t)p[2] << 16 | (uint32_t)p[3] << 24; }

static void fail(char *err, size_t errlen, const char *msg)
{
    if (err) snprintf(err, errlen, "%s", msg);
}

bool ns_zip_open(NsZipReader *z, const uint8_t *data, size_t len, char *err, size_t errlen)
{
    memset(z, 0, sizeof *z);
    z->data = data;
    z->len = len;
    if (len < 22) { fail(err, errlen, "not a ZIP file (too small)"); return false; }
    /* End of central directory: search backwards over the comment and verify comment length. */
    size_t eocd = SIZE_MAX;
    size_t lo = len > 22 + 65535 ? len - 22 - 65535 : 0;
    for (size_t i = len - 22 + 1; i-- > lo;) {
        if (rd32(data + i) == 0x06054b50u && i + 22 + rd16(data + i + 20) == len) { eocd = i; break; }
    }
    if (eocd == SIZE_MAX) {
        for (size_t i = len - 22 + 1; i-- > lo;) {
            if (rd32(data + i) == 0x06054b50u) { eocd = i; break; }
        }
    }
    if (eocd == SIZE_MAX) { fail(err, errlen, "not a ZIP file (no end record)"); return false; }
    size_t count = rd16(data + eocd + 10);
    size_t cd_size = rd32(data + eocd + 12), cd_off = rd32(data + eocd + 16);
    if (count == 0xFFFF || cd_off == 0xFFFFFFFFu) { fail(err, errlen, "ZIP64 archives are not supported"); return false; }
    if (count > NS_ZIP_MAX_ENTRIES) { fail(err, errlen, "too many ZIP entries"); return false; }
    if (cd_off > len || cd_size > len - cd_off) { fail(err, errlen, "corrupt ZIP central directory"); return false; }
    z->entries = ns_alloc(sizeof(NsZipEntry) * (count ? count : 1));
    size_t p = cd_off;
    for (size_t i = 0; i < count; i++) {
        if (p + 46 > cd_off + cd_size || rd32(data + p) != 0x02014b50u) { fail(err, errlen, "corrupt ZIP directory entry"); ns_zip_close(z); return false; }
        uint16_t flags = rd16(data + p + 8);
        NsZipEntry *e = &z->entries[z->n];
        e->method = rd16(data + p + 10);
        e->crc = rd32(data + p + 16);
        e->csize = rd32(data + p + 20);
        e->usize = rd32(data + p + 24);
        size_t nlen = rd16(data + p + 28), xlen = rd16(data + p + 30), clen = rd16(data + p + 32);
        e->local_offset = rd32(data + p + 42);
        if (nlen + xlen + clen > (cd_off + cd_size) - (p + 46)) { fail(err, errlen, "corrupt ZIP directory entry"); ns_zip_close(z); return false; }
        if (flags & 1) { fail(err, errlen, "encrypted ZIP entries are not supported"); ns_zip_close(z); return false; }
        e->name = ns_strndup((const char *)data + p + 46, nlen);
        z->n++;
        p += 46 + nlen + xlen + clen;
    }
    return true;
}

static NsZipEntry *find(const NsZipReader *z, const char *name)
{
    if (name[0] == '/') name++;
    for (size_t i = 0; i < z->n; i++) {
        const char *n = z->entries[i].name;
        if (n[0] == '/') n++;
        if (ns_stricmp(n, name) == 0) return &z->entries[i];
    }
    return NULL;
}

bool ns_zip_has(const NsZipReader *z, const char *name) { return find(z, name) != NULL; }

bool ns_zip_read(NsZipReader *z, const char *name, NsBuf *out, char *err, size_t errlen)
{
    NsZipEntry *e = find(z, name);
    if (!e) { if (err) snprintf(err, errlen, "missing part %s", name); return false; }
    size_t lo = e->local_offset;
    if (lo + 30 > z->len || rd32(z->data + lo) != 0x04034b50u) { fail(err, errlen, "corrupt ZIP local header"); return false; }
    size_t start = lo + 30 + rd16(z->data + lo + 26) + rd16(z->data + lo + 28);
    if (start > z->len || e->csize > z->len - start) { fail(err, errlen, "ZIP entry extends past the end of the file"); return false; }
    if (e->usize > NS_ZIP_MAX_ENTRY) { fail(err, errlen, "ZIP entry is too large"); return false; }
    size_t budget = NS_ZIP_MAX_TOTAL - z->total_out;
    size_t limit = e->usize < budget ? e->usize : budget;
    nsb_clear(out);
    if (e->method == 0) {
        if (e->csize != e->usize) { fail(err, errlen, "ZIP entry size mismatch"); return false; }
        if (e->csize > limit) { fail(err, errlen, "ZIP entry is too large"); return false; }
        nsb_put(out, z->data + start, e->csize);
    } else if (e->method == 8) {
        if (!ns_inflate(z->data + start, e->csize, out, limit, err, errlen)) return false;
    } else {
        fail(err, errlen, "unsupported ZIP compression method");
        return false;
    }
    if (out->len != e->usize) { fail(err, errlen, "ZIP entry size mismatch"); return false; }
    if (ns_crc32(out->data, out->len, 0) != e->crc) { fail(err, errlen, "ZIP entry checksum mismatch"); return false; }
    z->total_out += out->len;
    if (!out->data) nsb_reserve(out, 0);
    return true;
}

void ns_zip_close(NsZipReader *z)
{
    for (size_t i = 0; i < z->n; i++) free(z->entries[i].name);
    free(z->entries);
    memset(z, 0, sizeof *z);
}

static void w16(NsBuf *b, uint16_t v) { uint8_t t[2] = {(uint8_t)v, (uint8_t)(v >> 8)}; nsb_put(b, t, 2); }
static void w32(NsBuf *b, uint32_t v)
{
    uint8_t t[4] = {(uint8_t)v, (uint8_t)(v >> 8), (uint8_t)(v >> 16), (uint8_t)(v >> 24)};
    nsb_put(b, t, 4);
}

/* DOS date/time for 1980-01-01 00:00: archives are byte-identical for the
 * same workbook, which keeps saves reproducible. */
#define DOS_TIME 0
#define DOS_DATE 0x21

void ns_zip_add(NsZipWriter *z, const char *name, const void *data, size_t len)
{
    NsBuf comp = {0};
    ns_deflate(data, len, &comp);
    bool store = comp.len >= len;
    NsZipEntry e = {0};
    e.name = ns_strdup(name);
    e.local_offset = z->out.len;
    e.usize = len;
    e.csize = store ? len : comp.len;
    e.method = store ? 0 : 8;
    e.crc = ns_crc32(data, len, 0);
    size_t nlen = strlen(name);
    w32(&z->out, 0x04034b50u);
    w16(&z->out, 20);
    w16(&z->out, 0x0800); /* UTF-8 names */
    w16(&z->out, e.method);
    w16(&z->out, DOS_TIME);
    w16(&z->out, DOS_DATE);
    w32(&z->out, e.crc);
    w32(&z->out, (uint32_t)e.csize);
    w32(&z->out, (uint32_t)e.usize);
    w16(&z->out, (uint16_t)nlen);
    w16(&z->out, 0);
    nsb_put(&z->out, name, nlen);
    if (store) nsb_put(&z->out, data, len);
    else nsb_put(&z->out, comp.data, comp.len);
    nsb_free(&comp);
    NS_PUSH(z->entries, z->n, z->cap, e);
}

void ns_zip_finish(NsZipWriter *z, NsBuf *result)
{
    size_t cd = z->out.len;
    for (size_t i = 0; i < z->n; i++) {
        NsZipEntry *e = &z->entries[i];
        size_t nlen = strlen(e->name);
        w32(&z->out, 0x02014b50u);
        w16(&z->out, 20);
        w16(&z->out, 20);
        w16(&z->out, 0x0800);
        w16(&z->out, e->method);
        w16(&z->out, DOS_TIME);
        w16(&z->out, DOS_DATE);
        w32(&z->out, e->crc);
        w32(&z->out, (uint32_t)e->csize);
        w32(&z->out, (uint32_t)e->usize);
        w16(&z->out, (uint16_t)nlen);
        w16(&z->out, 0);
        w16(&z->out, 0);
        w16(&z->out, 0);
        w16(&z->out, 0);
        w32(&z->out, 0);
        w32(&z->out, (uint32_t)e->local_offset);
        nsb_put(&z->out, e->name, nlen);
        free(e->name);
    }
    size_t cd_size = z->out.len - cd;
    w32(&z->out, 0x06054b50u);
    w16(&z->out, 0);
    w16(&z->out, 0);
    w16(&z->out, (uint16_t)z->n);
    w16(&z->out, (uint16_t)z->n);
    w32(&z->out, (uint32_t)cd_size);
    w32(&z->out, (uint32_t)cd);
    w16(&z->out, 0);
    free(z->entries);
    *result = z->out;
    memset(z, 0, sizeof *z);
}
