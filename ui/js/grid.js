// Canvas worksheet grid: geometry, data windows, rendering and pointer
// interaction. Scrolling is row/column based (like other spreadsheet
// programs), so a million rows never become a million DOM pixels.

import { api } from './api.js';
import { MAX_ROWS, MAX_COLS, colName, clamp, rectContains, normRect, parseRange, tableStyleInfo, shade } from './util.js';

const KEY = (r, c) => r * 16384 + c;
function gridDimension(token, fallback) {
  const value = parseFloat(getComputedStyle(document.documentElement).getPropertyValue(token));
  return Number.isFinite(value) ? value : fallback;
}
const FONT_FALLBACK = '"Segoe UI", Calibri, Carlito, Arial, sans-serif';
const BORDER_W = { thin: 1, hair: 1, dotted: 1, dashed: 1, dashDot: 1, dashDotDot: 1, medium: 2, mediumDashed: 2, mediumDashDot: 2, mediumDashDotDot: 2, slantDashDot: 2, thick: 3, double: 3 };
const BORDER_DASH = { dotted: [1, 2], hair: [1, 1], dashed: [4, 2], mediumDashed: [6, 3], dashDot: [5, 2, 1, 2], mediumDashDot: [6, 2, 2, 2], dashDotDot: [5, 2, 1, 2, 1, 2], mediumDashDotDot: [6, 2, 2, 2, 2, 2], slantDashDot: [7, 2, 3, 2] };
const ICON_SETS = {
  '3TrafficLights1': ['#E74C3C', '#F1C40F', '#2ECC71'],
  '3Arrows': ['#E74C3C', '#F1C40F', '#2ECC71'],
  '3Symbols': ['#E74C3C', '#F1C40F', '#2ECC71'],
  '4TrafficLights': ['#333333', '#E74C3C', '#F1C40F', '#2ECC71'],
  '5Arrows': ['#E74C3C', '#F39C12', '#F1C40F', '#9ACD32', '#2ECC71'],
  '3Flags': ['#E74C3C', '#F1C40F', '#2ECC71'],
};

// Shortens a General-format number to fit `avail` pixels: fewer decimals
// first (152474.75 -> 152474.8 -> 152475), then scientific notation
// (1.5E+05). Returns null when even the shortest form does not fit.
export function fitGeneral(text, avail, measure) {
  const n = Number(text);
  if (!Number.isFinite(n) || /[^0-9eE.+-]/.test(text)) return null;
  const sci = (p) => {
    const [m, e] = n.toExponential(p).split('e');
    const exp = Math.abs(+e);
    return m.replace(/\.?0+$/, '') + 'E' + (+e < 0 ? '-' : '+') + (exp < 10 ? '0' : '') + exp;
  };
  if (!/[eE]/.test(text)) {
    const dot = text.indexOf('.');
    const decimals = dot < 0 ? 0 : text.length - dot - 1;
    for (let d = decimals - 1; d >= 0; d--) {
      const s = n.toFixed(d).replace(/(\.\d*?)0+$/, '$1').replace(/\.$/, '');
      if (s === '0' || s === '-0') break; // small numbers keep their digits in scientific form
      if (measure(s) <= avail) return s;
    }
  }
  for (let p = 5; p >= 0; p--) {
    const s = sci(p);
    if (measure(s) <= avail) return s;
  }
  return null;
}

export class Grid {
  constructor(app, wrap) {
    this.app = app;
    this.wrap = wrap;
    this.canvas = wrap.querySelector('#grid');
    this.ctx = this.canvas.getContext('2d');
    this.overlay = wrap.querySelector('#grid-overlay');
    this.objectsEl = wrap.querySelector('#objects');
    this.vthumb = document.getElementById('vthumb');
    this.hthumb = document.getElementById('hthumb');
    this.sheetId = 0;
    this.info = null; // sheet metadata from the server
    this.rowDims = new Map();
    this.colDims = new Map();
    this.cells = new Map();
    this.cf = new Map();
    this.sparks = new Map();
    this.styles = new Map();
    this.windows = [];
    this.version = -1;
    this.zoom = 1;
    this.top = 0;
    this.left = 0;
    this.sel = { ranges: [[0, 0, 0, 0]], active: [0, 0], anchor: [0, 0] };
    this.highlights = []; // formula reference highlights [{rect, color}]
    this.arrows = []; // trace arrows [{from: rect, to: [r, c]}]
    this.circles = []; // invalid data circles [[r, c]]
    this.tables = [];
    this.copyRect = null;
    this.clients = [];
    this.pages = null;
    this.drag = null;
    this.frameRequested = false;
    this.fetching = null;
    this.measureCtx = document.createElement('canvas').getContext('2d');
    this.dpr = window.devicePixelRatio || 1;
    this.width = 0;
    this.height = 0;
    this.installEvents();
    new ResizeObserver(() => this.resize()).observe(wrap);
  }

  // ---------------------------------------------------------------- sheet

  async loadSheet(id, keepView) {
    const changed = id !== this.sheetId;
    this.sheetId = id;
    if (changed && !keepView) {
      const v = this.app.viewState.get(id);
      this.top = v ? v.top : 0;
      this.left = v ? v.left : 0;
      this.sel = v ? JSON.parse(JSON.stringify(v.sel)) : { ranges: [[0, 0, 0, 0]], active: [0, 0], anchor: [0, 0] };
      this.cells = new Map();
      this.cf = new Map();
      this.sparks = new Map();
      this.windows = [];
      this.copyRectSheet = this.copyRect ? this.copyRectSheet : 0;
    }
    await this.refresh(true);
  }

  saveViewState() {
    if (this.sheetId) this.app.viewState.set(this.sheetId, { top: this.top, left: this.left, sel: JSON.parse(JSON.stringify(this.sel)) });
  }

  async refresh(force) {
    const info = await api('sheet', { sheet: this.sheetId });
    this.applyInfo(info);
    this.windows = [];
    await this.ensureData(true);
    this.app.objects.render();
    this.render();
  }

  applyInfo(info) {
    this.info = info;
    this.rowDims = new Map();
    this.colDims = new Map();
    for (const [i, size, hidden, level, filtered, style] of info.rows) this.rowDims.set(i, { size, hidden, level, filtered, style });
    for (const [i, size, hidden, level, filtered, style] of info.cols) this.colDims.set(i, { size, hidden, level, filtered, style });
    for (const [id, st] of Object.entries(info.styles || {})) this.styles.set(+id, st);
    const view = info.meta.view || {};
    this.zoom = (view.zoom || 100) / 100;
    const fz = view.freeze || {};
    this.frozenRows = fz.rows || 0;
    this.frozenCols = fz.cols || 0;
    if (this.top < this.frozenRows) this.top = this.frozenRows;
    if (this.left < this.frozenCols) this.left = this.frozenCols;
    this.showGrid = view.gridlines !== false;
    this.showHeadings = view.headings !== false;
    this.viewMode = view.mode || 'normal';
    this.merges = info.merges || [];
    this.maxRowLevel = 0;
    this.maxColLevel = 0;
    for (const d of this.rowDims.values()) this.maxRowLevel = Math.max(this.maxRowLevel, d.level);
    for (const d of this.colDims.values()) this.maxColLevel = Math.max(this.maxColLevel, d.level);
    this.filter = info.meta.filter || null;
    this.filterRect = null;
    if (this.filter) {
      const m = /^\$?([A-Z]+)\$?(\d+):\$?([A-Z]+)\$?(\d+)$/i.exec(this.filter.ref || '');
      if (m) {
        const toC = (s) => [...s.toUpperCase()].reduce((a, ch) => a * 26 + ch.charCodeAt(0) - 64, 0) - 1;
        this.filterRect = [+m[2] - 1, toC(m[1]), +m[4] - 1, toC(m[3])];
      }
    }
    this.noteRefs = new Map();
    for (const n of info.meta.notes || []) this.noteRefs.set(n.ref, { kind: 'note', data: n });
    for (const n of info.meta.comments || []) this.noteRefs.set(n.ref, { kind: 'comment', data: n });
    this.links = new Map();
    for (const l of info.meta.links || []) this.links.set(l.ref, l);
    this.tables = (info.meta.tables || []).map((t) => ({ t, rect: parseRange(t.ref || ''), style: tableStyleInfo(t.style) })).filter((x) => x.rect);
    if (this.viewMode !== 'normal') this.loadPages();
    else this.pages = null;
  }

  async loadPages() {
    try {
      this.pages = await api('printLayout', { sheet: this.sheetId });
      this.render();
    } catch (e) { this.pages = null; }
  }

  // ------------------------------------------------------------- geometry

  defRowH() { return this.info ? this.info.defRowH || 20 : 20; }
  defColW() { return this.info ? this.info.defColW || 64 : 64; }
  rowH(r) {
    const d = this.rowDims.get(r);
    if (!d) return this.defRowH() * this.zoom;
    if (d.hidden) return 0;
    return (d.size || this.defRowH()) * this.zoom;
  }
  colW(c) {
    const d = this.colDims.get(c);
    if (!d) return this.defColW() * this.zoom;
    if (d.hidden) return 0;
    return (d.size || this.defColW()) * this.zoom;
  }
  outlineW() { return this.maxRowLevel ? (this.maxRowLevel + 1) * 14 + 4 : 0; }
  outlineH() { return this.maxColLevel ? (this.maxColLevel + 1) * 14 + 4 : 0; }
  headerW() {
    if (!this.showHeadings) return this.outlineW();
    this.ctx.font = `${11 * Math.max(this.zoom, 0.6)}px ${FONT_FALLBACK}`;
    const last = this.top + 60;
    return Math.ceil(Math.max(gridDimension('--ns-row-gutter', 48), this.ctx.measureText(String(last + 1)).width + 16)) + this.outlineW();
  }
  headerH() { return (this.showHeadings ? Math.round(gridDimension('--ns-column-header', 26) * Math.max(this.zoom, 0.6)) : 0) + this.outlineH(); }

