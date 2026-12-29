// DOM and reference helpers shared by the UI modules. User-provided text is
// always inserted with textContent, never as HTML.

export const MAX_ROWS = 1048576;
export const MAX_COLS = 16384;

export function el(tag, attrs, ...kids) {
  const e = document.createElement(tag);
  if (attrs) {
    for (const [k, v] of Object.entries(attrs)) {
      if (v === undefined || v === null || v === false) continue;
      if (k === 'class') e.className = v;
      else if (k === 'text') e.textContent = v;
      else if (k === 'style' && typeof v === 'object') Object.assign(e.style, v);
      else if (k.startsWith('on') && typeof v === 'function') e.addEventListener(k.slice(2), v);
      else if (k === 'html') e.innerHTML = v; // only for trusted, static markup (icons)
      else if (v === true) e.setAttribute(k, '');
      else e.setAttribute(k, v);
    }
  }
  for (const k of kids.flat()) {
    if (k === null || k === undefined || k === false) continue;
    e.append(k instanceof Node ? k : document.createTextNode(String(k)));
  }
  return e;
}

export function colName(c) {
  let s = '';
  c += 1;
  while (c > 0) {
    const m = (c - 1) % 26;
    s = String.fromCharCode(65 + m) + s;
    c = Math.floor((c - 1) / 26);
  }
  return s;
}

export function colIndex(s) {
  let c = 0;
  for (const ch of s.toUpperCase()) {
    const v = ch.charCodeAt(0) - 64;
    if (v < 1 || v > 26) return -1;
    c = c * 26 + v;
  }
  return c - 1;
}

export function a1(r, c) { return colName(c) + (r + 1); }

export function rectA1(rc) {
  const [r1, c1, r2, c2] = rc;
  if (r1 === 0 && r2 === MAX_ROWS - 1) return colName(c1) + ':' + colName(c2);
  if (c1 === 0 && c2 === MAX_COLS - 1) return (r1 + 1) + ':' + (r2 + 1);
  if (r1 === r2 && c1 === c2) return a1(r1, c1);
  return a1(r1, c1) + ':' + a1(r2, c2);
}

