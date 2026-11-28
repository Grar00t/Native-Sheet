# File formats

Source: `src/ns_deflate.c`, `ns_zip.c`, `ns_xml.c`, `ns_csv.c`,
`ns_xlsx_read.c`, `ns_xlsx_write.c`, `ns_crypto.c`.

All parsers are written for untrusted input: every length is checked
against the remaining buffer, decompression is bounded, and malformed input
returns an error message instead of a partial workbook.

## DEFLATE (RFC 1951)

- **Decoder** (`ns_inflate`): stored, fixed-Huffman and dynamic-Huffman
  blocks; canonical code tables are built per block and validated (code
  length counts, over-subscribed or incomplete sets, distance beyond the
  output). Output is capped by the caller (`max_out`).
- **Encoder** (`ns_deflate`): LZ77 with a hash chain over 3-byte prefixes and
  fixed Huffman codes. The ZIP writer stores a part uncompressed when
  compression would not make it smaller.
- `ns_crc32` is the standard reflected CRC-32 (polynomial 0xEDB88320).

## ZIP

Reader (`ns_zip_open`, `ns_zip_read`): locates the end-of-central-directory
record, reads the central directory, and inflates entries on demand. Methods
0 (stored) and 8 (deflate) are supported; encrypted entries and ZIP64
archives are rejected. Limits against decompression bombs:

| Limit                  | Value  |
|------------------------|--------|
| entries per archive    | 20,000 |
| uncompressed entry size| 256 MB |
| total inflated per file| 1 GB   |

The CRC of every inflated entry is verified. Writer: local headers, central
directory and end record; UTF-8 names (general purpose flag bit 11); a fixed
timestamp (1980-01-01) so the same workbook always produces the same bytes.

## XML

`ns_xml.c` is a pull tokenizer (start tag, end tag, text, end of input)
sufficient for the OOXML parts. It decodes the five predefined entities and
numeric character references, and normalises attribute whitespace. Any `<!`
construct other than comments and CDATA, in particular `<!DOCTYPE` and
`<!ENTITY`, is an error, so external entities and entity expansion attacks
are impossible. Namespace prefixes are kept; lookups compare local names.

## XLSX (Office Open XML SpreadsheetML)

### Reading

`ns_xlsx_read` follows the package relationships from `_rels/.rels` to the
workbook part (matching the relationship type by suffix, so both the
transitional and strict namespaces work), then the workbook relationships to
sheets, styles and shared strings.

Read into the model:

- **Workbook**: sheet names, order, visibility (hidden, very hidden), active
  tab, defined names (workbook and sheet scope, hidden flag, comments),
  calculation properties (mode, iterative, count, delta), workbook protection.
- **Styles**: number formats (built-in ids 0–49 and custom), fonts, solid
  fills, borders (all styles and colours, diagonals), cell XFs with alignment
  and protection, theme colours resolved through the colour scheme with tint,
  differential formats used by conditional formatting.
- **Cells**: shared strings (including rich-text runs, flattened), inline
  strings, numbers, booleans, errors, formulas (normal, shared formulas
  expanded per cell, array formulas with their range, dynamic-array formulas
  marked through the cell metadata), cached values.
- **Sheets**: column widths and styles, row heights, hidden rows and columns,
  outline levels and summary position, merged cells, frozen panes,
  zoom, gridlines/headings visibility, tab colour, selection, hyperlinks
  (external targets from relationships, internal locations), data validation,
  conditional formatting (cell value, expression, colour scale, data bar, icon
  set, top/bottom, above/below average, duplicate/unique, text and time
  period rules), AutoFilter with value and custom filters, page margins,
  page setup, print options, headers and footers, manual page breaks,
  sheet protection with its options, legacy notes (comments part), tables
  (name, range, header/totals rows, column names and totals functions, style
  options).
- **Extension part** `xl/nativesheet.json` (see below), if present.

### Writing

`ns_xlsx_write` produces `[Content_Types].xml`, package and workbook
relationships, `docProps/core.xml` and `docProps/app.xml`, `xl/workbook.xml`,
`xl/styles.xml` (fonts, fills, borders and XFs generated from the interned
style table; custom number formats from id 164), `xl/sharedStrings.xml`,
one `xl/worksheets/sheetN.xml` per sheet, `xl/tables/tableN.xml`,
`xl/commentsN.xml` with the VML drawing for notes, `xl/metadata.xml` for
dynamic arrays, and the extension part.

Formulas are written in file syntax: functions introduced after the original
format get the `_xlfn.` (and `_xlfn._xlws.` for `FILTER`/`SORT`) prefix,
LAMBDA parameters get `_xlpm.`, spill references `A1#` become
`ANCHORARRAY(A1)`, and spilling formulas are flagged through the cell
metadata part so other programs treat them as dynamic arrays. Every formula
cell is written with its cached value.

### Extension part

Features that SpreadsheetML has no simple place for are stored in
`xl/nativesheet.json`, referenced from the package relationships with the
type `urn:native-sheet:metadata`. Other programs ignore it. Schema:

```json
{
  "format": "native-sheet/1",
  "book":   { "...": "the complete book metadata object" },
  "sheets": [ { "name": "Sheet1", "kind": "chart", "meta": { "...": "sheet metadata" } } ]
}
```

On read, metadata from the extension part is merged onto what was read from
the SpreadsheetML parts by sheet name. This round-trips PivotTable
definitions, queries, scripts, scenarios, Solver models, charts and other
drawing objects, slicers, timelines, sparklines, threaded comments and view
settings.

### Not preserved

Content that is read but not kept when saving: VBA projects, external
workbook links, embedded OLE objects, data model parts, chart parts and
drawings written by other programs (charts are only kept through the
extension part), pivot cache parts written by other programs, rich-text
formatting inside a cell, and cell styles beyond the attributes listed in
[ENGINE.md](ENGINE.md#workbook-model).

## CSV and text

Import (`ns_csv_import`): RFC 4180 quoting (doubled quotes, embedded
delimiters and line breaks), CR/LF/CRLF line ends, a UTF-8 byte order mark is
skipped, and each field goes through the same typed-input recognition as
keyboard entry (numbers, percentages, currency, dates, times, booleans).
The delimiter is detected by counting candidate characters (`,` `;` tab `|`)
outside quotes over the first lines and choosing the most consistent one;
`.tsv` files always use tabs.

Export (`ns_csv_export`): the active sheet's used range, numbers in General
format with 15 significant digits, dates in their display format, CRLF line
ends. Text that starts with `=`, `+`, `-`, `@`, tab or carriage return is
quoted and prefixed with an apostrophe so that another program opening the
file does not execute it as a formula (CSV formula injection).

## Protection hashes

Sheet and workbook protection passwords are stored as ECMA-376 hashes
(`ns_crypto.c`): SHA-512 over a 16-byte random salt followed by the
UTF-16LE password, then 100,000 iterations of
`H = SHA-512(H || iteration as 32-bit little-endian)`. The algorithm name,
base64 hash, base64 salt and spin count are written as the
`sheetProtection`/`workbookProtection` attributes. Verification uses a
constant-time comparison. Files with the legacy 16-bit `password` attribute
are also accepted. Protection is a guard against accidental edits, not
encryption: the cell data in the file stays readable.
