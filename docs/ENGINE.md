# Calculation engine

Source: `src/ns_core.h` (interfaces), `ns_value.c`, `ns_book.c`, `ns_struct.c`,
`ns_parse.c`, `ns_eval.c`, `ns_calc.c`, `ns_deps.c`, `ns_numfmt.c`, `ns_func.c`,
`fn_*.c`.

## Values

`NsValue` is a 16-byte tagged union (`ns_core.h`):

| Tag         | Payload                         | Notes |
|-------------|---------------------------------|-------|
| `NV_BLANK`  | none                            | empty cell; compares as 0, "" or FALSE depending on the other side |
| `NV_NUM`    | `double`                        | IEEE-754; non-finite results become `#NUM!` |
| `NV_STR`    | `NsStr*` (length + UTF-8 bytes) | up to 32,767 characters in a cell |
| `NV_BOOL`   | `bool`                          | |
| `NV_ERR`    | `NsErr`                         | `#NULL! #DIV/0! #VALUE! #REF! #NAME? #NUM! #N/A #SPILL! #CALC!` |
| `NV_ARR`    | `NsArray*` (rows × cols values) | row-major; produced by array constants, ranges and array functions |
| `NV_REF`    | `NsRef*` (sheet id + rectangle) | only during evaluation |
| `NV_LAMBDA` | `NsLambda*`                     | only during evaluation |
| `NV_MISSING`| none                            | an omitted argument, `f(1,,3)` |

Evaluation temporaries live in an arena (`NsArena`) that is reset after each
recalculation round. Values stored in cells are deep-copied to the heap with
`nv_persist` and freed with `nv_release`.

Ordering (`nv_compare`) follows spreadsheet rules: numbers < text < logicals,
text compared case-insensitively, blank compared as the neutral value of the
other operand.

Numbers are rounded to 15 significant digits for display (`ns_format_general`)
and for half-away-from-zero rounding (`ns_round_digits`), which removes binary
noise such as `0.1+0.2`.

### Dates

The 1900 date system: serial 1 is 1900-01-01 and serial 60 is the
non-existent 1900-02-29, kept for file compatibility. `ns_date_serial`
normalises overflowing months and days (`DATE(2024,14,1)` is 2025-02-01).
Times are the fractional part of a serial.

## Workbook model

```
NsBook
 ├─ sheets[]      NsSheet: rows[] (sparse), rowdim[], coldim[], merges[], meta (JSON)
 ├─ styles[]      interned NsStyle records; a cell stores a 32-bit style id
 ├─ numfmts[]     interned number format codes
 ├─ names[]       defined names (workbook or sheet scope) with parsed ASTs
 ├─ formulas[]    every formula cell, for dependency tracking
 └─ meta (JSON)   properties, theme, pivots, queries, scripts, scenarios, solver model
```

**Cells.** `NsSheet.rows` is indexed by row; each `NsRow` holds a vector of
`NsCell` sorted by column, so lookups are a binary search and memory is
proportional to the number of non-empty cells. A cell has a style id and
either a constant `NsValue` or an `NsFormula*`.

**Dimensions.** `NsDim` per row/column: size in pixels at 100% (0 means the
sheet default), `hidden`, outline `level` (0–7), `filtered` (hidden by an
AutoFilter, independent of `hidden`) and a row/column style used for cells
that do not exist yet.

**Styles.** `NsStyle` is a fixed-size record (font, size, colour, bold,
italic, underline, strike, super/subscript, fill, six borders, alignment,
wrap, shrink, indent, rotation, number format id, locked, hidden). Styles are
interned: identical records share an id, so formatting a million cells with
one style stores one record. Style patches use a small JSON vocabulary
(`ns_style_from_json`): `font size sizeDelta color fill b i u s va bl br bt bb
bu bd ha vat wrap shrink indent indentDelta rot fmt locked hidden`.