  // Visible rows: frozen rows then scrollable rows from `top`.
  layout() {
    const hw = this.headerW(), hh = this.headerH();
    const rows = [], cols = [];
    let y = hh;
    for (let r = 0; r < this.frozenRows; r++) { const h = this.rowH(r); rows.push({ r, y, h, frozen: true }); y += h; }
    this.frozenY = y;
    for (let r = this.top; r < MAX_ROWS && y < this.height; r++) { const h = this.rowH(r); rows.push({ r, y, h }); y += h; }
    let x = hw;
    for (let c = 0; c < this.frozenCols; c++) { const w = this.colW(c); cols.push({ c, x, w, frozen: true }); x += w; }
    this.frozenX = x;
    for (let c = this.left; c < MAX_COLS && x < this.width; c++) { const w = this.colW(c); cols.push({ c, x, w }); x += w; }
    this.L = { rows, cols, hw, hh };
    return this.L;
  }

  // Pixel rectangle of a cell (merged areas included) relative to the canvas.
  cellRect(r, c, noMerge) {
    let r2 = r, c2 = c;
    if (!noMerge) {
      const m = this.mergeAt(r, c);
      if (m) { r = m[0]; c = m[1]; r2 = m[2]; c2 = m[3]; }
    }
    const y = this.rowY(r), x = this.colX(c);
    let h = 0, w = 0;
    for (let i = r; i <= r2 && i - r < 2000; i++) h += this.rowH(i);
    for (let i = c; i <= c2 && i - c < 500; i++) w += this.colW(i);
    return { x, y, w, h };
  }

  rowY(r) {
    const L = this.L || this.layout();
    if (r < this.frozenRows) {
      let y = L.hh;
      for (let i = 0; i < r; i++) y += this.rowH(i);
      return y;
    }
    let y = this.frozenY;
    if (r >= this.top) { for (let i = this.top; i < r && y < this.height + 5000; i++) y += this.rowH(i); }
    else { for (let i = this.top - 1; i >= r && y > -5000; i--) y -= this.rowH(i); }
    return y;
  }

  colX(c) {
    const L = this.L || this.layout();
    if (c < this.frozenCols) {
      let x = L.hw;
      for (let i = 0; i < c; i++) x += this.colW(i);
      return x;
    }
    let x = this.frozenX;
    if (c >= this.left) { for (let i = this.left; i < c && x < this.width + 5000; i++) x += this.colW(i); }
    else { for (let i = this.left - 1; i >= c && x > -5000; i--) x -= this.colW(i); }
    return x;
  }

  mergeAt(r, c) {
    for (const m of this.merges) if (r >= m[0] && r <= m[2] && c >= m[1] && c <= m[3]) return m;
    return null;
  }

  visibleRect() {
    const L = this.L || this.layout();
    const rs = L.rows.filter((x) => !x.frozen), cs = L.cols.filter((x) => !x.frozen);
    return [this.top, this.left, rs.length ? rs[rs.length - 1].r : this.top, cs.length ? cs[cs.length - 1].c : this.left];
  }

  // ------------------------------------------------------------------ data

  neededRects() {
    const L = this.layout();
    const lastR = L.rows.length ? L.rows[L.rows.length - 1].r : this.top;
    const lastC = L.cols.length ? L.cols[L.cols.length - 1].c : this.left;
    const r1 = Math.max(0, this.top - 2), r2 = Math.min(MAX_ROWS - 1, lastR + 2);
    const c1 = Math.max(0, this.left - 12), c2 = Math.min(MAX_COLS - 1, lastC + 12);
    const out = [[r1, c1, r2, c2]];
    if (this.frozenRows) out.push([0, c1, this.frozenRows - 1, c2]);
    if (this.frozenCols) out.push([r1, 0, r2, this.frozenCols - 1]);
    if (this.frozenRows && this.frozenCols) out.push([0, 0, this.frozenRows - 1, this.frozenCols - 1]);
    return out;
  }

  covered(rc) {
    return this.windows.some((w) => rc[0] >= w[0] && rc[1] >= w[1] && rc[2] <= w[2] && rc[3] <= w[3]);
  }

  async ensureData(replace) {
    const need = this.neededRects().filter((rc) => replace || !this.covered(rc));
    if (!need.length) return;
    // Fetch with a margin so small scrolls stay in the window.
    const grown = need.map(([r1, c1, r2, c2]) => {
      const h = r2 - r1 + 1, w = c2 - c1 + 1;
      return [Math.max(0, r1 - h), Math.max(0, c1 - Math.ceil(w / 2)), Math.min(MAX_ROWS - 1, r2 + h), Math.min(MAX_COLS - 1, c2 + Math.ceil(w / 2))];
    });
    const sheet = this.sheetId;
    const results = await Promise.all(grown.map((rect) => api('view', { sheet, rect }).catch(() => null)));
    if (sheet !== this.sheetId) return;
    const cells = replace ? new Map() : this.cells;
    const cf = replace ? new Map() : this.cf;
    const sparks = replace ? new Map() : this.sparks;
    if (!replace) {
      // Drop stale entries inside the refreshed windows.
      for (const rect of grown) {
        for (const key of [...cells.keys()]) {
          const r = Math.floor(key / 16384), c = key % 16384;
          if (rectContains(rect, r, c)) { cells.delete(key); cf.delete(key); }
        }
      }
    }
    results.forEach((res, i) => {
      if (!res) return;
      for (const [id, st] of Object.entries(res.styles)) this.styles.set(+id, st);
      for (const cell of res.cells) cells.set(KEY(cell.r, cell.c), cell);
      for (const [r, c, st] of res.cf) cf.set(KEY(r, c), st);
      for (const s of res.sparklines) sparks.set(KEY(s.r, s.c), s);
      this.version = res.version;
    });
    this.cells = cells;
    this.cf = cf;
    this.sparks = sparks;
    this.windows = replace ? grown : this.windows.concat(grown);
    if (this.windows.length > 12) this.windows = this.windows.slice(-12);
  }

  cell(r, c) { return this.cells.get(KEY(r, c)); }

  style(id) { return this.styles.get(id) || this.styles.get(0) || { font: 'Calibri', size: 11, ha: 'general', vat: 'bottom' }; }

  cellStyleId(r, c) {
    const cell = this.cell(r, c);
    if (cell) return cell.s;
    const rd = this.rowDims.get(r);
    if (rd && rd.style) return rd.style;
    const cd = this.colDims.get(c);
    if (cd && cd.style) return cd.style;
    return 0;
  }

  // --------------------------------------------------------------- render

  resize() {
    const rect = this.canvas.getBoundingClientRect();
    this.dpr = window.devicePixelRatio || 1;
    this.width = Math.max(1, rect.width);
    this.height = Math.max(1, rect.height);
    this.canvas.width = Math.round(this.width * this.dpr);
    this.canvas.height = Math.round(this.height * this.dpr);
    this.render();
    if (this.info) this.ensureData(false).then(() => this.render());
    this.app.objects && this.app.objects.render();
  }

  render() {
    if (this.frameRequested) return;
    this.frameRequested = true;
    requestAnimationFrame(() => {
      this.frameRequested = false;
      if (this.info) this.draw();
    });
  }

  font(st, z = this.zoom) {
    const px = (st.size || 11) * 96 / 72 * z;
    const fam = st.font ? `"${st.font.replace(/"/g, '')}", ${FONT_FALLBACK}` : FONT_FALLBACK;
    return `${st.i ? 'italic ' : ''}${st.b ? 'bold ' : ''}${px.toFixed(2)}px ${fam}`;
  }

  draw() {
    const ctx = this.ctx;
    const L = this.layout();
    ctx.setTransform(this.dpr, 0, 0, this.dpr, 0, 0);
    ctx.fillStyle = '#ffffff';
    ctx.fillRect(0, 0, this.width, this.height);
    // Four quadrants so frozen panes clip independently.
    const fr = L.rows.filter((x) => x.frozen), sr = L.rows.filter((x) => !x.frozen);
    const fc = L.cols.filter((x) => x.frozen), sc = L.cols.filter((x) => !x.frozen);
    const quads = [[sr, sc], [fr, sc], [sr, fc], [fr, fc]];
    for (const [rows, cols] of quads) {
      if (!rows.length || !cols.length) continue;
      const x0 = cols[0].x, y0 = rows[0].y;
      const x1 = cols[cols.length - 1].x + cols[cols.length - 1].w, y1 = rows[rows.length - 1].y + rows[rows.length - 1].h;
      ctx.save();
      ctx.beginPath();
      ctx.rect(x0, y0, Math.min(x1, this.width) - x0, Math.min(y1, this.height) - y0);
      ctx.clip();
      this.drawCells(rows, cols);
      this.drawSelection(rows, cols);
      ctx.restore();
    }
    this.drawPages(L);
    this.drawHeaders(L);
    if (this.frozenRows || this.frozenCols) {
      ctx.strokeStyle = '#9a9a9a';
      ctx.lineWidth = 1;
      ctx.beginPath();
      if (this.frozenRows) { ctx.moveTo(0, this.frozenY + 0.5); ctx.lineTo(this.width, this.frozenY + 0.5); }
      if (this.frozenCols) { ctx.moveTo(this.frozenX + 0.5, 0); ctx.lineTo(this.frozenX + 0.5, this.height); }
      ctx.stroke();
    }
    this.updateScrollbars();
    this.placeOverlayButtons();
  }

