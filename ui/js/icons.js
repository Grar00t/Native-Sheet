// Ribbon icons on a 20x20 grid, built from a tiny drawing language:
//   R x y w h        outlined rectangle      F x y w h c   filled rectangle
//   L x1 y1 x2 y2    line                    P d           outlined path
//   Q c d            filled path             C cx cy r     circle (D = filled, colour last)
//   T x y size text  text (bold when size is negative)
// Colours: a = accent, k = current colour, or a #hex value.

const COL = { a: 'var(--accent)', k: 'currentColor', r: '#C0504D', g: '#4E9A4E', b: '#4472C4', o: '#ED7D31', y: '#E6B800', p: '#8064A2', s: '#9A9A9A', w: '#FFFFFF' };
const c = (x) => COL[x] || x;

const ICONS = {
  save: 'R 3 3 14 14|F 6 3 8 5 k|R 6 11 8 6',
  open: 'P M2 6h6l2 2h8v8H2z',
  new: 'P M5 2h7l4 4v12H5z|P M12 2v4h4',
  print: 'R 5 2 10 5|R 2 7 16 7|R 5 11 10 7',
  undo: 'P M8 4L3 8l5 4|P M3 8h9a5 5 0 0 1 0 10H8',
  redo: 'P M12 4l5 4-5 4|P M17 8H8a5 5 0 0 0 0 10h4',
  cut: 'C 6 15 2.5|C 14 15 2.5|L 7.5 13 14 3|L 12.5 13 6 3',
  copy: 'R 6 6 11 12|P M3 14V2h10',
  paste: 'R 4 4 12 14|F 7 2 6 4 a|F 7 9 6 1 s|F 7 12 6 1 s',
  painter: 'R 3 2 13 6|F 3 2 13 6 y|L 15 5 17 5|P M17 5v5H10v3|R 8.5 13 3 6',
  bold: 'T 5 16 -15 B',
  italic: 'T 7 16 15 I',
  underline: 'T 5 13 13 U|L 4 17 16 17',
  dunderline: 'T 5 12 12 U|L 4 15 16 15|L 4 18 16 18',
  strike: 'T 5 15 14 ab|L 3 10 17 10',
  fontcolor: 'T 5 13 -13 A|F 3 15 14 4 r',
  fill: 'P M4 9l6-6 6 6-6 6z|Q y M16 12c1 2 2 3 1 4s-2 0-1-4z|F 2 16 16 3 y',
  borders: 'R 3 3 14 14|L 10 3 10 17|L 3 10 17 10',
  bottomborder: 'P M3 3h14v14H3z|L 3 17 17 17',
  alignl: 'L 3 5 17 5|L 3 9 12 9|L 3 13 17 13|L 3 17 12 17',
  alignc: 'L 3 5 17 5|L 6 9 14 9|L 3 13 17 13|L 6 17 14 17',
  alignr: 'L 3 5 17 5|L 8 9 17 9|L 3 13 17 13|L 8 17 17 17',
  alignt: 'L 3 3 17 3|F 6 5 3 9 k|F 11 5 3 6 k',
  alignm: 'L 3 10 17 10|F 6 4 3 12 k|F 11 6 3 8 k',
  alignb: 'L 3 17 17 17|F 6 6 3 9 k|F 11 9 3 6 k',
  wrap: 'L 3 5 17 5|P M3 10h11a3 3 0 0 1 0 6h-4|P M12 14l-2 2 2 2|L 3 15 7 15',
  merge: 'R 2 5 16 10|P M5 10h10|P M7 8l-2 2 2 2|P M13 8l2 2-2 2',
  indentinc: 'L 9 5 17 5|L 9 9 17 9|L 9 13 17 13|L 3 17 17 17|P M3 7l3 2-3 2',
  indentdec: 'L 9 5 17 5|L 9 9 17 9|L 9 13 17 13|L 3 17 17 17|P M6 7l-3 2 3 2',
  orient: 'T 3 15 10 ab|P M12 15l5-10|P M14 5h3v3',
  currency: 'R 2 5 16 10|C 10 10 3|D 4 10 1 k|D 16 10 1 k',
  percent: 'T 4 15 -14 %',
  comma: 'T 4 15 -13 ,0',
  incdec: 'T 1 12 9 .0|T 8 18 9 .00|P M15 4v6|P M13 8l2 2 2-2',
  decdec: 'T 1 12 9 .00|T 9 18 9 .0|P M16 4v6|P M14 8l2 2 2-2',
  condfmt: 'R 2 3 16 14|F 4 5 5 3 r|F 4 9 8 3 y|F 4 13 11 3 g',
  table: 'R 2 3 16 14|F 2 3 16 4 a|L 2 10 18 10|L 2 13 18 13|L 8 3 8 17',
  cellstyles: 'R 2 3 16 14|F 3 4 6 5 g|F 11 4 6 5 r|F 3 11 6 5 y|F 11 11 6 5 b',
  insert: 'R 2 6 16 12|L 2 12 18 12|F 8 1 4 9 a|F 5.5 3.5 9 4 a',
  delete: 'R 2 6 16 12|L 2 12 18 12|P M7 2l6 6|P M13 2l-6 6',
  format: 'R 2 3 16 14|L 2 8 18 8|L 8 3 8 17|F 10 10 6 5 a',
  autosum: 'T 4 17 -16 Σ',
  filldown: 'R 3 2 14 16|P M10 5v9|P M7 11l3 3 3-3',
  clear: 'P M3 14l7-9 6 5-6 7H6z|L 7 11 12 15|L 3 18 17 18',
  sortfilter: 'T 2 9 8 A|T 2 18 8 Z|P M10 4v13|P M8 15l2 2 2-2|P M12 4h6l-2.5 4v5l-1 1v-6z',
  find: 'C 8 8 5|L 12 12 17 17',
  sortaz: 'T 2 9 8 A|T 2 18 8 Z|P M13 3v14|P M10 14l3 3 3-3',
  sortza: 'T 2 9 8 Z|T 2 18 8 A|P M13 3v14|P M10 14l3 3 3-3',
  filter: 'P M3 4h14l-5 6v6l-4 2v-8z',
  clearfilter: 'P M3 4h10l-4 5v5l-2 1v-6z|P M12 12l5 5|P M17 12l-5 5',
  reapply: 'P M3 4h10l-4 5v5l-2 1v-6z|P M17 10a4 4 0 1 1-1-3|P M17 5v3h-3',
  column: 'F 3 10 3 7 b|F 8 5 3 12 o|F 13 8 3 9 s|L 2 17 18 17',
  bar: 'F 3 3 7 3 b|F 3 8 13 3 o|F 3 13 10 3 s|L 3 2 3 18',
  line: 'P M2 15l5-6 4 3 7-8|L 2 17 18 17',
  area: 'Q b M2 17V12l5-5 4 3 7-6v13z',
  pie: 'Q b M10 10V2a8 8 0 1 1-7.5 5.2z|Q o M10 10L2.5 7.2A8 8 0 0 1 10 2z',
  doughnut: 'C 10 10 7|C 10 10 3.5|Q b M10 3a7 7 0 0 1 7 7h-3.5a3.5 3.5 0 0 0-3.5-3.5z',
  scatter: 'D 5 13 1.4 b|D 8 9 1.4 b|D 11 11 1.4 o|D 14 6 1.4 o|D 16 8 1.4 b|L 2 17 18 17|L 2 2 2 17',
  bubble: 'C 6 12 3|C 13 7 4|C 15 15 2|L 2 18 18 18',
  combo: 'F 3 10 3 7 b|F 8 7 3 10 b|F 13 9 3 8 b|P M2 8l5-4 5 3 6-5',
  histogram: 'F 2 12 4 5 b|F 6 6 4 11 b|F 10 3 4 14 b|F 14 9 4 8 b',
  waterfall: 'F 2 10 3 7 b|F 6 6 3 4 g|F 10 4 3 2 g|F 14 4 3 7 r',
  funnel: 'F 2 3 16 3 b|F 4 8 12 3 b|F 6 13 8 3 b',
  treemap: 'F 2 3 9 14 b|F 12 3 6 8 o|F 12 12 6 5 s',
  sunburst: 'C 10 10 3|C 10 10 7|L 10 3 10 7|L 17 10 13 10|L 5 15 7.8 12.2',
  boxplot: 'R 3 7 5 6|L 3 10 8 10|L 5.5 3 5.5 7|L 5.5 13 5.5 17|R 12 5 5 8|L 12 9 17 9|L 14.5 2 14.5 5|L 14.5 13 14.5 16',
  radar: 'P M10 2l7 5-3 9H6L3 7z|P M10 6l3 3-1 4H8L7 9z',
  stock: 'L 5 3 5 15|F 3.5 6 3 6 g|L 10 5 10 17|F 8.5 8 3 5 r|L 15 2 15 13|F 13.5 4 3 6 g',
  surface: 'P M2 14l5-6 5 3 6-7|P M2 17l5-4 5 2 6-5|L 2 14 2 17|L 18 4 18 13',
  pivot: 'R 2 2 16 16|F 2 2 16 4 a|F 2 2 5 16 a|L 7 10 18 10|L 12 6 12 18',
  recpivot: 'R 2 2 16 16|F 2 2 16 4 a|P M7 12l3 3 6-7',
  picture: 'R 2 4 16 12|P M2 14l5-5 4 4 3-3 4 4|D 13 8 1.5 y',
  shapes: 'R 2 9 8 8|C 13 7 5',
  smartart: 'F 2 8 5 4 a|F 8 8 5 4 a|F 14 8 5 4 a|P M7 10h1|P M13 10h1',
  textbox: 'R 3 3 14 14|T 6 14 10 A',
  link: 'P M9 11a3 3 0 0 0 4 0l3-3a3 3 0 0 0-4-4l-1 1|P M11 9a3 3 0 0 0-4 0l-3 3a3 3 0 0 0 4 4l1-1',
  comment: 'P M3 3h14v10H9l-4 4v-4H3z',
  newcomment: 'P M3 3h14v10H9l-4 4v-4H3z|L 10 5 10 11|L 7 8 13 8',
  note: 'P M3 3h14v10l-4 4H3z|P M13 17v-4h4',
  symbol: 'T 4 16 -15 Ω',
  sparkline: 'R 2 4 16 12|P M4 12l3-4 3 3 3-5 3 2',
  sparkcol: 'R 2 4 16 12|F 4 10 2 4 b|F 7 7 2 7 b|F 10 9 2 5 b|F 13 6 2 8 b',
  winloss: 'R 2 4 16 12|F 4 6 2 4 g|F 7 6 2 4 g|F 10 10 2 4 r|F 13 6 2 4 g',
  slicer: 'R 3 2 14 16|F 5 5 10 3 a|R 5 9 10 3|R 5 13 10 3',
  timeline: 'R 2 6 16 8|F 4 9 3 3 a|F 8 9 3 3 a|R 12 9 3 3',
  fx: 'T 3 15 -13 fx',
  names: 'R 2 4 16 12|T 4 13 8 abc|L 2 8 18 8',
  defname: 'T 2 12 9 [ab]|P M14 14l3 3|R 2 14 9 4',
  traceprec: 'R 2 10 6 6|R 12 3 6 6|P M8 13l5-5|D 8 13 1.5 b',
  tracedep: 'R 2 3 6 6|R 12 10 6 6|P M8 6l5 5|D 13 11 1.5 b',
  noarrows: 'R 2 10 6 6|R 12 3 6 6|P M8 13l5-5|P M12 13l5 5|P M17 13l-5 5',
  showformulas: 'R 2 3 16 14|T 4 14 9 fx',
  errorcheck: 'Q y M10 2l8 15H2z|L 10 8 10 12|D 10 14.5 1 k',
  evaluate: 'R 2 3 16 14|T 3 13 8 (fx)|P M13 16h4',
  calcopts: 'R 3 2 14 16|F 5 4 10 4 a|D 6.5 11 1 k|D 10 11 1 k|D 13.5 11 1 k|D 6.5 14.5 1 k|D 10 14.5 1 k|D 13.5 14.5 1 k',
  calcnow: 'R 3 2 14 16|F 5 4 10 4 a|P M7 13l2 2 4-5',
  getdata: 'R 2 3 10 14|L 2 7 12 7|P M12 10h6|P M15 7l3 3-3 3',
  refresh: 'P M16 10a6 6 0 1 1-2-4.5|P M16 3v4h-4',
  queries: 'R 2 2 16 16|L 2 6 18 6|L 6 6 6 18|P M9 10h6|P M9 13h6',
  validation: 'R 2 3 10 14|P M11 12l3 3 5-7',
  texttocols: 'R 2 4 7 12|R 11 4 7 12|P M9 10h2',
  flashfill: 'R 2 3 16 14|P M11 4l-3 6h4l-3 6',
  removedup: 'R 2 3 7 6|R 2 11 7 6|P M12 11l5 5|P M17 11l-5 5',
  consolidate: 'R 2 2 6 5|R 2 13 6 5|R 12 7 6 6|P M8 5l4 4|P M8 15l4-4',
  whatif: 'R 2 3 16 14|T 7 14 -11 ?',
  forecast: 'P M2 15l4-4 3 2 4-5|P M13 8l5-3|P M13 8l5 1',
  group: 'L 4 3 4 17|L 4 3 7 3|L 4 17 7 17|L 9 6 17 6|L 9 10 17 10|L 9 14 17 14|F 2 9 4 2 k',
  ungroup: 'L 9 6 17 6|L 9 10 17 10|L 9 14 17 14|P M3 7l3 3-3 3',
  subtotal: 'L 3 4 17 4|L 3 8 17 8|F 3 11 14 2 a|L 3 16 17 16',
  analysis: 'P M2 17V8l4 3 4-7 4 5 4-4v12z',
  solver: 'C 10 10 7|C 10 10 3|D 10 10 1 a',
  accessibility: 'D 10 4 1.6 k|P M4 8h12|P M10 8v5l-3 5|P M10 13l3 5',
  protectsheet: 'R 4 9 12 9|P M7 9V6a3 3 0 0 1 6 0v3|D 10 13.5 1.3 k',
  protectbook: 'R 2 3 12 14|R 9 11 9 7|P M11 11v-2a2.5 2.5 0 0 1 5 0v2',
  allowedit: 'R 2 3 12 14|P M10 15l7-7 2 2-7 7h-2z',
  changes: 'R 3 2 14 16|L 6 6 14 6|L 6 10 14 10|L 6 14 10 14|D 15 15 2 r',
  freeze: 'R 2 3 16 14|F 2 3 16 4 b|F 2 3 4 14 b',
  split: 'R 2 3 16 14|L 10 3 10 17|L 2 10 18 10',
  hidewin: 'R 2 3 16 14|L 2 7 18 7|P M5 12l10 0',
  zoom: 'C 8 8 5|L 12 12 17 17|L 6 8 10 8|L 8 6 8 10',
  zoom100: 'C 8 8 5|L 12 12 17 17|T 5.5 10.5 6 1',
  zoomsel: 'C 9 9 5|L 13 13 17 17|R 6 6 6 6',
  newwin: 'R 2 6 11 11|R 7 2 11 11',
  gridlines: 'R 2 3 16 14|L 2 8 18 8|L 2 12 18 12|L 7 3 7 17|L 12 3 12 17',
  headings: 'R 2 3 16 14|F 2 3 16 3 s|F 2 3 3 14 s',
  macros: 'R 2 3 16 14|P M6 13V7l4 4 4-4v6',
  record: 'R 2 3 16 14|D 10 10 3.5 r',
  stoprec: 'R 2 3 16 14|F 7 7 6 6 r',
  pen: 'P M3 17l2-6 9-9 4 4-9 9z|L 12 4 16 8',
  highlighter: 'P M5 13l7-9 4 3-7 9z|F 3 15 9 3 y',
  eraser: 'P M3 13l8-9 6 5-6 7H7z|L 7 9 13 14',
  lasso: 'P M10 4c5 0 8 2 8 5s-3 5-8 5-8-2-8-5 3-5 8-5|P M6 13c-1 2 0 4 2 4',
  inktomath: 'T 2 15 12 x²|P M12 10h6',
  help: 'C 10 10 8|T 7 15 -12 ?',
  keyboard: 'R 1 5 18 10|L 4 12 16 12|D 5 8 .8 k|D 8 8 .8 k|D 11 8 .8 k|D 14 8 .8 k',
  script: 'R 3 2 14 16|P M7 8l-2 2 2 2|P M13 8l2 2-2 2',
  newscript: 'R 3 2 14 16|P M7 8l-2 2 2 2|L 12 8 12 14|L 9 11 15 11',
  margins: 'R 3 2 14 16|R 6 5 8 10',
  orientation: 'R 2 6 16 10|R 6 2 8 16',
  size: 'R 4 2 12 16|P M13 2v3h3',
  printarea: 'R 3 3 14 14|F 6 6 8 8 a',
  breaks: 'R 3 2 14 16|L 3 10 17 10',
  background: 'R 2 3 16 14|P M2 14l5-5 4 4 3-3 4 4',
  printtitles: 'R 3 3 14 14|F 3 3 14 3 a',
  themes: 'C 10 10 7|Q a M10 3a7 7 0 0 1 0 14z',
  colors: 'D 7 8 4 r|D 13 8 4 b|D 10 13 4 g',
  fonts: 'T 3 15 12 Aa',
  insertsheet: 'R 2 4 12 14|L 15 2 15 8|L 12 5 18 5',
  checkbox: 'R 3 3 14 14|P M6 10l3 3 5-6',
  button: 'R 2 6 16 8|F 5 9 10 2 s',
  combo2: 'R 2 6 16 8|P M13 9l2 2 2-2',
  properties: 'R 3 2 14 16|L 6 6 14 6|L 6 10 14 10|L 6 14 14 14',
  equation: 'T 2 15 -12 π',
  share: 'D 5 10 2 k|D 15 5 2 k|D 15 15 2 k|L 5 10 15 5|L 5 10 15 15',
  stats: 'R 3 2 14 16|L 6 7 14 7|L 6 11 14 11|L 6 15 10 15',
  chartsheet: 'R 2 3 16 14|F 5 10 2 5 b|F 9 6 2 9 o|F 13 8 2 7 s',
  movechart: 'R 2 6 10 10|P M10 3h7v7|P M17 3l-7 7',
  switchrc: 'P M4 6h12|P M13 3l3 3-3 3|P M16 14H4|P M7 11l-3 3 3 3',
  selectdata: 'R 2 3 16 14|F 5 6 10 8 a',
  layout: 'R 2 3 16 14|F 4 5 12 2 k|F 4 9 5 6 s',
  addelement: 'R 2 3 16 14|L 10 6 10 14|L 6 10 14 10',
  convert: 'P M3 7h12|P M12 4l3 3-3 3|P M17 13H5|P M8 10l-3 3 3 3',
  resize: 'R 2 3 16 14|R 8 9 10 8',
  rename: 'R 2 6 16 8|L 6 8 6 12',
  watch: 'C 10 10 7|P M10 6v4l3 2',
  goto: 'P M3 10h12|P M11 6l4 4-4 4',
  select: 'P M4 3v13l4-4 3 6 2-1-3-6h5z',
  normalview: 'R 2 3 16 14|L 2 8 18 8|L 2 12 18 12|L 7 3 7 17|L 12 3 12 17',
  layoutview: 'R 4 2 12 16|L 6 5 14 5|L 6 8 14 8|L 6 11 14 11',
  breakview: 'R 2 2 16 16|L 10 2 10 18|L 2 10 18 10',
  workbookstats: 'R 2 3 16 14|F 5 11 2 4 a|F 9 8 2 7 a|F 13 6 2 9 a',
  translate: 'T 2 12 9 A|T 10 17 9 文',
  recover: 'P M3 10a7 7 0 1 0 2-5|P M3 3v4h4|P M10 6v4l3 2',
};