**Sheet metadata.** Everything not needed during recalculation is a JSON
object in `NsSheet.meta`: view settings, print setup, outline settings, data
validation, conditional formats, notes, threaded comments, hyperlinks,
tables, AutoFilter, sparklines, drawing objects and protection. The schemas
are listed in [FEATURES.md](FEATURES.md). Keeping these as JSON lets new
features be added without touching storage code; structural edits rewrite
references inside them generically (see "Reference adjustment").

## Formula language

### Grammar

Precedence from lowest to highest:

```
comparison   =  <>  <  <=  >  >=
concatenation &
additive     +  -
multiplicative *  /
power        ^          (left associative, as in other spreadsheet programs)
percent      postfix %
unary        prefix + - and the implicit-intersection operator @
range        :          (also space = intersection, comma inside parentheses = union)
postfix      function call  f(...)   spill reference  A1#   LAMBDA call  (...)(args)
```

So `-2^2` is 4 and `=1+2&3` is `"33"`. Operands: numbers, strings with `""`
escapes, `TRUE`/`FALSE`, error literals, array constants `{1,2;3,4}`, cell
and range references (`A1`, `$A$1`, `A:A`, `1:1`, `Sheet 2!A1:B3`,
`'it''s'!A1`), defined names, structured references
(`Table1[Col]`, `Table1[[#Headers],[A]:[C]]`, `[@Col]`), function calls and
`LAMBDA`/`LET` parameters.

The parser (`ns_parse.c`) produces an AST of `NsNode` allocated in the
formula's arena. Function names are resolved at parse time to `NsFunc*`;
unknown names become `#NAME?` when evaluated, not a parse error, so files
with functions this version lacks still load. File-format prefixes
(`_xlfn.`, `_xlfn._xlws.`, `_xlpm.` for LAMBDA parameters) are stripped on
read and added on write according to `FN_XLFN`/`FN_XLWS` flags.

`ns_formula_to_text` serializes a tree back to canonical text; with an offset
it shifts relative references, which is how copy, fill and the editor's
reference adjustment work. References that move off the sheet become
`#REF!`.

### Evaluation

`ns_eval_node` evaluates a tree for a home cell. Important rules:

- **References** evaluate to `NV_REF`; functions that take ranges (the `refs`
  bit mask in `NsFunc`) receive the reference, everything else receives the
  dereferenced value or array (`ns_deref`).
- **Lifting.** Arguments marked scalar in the `scalar` mask are applied
  element-wise when given arrays (`=LEN(A1:A3)` returns a 3×1 array).
  Broadcasting follows array-function rules: a 1×n and an m×1 array combine
  into m×n; mismatched sizes give `#N/A` in the missing positions.
- **Lazy functions** (`IF`, `IFS`, `IFERROR`, `IFNA`, `SWITCH`, `CHOOSE`, `LET`,
  `LAMBDA`) receive unevaluated argument nodes, so only the chosen branch is
  evaluated.
- **Errors** propagate unless a function sets `FN_ERRARGS`.
- **LAMBDA** creates a closure over the current `NsScope` chain; recursion
  through names is limited by `NsEval.calls`.
- **Implicit intersection** (`@`) reduces a range to the cell in the formula's
  row or column, or `#VALUE!`.
- **Lookups** (`VLOOKUP`, `HLOOKUP`, `LOOKUP`, `MATCH`, `XMATCH`, `XLOOKUP`)
  receive their tables as references and read the cells in place: an exact
  search stops at the first match and a binary search reads about log₂(n)
  cells, instead of copying the whole table on every call.

### Dynamic arrays and spills

A formula whose result is an array larger than 1×1 *spills*: the anchor cell
stores the array, and the cells to the right and below display its elements
without having cell records. If any of those cells is non-empty or merged the
anchor shows `#SPILL!` (`NS_F_BLOCKED`). `A1#` refers to the current spill
range of A1. Legacy array formulas (Ctrl+Shift+Enter) store a fixed target
range (`NS_F_CSE`).

## Dependencies and recalculation

