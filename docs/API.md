# Command API

Source: `src/ns_api.c` (commands), `src/ns_server.c` (routing and policy),
`src/ns_http.c` (HTTP). The browser interface uses only this API, and
scripts (Automate, Developer > Macros) are lists of the same commands.

## Transport

```
POST /api/<command>
Host: 127.0.0.1:<port>
X-NS-Token: <64 hex characters>
Content-Type: application/json

{ ...arguments... }
```

Every response is a JSON object with `ok`, the workbook `version` (a counter
that increases on every change) and `dirty`. Failures have `ok: false`,
`error` (a sentence suitable for display) and an HTTP status:

| Status | Meaning |
|--------|---------|
| 400 | invalid arguments or the operation cannot be done |
| 401 | missing or wrong token |
| 403 | cross-origin request, or blocked by sheet/workbook protection |
| 404 | unknown command, sheet, name, object, ... |
| 405 | wrong HTTP method |
| 409 | data validation rejected the input (body carries `validation`, `title`, `message`) |
| 413, 431, 411 | request body too large, header too large, body without Content-Length |
| 421 | the Host header does not name this server |
| 423 | the workbook is in Protected View (uploaded file, editing not enabled) |

Three endpoints do not take JSON:

| Endpoint | Body | Result |
|----------|------|--------|
| `POST /api/upload?name=<file name>` | raw file bytes (.xlsx, .csv, .tsv, .txt) | opens it in Protected View |
| `POST /api/download?format=xlsx\|csv\|tsv` | none | the file as an attachment |
| `POST /api/quit` | none | stops the server |

## Conventions

- Rows and columns are zero-based. A rectangle is `[row1, col1, row2, col2]`,
  inclusive. Whole columns use rows `0..1048575`, whole rows columns `0..16383`.
- `sheet` is a sheet id (stable for the life of the workbook, not the tab
  position). When omitted, the active sheet is used.
- `ranges` is a list of rectangles (a multi-area selection); `rect` a single one.
- References in arguments (`"Sheet1!A1:B5"`, `"A1"`, defined names) use
  formula syntax and are resolved relative to the active sheet.

## Transactions and undo

Each mutating command runs in a transaction:

1. The dispatcher chooses a snapshot scope: the command's rectangle when it
   only changes cells in that rectangle, the sheet when it changes
   dimensions, merges or sheet metadata (or touches whole rows/columns or a
   sheet with tables), or the whole book when it can affect other sheets
   (structure, names, PivotTables, queries, scripts, sheet operations).
2. The snapshot is taken, the command runs, and the book is recalculated.
3. On failure the snapshot is restored, so a failed command leaves no trace.
4. On success the snapshot becomes the undo record, labelled for the
   Undo/Redo lists, and the redo stack is cleared.

`undo` restores the most recent record after capturing the current state at
the same scope as the redo record. While a macro is being recorded, every
successful top-level mutating command is appended to it with its arguments.

## Commands

Scope column: R = rectangle, S = sheet, B = book, – = read-only or
non-undoable.

### Reading