  drawCells(rows, cols) {
    const ctx = this.ctx;
    const firstC = cols[0].c, lastC = cols[cols.length - 1].c;
    const colInfo = new Map(cols.map((x) => [x.c, x]));
    // Gridlines.
    if (this.showGrid) {
      ctx.strokeStyle = '#dadcdf';
      ctx.lineWidth = 1;
      ctx.beginPath();
      for (const rw of rows) { const y = Math.round(rw.y + rw.h) - 0.5; ctx.moveTo(cols[0].x, y); ctx.lineTo(cols[cols.length - 1].x + cols[cols.length - 1].w, y); }
      for (const cl of cols) { const x = Math.round(cl.x + cl.w) - 0.5; ctx.moveTo(x, rows[0].y); ctx.lineTo(x, rows[rows.length - 1].y + rows[rows.length - 1].h); }
      ctx.stroke();
    }
    // Merged areas intersecting the view are drawn once from their anchor.
    const merges = this.merges.filter((m) => m[2] >= rows[0].r && m[0] <= rows[rows.length - 1].r && m[3] >= firstC && m[1] <= lastC);
    const inMerge = (r, c) => merges.find((m) => r >= m[0] && r <= m[2] && c >= m[1] && c <= m[3]);
    // Fills, data bars and borders.
    const borderJobs = [];
    for (const rw of rows) {
      if (!rw.h) continue;
      for (const cl of cols) {
        if (!cl.w) continue;
        const m = inMerge(rw.r, cl.c);
        if (m && (m[0] !== rw.r || m[1] !== cl.c)) {
          const first = rw.r === Math.max(m[0], rows[0].r) && cl.c === Math.max(m[1], firstC);
          if (!first) continue;
        }
        const rect = m ? this.cellRect(m[0], m[1]) : { x: cl.x, y: rw.y, w: cl.w, h: rw.h };
        if (m) {
          // White-out gridlines inside the merged area.
          ctx.fillStyle = '#ffffff';
          ctx.fillRect(rect.x, rect.y, rect.w - 1, rect.h - 1);
        }
        const r = m ? m[0] : rw.r, c = m ? m[1] : cl.c;
        const st0 = this.style(this.cellStyleId(r, c));
        const tf = this.tables.length ? this.tableFmt(r, c) : null;
        const st = tf ? { ...st0, fill: st0.fill || tf.fill, bb: st0.bb || tf.bb, bt: st0.bt || tf.bt } : st0;
        const cfst = this.cf.get(KEY(r, c));
        const fill = (cfst && cfst.fill) || st.fill;
        if (fill) { ctx.fillStyle = fill; ctx.fillRect(rect.x - 0.5, rect.y - 0.5, rect.w, rect.h); }
        if (cfst && cfst.bar) {
          const pad = 2 * this.zoom, bw = Math.max(0, (rect.w - pad * 2) * cfst.bar.pct);
          const g = ctx.createLinearGradient(rect.x, 0, rect.x + rect.w, 0);
          g.addColorStop(0, cfst.bar.color);
          g.addColorStop(1, '#ffffff');
          ctx.fillStyle = cfst.bar.neg ? '#FF5050' : g;
          ctx.fillRect(rect.x + pad, rect.y + pad, bw, rect.h - pad * 2 - 1);
          ctx.strokeStyle = cfst.bar.neg ? '#FF0000' : cfst.bar.color;
          ctx.strokeRect(rect.x + pad + 0.5, rect.y + pad + 0.5, Math.max(0, bw - 1), rect.h - pad * 2 - 2);
        }
        if (st.bl || st.br || st.bt || st.bb || st.bu || st.bd) borderJobs.push([rect, st]);
      }
    }
    for (const [rect, st] of borderJobs) this.drawBorders(rect, st);
    // Text, with overflow into empty neighbours.
    for (const rw of rows) {
      if (!rw.h) continue;
      for (let c = firstC - 12; c <= lastC + 12; c++) {
        if (c < 0) continue;
        const cell = this.cell(rw.r, c);
        const spark = this.sparks.get(KEY(rw.r, c));
        if (spark && colInfo.has(c)) this.drawSparkline(spark, { x: colInfo.get(c).x, y: rw.y, w: colInfo.get(c).w, h: rw.h });
        if (!cell || cell.v === '') continue;
        const m = inMerge(rw.r, c);
        if (m && (m[0] !== rw.r || m[1] !== c)) continue;
        let rect;
        if (m) rect = this.cellRect(m[0], m[1]);
        else if (colInfo.has(c)) rect = { x: colInfo.get(c).x, y: rw.y, w: colInfo.get(c).w, h: rw.h };
        else if (c < firstC) rect = { x: this.colX(c), y: rw.y, w: this.colW(c), h: rw.h };
        else rect = { x: this.colX(c), y: rw.y, w: this.colW(c), h: rw.h };
        if (!rect.w) continue;
        this.drawText(cell, rect, rw.r, c, !!m);
      }
    }
    // Note/comment markers and filter buttons.
    for (const rw of rows) {
      for (const cl of cols) {
        const ref = colName(cl.c) + (rw.r + 1);
        const n = this.noteRefs.get(ref);
        if (n && rw.h && cl.w) {
          ctx.fillStyle = n.kind === 'note' ? '#D32F2F' : '#7B3FA0';
          const x = cl.x + cl.w - 1, y = rw.y;
          ctx.beginPath();
          ctx.moveTo(x - 6 * this.zoom, y);
          ctx.lineTo(x, y);
          ctx.lineTo(x, y + 6 * this.zoom);
          ctx.fill();
        }
      }
    }
  }

  // Formatting a table style gives a cell (used where the cell has none).
  tableFmt(r, c) {
    for (const tb of this.tables) {
      const [r1, c1, r2, c2] = tb.rect;
      if (r < r1 || r > r2 || c < c1 || c > c2) continue;
      const t = tb.t, s = tb.style;
      const header = t.header !== false && r === r1;
      const totals = t.totals && r === r2;
      const out = {};
      const accent = s.color;
      if (header) {
        out.b = 1;
        if (s.kind === 'Medium') { out.fill = accent === '#000000' ? '#000000' : accent; out.color = '#FFFFFF'; }
        else if (s.kind === 'Dark') { out.fill = accent === '#000000' ? '#000000' : shade(accent, -0.5); out.color = '#FFFFFF'; }
        else out.bb = { s: 'thin', c: accent };
        return out;
      }
      if (totals) { out.b = 1; out.bt = { s: 'double', c: accent }; return out; }
      const di = r - r1 - (t.header !== false ? 1 : 0);
      if (t.bandedRows !== false && di % 2 === 0) out.fill = s.kind === 'Dark' ? shade(accent, -0.25) : shade(accent, s.kind === 'Light' ? 0.85 : 0.8);
      if (t.bandedCols && (c - c1) % 2 === 0) out.fill = shade(accent, 0.8);
      if (s.kind === 'Dark') out.color = '#FFFFFF';
      if ((t.firstCol && c === c1) || (t.lastCol && c === c2)) out.b = 1;
      if (s.kind === 'Light' && r === r2) out.bb = { s: 'thin', c: accent };
      return out;
    }
    return null;
  }

  drawBorders(rect, st) {
    const ctx = this.ctx;
    const side = (b, x1, y1, x2, y2) => {
      if (!b) return;
      const w = BORDER_W[b.s] || 1;
      ctx.strokeStyle = b.c || '#000000';
      ctx.lineWidth = w;
      ctx.setLineDash(BORDER_DASH[b.s] || []);
      ctx.beginPath();
      if (b.s === 'double') {
        const horizontal = y1 === y2;
        ctx.lineWidth = 1;
        if (horizontal) { ctx.moveTo(x1, y1 - 1.5); ctx.lineTo(x2, y2 - 1.5); ctx.moveTo(x1, y1 + 0.5); ctx.lineTo(x2, y2 + 0.5); }
        else { ctx.moveTo(x1 - 1.5, y1); ctx.lineTo(x2 - 1.5, y2); ctx.moveTo(x1 + 0.5, y1); ctx.lineTo(x2 + 0.5, y2); }
      } else {
        const off = w % 2 ? 0.5 : 0;
        if (y1 === y2) { ctx.moveTo(x1, Math.round(y1) - off); ctx.lineTo(x2, Math.round(y2) - off); }
        else if (x1 === x2) { ctx.moveTo(Math.round(x1) - off, y1); ctx.lineTo(Math.round(x2) - off, y2); }
        else { ctx.moveTo(x1, y1); ctx.lineTo(x2, y2); }
      }
      ctx.stroke();
      ctx.setLineDash([]);
    };
    const { x, y, w, h } = rect;
    side(st.bt, x - 1, y, x + w, y);
    side(st.bb, x - 1, y + h, x + w, y + h);
    side(st.bl, x, y - 1, x, y + h);
    side(st.br, x + w, y - 1, x + w, y + h);
    side(st.bu, x, y + h, x + w, y);
    side(st.bd, x, y, x + w, y + h);
  }