Each formula records its *static precedents*: the areas its references,
names and structured references cover (`ns_collect_deps`). `INDIRECT` and
`OFFSET` choose their targets while evaluating, which no index can predict,
so they are volatile and also carry `NS_F_DYNREF`. Volatile formulas (`NOW`,
`RAND`, `INDIRECT`, `OFFSET`, …) run on every recalculation.

### Dependency index

`ns_deps.c` keeps a reverse index from areas to the formulas that read them,
so an edit finds its readers without scanning the book. The cost of an edit
follows the number of formulas it affects, not the size of the workbook.

- **Single cells** are kept in a hash table keyed by sheet, row and column. A
  changed area of up to 4,096 cells is looked up cell by cell; a larger one
  scans the single-cell entries.
- **Ranges** are kept sorted by sheet and first row, with a segment tree over
  their last rows. A query visits only ranges that start at or above the
  changed area's last row and end at or below its first row, then checks
  columns.
- Ranges added since the last sort wait in a pending list that queries scan.
  It is sorted into the tree when it passes an eighth of the sorted ranges,
  and at the end of each recalculation (`ns_deps_settle`), so loading a
  million formulas pays for the sort during the first full calculation
  rather than in the first edit.
- An area is stored once with the list of formulas that read it. Each formula
  remembers where it was registered (`dep_reg`), so changing or deleting a
  formula removes its entries in constant time.

Structural edits (inserting or deleting rows and columns, shifting, moving)
rewrite references, so they register every formula again.

### Recalculation

An edit registers the changed rectangle in `book->changes`. Dirty and
volatile formulas are kept in lists (`book->dirty`, `book->volatiles`), so a
recalculation does not walk the whole book unless a quarter of it or more is
dirty. `ns_recalc`:

1. Marks volatile formulas dirty.
2. **Propagates dirtiness** in waves: the index returns every formula whose
   precedents intersect a changed area; it becomes dirty, and its own cell
   (plus spill area) becomes a changed area for the next wave. A formula also
   depends on a formula whose current spill area overlaps what it reads.
3. **Orders and evaluates** the dirty formulas, starting from them in book
   order so results do not depend on edit history. Each formula is evaluated
   after its dirty precedents using an explicit stack (no recursion on the C
   stack, so a 100,000-cell chain is fine). Formulas on the current path are
   marked `NS_F_ACTIVE`; reaching one again closes a loop.
4. **Repeats** while spill ranges changed size, since cells entering or
   leaving a spill are changes too. `INDIRECT` and `OFFSET` formulas run
   again in every repeat that has changes.

A loop made only of fixed references is a circular reference. A loop that
passes through a spill (A reads the spill area of B) may only reflect B's
previous extent, so it is held as a suspect until B is evaluated. If B's new
spill still overlaps what A reads, the loop is real: B shows 0 and keeps
`NS_F_SPILLCYCLE`, still watching the area it wanted, so it recovers once the
loop is broken.

Evaluation uses one scratch arena per book (`book->eval_arena`), reset after
each formula once its result has been copied out, so a pass over a million
lookups does not hold every range it read. A formula evaluated inside
another (a dirty cell reached through `INDIRECT` or a lookup) leaves the
arena alone, because the formula reading it still holds values there.

`tests/test_recalc.c` checks all of this by applying random edit sequences
and comparing every cell with a full recalculation of the same workbook.

Circular references evaluate deterministically to 0 and the book records the
first cell found (`book->circular`) for the status bar. With iterative
calculation enabled, the formulas in the cycle are re-evaluated up to
`max_iter` times until the largest change is below `max_change`.

Calculation modes: automatic, automatic except data tables, manual (only
explicit Calculate Now/Sheet evaluates).

## Structural edits

`ns_struct.c` implements row/column insert and delete, shifting cells
(down/up/right/left), copy with relative reference shifting, transposition,
skip-blanks and paste operations, and cut (move) which re-targets every
reference to the moved cells.

### Reference adjustment

`NsAdjust` describes an edit. `ns_adjust_tree` rewrites references in a
formula AST: ranges grow or shrink, references into deleted rows become
`#REF!`, and moves re-point references. The same logic is applied to:

- every formula in the book,
- defined names,
- sheet metadata, generically by key: values of keys named `ref`, `sqref`,
  `range` or ending in `Ref`/`Range` are treated as reference lists, values of
  keys starting with `formula` are treated as formulas (`ns_adjust_json`).

So a conditional format on `C2:C100`, a chart range, a hyperlink cell or an
object anchor (`anchorRef`) follows inserted rows without feature-specific
code.

## Undo

`NsSnapshot` captures state at one of three scopes: a rectangle of cells, a
whole sheet (cells, dimensions, merges, metadata) or the whole book (all
sheets, names, book metadata, calculation settings). The command layer picks
the narrowest scope that covers a command (`docs/API.md`), takes the snapshot
before running it, restores it if the command fails, and otherwise keeps it as
the undo record. Undo takes a snapshot of the same scope before restoring, which
becomes the redo record. History is capped at 100 entries and 512 MB.

## Number formats

`ns_numfmt.c` renders format codes: up to four sections
(`positive;negative;zero;text`), conditions (`[>=100]`), colours
(`[Red]`, `[Color10]`), digit placeholders `0 # ?`, thousands separators and
scaling commas, percent, scientific notation, fractions (`# ?/?`),
literal text and escapes, padding `_x`, fill `*x`, elapsed time `[h]:mm`,
date/time tokens (`yyyy m mm mmm mmmm mmmmm d dd ddd dddd h hh m mm s ss AM/PM`,
fractional seconds) and the text placeholder `@`. Entering text such as
`12%`, `$1,200`, `2024-03-01` or `1:30 PM` stores a number and assigns a
matching format (`ns_parse_number_text`).

## Functions

461 functions in 12 categories are registered in `ns_func.c` and implemented
in `fn_math.c`, `fn_stat.c`, `fn_text.c`, `fn_date.c`, `fn_lookup.c`,
`fn_logic.c`, `fn_fin.c` and `fn_eng.c`. Each entry declares its argument
count, category, scalar/reference masks, flags, an argument signature and a
one-line description (used by Insert Function and the argument tips).

Highlights: dynamic arrays (`FILTER SORT SORTBY UNIQUE SEQUENCE RANDARRAY`),
reshaping (`TOCOL TOROW WRAPROWS WRAPCOLS VSTACK HSTACK TAKE DROP CHOOSEROWS
CHOOSECOLS EXPAND`), lookup (`XLOOKUP XMATCH INDEX MATCH VLOOKUP HLOOKUP
LOOKUP OFFSET INDIRECT`), `LAMBDA LET MAP REDUCE SCAN BYROW BYCOL MAKEARRAY
ISOMITTED`, text (`TEXTBEFORE TEXTAFTER TEXTSPLIT TEXTJOIN TEXT VALUE NUMBERVALUE`),
the statistical distributions with their inverses, financial functions
including `XIRR XNPV PRICE YIELD DURATION MDURATION`, engineering functions
(Bessel, complex numbers, base conversion) and database functions. By
category: Statistical 106, Math 81, Financial 46, Engineering 45, Compatibility
39, Lookup 34, Text 33, Date 25, Logical 20, Information 19, Database 12, Web 1.

Every function must have at least one case in `tests/formulas/*.txt`; the
`formulas` test fails otherwise. Expected values were computed independently
(closed forms or a separate implementation), not copied from this engine.
Two documented deviations, where this engine returns the mathematically exact
value: `BESSELJ(1.9, 2)` = 0.329925727692387 and `MDURATION` of the reference
example = 5.73566981391884.

## Limits

| Item              | Limit |
|-------------------|-------|
| Rows × columns    | 1,048,576 × 16,384 |
| Text in a cell    | 32,767 characters |
| Formula nesting   | 200 levels of parentheses and calls (parser `MAX_DEPTH`) |
| Function arguments| 255 |
| LAMBDA call depth | 1,000 nested calls (`MAX_LAMBDA_DEPTH`), then `#NUM!` |
| Undo history      | 100 commands or 512 MB of snapshots |