export function quoteSheet(name) {
  return /^[A-Za-z_][A-Za-z0-9_.]*$/.test(name) && !/^[A-Za-z]{1,3}[0-9]+$/.test(name) ? name : "'" + name.replace(/'/g, "''") + "'";
}

// Parses "A1", "A1:B5", "A:C", "3:5" (no sheet). Returns [r1,c1,r2,c2] or null.
export function parseRange(text) {
  const t = text.trim().replace(/\$/g, '');
  let m = /^([A-Za-z]{1,3})(\d{1,7})(?::([A-Za-z]{1,3})(\d{1,7}))?$/.exec(t);
  if (m) {
    const c1 = colIndex(m[1]), r1 = +m[2] - 1;
    const c2 = m[3] ? colIndex(m[3]) : c1, r2 = m[4] ? +m[4] - 1 : r1;
    if (c1 < 0 || c2 < 0 || r1 < 0 || r2 < 0 || r1 >= MAX_ROWS || r2 >= MAX_ROWS || c1 >= MAX_COLS || c2 >= MAX_COLS) return null;
    return [Math.min(r1, r2), Math.min(c1, c2), Math.max(r1, r2), Math.max(c1, c2)];
  }
  m = /^([A-Za-z]{1,3}):([A-Za-z]{1,3})$/.exec(t);
  if (m) {
    const c1 = colIndex(m[1]), c2 = colIndex(m[2]);
    if (c1 < 0 || c2 < 0 || c1 >= MAX_COLS || c2 >= MAX_COLS) return null;
    return [0, Math.min(c1, c2), MAX_ROWS - 1, Math.max(c1, c2)];
  }
  m = /^(\d{1,7}):(\d{1,7})$/.exec(t);
  if (m) {
    const r1 = +m[1] - 1, r2 = +m[2] - 1;
    if (r1 < 0 || r2 < 0 || r1 >= MAX_ROWS || r2 >= MAX_ROWS) return null;
    return [Math.min(r1, r2), 0, Math.max(r1, r2), MAX_COLS - 1];
  }
  return null;
}

// Splits "Sheet 2!A1:B3" or "'My sheet'!A1" into {sheet, ref}.
export function splitSheet(text) {
  const t = text.trim();
  if (t.startsWith("'")) {
    let i = 1, name = '';
    while (i < t.length) {
      if (t[i] === "'" && t[i + 1] === "'") { name += "'"; i += 2; continue; }
      if (t[i] === "'") break;
      name += t[i++];
    }
    if (t[i + 1] === '!') return { sheet: name, ref: t.slice(i + 2) };
    return { sheet: null, ref: t };
  }
  const bang = t.lastIndexOf('!');
  if (bang > 0) return { sheet: t.slice(0, bang), ref: t.slice(bang + 1) };
  return { sheet: null, ref: t };
}

export function clamp(v, a, b) { return v < a ? a : v > b ? b : v; }

export function debounce(fn, ms) {
  let t = 0;
  return (...args) => { clearTimeout(t); t = setTimeout(() => fn(...args), ms); };
}

export function rectContains(rc, r, c) { return r >= rc[0] && r <= rc[2] && c >= rc[1] && c <= rc[3]; }
export function rectsIntersect(a, b) { return a[0] <= b[2] && a[2] >= b[0] && a[1] <= b[3] && a[3] >= b[1]; }
export function normRect(r1, c1, r2, c2) { return [Math.min(r1, r2), Math.min(c1, c2), Math.max(r1, r2), Math.max(c1, c2)]; }

// Office-style palette: theme colours with tints/shades, plus standard colours.
export const THEME_COLORS = ['#FFFFFF', '#000000', '#E7E6E6', '#44546A', '#4472C4', '#ED7D31', '#A5A5A5', '#FFC000', '#5B9BD5', '#70AD47'];
export const STANDARD_COLORS = ['#C00000', '#FF0000', '#FFC000', '#FFFF00', '#92D050', '#00B050', '#00B0F0', '#0070C0', '#002060', '#7030A0'];

export function shade(hex, amount) {
  // amount > 0 lightens toward white, < 0 darkens toward black
  const n = parseInt(hex.slice(1), 16);
  let r = (n >> 16) & 255, g = (n >> 8) & 255, b = n & 255;
  const f = (x) => Math.round(amount >= 0 ? x + (255 - x) * amount : x * (1 + amount));
  r = f(r); g = f(g); b = f(b);
  return '#' + ((1 << 24) | (r << 16) | (g << 8) | b).toString(16).slice(1).toUpperCase();
}

export function toast(msg, isError) {
  const t = document.getElementById('toast');
  t.textContent = msg;
  t.classList.toggle('error', !!isError);
  t.hidden = false;
  clearTimeout(toast.timer);
  toast.timer = setTimeout(() => { t.hidden = true; }, isError ? 5000 : 2600);
}

export function fmtNum(n, digits = 10) {
  if (!isFinite(n)) return String(n);
  const a = Math.abs(n);
  if (a !== 0 && (a >= 1e11 || a < 1e-9)) return n.toExponential(4).replace('e+', 'E+').replace('e-', 'E-');
  return String(+n.toPrecision(digits));
}

// Tab-separated text (Excel clipboard format) to rows of strings.
export function parseTSV(text) {
  const rows = [];
  let row = [], field = '', i = 0, q = false;
  while (i < text.length) {
    const ch = text[i];
    if (q) {
      if (ch === '"') {
        if (text[i + 1] === '"') { field += '"'; i += 2; continue; }
        q = false; i++; continue;
      }
      field += ch; i++; continue;
    }
    if (ch === '"' && field === '') { q = true; i++; continue; }
    if (ch === '\t') { row.push(field); field = ''; i++; continue; }
    if (ch === '\r' || ch === '\n') {
      row.push(field); rows.push(row); row = []; field = '';
      if (ch === '\r' && text[i + 1] === '\n') i++;
      i++; continue;
    }
    field += ch; i++;
  }
  if (field !== '' || row.length) { row.push(field); rows.push(row); }
  return rows;
}

export function download(blob, name) {
  const url = URL.createObjectURL(blob);
  const a = el('a', { href: url, download: name });
  document.body.append(a);
  a.click();
  a.remove();
  setTimeout(() => URL.revokeObjectURL(url), 2000);
}

export function initials(name) {
  const p = String(name || '?').trim().split(/\s+/);
  return ((p[0] || '?')[0] + (p.length > 1 ? p[p.length - 1][0] : '')).toUpperCase();
}

// Table style families: Light/Medium/Dark N; the accent repeats every 7.
export const TABLE_STYLE_COLORS = ['#000000', '#4472C4', '#ED7D31', '#A5A5A5', '#FFC000', '#5B9BD5', '#70AD47'];
export function tableStyleInfo(name) {
  const m = /TableStyle(Light|Medium|Dark)(\d+)/.exec(name || 'TableStyleMedium2');
  if (!m) return { kind: 'Medium', color: '#4472C4', n: 2 };
  const n = +m[2];
  return { kind: m[1], color: TABLE_STYLE_COLORS[(n - 1) % 7], n };
}