  drawText(cell, rect, r, c, merged) {
    const ctx = this.ctx;
    const st0 = this.style(cell.s);
    const tf = this.tables.length ? this.tableFmt(r, c) : null;
    const st = tf ? { ...st0, b: st0.b || tf.b, color: st0.color || tf.color, fill: st0.fill || tf.fill } : st0;
    const cfst = this.cf.get(KEY(r, c)) || {};
    if (cfst.hideValue) return;
    const z = this.zoom;
    const fontSt = { ...st, b: cfst.b !== undefined ? cfst.b : st.b, i: cfst.i !== undefined ? cfst.i : st.i };
    ctx.font = this.font(fontSt);
    let color = cell.fc || cfst.color || st.color || '#000000';
    if (this.links.has(colName(c) + (r + 1)) && !st.color) color = '#0563C1';
    const pad = 3 * z;
    let iconW = 0;
    if (cfst.icon) {
      const cols = ICON_SETS[cfst.icon.set] || ICON_SETS['3TrafficLights1'];
      const i = clamp(cfst.icon.i, 0, cols.length - 1);
      const size = Math.min(rect.h - 4, 12 * z);
      ctx.fillStyle = cols[Math.round(i * (cols.length - 1) / Math.max(1, cfst.icon.n - 1))] || cols[i];
      ctx.beginPath();
      ctx.arc(rect.x + pad + size / 2, rect.y + rect.h / 2, size / 2, 0, Math.PI * 2);
      ctx.fill();
      iconW = size + 3;
    }
    let text = cell.v;
    const isNum = cell.k === 1;
    let ha = st.ha || 'general';
    if (ha === 'general') ha = isNum ? 'right' : cell.k === 3 || cell.k === 4 ? 'center' : 'left';
    if (ha === 'centerContinuous' || ha === 'distributed') ha = 'center';
    if (ha === 'justify') ha = 'left';
    const indent = (st.indent || 0) * 9 * z;
    const lineH = (st.size || 11) * 96 / 72 * z * 1.2;
    const rot = st.rot || 0;
    ctx.fillStyle = color;
    ctx.textBaseline = 'alphabetic';
    if (st.wrap || text.includes('\n')) {
      // Wrapped text stays inside its cell.
      const lines = this.wrapLines(text, rect.w - pad * 2 - indent, !!st.wrap);
      const total = lines.length * lineH;
      let y = st.vat === 'top' ? rect.y + lineH * 0.85 + 1 : st.vat === 'center' ? rect.y + (rect.h - total) / 2 + lineH * 0.85 : rect.y + rect.h - total + lineH * 0.85 - 3 * z;
      ctx.save();
      ctx.beginPath();
      ctx.rect(rect.x, rect.y, rect.w - 1, rect.h - 1);
      ctx.clip();
      for (const ln of lines) {
        const tw = ctx.measureText(ln).width;
        const x = ha === 'right' ? rect.x + rect.w - pad - tw - indent : ha === 'center' ? rect.x + (rect.w - tw) / 2 : rect.x + pad + indent + iconW;
        ctx.fillText(ln, x, y);
        this.decorate(st, cfst, x, y, tw);
        y += lineH;
      }
      ctx.restore();
      return;
    }
    let tw = ctx.measureText(text).width;
    let shrinkScale = 1;
    if (st.shrink && tw > rect.w - pad * 2) {
      shrinkScale = (rect.w - pad * 2) / tw;
      ctx.font = this.font(fontSt, z * shrinkScale);
      tw = ctx.measureText(text).width;
    }
    if (isNum && tw > rect.w - pad * 2 + 1 && !merged) {
      // Numbers never overflow. General format rounds to fit; anything else,
      // or a General number that cannot fit at all, shows #s.
      const fitted = (st.fmt || 'General') === 'General' ? fitGeneral(text, rect.w - pad * 2 + 1, (s) => ctx.measureText(s).width) : null;
      if (fitted) text = fitted;
      else {
        const hashW = ctx.measureText('#').width;
        text = '#'.repeat(Math.max(1, Math.floor((rect.w - pad * 2) / hashW)));
      }
      tw = ctx.measureText(text).width;
    }
    const baseY = st.vat === 'top' ? rect.y + lineH * 0.85 + 1 : st.vat === 'center' ? rect.y + rect.h / 2 + lineH * 0.3 : rect.y + rect.h - 4 * z;
    if (rot) {
      ctx.save();
      ctx.beginPath();
      ctx.rect(rect.x, rect.y, rect.w, rect.h);
      ctx.clip();
      const cx = rect.x + rect.w / 2, cy = rect.y + rect.h / 2;
      ctx.translate(cx, cy);
      if (rot === 255) {
        // Stacked vertical text.
        const chars = [...text];
        let y = -chars.length * lineH / 2 + lineH * 0.8;
        for (const ch of chars) { const w = ctx.measureText(ch).width; ctx.fillText(ch, -w / 2, y); y += lineH; }
      } else {
        ctx.rotate(-rot * Math.PI / 180);
        ctx.fillText(text, -tw / 2, lineH * 0.3);
      }
      ctx.restore();
      return;
    }
    // Overflow span for unwrapped text.
    let clipL = rect.x, clipR = rect.x + rect.w;
    if (cell.k === 2 && !merged && tw > rect.w - pad * 2) {
      if (ha === 'left' || ha === 'center') {
        let cc = c + 1, x = rect.x + rect.w;
        while (x < rect.x + pad + tw + indent + iconW && cc < MAX_COLS && !this.cell(r, cc) && !this.mergeAt(r, cc) && cc < c + 60) { x += this.colW(cc); cc++; }
        clipR = x;
      }
      if (ha === 'right' || ha === 'center') {
        let cc = c - 1, x = rect.x;
        while (x > rect.x + rect.w - pad - tw && cc >= 0 && !this.cell(r, cc) && !this.mergeAt(r, cc) && cc > c - 60) { x -= this.colW(cc); cc--; }
        clipL = x;
      }
    }
    let x;
    if (ha === 'right') x = rect.x + rect.w - pad - tw - indent;
    else if (ha === 'center') x = rect.x + (rect.w - tw) / 2;
    else if (ha === 'fill') {
      const unit = tw || 1;
      const n = Math.max(1, Math.floor((rect.w - pad * 2) / unit));
      text = text.repeat(n);
      x = rect.x + pad;
      tw = ctx.measureText(text).width;
    } else x = rect.x + pad + indent + iconW;
    ctx.save();
    ctx.beginPath();
    ctx.rect(clipL, rect.y, clipR - clipL - 1, rect.h);
    ctx.clip();
    if (clipR > rect.x + rect.w || clipL < rect.x) {
      // Overflowing text covers the gridlines it crosses.
      ctx.fillStyle = '#ffffff';
      const covered = this.style(cell.s).fill;
      if (!covered) {
        if (clipR > rect.x + rect.w) ctx.fillRect(rect.x + rect.w - 1, rect.y, clipR - rect.x - rect.w, rect.h - 1);
        if (clipL < rect.x) ctx.fillRect(clipL, rect.y, rect.x - clipL + 1, rect.h - 1);
      }
      ctx.fillStyle = color;
    }
    if (st.va === 1 || st.va === 2) {
      ctx.font = this.font({ ...fontSt, size: (fontSt.size || 11) * 0.7 });
      ctx.fillText(text, x, baseY + (st.va === 1 ? -lineH * 0.35 : lineH * 0.15));
    } else ctx.fillText(text, x, baseY);
    this.decorate(st, cfst, x, baseY, tw);
    ctx.restore();
  }

  decorate(st, cfst, x, y, w) {
    const ctx = this.ctx;
    const u = cfst.u !== undefined ? cfst.u : st.u;
    const s = cfst.s !== undefined ? cfst.s : st.s;
    if (!u && !s) return;
    ctx.strokeStyle = ctx.fillStyle;
    ctx.lineWidth = Math.max(1, this.zoom);
    ctx.beginPath();
    if (u) { ctx.moveTo(x, y + 2.5); ctx.lineTo(x + w, y + 2.5); if (u === 2) { ctx.moveTo(x, y + 4.5); ctx.lineTo(x + w, y + 4.5); } }
    if (s) { const sy = y - (st.size || 11) * 96 / 72 * this.zoom * 0.3; ctx.moveTo(x, sy); ctx.lineTo(x + w, sy); }
    ctx.stroke();
  }

  wrapLines(text, width, wrap) {
    const ctx = this.ctx;
    const out = [];
    for (const para of text.split('\n')) {
      if (!wrap) { out.push(para); continue; }
      const words = para.split(/(\s+)/);
      let line = '';
      for (const w of words) {
        const test = line + w;
        if (line && ctx.measureText(test).width > width) {
          out.push(line.trimEnd());
          line = w.trimStart();
          // Very long words are broken by characters.
          while (ctx.measureText(line).width > width && line.length > 1) {
            let k = line.length - 1;
            while (k > 1 && ctx.measureText(line.slice(0, k)).width > width) k--;
            out.push(line.slice(0, k));
            line = line.slice(k);
          }
        } else line = test;
      }
      out.push(line);
    }
    return out;
  }

  drawSparkline(sp, rect) {
    const ctx = this.ctx;
    const vals = sp.values.filter((v) => v !== null);
    if (!vals.length || !rect.w || !rect.h) return;
    const pad = 3 * this.zoom;
    const mn = Math.min(...vals), mx = Math.max(...vals);
    const x0 = rect.x + pad, y0 = rect.y + pad, w = rect.w - pad * 2, h = rect.h - pad * 2;
    const n = sp.values.length;
    ctx.save();
    ctx.beginPath();
    ctx.rect(rect.x, rect.y, rect.w, rect.h);
    ctx.clip();
    if (sp.type === 'column' || sp.type === 'winloss') {
      const bw = w / n * 0.8;
      sp.values.forEach((v, i) => {
        if (v === null) return;
        const x = x0 + (w / n) * i + (w / n) * 0.1;
        if (sp.type === 'winloss') {
          ctx.fillStyle = v >= 0 ? sp.color : '#C0504D';
          ctx.fillRect(x, v >= 0 ? y0 : y0 + h / 2, bw, h / 2);
        } else {
          const base = mn < 0 ? y0 + h * (mx / (mx - mn || 1)) : y0 + h;
          const top = y0 + h - ((v - Math.min(0, mn)) / ((mx - Math.min(0, mn)) || 1)) * h;
          ctx.fillStyle = v < 0 ? '#C0504D' : sp.color;
          ctx.fillRect(x, Math.min(top, base), bw, Math.abs(base - top) || 1);
        }
      });
    } else {
      ctx.strokeStyle = sp.color;
      ctx.lineWidth = 1.25 * this.zoom;
      ctx.beginPath();
      let started = false;
      sp.values.forEach((v, i) => {
        if (v === null) return;
        const x = x0 + (n > 1 ? (w * i) / (n - 1) : w / 2);
        const y = y0 + h - ((v - mn) / ((mx - mn) || 1)) * h;
        if (!started) { ctx.moveTo(x, y); started = true; } else ctx.lineTo(x, y);
      });
      ctx.stroke();
      if (sp.markers) {
        ctx.fillStyle = sp.color;
        sp.values.forEach((v, i) => {
          if (v === null) return;
          const x = x0 + (n > 1 ? (w * i) / (n - 1) : w / 2), y = y0 + h - ((v - mn) / ((mx - mn) || 1)) * h;
          ctx.fillRect(x - 1.5, y - 1.5, 3, 3);
        });
      }
    }
    ctx.restore();
  }

