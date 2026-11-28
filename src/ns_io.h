/* File formats: DEFLATE, ZIP, XML tokenizer, CSV and XLSX. */
#ifndef NS_IO_H
#define NS_IO_H

#include "ns_core.h"

/* ---- DEFLATE (RFC 1951) ---- */

uint32_t ns_crc32(const void *data, size_t n, uint32_t crc);
/* Raw DEFLATE stream to bytes. Fails when the output would exceed max_out. */
bool     ns_inflate(const uint8_t *in, size_t inlen, NsBuf *out, size_t max_out, char *err, size_t errlen);
/* LZ77 with hash chains and fixed Huffman codes. */
void     ns_deflate(const uint8_t *in, size_t len, NsBuf *out);

/* ---- ZIP ---- */

typedef struct NsZipEntry {
    char    *name;
    size_t   local_offset;
    size_t   csize, usize;
    uint16_t method;
    uint32_t crc;
} NsZipEntry;

typedef struct NsZipReader {
    const uint8_t *data;
    size_t         len;
    NsZipEntry    *entries;
    size_t         n;
    size_t         total_out; /* bytes inflated so far, for bomb limits */
} NsZipReader;

#define NS_ZIP_MAX_ENTRIES 20000
#define NS_ZIP_MAX_ENTRY   (256u << 20)
#define NS_ZIP_MAX_TOTAL   (1024u << 20)

bool ns_zip_open(NsZipReader *z, const uint8_t *data, size_t len, char *err, size_t errlen);
bool ns_zip_has(const NsZipReader *z, const char *name);
bool ns_zip_read(NsZipReader *z, const char *name, NsBuf *out, char *err, size_t errlen);
void ns_zip_close(NsZipReader *z);

typedef struct NsZipWriter {
    NsBuf       out;
    NsZipEntry *entries;
    size_t      n, cap;
} NsZipWriter;

void ns_zip_add(NsZipWriter *z, const char *name, const void *data, size_t len);
void ns_zip_finish(NsZipWriter *z, NsBuf *result); /* frees writer state */

/* ---- XML pull tokenizer ---- */

typedef enum { NX_EOF, NX_START, NX_END, NX_TEXT, NX_ERROR } NsXmlTok;

typedef struct NsXmlAttr {
    const char *name;
    size_t      name_len;
    char       *value; /* decoded, NUL terminated (owned by tokenizer) */
} NsXmlAttr;

typedef struct NsXml {
    const char *s;
    size_t      len, pos;
    const char *name; /* element name (with prefix) */
    size_t      name_len;
    bool        empty; /* <x/> also produces an NX_END */
    bool        pending_end;
    NsXmlAttr  *attrs;
    size_t      nattrs, attrs_cap;
    NsBuf       text;  /* decoded text for NX_TEXT */
    NsBuf       scratch;
    int         depth;
} NsXml;

void        ns_xml_init(NsXml *x, const char *s, size_t len);
void        ns_xml_free(NsXml *x);
NsXmlTok    ns_xml_next(NsXml *x);
bool        ns_xml_is(const NsXml *x, const char *local); /* compares the local name */
const char *ns_xml_attr(const NsXml *x, const char *name); /* local or qualified name; NULL if absent */
/* Reads concatenated text until the end of the current element. */
void        ns_xml_text_until_end(NsXml *x, NsBuf *out);
void        ns_xml_skip(NsXml *x); /* skip the current element's subtree */
void        ns_xml_escape(NsBuf *out, const char *s, size_t len, bool attr);

/* ---- CSV ---- */

char  ns_csv_detect(const char *text, size_t len);
/* Imports text into sheet s at (r0,c0). Each field goes through typed input
 * recognition unless as_text is set. */
bool  ns_csv_import(NsBook *b, NsSheet *s, const char *text, size_t len, char delim, uint32_t r0, uint32_t c0,
                    bool as_text, size_t *rows, size_t *cols, char *err, size_t errlen);
/* Parses into a JSON array of arrays of strings (for previews and queries). */
NsJson *ns_csv_parse(const char *text, size_t len, char delim, size_t max_rows);
char *ns_csv_export(NsBook *b, NsSheet *s, char delim, size_t *len);

/* ---- XLSX ---- */

NsBook *ns_xlsx_read(const uint8_t *data, size_t len, char *err, size_t errlen);
bool    ns_xlsx_write(NsBook *b, NsBuf *out, char *err, size_t errlen);

/* Formula text as stored in files: _xlfn./_xlws. prefixes and _xlpm.
 * LAMBDA/LET parameter names. */
char *ns_formula_to_file_text_at(const NsBook *b, const NsSheet *home, uint32_t row, uint32_t col, const NsNode *node);

#endif
