# Browser interface

Source: `ui/`. Plain HTML, CSS and ES modules with no frameworks, build step
or third-party code. The files are compiled into the executable
(`cmake/embed_assets.cmake`); `--ui-dir ui` serves them from disk instead so
a change only needs a browser reload.

The interface holds no workbook state of its own. Everything it shows comes
from the command API ([API.md](API.md)) and every edit is a command; the
browser keeps only view state (scroll position, selection per sheet) and
preferences.

## Modules

| Module | Responsibility |
|--------|----------------|
| `index.html` | page skeleton: title bar, ribbon, formula bar, grid, side pane, sheet tabs, status bar |
| `app.css` | design tokens, light and dark themes, layout, print rules |
| `js/app.js` | `App` controller: start-up, command execution, selection, editing, clipboard, context menus, sheet tabs, polling |
| `js/grid.js` | `Grid`: canvas rendering, data windows, hit testing, mouse and scroll handling |
| `js/editor.js` | `Editor`: in-cell and formula-bar editing, point mode, reference colouring, autocomplete, argument tips |
| `js/ribbon.js` | `Ribbon` (tabs, groups, contextual tabs, collapse) and `Menus` (drop-down and context menus) |
| `js/dialogs.js` | dialog framework and the cell, find, sort, rules, names, functions, protection and page setup dialogs |
| `js/dialogs2.js` | charts, tables, PivotTables, data tools, what-if analysis, Solver, forecast, analysis tools, get data, macros, sparklines, slicers, controls |
| `js/panes.js` | side panes: comments, changes, versions, accessibility, PivotTable fields, queries and the query editor, scripts, chart and shape format, selection, watch window, help |
| `js/objects.js` | `Objects`: charts, shapes, text boxes, pictures, SmartArt, slicers, timelines, form controls and ink, positioned over the grid |
| `js/charts.js` | SVG chart renderer for 30 chart types, palettes, thumbnails |
| `js/backstage.js` | File view: new, open (with a folder browser), save, export, print, info, options |
| `js/icons.js` | icon set described as a compact path language and rendered to inline SVG |
| `js/api.js` | token handling and the `fetch` wrappers |
| `js/util.js` | DOM builder `el()`, A1 conversion, colour helpers, TSV parsing |

`app.js` is the only module that knows all the others. The others receive
the `App` instance and call back into it (`app.exec`, `app.grid`,
`app.editor`).

## Command flow

```
user action ──▶ App.exec(cmd, args) ──▶ POST /api/<cmd> ──▶ ns_api_call
                       │                                         │
                       ◀──────────── { ok, version, ... } ◀──────┘
                       ▼
               App.afterChange: reload state; if the version changed,
               refetch the grid's data windows and chart data; re-render
               title, tabs, ribbon state and open panes
```

Errors come back as HTTP statuses and are shown as toasts, except two that
change the flow: 409 (data validation) opens the Stop / Warning /
Information box and resends with `force` when the user continues, and 423
shows the Protected View bar.

`App.poll()` runs every 1.5 s while the page is visible. It reports this
window's selection and receives the other windows' selections (drawn as
coloured outlines with initials in the title bar). When the version differs
from the grid's, it reloads exactly as after a local edit, unless the user
is editing a cell, dragging or has a dialog open.

## Grid rendering

The grid is one `<canvas>` scaled by `devicePixelRatio`. Scrolling moves by
whole rows and columns (`top` and `left` are indexes, not pixels), so drawing
cost depends on the window size and never on the sheet size.

- **Layout** (`layout()`): from `top`/`left`, the frozen panes, row heights
  and column widths (only non-default sizes are sent by the server), compute
  the visible rows and columns with their pixel offsets. Hidden and filtered
  rows have zero height.
- **Data windows** (`ensureData()`): the cells needed are the visible
  rectangle plus 2 rows and 12 columns, and separately each frozen quadrant.
  Rectangles not already covered are requested with `view`, grown by one
  screen height and half a screen width so that small scrolls need no
  request. The last 12 windows are kept. A changed version replaces all of
  them.
- **Drawing** (`draw()`, coalesced with `requestAnimationFrame`): fills
  (style, table style band, conditional format), gridlines, borders, text
  (number formats are applied by the server; the client handles alignment,
  wrapping, rotation, shrink-to-fit, overflow into empty neighbours and
  `####` for numbers that do not fit), data bars and icons, sparklines,
  spill and copy outlines, the selection with its fill handle, formula
  reference highlights, trace arrows, invalid-data circles, page breaks, then
  headers and outline buttons.