  drawSelection(rows, cols) {
    const ctx = this.ctx;
    const accent = getComputedStyle(document.documentElement).getPropertyValue('--ns-selection').trim() || '#006d62';
    const pxRect = (rc) => {
      const r1 = rc[0], c1 = rc[1];
      const r2 = Math.min(rc[2], rows[rows.length - 1].r + 1), c2 = Math.min(rc[3], cols[cols.length - 1].c + 1);
      const x = this.colX(Math.max(c1, 0)), y = this.rowY(Math.max(r1, 0));
      let w = 0, h = 0;
      for (let c = c1; c <= c2 && w < this.width * 2; c++) w += this.colW(c);
      for (let r = r1; r <= r2 && h < this.height * 2; r++) h += this.rowH(r);
      return { x, y, w, h };
    };
    // Expand ranges over merged cells.
    const ranges = this.sel.ranges.map((rc) => this.expandMerges(rc));
    ctx.fillStyle = 'rgba(14, 116, 144, 0.10)';
    const [ar, ac] = this.sel.active;
    const activeRect = this.cellRect(ar, ac);
    for (const rc of ranges) {
      const p = pxRect(rc);
      ctx.fillRect(p.x, p.y, p.w, p.h);
    }
    // The active cell is not shaded.
    if (ranges.length === 1 && !(ranges[0][0] === ranges[0][2] && ranges[0][1] === ranges[0][3])) {
      ctx.fillStyle = '#ffffff';
      const st = this.style(this.cellStyleId(ar, ac));
      ctx.save();
      ctx.globalCompositeOperation = 'source-over';
      if (!st.fill) ctx.fillRect(activeRect.x, activeRect.y, activeRect.w - 1, activeRect.h - 1);
      ctx.restore();
      const cell = this.cell(ar, ac);
      if (cell && !st.fill) this.drawText(cell, activeRect, ar, ac, !!this.mergeAt(ar, ac));
    }
    // Formula reference highlights.
    for (const hl of this.highlights) {
      if (hl.sheet && hl.sheet !== this.sheetId) continue;
      const p = pxRect(hl.rect);
      ctx.strokeStyle = hl.color;
      ctx.lineWidth = 2;
      ctx.strokeRect(p.x + 1, p.y + 1, p.w - 2, p.h - 2);
      ctx.fillStyle = hl.color + '22';
      ctx.fillRect(p.x, p.y, p.w, p.h);
    }
    // Spill range of the active cell.
    const ac2 = this.cell(ar, ac);
    let spill = ac2 && ac2.spill;
    if (!spill && ac2 && ac2.sp) {
      for (const cl of this.cells.values()) if (cl.spill && rectContains(cl.spill, ar, ac)) { spill = cl.spill; break; }
    }
    if (spill) {
      const p = pxRect(spill);
      ctx.strokeStyle = '#2F75B5';
      ctx.lineWidth = 1;
      ctx.setLineDash([3, 2]);
      ctx.strokeRect(p.x + 0.5, p.y + 0.5, p.w - 1, p.h - 1);
      ctx.setLineDash([]);
    }
    // Other people's selections.
    for (const cl of this.clients) {
      if (cl.sheet !== this.sheetId || cl.id === this.app.clientId) continue;
      const p = pxRect(cl.sel);
      ctx.strokeStyle = cl.color;
      ctx.lineWidth = 2;
      ctx.strokeRect(p.x + 1, p.y + 1, p.w - 2, p.h - 2);
      ctx.fillStyle = cl.color;
      ctx.font = `10px ${FONT_FALLBACK}`;
      const tw = ctx.measureText(cl.name).width + 6;
      ctx.fillRect(p.x, p.y - 13, tw, 13);
      ctx.fillStyle = '#fff';
      ctx.fillText(cl.name, p.x + 3, p.y - 3);
    }
    // Copy marquee.
    if (this.copyRect && this.copyRectSheet === this.sheetId) {
      const p = pxRect(this.copyRect);
      ctx.strokeStyle = accent;
      ctx.lineWidth = 2;
      ctx.setLineDash([4, 3]);
      ctx.lineDashOffset = -(Date.now() / 60) % 14;
      ctx.strokeRect(p.x + 1, p.y + 1, p.w - 2, p.h - 2);
      ctx.setLineDash([]);
      if (!this.antsTimer) this.antsTimer = setInterval(() => this.render(), 120);
    } else if (this.antsTimer) { clearInterval(this.antsTimer); this.antsTimer = 0; }
    // Validation circles.
    for (const [cr, cc] of this.circles) {
      const p = this.cellRect(cr, cc);
      ctx.strokeStyle = '#E00000';
      ctx.lineWidth = 1.5;
      ctx.beginPath();
      ctx.ellipse(p.x + p.w / 2, p.y + p.h / 2, p.w / 2 + 3, p.h / 2 + 2, 0, 0, Math.PI * 2);
      ctx.stroke();
    }
    // Trace precedent/dependent arrows.
    for (const ar2 of this.arrows) {
      const src = ar2.from, single = src[0] === src[2] && src[1] === src[3];
      const sp = pxRect(src);
      if (!single) { ctx.strokeStyle = '#1F4E9C'; ctx.lineWidth = 1.5; ctx.strokeRect(sp.x + 1, sp.y + 1, sp.w - 2, sp.h - 2); }
      const tp = this.cellRect(ar2.to[0], ar2.to[1]);
      const x1 = single ? sp.x + sp.w / 2 : sp.x + 4, y1 = single ? sp.y + sp.h / 2 : sp.y + 4;
      const x2 = tp.x + tp.w / 2, y2 = tp.y + tp.h / 2;
      ctx.strokeStyle = ar2.color || '#1F4E9C';
      ctx.fillStyle = ar2.color || '#1F4E9C';
      ctx.lineWidth = 1.5;
      ctx.beginPath();
      ctx.moveTo(x1, y1);
      ctx.lineTo(x2, y2);
      ctx.stroke();
      ctx.beginPath();
      ctx.arc(x1, y1, 3, 0, Math.PI * 2);
      ctx.fill();
      const ang = Math.atan2(y2 - y1, x2 - x1);
      ctx.beginPath();
      ctx.moveTo(x2, y2);
      ctx.lineTo(x2 - 9 * Math.cos(ang - 0.4), y2 - 9 * Math.sin(ang - 0.4));
      ctx.lineTo(x2 - 9 * Math.cos(ang + 0.4), y2 - 9 * Math.sin(ang + 0.4));
      ctx.fill();
    }
    // Selection outline, active cell and fill handle.
    const last = ranges[ranges.length - 1];
    const p = pxRect(last);
    ctx.strokeStyle = accent;
    ctx.lineWidth = 2;
    if (ranges.length === 1) ctx.strokeRect(p.x, p.y, p.w - 1, p.h - 1);
    else {
      ctx.lineWidth = 2;
      ctx.strokeRect(activeRect.x, activeRect.y, activeRect.w - 1, activeRect.h - 1);
    }
    if (ranges.length === 1 && !this.app.editing) {
      ctx.fillStyle = accent;
      ctx.fillRect(p.x + p.w - 4, p.y + p.h - 4, 6, 6);
      ctx.fillStyle = '#fff';
      ctx.fillRect(p.x + p.w - 5, p.y + p.h - 5, 1, 7);
      ctx.fillRect(p.x + p.w - 5, p.y + p.h - 5, 7, 1);
    }
    // Drag feedback.
    if (this.drag && this.drag.ghost) {
      const g = pxRect(this.drag.ghost);
      ctx.strokeStyle = '#7f7f7f';
      ctx.lineWidth = 1.5;
      ctx.setLineDash([3, 3]);
      ctx.strokeRect(g.x + 1, g.y + 1, g.w - 2, g.h - 2);
      ctx.setLineDash([]);
    }
  }

  expandMerges(rc) {
    let [r1, c1, r2, c2] = rc;
    let changed = true;
    for (let it = 0; changed && it < 20; it++) {
      changed = false;
      for (const m of this.merges) {
        if (m[0] <= r2 && m[2] >= r1 && m[1] <= c2 && m[3] >= c1) {
          if (m[0] < r1 || m[1] < c1 || m[2] > r2 || m[3] > c2) {
            r1 = Math.min(r1, m[0]); c1 = Math.min(c1, m[1]); r2 = Math.max(r2, m[2]); c2 = Math.max(c2, m[3]);
            changed = true;
          }
        }
      }
    }
    return [r1, c1, r2, c2];
  }

  drawPages(L) {
    if (!this.pages || !this.pages.pages || this.viewMode === 'normal') return;
    const ctx = this.ctx;
    const pages = this.pages.pages;
    ctx.save();
    ctx.beginPath();
    ctx.rect(L.hw, L.hh, this.width - L.hw, this.height - L.hh);
    ctx.clip();
    if (this.viewMode === 'pageBreak') {
      // Grey out everything outside the print area.
      const a = this.pages.area;
      if (a) {
        const x1 = this.colX(a[1]), y1 = this.rowY(a[0]);
        const x2 = this.colX(a[3] + 1), y2 = this.rowY(a[2] + 1);
        ctx.fillStyle = 'rgba(128,128,128,0.35)';
        ctx.fillRect(L.hw, L.hh, this.width, Math.max(0, y1 - L.hh));
        ctx.fillRect(L.hw, y2, this.width, this.height);
        ctx.fillRect(L.hw, y1, Math.max(0, x1 - L.hw), y2 - y1);
        ctx.fillRect(x2, y1, this.width, y2 - y1);
      }
    }
    pages.forEach((p, i) => {
      const x1 = this.colX(p[1]), y1 = this.rowY(p[0]), x2 = this.colX(p[3] + 1), y2 = this.rowY(p[2] + 1);
      if (x2 < 0 || y2 < 0 || x1 > this.width || y1 > this.height) return;
      ctx.strokeStyle = '#1F4E9C';
      ctx.lineWidth = this.viewMode === 'pageBreak' ? 2.5 : 1;
      ctx.setLineDash(this.viewMode === 'pageBreak' ? [] : [6, 4]);
      ctx.strokeRect(x1, y1, x2 - x1, y2 - y1);
      ctx.setLineDash([]);
      if (this.viewMode === 'pageBreak') {
        ctx.fillStyle = 'rgba(31,78,156,0.18)';
        ctx.font = `bold ${Math.min(48, (x2 - x1) / 6)}px ${FONT_FALLBACK}`;
        const t = 'Page ' + (i + 1), tw = ctx.measureText(t).width;
        ctx.fillText(t, (x1 + x2 - tw) / 2, (y1 + y2) / 2);
      }
    });
    ctx.restore();
  }