| Command | Arguments | Returns |
|---------|-----------|---------|
| `state` | | title, path, dirty, readonly, version, active sheet id, sheets (id, name, visibility, kind, tabColor, protected), calculation settings, undo/redo labels, user, autosave, recording, bookProtected, circular, props, recent files, theme |
| `sheet` | sheet | default sizes, used range, non-default row/column dimensions `[index, size, hidden, level, filtered, style]`, merges, metadata (protection without hashes), row/column styles |
| `view` | sheet, rect (≤ 400,000 cells) | cells `{r, c, v (display), k (1 number, 2 text, 3 logical, 4 error), s (style id), f, spill, blocked, sp (spilled member), fc (format colour)}`, styles by id, conditional format results `[r, c, {fill, color, b, i, bar, icon, hideValue}]`, sparkline data |
| `cell` | sheet, r, c | input text, display, style, type, value, spill owner, merge, validation rule and list items, note, comment thread, hyperlink, locked, editable |
| `functions` | | name, category, argument signature, description for every function |
| `names` | | defined names with scope and current value; tables |
| `bookMeta` | | book metadata (pivots, queries, scripts, scenarios, Solver model, theme) without hashes |
| `find` | query, matchCase, entire, lookIn (values\|formulas), byCols, within (sheet\|workbook) | matches with sheet, r, c, text |
| `audit` | what: precedents\|dependents\|evaluate\|errors\|invalid, r, c | areas, evaluation steps, error cells with explanations, cells failing validation |
| `filterValues` | sheet, c | distinct display values of a filter column with counts |
| `stats` | sheet, ranges | count, numCount, sum, average, min, max over visible cells |
| `chartData` | sheet, id \| range \| pivot, by | categories, series, number format, raw matrix |
| `accessibility` | | issues with severity, location, message and fix |
| `queryPreview` | query, rows | columns, rows and total row count after the query steps |
| `changes` / `versions` | | change log; saved versions of this session |
| `bookStats` | sheet | counts of cells, formulas, tables, PivotTables, charts, ... |
| `region` | sheet, r, c | the contiguous data region around the cell and whether its first row looks like headers |
| `gotoSpecial` | sheet, ranges, type | rectangles of constants, formulas, errors, blanks, notes, validation, conditional formats, visible cells, current region or last cell |
| `printLayout` | sheet | page rectangles, scale, page and margin sizes in pixels |
| `edge` | sheet, r, c, dr, dc | target of Ctrl+Arrow |
| `measure` | sheet, axis, a, z | the longest display texts per column (or row) for AutoFit |
| `copyText` | sheet, rect | tab-separated text and an HTML table of the display values |
| `evaluate` | sheet, r, c, formula | display text of a formula fragment's value |
| `formatValue` | value, fmt | text and colour of a value under a number format |
| `listDir` | path | folders and workbook files in a local folder |
| `poll` | client {id, name, sheet, sel} | version, dirty, title and the other open windows with their selections |

### Cells and formatting

| Command | Scope | Arguments |
|---------|-------|-----------|
| `set` | R | sheet, r, c, text, force (accept a validation warning), arrayRect (legacy array formula) |
| `setRange` | R | sheet, r, c, values (2-D array of text, numbers, booleans or null), typed |
| `clear` | R | sheet, ranges, what: contents\|formats\|comments\|links\|all |
| `format` | R | sheet, ranges, patch (style JSON, see ENGINE.md), border {preset, style, color} |
| `merge` | S | sheet, ranges, mode: merge\|center\|across\|unmerge |
| `insertDelete` | B | sheet, what: rows\|cols\|cells, at, n, rect, shift, delete |
| `dims` | S | sheet, axis, a, z, size, sizes (per index), hidden, default |
| `paste` | B | sheet, src {sheet, rect}, rect, what (all, formulas, values, formats, comments, validation, allNoBorders, colWidths, formulasFormats, valuesFormats, link), transpose, skipBlanks, op (add\|sub\|mul\|div), cut |
| `fill` | R | sheet, src, dst, mode: series\|copy\|formats |
| `fillDir` | R | sheet, rect, dir: down\|right\|up\|left |
| `series` | R | sheet, rect, in, type (linear\|growth\|date\|autofill), step, stop, unit |
| `flashFill` | S | sheet, r, c |
| `autoSum` | S | sheet, rect, fn; a single cell returns a suggested formula instead |
| `replace` | B | query, replacement, matchCase, entire, within |

### Data