const ATTR = 'fill="none" stroke="currentColor" stroke-width="1.3" stroke-linecap="round" stroke-linejoin="round"';

function part(s) {
  const t = s.trim().split(/\s+/);
  const op = t[0];
  switch (op) {
    case 'R': return `<rect x="${t[1]}" y="${t[2]}" width="${t[3]}" height="${t[4]}" rx=".8"/>`;
    case 'F': return `<rect x="${t[1]}" y="${t[2]}" width="${t[3]}" height="${t[4]}" stroke="none" style="fill:${c(t[5])}"/>`;
    case 'L': return `<line x1="${t[1]}" y1="${t[2]}" x2="${t[3]}" y2="${t[4]}"/>`;
    case 'P': return `<path d="${s.trim().slice(2)}"/>`;
    case 'Q': return `<path stroke="none" style="fill:${c(t[1])}" d="${s.trim().slice(3 + t[1].length)}"/>`;
    case 'C': return `<circle cx="${t[1]}" cy="${t[2]}" r="${t[3]}"/>`;
    case 'D': return `<circle cx="${t[1]}" cy="${t[2]}" r="${t[3]}" stroke="none" style="fill:${c(t[4] || 'k')}"/>`;
    case 'T': {
      const size = +t[3];
      const text = t.slice(4).join(' ').replace(/&/g, '&amp;').replace(/</g, '&lt;');
      return `<text x="${t[1]}" y="${t[2]}" font-size="${Math.abs(size)}" font-weight="${size < 0 ? 700 : 400}" stroke="none" fill="currentColor" font-family="Segoe UI, Arial, sans-serif">${text}</text>`;
    }
    default: return '';
  }
}

const cache = new Map();

// Returns SVG markup for a named icon (static, trusted content).
export function icon(name) {
  if (cache.has(name)) return cache.get(name);
  const def = ICONS[name] || ICONS.properties;
  const svg = `<svg viewBox="0 0 20 20" ${ATTR} aria-hidden="true">${def.split('|').map(part).join('')}</svg>`;
  cache.set(name, svg);
  return svg;
}