  drawHeaders(L) {
    const ctx = this.ctx;
    const css = getComputedStyle(document.documentElement);
    const bg = css.getPropertyValue('--header-bg').trim() || '#f1f4ee';
    const selBg = css.getPropertyValue('--header-sel').trim() || '#dfe1f4';
    const txt = css.getPropertyValue('--header-text').trim() || '#4d5263';
    const accent = css.getPropertyValue('--accent').trim() || '#3a3f9e';
    const line = css.getPropertyValue('--line').trim() || '#d6d6d6';
    const onAccent = css.getPropertyValue('--ns-on-accent').trim() || '#fff';
    const oh = this.outlineH(), ow = this.outlineW();
    const hh = L.hh, hw = L.hw;
    const selCols = new Set(), selRows = new Set(), fullCols = new Set(), fullRows = new Set();
    for (const rc of this.sel.ranges) {
      for (let c = Math.max(rc[1], L.cols[0] ? L.cols[0].c - 1 : 0); c <= rc[3] && c <= (L.cols.length ? L.cols[L.cols.length - 1].c : 0); c++) { selCols.add(c); if (rc[0] === 0 && rc[2] === MAX_ROWS - 1) fullCols.add(c); }
      for (let r = Math.max(rc[0], 0); r <= rc[2] && r <= (L.rows.length ? L.rows[L.rows.length - 1].r : 0); r++) { selRows.add(r); if (rc[1] === 0 && rc[3] === MAX_COLS - 1) fullRows.add(r); }
    }
    if (oh || ow) {
      ctx.fillStyle = bg;
      if (oh) ctx.fillRect(0, 0, this.width, oh);
      if (ow) ctx.fillRect(0, 0, ow, this.height);
      this.drawOutline(L, oh, ow, txt, line);
    }
    if (!this.showHeadings) return;
    ctx.font = `${11 * Math.max(this.zoom, 0.6)}px ${FONT_FALLBACK}`;
    ctx.textBaseline = 'middle';
    // Column headers.
    ctx.fillStyle = bg;
    ctx.fillRect(ow, oh, this.width, hh - oh);
    for (const cl of L.cols) {
      if (!cl.w) continue;
      const sel = selCols.has(cl.c);
      if (sel) { ctx.fillStyle = fullCols.has(cl.c) ? accent : selBg; ctx.fillRect(cl.x, oh, cl.w, hh - oh); }
      ctx.fillStyle = fullCols.has(cl.c) ? onAccent : sel ? accent : txt;
      const name = colName(cl.c), tw = ctx.measureText(name).width;
      if (cl.w > tw) ctx.fillText(name, cl.x + (cl.w - tw) / 2, oh + (hh - oh) / 2 + 1);
      ctx.fillStyle = line;
      ctx.fillRect(Math.round(cl.x + cl.w) - 1, oh, 1, hh - oh);
      if (sel) { ctx.fillStyle = accent; ctx.fillRect(cl.x, hh - 2, cl.w, 2); }
    }
    // Row headers.
    ctx.fillStyle = bg;
    ctx.fillRect(ow, hh, hw - ow, this.height);
    for (const rw of L.rows) {
      if (!rw.h) continue;
      const sel = selRows.has(rw.r);
      if (sel) { ctx.fillStyle = fullRows.has(rw.r) ? accent : selBg; ctx.fillRect(ow, rw.y, hw - ow, rw.h); }
      const d = this.rowDims.get(rw.r);
      ctx.fillStyle = fullRows.has(rw.r) ? onAccent : sel ? accent : d && d.filtered === 0 && this.filterRect && rw.r > this.filterRect[0] && rw.r <= this.filterRect[2] && this.filterActive() ? '#1F4E9C' : txt;
      const t = String(rw.r + 1), tw = ctx.measureText(t).width;
      if (rw.h > 8) ctx.fillText(t, hw - tw - 5, rw.y + rw.h / 2 + 1);
      ctx.fillStyle = line;
      ctx.fillRect(ow, Math.round(rw.y + rw.h) - 1, hw - ow, 1);
      if (sel) { ctx.fillStyle = accent; ctx.fillRect(hw - 2, rw.y, 2, rw.h); }
    }
    // Corner (select all).
    ctx.fillStyle = bg;
    ctx.fillRect(ow, oh, hw - ow, hh - oh);
    ctx.fillStyle = line;
    ctx.beginPath();
    ctx.moveTo(hw - 3, hh - 3);
    ctx.lineTo(hw - 3, hh - 12);
    ctx.lineTo(hw - 12, hh - 3);
    ctx.fill();
    ctx.fillRect(0, hh - 1, this.width, 1);
    ctx.fillRect(hw - 1, 0, 1, this.height);
    ctx.textBaseline = 'alphabetic';
  }

  filterActive() { return this.filter && this.filter.columns && this.filter.columns.length > 0; }

  // Outline gutters: level buttons and collapse/expand boxes.
  drawOutline(L, oh, ow, txt, line) {
    const ctx = this.ctx;
    ctx.font = `bold 9px ${FONT_FALLBACK}`;
    ctx.textBaseline = 'middle';
    this.outlineHits = [];
    const box = (x, y, label, hit) => {
      ctx.fillStyle = '#fff';
      ctx.fillRect(x, y, 11, 11);
      ctx.strokeStyle = '#888';
      ctx.lineWidth = 1;
      ctx.strokeRect(x + 0.5, y + 0.5, 10, 10);
      ctx.fillStyle = '#333';
      const tw = ctx.measureText(label).width;
      ctx.fillText(label, x + (11 - tw) / 2, y + 6);
      this.outlineHits.push({ x, y, w: 11, h: 11, ...hit });
    };
    if (ow) {
      for (let lv = 1; lv <= this.maxRowLevel + 1; lv++) box(2 + (lv - 1) * 14, this.headerH() - 14, String(lv), { axis: 'rows', level: lv });
      // Brackets for each level: a vertical line beside grouped rows with a
      // button on the summary row below the group.
      for (let lv = 1; lv <= this.maxRowLevel; lv++) {
        const x = 2 + (lv - 1) * 14 + 5;
        let start = null;
        const rows = L.rows;
        for (let i = 0; i <= rows.length; i++) {
          const rw = rows[i];
          const d = rw ? this.rowDims.get(rw.r) : null;
          const inGroup = d && d.level >= lv;
          if (inGroup && start === null) start = rw;
          if ((!inGroup || !rw) && start !== null) {
            const endY = rw ? rw.y : rows[rows.length - 1].y + rows[rows.length - 1].h;
            ctx.strokeStyle = '#666';
            ctx.beginPath();
            ctx.moveTo(x + 0.5, start.y + 2);
            ctx.lineTo(x + 0.5, endY - 2);
            ctx.stroke();
            if (rw) box(x - 5, rw.y + (rw.h - 11) / 2, '-', { axis: 'rows', toggle: start.r, level: lv, hide: true });
            start = null;
          }
          // Collapsed groups: a hidden run followed by this summary row.
          if (rw && !inGroup && i > 0) {
            const prevHidden = this.rowDims.get(rw.r - 1);
            if (prevHidden && prevHidden.level >= lv && prevHidden.hidden && rw.h) box(x - 5, rw.y + (rw.h - 11) / 2, '+', { axis: 'rows', toggle: rw.r - 1, level: lv, hide: false });
          }
        }
      }
    }
    if (oh) {
      for (let lv = 1; lv <= this.maxColLevel + 1; lv++) box(this.headerW() - 14, 2 + (lv - 1) * 14, String(lv), { axis: 'cols', level: lv });
      for (let lv = 1; lv <= this.maxColLevel; lv++) {
        const y = 2 + (lv - 1) * 14 + 5;
        let start = null;
        const cols = L.cols;
        for (let i = 0; i <= cols.length; i++) {
          const cl = cols[i];
          const d = cl ? this.colDims.get(cl.c) : null;
          const inGroup = d && d.level >= lv;
          if (inGroup && start === null) start = cl;
          if ((!inGroup || !cl) && start !== null) {
            const endX = cl ? cl.x : cols[cols.length - 1].x + cols[cols.length - 1].w;
            ctx.strokeStyle = '#666';
            ctx.beginPath();
            ctx.moveTo(start.x + 2, y + 0.5);
            ctx.lineTo(endX - 2, y + 0.5);
            ctx.stroke();
            if (cl) box(cl.x + (cl.w - 11) / 2, y - 5, '-', { axis: 'cols', toggle: start.c, level: lv, hide: true });
            start = null;
          }
          if (cl && !inGroup && i > 0) {
            const prev = this.colDims.get(cl.c - 1);
            if (prev && prev.level >= lv && prev.hidden && cl.w) box(cl.x + (cl.w - 11) / 2, y - 5, '+', { axis: 'cols', toggle: cl.c - 1, level: lv, hide: false });
          }
        }
      }
    }
    ctx.textBaseline = 'alphabetic';
  }

  placeOverlayButtons() {
    // Filter drop-down buttons on the header row of the filter range.
    for (const b of this.overlay.querySelectorAll('.filter-btn')) b.remove();
    if (this.filterRect) {
      const [hr, c1, , c2] = this.filterRect;
      const y = this.rowY(hr), h = this.rowH(hr);
      if (h && y >= this.L.hh - 1 && y < this.height) {
        for (let c = c1; c <= c2; c++) {
          const x = this.colX(c), w = this.colW(c);
          if (!w || x + w < this.L.hw || x > this.width) continue;
          const active = (this.filter.columns || []).some((fc) => fc.col === c - c1);
          const b = document.createElement('button');
          b.className = 'filter-btn' + (active ? ' active' : '');
          b.textContent = active ? '⧩' : '▾';
          b.title = active ? 'Filter applied' : 'Filter';
          b.style.left = x + w - 18 + 'px';
          b.style.top = y + h - 17 + 'px';
          b.addEventListener('mousedown', (e) => { e.stopPropagation(); e.preventDefault(); this.app.openFilterMenu(c, b); });
          this.overlay.append(b);
        }
      }
    }
    this.app.positionCellButtons && this.app.positionCellButtons();
  }

  updateScrollbars() {
    const used = this.info && this.info.used;
    const vis = this.visibleRect();
    const rowsVisible = vis[2] - vis[0] + 1, colsVisible = vis[3] - vis[1] + 1;
    const extentR = Math.max((used ? used[2] + 1 : 0) + rowsVisible, this.top + rowsVisible * 2, 200);
    const extentC = Math.max((used ? used[3] + 1 : 0) + colsVisible, this.left + colsVisible * 2, 40);
    this.extentR = extentR;
    this.extentC = extentC;
    const vtrack = this.vthumb.parentElement.clientHeight, htrack = this.hthumb.parentElement.clientWidth;
    const vh = Math.max(24, vtrack * rowsVisible / extentR), vt = (vtrack - vh) * (this.top - this.frozenRows) / Math.max(1, extentR - rowsVisible);
    this.vthumb.style.height = vh + 'px';
    this.vthumb.style.top = clamp(vt, 0, vtrack - vh) + 'px';
    const hwid = Math.max(24, htrack * colsVisible / extentC), hl = (htrack - hwid) * (this.left - this.frozenCols) / Math.max(1, extentC - colsVisible);
    this.hthumb.style.width = hwid + 'px';
    this.hthumb.style.left = clamp(hl, 0, htrack - hwid) + 'px';
  }

