# Features

How the application features are implemented, where their data lives, and
what is deliberately not included. Commands are described in
[API.md](API.md); the engine in [ENGINE.md](ENGINE.md).

## Metadata schemas

Sheet metadata (`NsSheet.meta`):

| Key | Content |
|-----|---------|
| `view` | `freeze {rows, cols}`, `zoom` (10–400), `gridlines`, `headings`, `showFormulas`, `showZeros`, `rtl`, `mode` (`normal`\|`pageLayout`\|`pageBreak`), `tabColor` |
| `print` | `orientation`, `paper` (1 Letter, 5 Legal, 8 A3, 9 A4, 11 A5), `scale`, `fitWidth`, `fitHeight`, `margins {left,right,top,bottom,header,footer}` in inches, `centerH`, `centerV`, `header`, `footer` (with `&L &C &R &P &N &D &T &F &A`), `area`, `titleRows`, `titleCols`, `gridlines`, `headings`, `blackAndWhite`, `order`, `breaks {rows, cols}` |
| `outline` | `summaryBelow`, `summaryRight` |
| `validations` | `[{sqref, type (whole, decimal, list, date, time, textLength, custom), operator, formula1, formula2, allowBlank, showDropDown, prompt, promptTitle, showInput, error, errorTitle, errorStyle (stop, warning, information), showError}]` |
| `cf` | `[{sqref, type, priority, stopIfTrue, style {fill, color, b, i, u, s}, ...type fields}]`; types: `cellIs` (operator, formula1/2), `expression`, `colorScale` (colors, cfvo), `dataBar`, `iconSet` (iconSet, cfvo, reverse, showValue), `top10` (rank, percent, bottom), `aboveAverage` (above, equal, stdDev), `duplicateValues`, `uniqueValues`, `containsText`, `notContainsText`, `beginsWith`, `endsWith`, `containsBlanks`, `notContainsBlanks`, `containsErrors`, `notContainsErrors`, `timePeriod` |
| `notes` | `[{ref, text, author, visible}]` |
| `comments` | `[{id, ref, resolved, thread: [{id, author, text, time, edited, mentions}]}]` |
| `links` | `[{ref, url \| location, tip}]` |
| `tables` | `[{name, ref, header, totals, columns [{name, totalsFn, totalsLabel}], style, bandedRows, bandedCols, firstCol, lastCol, filterButton, query}]` |
| `filter` | `{ref, columns [{col, ...spec}], table, sort}` |
| `sparklines` | `[{ref, data, type (line, column, winloss), color, markers, group}]` |
| `objects` | `[{id, type, name, anchorRef, dx, dy, w, h, alt, ...}]`; types below |
| `protection` | `{enabled, algorithmName, hashValue, saltValue, spinCount, options {...}, allowRanges [{title, ref, hash fields}]}` |

Book metadata (`NsBook.meta`): `props` (title, subject, creator, keywords,
description, category, company), `theme {palette}`, `pivots`, `queries`,
`scripts`, `scenarios`, `solver` (the last model), `protection`.