| Command | Scope | Arguments |
|---------|-------|-----------|
| `sort` | S | sheet, rect, keys [{col, desc, by (value\|fill\|font), color, custom}], header, leftToRight, matchCase |
| `filter` | S | sheet, action: toggle\|column\|clear\|reapply, rect, col (relative), spec ({values, blanks} \| {custom:[{op,val}], and} \| {top:{n, percent, bottom}} \| {dynamic} \| {fillColor}) |
| `removeDuplicates` | S | sheet, rect, cols, header |
| `textToColumns` | S | sheet, rect, delimiters, consecutive, qualifier, widths |
| `subtotal` | B | sheet, rect, groupCol, fn (SUBTOTAL code), cols, replace, below, remove |
| `group` | S | sheet, axis, action: group\|ungroup\|clear\|level\|show\|hide, a, z, level |
| `consolidate` | S | sheet, r, c, refs, fn, top, left |
| `goalSeek` | B | set, value, by |
| `dataTable` | B | sheet, rect, rowInput, colInput |
| `scenario` | B | action: add\|update\|delete\|show\|summary, name, cells, values, comment, result |
| `solver` | B | spec {objective, goal (max\|min\|value), value, vars, constraints [{ref, op (<=, =, >=, int, bin), rhs}], nonneg, method (simplex\|grg\|evolutionary), report, seed} |
| `analysis` | B | kind (tool\|forecast), spec (see FEATURES.md) |
| `pivot` | B | action: create\|update\|refresh\|refreshAll\|delete, id, spec, patch |
| `query` | B | action: add\|update\|refresh\|refreshAll\|delete, name, query |
| `table` | B | action: create\|update\|resize\|convert\|delete, sheet, rect, name, header, style, patch |
| `name` | B | action: set\|delete\|fromSelection, name, scope, formula, comment, old |
| `cf` | S | sheet, action: add\|update\|delete\|move\|clear, rule, index, dir, ranges, all |
| `validation` | S | sheet, ranges, rule (null clears) |

### Review, sheets and objects

| Command | Scope | Arguments |
|---------|-------|-----------|
| `note` | S | sheet, r, c, text (null deletes), visible |
| `comment` | S | sheet, action: add\|reply\|edit\|deleteMsg\|delete\|resolve, r, c, id, msg, text, resolved |
| `link` | S | sheet, r, c, url (http, https, mailto, file) \| location, text, tip, remove |
| `protect` | B | action: sheet\|unsheet\|book\|unbook\|allowRange\|unlockRange, sheet, password, allow, title, ref, index |
| `sheetOp` | B | action: add\|delete\|rename\|move\|copy\|hide\|unhide\|tabColor\|activate, sheet, name, index, kind, very, color |
| `sheetView` | – | sheet, patch: freeze, zoom, gridlines, headings, showFormulas, showZeros, rtl, mode, ... (saved, not undoable) |
| `sheetMeta` | S | sheet, key: print\|outline\|background, patch |
| `object` | S | sheet, action: add\|update\|delete\|order, obj, id, ids, patch, to, transient |
| `sparkline` | S | sheet, action: add\|update\|delete, type, data, location, ranges, patch |
| `props` | B | key: props\|theme, patch |
| `calc` | – | action: now\|full\|sheet\|settings, mode, iterative, maxIter, maxChange |
| `undo` | – | redo, steps |
| `file` | – | action: new\|open\|save\|saveAs\|saveCopy\|autosave\|user\|enableEditing\|restoreVersion, path, on, name, index |
| `script` | B | action: record\|stop\|save\|delete\|run, name, script {name, steps [{cmd, args}]} |

## Scripts

A script is a JSON list of steps, each `{"cmd": <command>, "args": {...}}`
using the commands above. Recording a macro produces this format. Running a
script executes its steps in order as one transaction: one Undo reverts the
whole script, and an error in any step rolls the whole script back and
reports the step number. Scripts cannot run other scripts.

```json
[
  { "cmd": "set",    "args": { "r": 0, "c": 0, "text": "Total" } },
  { "cmd": "set",    "args": { "r": 0, "c": 1, "text": "=SUM(B2:B100)" } },
  { "cmd": "format", "args": { "ranges": [[0, 0, 0, 1]], "patch": { "b": 1, "fill": "#DDEBF7" } } }
]
```