  // ---------------------------------------------------------- navigation

  scrollTo(top, left) {
    top = clamp(Math.round(top), this.frozenRows, MAX_ROWS - 1);
    left = clamp(Math.round(left), this.frozenCols, MAX_COLS - 1);
    if (top === this.top && left === this.left) return;
    this.top = top;
    this.left = left;
    this.layout();
    this.render();
    this.app.objects.render();
    this.app.positionEditor && this.app.positionEditor();
    if (!this.neededRects().every((rc) => this.covered(rc))) {
      clearTimeout(this.fetchTimer);
      this.fetchTimer = setTimeout(() => this.ensureData(false).then(() => this.render()), 30);
    }
  }

  // Scrolls so (r, c) is fully visible.
  reveal(r, c) {
    const L = this.layout();
    let top = this.top, left = this.left;
    if (r >= this.frozenRows) {
      if (r < top) top = r;
      else {
        let y = this.frozenY;
        for (let i = top; i <= r; i++) y += this.rowH(i);
        while (y > this.height && top < r) { y -= this.rowH(top); top++; }
      }
    }
    if (c >= this.frozenCols) {
      if (c < left) left = c;
      else {
        let x = this.frozenX;
        for (let i = left; i <= c; i++) x += this.colW(i);
        while (x > this.width && left < c) { x -= this.colW(left); left++; }
      }
    }
    void L;
    this.scrollTo(top, left);
  }

  setSelection(ranges, active, anchor) {
    this.sel = { ranges, active, anchor: anchor || active };
    this.render();
    this.app.onSelection();
  }

  selectCell(r, c) {
    r = clamp(r, 0, MAX_ROWS - 1);
    c = clamp(c, 0, MAX_COLS - 1);
    const m = this.mergeAt(r, c);
    const rc = m ? [...m] : [r, c, r, c];
    this.setSelection([rc], [m ? m[0] : r, m ? m[1] : c]);
    this.reveal(r, c);
  }

  // Visible neighbour skipping hidden rows/columns.
  step(r, c, dr, dc) {
    let nr = r + dr, nc = c + dc;
    while (nr > 0 && nr < MAX_ROWS - 1 && dr && this.rowH(nr) === 0) nr += dr;
    while (nc > 0 && nc < MAX_COLS - 1 && dc && this.colW(nc) === 0) nc += dc;
    // Step past a merged area.
    const m = this.mergeAt(r, c);
    if (m) {
      if (dr > 0) nr = m[2] + 1;
      if (dc > 0) nc = m[3] + 1;
    }
    return [clamp(nr, 0, MAX_ROWS - 1), clamp(nc, 0, MAX_COLS - 1)];
  }

  // ------------------------------------------------------------ hit test

  hit(x, y) {
    const L = this.L || this.layout();
    if (this.outlineHits) for (const h of this.outlineHits) if (x >= h.x && x <= h.x + h.w && y >= h.y && y <= h.y + h.h) return { area: 'outline', ...h };
    const inHeaderRow = y < L.hh, inHeaderCol = x < L.hw;
    let row = null, col = null;
    for (const rw of L.rows) if (y >= rw.y && y < rw.y + rw.h) { row = rw; break; }
    for (const cl of L.cols) if (x >= cl.x && x < cl.x + cl.w) { col = cl; break; }
    if (inHeaderRow && inHeaderCol) return { area: 'corner' };
    if (inHeaderRow) {
      if (y < this.outlineH()) return { area: 'none' };
      // Column boundary for resizing (right edge of a column, 4px).
      for (const cl of L.cols) {
        const edge = cl.x + cl.w;
        if (Math.abs(x - edge) <= 3) {
          // Hidden columns after this one: grab the last visible.
          return { area: 'colresize', c: cl.c, x: cl.x };
        }
      }
      return { area: 'colhead', c: col ? col.c : this.lastVisibleCol() };
    }
    if (inHeaderCol) {
      if (x < this.outlineW()) return { area: 'none' };
      for (const rw of L.rows) if (Math.abs(y - (rw.y + rw.h)) <= 2) return { area: 'rowresize', r: rw.r, y: rw.y };
      return { area: 'rowhead', r: row ? row.r : this.lastVisibleRow() };
    }
    const r = row ? row.r : this.lastVisibleRow(), c = col ? col.c : this.lastVisibleCol();
    // Fill handle and selection border.
    const sel = this.sel.ranges;
    if (sel.length === 1) {
      const rc = this.expandMerges(sel[0]);
      const sx = this.colX(rc[1]), sy = this.rowY(rc[0]);
      const ex = this.colX(rc[3] + 1), ey = this.rowY(rc[2] + 1);
      if (Math.abs(x - ex) <= 5 && Math.abs(y - ey) <= 5) return { area: 'fill', r, c };
      const onV = (Math.abs(x - sx) <= 3 || Math.abs(x - ex) <= 3) && y >= sy - 3 && y <= ey + 3;
      const onH = (Math.abs(y - sy) <= 3 || Math.abs(y - ey) <= 3) && x >= sx - 3 && x <= ex + 3;
      if (onV || onH) return { area: 'border', r, c };
    }
    return { area: 'cell', r, c };
  }

  lastVisibleRow() { const L = this.L; return L.rows.length ? L.rows[L.rows.length - 1].r : this.top; }
  lastVisibleCol() { const L = this.L; return L.cols.length ? L.cols[L.cols.length - 1].c : this.left; }

  // ---------------------------------------------------------------- events

  installEvents() {
    const cv = this.canvas;
    cv.addEventListener('mousedown', (e) => this.onDown(e));
    window.addEventListener('mousemove', (e) => this.onMove(e));
    window.addEventListener('mouseup', (e) => this.onUp(e));
    cv.addEventListener('dblclick', (e) => this.onDouble(e));
    cv.addEventListener('wheel', (e) => this.onWheel(e), { passive: false });
    cv.addEventListener('contextmenu', (e) => { e.preventDefault(); this.app.contextMenu(e, this.hit(...this.local(e))); });
    cv.addEventListener('mouseleave', () => this.app.hideCellTip && this.app.hideCellTip());
    this.installScrollbar(this.vthumb, true);
    this.installScrollbar(this.hthumb, false);
    this.vthumb.parentElement.addEventListener('mousedown', (e) => {
      if (e.target !== this.vthumb.parentElement) return;
      const vis = this.visibleRect();
      const page = vis[2] - vis[0];
      this.scrollTo(e.offsetY < this.vthumb.offsetTop ? this.top - page : this.top + page, this.left);
    });
    this.hthumb.parentElement.addEventListener('mousedown', (e) => {
      if (e.target !== this.hthumb.parentElement) return;
      const vis = this.visibleRect();
      const page = vis[3] - vis[1];
      this.scrollTo(this.top, e.offsetX < this.hthumb.offsetLeft ? this.left - page : this.left + page);
    });
  }

  installScrollbar(thumb, vertical) {
    thumb.addEventListener('mousedown', (e) => {
      e.preventDefault();
      e.stopPropagation();
      const start = vertical ? e.clientY : e.clientX;
      const startPos = vertical ? this.top : this.left;
      const track = vertical ? thumb.parentElement.clientHeight - thumb.offsetHeight : thumb.parentElement.clientWidth - thumb.offsetWidth;
      const extent = vertical ? this.extentR : this.extentC;
      thumb.classList.add('drag');
      const move = (ev) => {
        const d = (vertical ? ev.clientY : ev.clientX) - start;
        const pos = startPos + (d / Math.max(1, track)) * extent;
        if (vertical) this.scrollTo(pos, this.left);
        else this.scrollTo(this.top, pos);
      };
      const up = () => { thumb.classList.remove('drag'); window.removeEventListener('mousemove', move); window.removeEventListener('mouseup', up); };
      window.addEventListener('mousemove', move);
      window.addEventListener('mouseup', up);
    });
  }

  local(e) {
    const r = this.canvas.getBoundingClientRect();
    return [e.clientX - r.left, e.clientY - r.top];
  }

  onWheel(e) {
    e.preventDefault();
    if (e.ctrlKey) {
      this.app.setZoom(Math.round(this.zoom * 100 + (e.deltaY < 0 ? 10 : -10)));
      return;
    }
    const lines = e.deltaMode === 1 ? e.deltaY : e.deltaY / 33;
    const linesX = e.deltaMode === 1 ? e.deltaX : e.deltaX / 33;
    if (e.shiftKey && !e.deltaX) this.scrollTo(this.top, this.left + Math.sign(lines) * Math.max(1, Math.round(Math.abs(lines))));
    else {
      const dr = Math.abs(lines) < 1 && lines !== 0 ? Math.sign(lines) : Math.round(lines);
      const dc = Math.abs(linesX) < 1 && linesX !== 0 ? Math.sign(linesX) : Math.round(linesX);
      this.scrollTo(this.top + dr, this.left + dc);
    }
  }