- **Overlays**: drop-down buttons (filter, validation list), the cell editor
  and the objects layer are DOM elements positioned over the canvas after
  each draw.

Hit testing (`hit()`) maps a point to a cell, header, header edge (resize),
fill handle, outline button or selection border (move), and the mouse
handlers implement selection, extension with Shift, multi-area with Ctrl,
drag-fill, drag-move, resize and auto-scroll.

## Editing

`Editor` is a `<textarea>` placed over the active cell (with the browser's
spell checking), mirrored in the formula bar. In a formula, it:

- enters point mode where a reference may follow (after `=`, an operator, `(`
  or `,`), so arrow keys and clicks insert or extend a reference;
- colours each reference and outlines the referenced range in the same
  colour on the grid;
- cycles `$` anchoring with F4 and replaces a selected part with its value
  with F9 (the `evaluate` command);
- completes function names, defined names and table names, and shows the
  signature of the function around the cursor with the current argument in
  bold.

Commit moves the selection first and sends `set` afterwards, so typing
continues in the next cell without waiting for the server.

## Objects

Objects live in sheet metadata (`objects`, see FEATURES.md) and are
rendered as absolutely positioned elements in `#objects`, anchored to a cell
plus an offset so they move with row and column changes. Charts fetch
`chartData` once per data version and render SVG; slicers and timelines read
the PivotTable cache; ink strokes are SVG paths. Dragging and resizing
update the element locally and send one `object update` on release.

## Dialogs and panes

`dialog()` builds a modal or modeless box with a title, body, buttons and
optional help. It focuses the first control, keeps Tab inside a modal
dialog, runs the primary button on Enter, closes on Escape, can be dragged
by its title, and returns focus to the grid when the last dialog closes. A
button that throws keeps the dialog open and shows the message in it.
Reference inputs (`refInput`) take the current grid selection with one
click. Panes are a single docked side panel whose content is rebuilt by
`Panes`. Open panes refresh after each change.

## Printing

File > Print asks `printLayout` for the page rectangles, builds each page as
an HTML table in a hidden print container (fonts, fills, borders, merges,
headers and footers with `&P`, `&N`, `&D`, `&T`, `&F`, `&A`), and calls
`window.print()`. `@media print` rules in `app.css` hide everything else.

## Ribbon fitting

`Ribbon.fit()` runs after each render and on every resize. While the ribbon
is wider than the window it compacts groups from the right: their large
buttons become one-line icon-and-label rows, three to a column. Whatever
still does not fit scrolls horizontally, and a fade on the clipped edge
shows that more commands are there. Menu carets on large buttons follow the
label text, so a two-line label never pushes a caret into the group name.

## Visual system

The chrome borrows from the ledger pad that spreadsheets descend from:
green-grey ruled paper (`--paper`, `--header-bg`), blue-black ink for text
(`--text`), an iron-gall indigo for selection, focus and active controls
(`--accent`), and the accountant's red double rule (`--ledger-red`) drawn
under the title bar and under the active sheet's tab, the way a final total
is ruled off. Cells are never tinted; they belong to the document. Type is
the system sans-serif for controls and a locally installed book face
(`--font-display`: Iowan Old Style, Charter, Cambria or Georgia, whichever
exists) for the document title, dialog and pane titles and the File view.
No font or image is downloaded. Figures in the status bar are tabular so
values do not shift as they change.

## Theme and preferences

Colours, spacing and type are CSS custom properties on `:root`. The dark
theme redefines them under `[data-theme="dark"]` and, when no theme is
chosen, under `prefers-color-scheme: dark`. Cell colours are document
colours and are not inverted. The theme, formula bar visibility, the status
bar statistics and the direction Enter moves are stored in `localStorage`
(`native-sheet-prefs`). Reading and writing are wrapped so that blocked
storage only loses those settings.

## Accessibility

Ribbon commands are buttons with labels and tooltips. Menus and dialogs
support the keyboard (arrows, Enter, Escape, Tab). Focus is always visible,
and the status bar reports the result of the accessibility checker. The
grid itself is a canvas. The name box, formula bar and keyboard navigation
(arrows, Ctrl+Arrow, Page Up/Down, Ctrl+Home/End, F5 Go To) are the
non-visual route to cell contents.