Every key above round-trips through `.xlsx` either as SpreadsheetML or in the
extension part ([FILE-FORMATS.md](FILE-FORMATS.md#extension-part)).

## Editing and formatting

- **Typed input** goes through `ns_set_input`: numbers, percentages,
  currency, dates and times are recognised and given a number format; a
  leading apostrophe forces text; `=` starts a formula. A number typed into a
  column of default width widens it so it does not display as `####`.
- **AutoFill** (`ns_autofill`) extends numeric series by least-squares trend
  over the selected cells, dates by one day, text with a trailing number
  (`Item 9` → `Item 10`), month and weekday names (full and abbreviated), and
  copies formulas with relative references shifted. Ctrl while dragging
  copies instead.
- **Flash Fill** (`ns_flash_fill`) learns a program from the typed examples:
  the target text is decomposed greedily into literals and tokens (runs of
  letters/digits) taken from the source columns by position from the start
  or the end, with case transforms and first-letter extraction. A program
  must reproduce every example before it is applied to the remaining rows.
- **Find and Replace** supports `*`, `?` and `~` wildcards, case matching,
  whole-cell matching, values or formulas, by rows or columns, sheet or
  workbook.
- **Format Cells** covers number categories (with custom codes), alignment,
  indent, rotation, vertical text, wrap, shrink, merge, fonts, underline
  styles, strikethrough, super/subscript, colours, all border styles and
  diagonals, fills and the locked/hidden protection flags. Cell styles and
  table styles are presets applied through the same style patches.

## Conditional formatting and validation

`ns_cf_eval` evaluates the rules intersecting the visible rectangle, in
priority order, honouring Stop If True. Rule formulas are evaluated relative
to the first cell of the rule's range, as in other spreadsheet programs.
Colour scales interpolate in RGB between the min/mid/max points (min, max,
number, percent, percentile, formula); data bars grow from zero; icon sets
split by percent thresholds.

`ns_validation_check` evaluates a rule for a candidate value before it is
stored. With the Stop style the API refuses the input (HTTP 409); Warning
and Information ask for confirmation and the client resends with `force`.
List rules accept a literal list or a range/formula; the cell shows a
drop-down. Circle Invalid Data marks existing cells that fail their rule.

## Sorting and filtering

Sorting (`ns_sort_range`) is stable and multi-key: values (numbers < text <
logicals, blanks last regardless of order), cell colour, font colour or a
custom list; top-to-bottom or left-to-right; optional case sensitivity.
Formulas move with their rows and have relative references re-shifted.

The AutoFilter (`ns_filter_apply`) sets the per-row `filtered` flag, kept
separate from manually hidden rows. Column criteria: value lists (with
blanks), up to two custom conditions joined by AND/OR with wildcards, top/
bottom N or percent, above/below average, and fill colour. Formatting a range
as a table turns its header row into the sheet's filter.

## Outline and subtotals

Rows and columns carry outline levels 0–7; the grid draws level buttons and
collapse/expand boxes. `ns_subtotal` groups a sorted list by a column,
inserts `SUBTOTAL(n, …)` rows (bold labels), a grand total that ignores the
inner subtotals, and sets outline levels so level 2 shows only the totals.

## What-if analysis

- **Goal Seek** uses the secant method on the changing cell (up to 200
  steps, relative tolerance 1e-9), recalculating the workbook at each step.
- **Data tables** substitute each input value (one- or two-variable),
  recalculate and write the results as values, then restore the inputs.
- **Scenarios** store a set of changing cells and values; Show writes them,
  Summary writes a new sheet with every scenario's inputs and result cells.
- **Solver** (`ns_analysis.c`):
  - *Simplex LP*: the objective and every constraint are measured as linear
    functions by evaluating the model at unit vectors; linearity is then
    checked at two other points and the method refuses non-linear models.
    The LP is solved with a dense two-phase simplex (Bland's rule). Integer
    and binary constraints use depth-first branch and bound (up to 5,000
    subproblems). Variables may be unrestricted (split into positive and
    negative parts).
  - *GRG Nonlinear*: Nelder–Mead on a penalised objective with increasing
    penalty weights (10², 10⁴, …, 10¹⁰). Despite the conventional name, no
    reduced-gradient step is used.
  - *Evolutionary*: differential evolution (F = 0.7, CR = 0.9) inside bounds
    taken from the constraints, followed by a Nelder–Mead polish; requires
    bounds on every variable.
  - With the two nonlinear methods, integer and binary variables are rounded
    after the search and the result is checked for feasibility again; there
    is no branch and bound.
  - The answer report lists objective, variables and constraints with
    binding status and slack.

## Analysis tools

`ns_analysis_run` writes a report to a new sheet (or an output range).
Statistics are computed with the workbook's own functions so they match cell
formulas exactly: descriptive statistics, histogram (Sturges bins by default,
Pareto, cumulative percentage, chart), correlation and covariance matrices,
regression (via `LINEST`, with ANOVA, coefficient statistics, confidence
intervals and residuals), paired and two-sample t-tests (equal and unequal
variances, Welch degrees of freedom), two-sample z-test, F-test, single-factor
ANOVA, two-factor ANOVA without replication, moving average and exponential
smoothing (written as live formulas), rank and percentile, sampling, random
number generation (uniform, normal, Bernoulli, binomial, Poisson, discrete;
reproducible with a seed) and Fourier analysis (radix-2 FFT and inverse,
complex numbers in the `COMPLEX` text form).

**Forecast sheet** (`ns_forecast_sheet`): additive Holt–Winters exponential
smoothing (level, trend, season). Seasonality is detected from the
autocorrelation of the detrended series unless given. α, β and γ are chosen
by a grid search followed by coordinate refinement of the one-step squared
error. Confidence bounds are ±z·σ·√(1 + Σ ψ²), where σ is the one-step
error and ψ the Holt–Winters error weights up to that horizon. The output sheet has the history, the forecast with lower and
upper bounds, the fitted parameters and a line chart.

## PivotTables

Definition (`book.meta.pivots[]`):

```json
{
  "id": "…", "name": "PivotTable1", "source": "Sheet1!A1:F500 or a table name",
  "sheet": 3, "r": 2, "c": 0,
  "rows": ["Region", {"field": "Date", "group": "months", "sort": "desc"}, {"field": "Price", "group": "bins", "by": 50}],
  "cols": ["Product"],
  "values": [{"field": "Units", "fn": "sum", "show": "pctCol", "name": "…", "numFmt": "…"},
             {"calc": "Revenue - Cost", "name": "Margin"}],
  "pageFields": ["Channel"],
  "filters": [{"field": "Channel", "values": ["Web"], "exclude": false}, {"field": "Date", "from": 45292, "to": 45382}],
  "layout": "compact | tabular", "subtotals": true, "grandRows": true, "grandCols": true,
  "cacheFields": ["Product"],
  "extent": [2, 0, 14, 5], "cache": {"fields": [], "items": {}, "numeric": {}, "records": 0}
}
```

`ns_pivot_refresh` reads the source once, assigns each row/column field
value an item index (text items case-insensitively; dates grouped by year,
quarter, month or day; numbers into bins of width `by`, default 10), and
accumulates sum,
count, numeric count, min, max, product and sum of squares for every
combination of row and column prefixes, so subtotals and grand totals are
exact for every summary function (averages and standard deviations of
subtotals are not averages of averages). Calculated fields are evaluated
from the field sums with `LET`. "Show values as" supports % of grand
total, column, row and running total. Output is assembled first and written
only if it does not overwrite other data; the previous output is cleared;
columns are auto-fitted. `extent` records the output range.

Slicers and timelines are objects bound to a PivotTable field; selecting
items rewrites the PivotTable's `filters`. PivotCharts are chart objects
with a `pivot` id that read the PivotTable's output without its total
rows and columns.

## Queries

A query (`book.meta.queries[]`) has a source and a list of steps, and may be
loaded to a table on its own sheet:

- Sources: `range` (with `headers`), `table`, `csv` (`text`, `delimiter`),
  `json` (list of records; nested values are kept as JSON text), `query`
  (another query), `blank`.
- Steps: `promoteHeaders`, `demoteHeaders`, `removeColumns`, `keepColumns`,
  `renameColumn`, `reorderColumns`, `changeType` (number, whole, text, date,
  bool), `filter` (eq, ne, gt, ge, lt, le, contains, notContains,
  beginsWith, endsWith, null, notNull), `sort` (stable, multiple keys),
  `removeDuplicates`, `removeBlankRows`, `keepTop`, `removeTop`,
  `keepBottom`, `removeBottom`, `fillDown`, `fillUp`, `replaceValues`,
  `transform` (upper, lower, proper, trim, clean, length, round, abs,
  negate, year, month, day, quarter), `splitColumn`, `mergeColumns`,
  `addColumn` (a worksheet formula where `[Column]` is the row's value),
  `addIndex`, `groupBy` (sum, count, countRows, countDistinct, average, min,
  max), `unpivot` (selected or other columns), `pivotColumn`, `transpose`,
  `append`, `merge` (left, inner, full, left anti).

Loading writes the result as a table named after the query, so formulas can
use structured references to it; Refresh re-runs the steps. Queries that
reference each other more than 16 levels deep are reported as a loop.

## Tables

`table create` takes a range (or the region around a cell), makes header
names unique and text, and registers the table for structured references.
The totals row writes `SUBTOTAL(10x, Table[Column])` formulas per column
function. Renaming a table rewrites formulas that use it; Convert to Range
replaces structured references with absolute A1 references.

## Review and collaboration

- **Comments** are threads with replies, edits, resolution and `@name`
  mentions (extracted and highlighted). **Notes** are the simple cell notes
  stored as legacy comments in `.xlsx`.
- **Change log**: every edit records time, user, sheet, range, action and the
  old/new input (Review > Show Changes; last 5,000 entries).
- **Version history**: every `.xlsx` save in a session keeps the saved bytes
  (last 20); a version can be restored.
- **Co-editing**: several browser windows on the same computer can open the
  workbook. Each polls `poll` every 1.5 s, sending its selection; windows show
  each other's selections and names and reload when the version changes.
  Edits are serialised by the single server process.
- **AutoSave** writes the open `.xlsx` file 2 seconds after the last change
  (at most every 10 seconds). **Document recovery** writes unsaved work to the
  temporary directory every 5 minutes and when the server stops.
- **Protection**: locked cells, hidden formulas (the formula bar shows nothing
  on a protected sheet), per-action sheet options (format, insert, delete,
  sort, filter, PivotTables, objects, hyperlinks, selection), allow-edit
  ranges with optional passwords, and workbook structure protection.
- **Accessibility checker**: default sheet names, hidden sheets, merged
  cells, objects without alternative text, tables without headers, text
  colour contrast below WCAG 2.1 ratios (4.5:1, or 3:1 for large text) and
  links whose text is the bare address.

## Drawing objects

Object `type`s and their fields:

| Type | Fields |
|------|--------|
| `chart` | `chartType`, `range` \| `pivot`, `by` (rows\|cols), `title`, `showTitle`, `legend`, `dataLabels`, `gridlines`, `trendline`, `xTitle`, `yTitle`, `palette`, `totals` (waterfall) |
| `shape` | `shape` (rect, roundRect, ellipse, triangle, rightTriangle, diamond, pentagon, hexagon, arrows, star, callout, line, arrow, plus, heart, flowchart shapes), `fill`, `stroke`, `strokeWidth`, `text`, `color`, `fontSize` |
| `textbox` | `text`, `fontSize`, `color`, `fill` |
| `picture` | `src` (data URL: PNG, JPEG, GIF, WebP, BMP or SVG, ≤ 12 MB) |
| `smartart` | `layout` (process, cycle, hierarchy, list, pyramid, matrix), `text` (indented outline), `color` |
| `slicer` / `timeline` | `pivot`, `field`, `title`, `columns` |
| `control` | `control` (button, checkbox, combo), `label`, `macro`, `cellLink`, `inputRange` |
| `ink` | `strokes [{tool (pen, highlighter), color, width, points}]` |

Charts are rendered as SVG in the browser (`ui/js/charts.js`): clustered,
stacked and 100% column/bar/line/area, pie, doughnut, scatter (with lines),
bubble, radar (filled), histogram, Pareto, box and whisker, waterfall,
funnel, treemap, sunburst, high-low-close and open-high-low-close stock,
contour (the top view of a surface) and column-line combinations with an
optional secondary axis. Charts keep their data range when rows are inserted
because `range` is adjusted like any other reference.

## Printing

`printLayout` splits the print area (or the used range) into pages from the
paper size, orientation, margins, scale or fit-to-pages setting and manual
breaks, down then over or over then down. The browser renders each page as
a table (fonts, fills, borders, alignment, merges, optional gridlines and
headings, headers and footers with field codes) and prints with the
browser's print dialog, which also saves PDF. Page Break Preview and Page
Layout view draw the same page boundaries on the grid.

## Not included

These features need resources that a self-contained local program does not
have, or were left out on purpose:

| Feature | Reason |
|---------|--------|
| Linked data types (stocks, geography), Translate, thesaurus, online pictures and icons, data import from web pages or online services | require network services |
| Map charts and 3-D maps | require geographic boundary data |
| Ink to text, shape or math recognition | requires handwriting recognition models |
| Spelling checker | no dictionary is shipped; the cell editor uses the browser's built-in spell checking |
| Data model, DAX measures, relationships, OLAP/cube functions | would need a separate columnar engine; not provided |
| VBA and add-ins | scripts are lists of API commands instead (Automate, Developer) |
| Password encryption of workbook files | protection hashes are implemented; AES file encryption is not |
| Sharing with people on other computers | the server binds to loopback by design (see SECURITY.md) |
| Split panes, custom views, sheet views, two-factor ANOVA with replication, equation editor, 3-D surface rendering | not provided |