  onDown(e) {
    if (e.button !== 0) return;
    const [x, y] = this.local(e);
    const h = this.hit(x, y);
    this.canvas.focus();
    if (this.app.editing && this.app.editor.wantsPointer(h, e)) return;
    if (this.app.editing) this.app.commitEdit();
    if (h.area === 'outline') {
      if (h.toggle !== undefined) this.app.exec('group', { sheet: this.sheetId, axis: h.axis, action: h.hide ? 'hide' : 'show', a: h.toggle, z: h.toggle });
      else this.app.exec('group', { sheet: this.sheetId, axis: h.axis, action: 'level', level: h.level });
      return;
    }
    const { ranges, anchor } = this.sel;
    if (h.area === 'corner') { this.setSelection([[0, 0, MAX_ROWS - 1, MAX_COLS - 1]], [this.top, this.left]); return; }
    if (h.area === 'colresize' || h.area === 'rowresize') {
      this.drag = { kind: h.area, index: h.area === 'colresize' ? h.c : h.r, start: h.area === 'colresize' ? x : y, size: h.area === 'colresize' ? this.colW(h.c) : this.rowH(h.r) };
      return;
    }
    if (h.area === 'fill') {
      this.drag = { kind: 'fill', src: this.expandMerges(ranges[0]), ghost: null, copy: e.ctrlKey };
      return;
    }
    if (h.area === 'border' && !e.shiftKey) {
      const src = this.expandMerges(ranges[0]);
      this.drag = { kind: 'move', src, startR: h.r, startC: h.c, ghost: null, copy: e.ctrlKey };
      return;
    }
    if (h.area === 'colhead') {
      const a = e.shiftKey ? anchor[1] : h.c;
      const rc = [0, Math.min(a, h.c), MAX_ROWS - 1, Math.max(a, h.c)];
      const next = e.ctrlKey ? [...ranges, rc] : [rc];
      this.setSelection(next, [this.top, e.shiftKey ? this.sel.active[1] : h.c], [0, a]);
      this.drag = { kind: 'cols', anchor: a, ctrl: e.ctrlKey };
      return;
    }
    if (h.area === 'rowhead') {
      const a = e.shiftKey ? anchor[0] : h.r;
      const rc = [Math.min(a, h.r), 0, Math.max(a, h.r), MAX_COLS - 1];
      const next = e.ctrlKey ? [...ranges, rc] : [rc];
      this.setSelection(next, [e.shiftKey ? this.sel.active[0] : h.r, this.left], [a, 0]);
      this.drag = { kind: 'rows', anchor: a, ctrl: e.ctrlKey };
      return;
    }
    if (h.area === 'cell') {
      // Hyperlinks open on click (without modifiers).
      const link = this.links.get(colName(h.c) + (h.r + 1));
      if (link && !e.shiftKey && !e.ctrlKey) {
        this.pendingLink = { link, r: h.r, c: h.c, t: Date.now() };
      }
      if (e.shiftKey) {
        const rc = this.expandMerges(normRect(anchor[0], anchor[1], h.r, h.c));
        const next = [...ranges.slice(0, -1), rc];
        this.setSelection(next, this.sel.active, anchor);
      } else {
        const m = this.mergeAt(h.r, h.c);
        const rc = m ? [...m] : [h.r, h.c, h.r, h.c];
        const next = e.ctrlKey ? [...ranges, rc] : [rc];
        this.setSelection(next, [m ? m[0] : h.r, m ? m[1] : h.c], [h.r, h.c]);
      }
      this.drag = { kind: 'select', ctrl: e.ctrlKey };
    }
  }

  onMove(e) {
    const [x, y] = this.local(e);
    if (!this.drag) {
      if (e.target !== this.canvas) return;
      const h = this.hit(x, y);
      const cursors = { colresize: 'col-resize', rowresize: 'row-resize', fill: 'crosshair', border: 'move', colhead: 's-resize', rowhead: 'e-resize', outline: 'pointer' };
      let cur = cursors[h.area] || 'cell';
      if (h.area === 'cell' && this.links.has(colName(h.c) + (h.r + 1))) cur = 'pointer';
      this.canvas.style.cursor = cur;
      if (h.area === 'cell') this.app.cellHover(h.r, h.c, e.clientX, e.clientY);
      else this.app.hideCellTip();
      return;
    }
    const d = this.drag;
    const h = this.hit(x, y);
    this.autoScroll(x, y);
    if (d.kind === 'colresize') {
      const size = Math.max(0, d.size + (x - d.start));
      this.colDims.set(d.index, { ...(this.colDims.get(d.index) || {}), size: size / this.zoom, hidden: size <= 0 });
      this.layout();
      this.render();
      d.moved = true;
      return;
    }
    if (d.kind === 'rowresize') {
      const size = Math.max(0, d.size + (y - d.start));
      this.rowDims.set(d.index, { ...(this.rowDims.get(d.index) || {}), size: size / this.zoom, hidden: size <= 0 });
      this.layout();
      this.render();
      d.moved = true;
      return;
    }
    if (d.kind === 'select' && (h.area === 'cell' || h.area === 'fill' || h.area === 'border')) {
      const [ar, ac] = this.sel.anchor;
      const rc = this.expandMerges(normRect(ar, ac, h.r, h.c));
      const ranges = [...this.sel.ranges.slice(0, -1), rc];
      if (JSON.stringify(ranges) !== JSON.stringify(this.sel.ranges)) this.setSelection(ranges, this.sel.active, this.sel.anchor);
      this.pendingLink = null;
      return;
    }
    if (d.kind === 'cols' && h.c !== undefined) {
      const rc = [0, Math.min(d.anchor, h.c), MAX_ROWS - 1, Math.max(d.anchor, h.c)];
      this.setSelection([...this.sel.ranges.slice(0, -1), rc], this.sel.active, this.sel.anchor);
      return;
    }
    if (d.kind === 'rows' && h.r !== undefined) {
      const rc = [Math.min(d.anchor, h.r), 0, Math.max(d.anchor, h.r), MAX_COLS - 1];
      this.setSelection([...this.sel.ranges.slice(0, -1), rc], this.sel.active, this.sel.anchor);
      return;
    }
    if (d.kind === 'fill' && h.r !== undefined) {
      const s = d.src;
      let g = s;
      const below = h.r - s[2], above = s[0] - h.r, right = h.c - s[3], leftw = s[1] - h.c;
      const vert = Math.max(below, above), horiz = Math.max(right, leftw);
      if (vert > 0 && vert >= horiz) g = below > 0 ? [s[0], s[1], h.r, s[3]] : [h.r, s[1], s[2], s[3]];
      else if (horiz > 0) g = right > 0 ? [s[0], s[1], s[2], h.c] : [s[0], h.c, s[2], s[3]];
      else if (h.r >= s[0] && h.r < s[2]) g = [s[0], s[1], h.r, s[3]]; // shrink to clear
      d.ghost = g;
      this.render();
      return;
    }
    if (d.kind === 'move' && h.r !== undefined) {
      const dr = h.r - d.startR, dc = h.c - d.startC;
      const s = d.src;
      const r1 = clamp(s[0] + dr, 0, MAX_ROWS - 1 - (s[2] - s[0])), c1 = clamp(s[1] + dc, 0, MAX_COLS - 1 - (s[3] - s[1]));
      d.ghost = [r1, c1, r1 + s[2] - s[0], c1 + s[3] - s[1]];
      d.copy = e.ctrlKey;
      this.render();
    }
  }

  autoScroll(x, y) {
    const L = this.L;
    clearInterval(this.scrollTimer);
    if (!this.drag || ['colresize', 'rowresize'].includes(this.drag.kind)) return;
    let dr = 0, dc = 0;
    if (y > this.height - 4) dr = 1;
    else if (y < L.hh && this.drag.kind !== 'cols') dr = -1;
    if (x > this.width - 4) dc = 1;
    else if (x < L.hw && this.drag.kind !== 'rows') dc = -1;
    if (dr || dc) this.scrollTimer = setInterval(() => this.scrollTo(this.top + dr, this.left + dc), 60);
  }

  onUp(e) {
    clearInterval(this.scrollTimer);
    const d = this.drag;
    this.drag = null;
    if (this.pendingLink) {
      const pl = this.pendingLink;
      this.pendingLink = null;
      if (Date.now() - pl.t < 600 && e.target === this.canvas) this.app.followLink(pl.link);
    }
    if (!d) return;
    if (d.kind === 'colresize' && d.moved) {
      const size = this.colDims.get(d.index).size;
      const ranges = this.sel.ranges.filter((rc) => rc[0] === 0 && rc[2] === MAX_ROWS - 1 && d.index >= rc[1] && d.index <= rc[3]);
      const [a, z] = ranges.length ? [ranges[0][1], ranges[0][3]] : [d.index, d.index];
      this.app.exec('dims', { sheet: this.sheetId, axis: 'cols', a, z, size: Math.round(size) });
    } else if (d.kind === 'rowresize' && d.moved) {
      const size = this.rowDims.get(d.index).size;
      const ranges = this.sel.ranges.filter((rc) => rc[1] === 0 && rc[3] === MAX_COLS - 1 && d.index >= rc[0] && d.index <= rc[2]);
      const [a, z] = ranges.length ? [ranges[0][0], ranges[0][2]] : [d.index, d.index];
      this.app.exec('dims', { sheet: this.sheetId, axis: 'rows', a, z, size: Math.round(size) });
    } else if (d.kind === 'fill' && d.ghost) {
      const dst = d.ghost;
      const copy = d.copy || e.ctrlKey;
      if (JSON.stringify(dst) !== JSON.stringify(d.src)) {
        this.app.exec('fill', { sheet: this.sheetId, src: d.src, dst, mode: copy ? 'copy' : 'series' }).then(() => {
          this.setSelection([dst[0] >= d.src[0] && dst[1] >= d.src[1] && dst[2] >= d.src[2] ? dst : dst], this.sel.active);
        });
      }
      this.render();
    } else if (d.kind === 'move' && d.ghost) {
      const dst = d.ghost;
      if (dst[0] !== d.src[0] || dst[1] !== d.src[1]) {
        this.app.exec('paste', { sheet: this.sheetId, src: { sheet: this.sheetId, rect: d.src }, rect: [dst[0], dst[1], dst[0], dst[1]], cut: !d.copy }).then(() => {
          this.setSelection([dst], [dst[0], dst[1]]);
        });
      }
      this.render();
    }
  }

  async onDouble(e) {
    const [x, y] = this.local(e);
    const h = this.hit(x, y);
    if (h.area === 'colresize') { this.app.autofit('cols', h.c, h.c); return; }
    if (h.area === 'rowresize') { this.app.autofit('rows', h.r, h.r); return; }
    if (h.area === 'fill') {
      // Double-click the fill handle: fill down as far as the column to the left has data.
      const s = this.expandMerges(this.sel.ranges[0]);
      const probe = s[1] > 0 ? s[1] - 1 : s[3] + 1;
      const res = await api('edge', { sheet: this.sheetId, r: s[2], c: probe, dr: 1, dc: 0 });
      if (res.r > s[2]) this.app.exec('fill', { sheet: this.sheetId, src: s, dst: [s[0], s[1], res.r, s[3]], mode: 'series' });
      return;
    }
    if (h.area === 'cell' || h.area === 'border') {
      const m = this.mergeAt(h.r, h.c);
      this.app.beginEdit(false, null, m ? m[0] : h.r, m ? m[1] : h.c);
    }
  }
}
