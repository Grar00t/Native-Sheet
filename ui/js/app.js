// Application controller: connects the grid, editor, ribbon, panes and
// dialogs to the command API.

import { initToken, api, ApiError, upload } from './api.js';
import { el, a1, rectA1, colName, parseRange, splitSheet, quoteSheet, toast, debounce, clamp, MAX_ROWS, MAX_COLS, parseTSV, THEME_COLORS, initials, fmtNum, rectContains } from './util.js';
import { icon } from './icons.js';
import { Grid } from './grid.js';
import { Editor } from './editor.js';
import { Objects, SMARTART_LAYOUTS, smartArtSvg } from './objects.js';
import { Panes } from './panes.js';
import { Ribbon, Menus } from './ribbon.js';
import { Backstage } from './backstage.js';
import * as D from './dialogs.js';
import * as D2 from './dialogs2.js';
import { PALETTES } from './charts.js';

class App {
  constructor() {
    this.viewState = new Map();
    this.state = { sheets: [], undo: [], redo: [] };
    this.bookMeta = {};
    this.pivots = [];
    this.functions = [];
    this.names = [];
    this.recentFunctions = [];
    this.watches = [];
    this.editing = false;
    this.activeCell = null;
    this.ctx = {};
    this.clip = null;
    this.lastFill = '#FFFF00';
    this.lastColor = '#C00000';
    this.borderStyle = 'thin';
    this.borderColor = '#000000';
    this.penColor = '#000000';
    this.hlColor = '#FFFF00';
    this.penWidth = 3;
    this.drawMode = null;
    this.clientId = Math.random().toString(36).slice(2, 12);
    this.prefs = this.loadPrefs();
    this.theme = this.prefs.theme || 'system';
  }

  // ------------------------------------------------------------- startup

  async start() {
    this.setTheme(this.theme, true);
    if (!initToken()) { document.getElementById('gate').hidden = false; return; }
    try {
      await this.loadState();
    } catch (e) {
      document.getElementById('gate').hidden = false;
      document.getElementById('gate-msg').textContent = e.status === 401 ? 'The access token is not valid for this server session. Open the address printed by native-sheet in the terminal.' : e.message;
      return;
    }
    document.getElementById('app').hidden = false;
    this.grid = new Grid(this, document.getElementById('grid-wrap'));
    this.editor = new Editor(this);
    this.objects = new Objects(this);
    this.panes = new Panes(this);
    this.menus = new Menus(this);
    this.ribbon = new Ribbon(this);
    this.backstage = new Backstage(this);
    D.initDialogs(this);
    D2.initDialogs2(this);
    const [fns] = await Promise.all([api('functions'), this.loadNames(), this.loadBookMeta()]);
    this.functions = fns.functions;
    this.pivots = this.bookMeta.pivots || [];
    this.wire();
    await this.grid.loadSheet(this.state.active);
    this.renderChrome();
    this.ribbon.render();
    this.onSelection();
    this.grid.canvas.focus();
    setInterval(() => this.poll(), 1500);
  }

  async loadState() {
    this.state = await api('state');
    return this.state;
  }

  async loadNames() { this.names = (await api('names')).names; }
  async loadBookMeta() {
    this.bookMeta = (await api('bookMeta')).meta;
    this.pivots = this.bookMeta.pivots || [];
  }
  async loadPivots() { await this.loadBookMeta(); }

  // Everything after a new workbook is opened.
  async reloadBook() {
    this.viewState.clear();
    this.clip = null;
    this.grid.copyRect = null;
    this.grid.styles.clear();
    await this.loadState();
    await Promise.all([this.loadNames(), this.loadBookMeta()]);
    this.panes.close();
    await this.grid.loadSheet(this.state.active);
    this.renderChrome();
    this.updateContext();
  }

  async refreshAll() {
    await this.loadState();
    await this.loadBookMeta();
    if (this.state.active !== this.grid.sheetId) { this.grid.saveViewState(); await this.grid.loadSheet(this.state.active); }
    else await this.grid.refresh();
    this.objects.invalidateCharts();
    this.renderChrome();
    this.updateContext();
    this.onSelection();
  }

  // ------------------------------------------------------- command calls

  async exec(cmd, body = {}) {
    try {
      const res = await api(cmd, body);
      if (cmd !== 'sheetOp' || body.action !== 'activate') this.lastAction = { cmd, body };
      await this.afterChange(res, cmd);
      return res;
    } catch (e) {
      if (e instanceof ApiError && e.status === 409 && e.data && e.data.validation) return this.validationFailed(cmd, body, e.data);
      if (e instanceof ApiError && e.status === 423) this.showProtectedView();
      toast(e.message, true);
      return null;
    }
  }

  async afterChange(res, cmd) {
    await this.loadState();
    if (cmd === 'file') { this.renderTitle(); return; }
    if (['name', 'table', 'sheetOp', 'undo', 'script', 'query'].includes(cmd)) await this.loadNames();
    if (['pivot', 'query', 'scenario', 'solver', 'script', 'undo', 'props', 'sheetOp'].includes(cmd)) await this.loadBookMeta();
    const changed = res.version !== this.grid.version;
    const sheetGone = !this.state.sheets.some((s) => s.id === this.grid.sheetId);
    if (this.state.active !== this.grid.sheetId || sheetGone) {
      this.grid.saveViewState();
      await this.grid.loadSheet(this.state.active);
    } else if (changed || cmd === 'sheetView' || cmd === 'undo') {
      await this.grid.refresh();
    }
    // Any change can alter values a chart, slicer or timeline reads.
    if (changed || cmd === 'undo') this.objects.invalidateCharts();
    this.renderTabs();
    this.renderTitle();
    this.panes.maybeRefresh();
    this.updateContext();
    this.onSelection();
  }

  async validationFailed(cmd, body, data) {
    if (data.validation === 'stop') {
      const retry = await D.confirmBox(data.title || 'Native Sheet', data.message, 'Retry', 'Cancel');
      if (retry) { this.grid.selectCell(body.r, body.c); this.beginEdit(false, null, body.r, body.c, false, body.text); }
      return null;
    }
    const go = await D.confirmBox(data.title || 'Native Sheet', data.message + (data.validation === 'warning' ? '\n\nContinue?' : ''), data.validation === 'warning' ? 'Yes' : 'OK', data.validation === 'warning' ? 'No' : 'Cancel');
    if (go) return this.exec(cmd, { ...body, force: true });
    return null;
  }

  showProtectedView() {
    const bar = document.getElementById('infobar');
    bar.replaceChildren(el('b', { text: 'PROTECTED VIEW' }), el('span', { text: 'This file was uploaded from another location and is open read-only. Enable editing if you trust its source.' }),
      el('button', { class: 'btn', text: 'Enable Editing', onclick: async () => { await this.exec('file', { action: 'enableEditing' }); await this.loadState(); bar.hidden = true; } }));
    bar.hidden = false;
  }

  // ---------------------------------------------------------- selection

  sheet() { return this.state.sheets.find((s) => s.id === this.grid.sheetId) || this.state.sheets[0]; }
  sheetByName(name) { return this.state.sheets.find((s) => s.name.toLowerCase() === String(name).toLowerCase()); }
  selRanges() { return this.grid.sel.ranges.map((r) => this.grid.expandMerges(r)); }
  sheetProtected() { return !!(this.grid.info && this.grid.info.meta.protection && this.grid.info.meta.protection.enabled); }

  selectionRef(withSheet = true) {
    const r = this.selRanges();
    const txt = r.map(rectA1).join(',');
    return withSheet ? quoteSheet(this.sheet().name) + '!' + rectA1(r[0]) : txt;
  }

  tableAt(r, c) {
    for (const t of this.grid.tables || []) if (rectContains(t.rect, r, c)) return { ...t.t, rect: t.rect };
    return null;
  }

  pivotAtSelection() {
    const [r, c] = this.grid.sel.active;
    return this.pivots.find((p) => p.sheet === this.grid.sheetId && p.extent && rectContains(p.extent, r, c));
  }

  onSelection = debounce(async () => {
    const g = this.grid;
    if (!g.info) return;
    const [r, c] = g.sel.active;
    this.updateNameBox();
    try {
      const info = await api('cell', { sheet: g.sheetId, r, c });
      if (g.sel.active[0] !== r || g.sel.active[1] !== c) return; // selection moved on
      this.activeCell = info;
      this.activeKey = g.sheetId + ':' + r + ':' + c;
    } catch (e) { this.activeCell = null; this.activeKey = null; }
    if (!this.editing) {
      const f = document.getElementById('formula');
      f.value = this.activeCell ? this.activeCell.input : '';
      f.readOnly = !!(this.activeCell && !this.activeCell.editable);
    }
    this.ribbon.update();
    this.updateContext();
    this.positionCellButtons();
    this.updateStats();
    if (this.painterPending) this.applyPainter();
  }, 60);

  updateNameBox() {
    const g = this.grid;
    const nb = document.getElementById('namebox');
    if (document.activeElement === nb) return;
    const rs = g.sel.ranges;
    const last = rs[rs.length - 1];
    if (g.drag && g.drag.kind === 'select' && (last[0] !== last[2] || last[1] !== last[3])) { nb.value = `${last[2] - last[0] + 1}R x ${last[3] - last[1] + 1}C`; return; }
    // A defined name that exactly matches the selection is shown instead.
    const sel = rectA1(g.expandMerges(last)).replace(/\$/g, '');
    const nm = this.names.find((n) => !n.table && n.formula.replace(/\$/g, '').replace(/^.*!/, '') === sel && n.formula.includes(this.sheet().name));
    nb.value = nm ? nm.name : a1(g.sel.active[0], g.sel.active[1]);
  }

  updateStats = debounce(async () => {
    const st = document.getElementById('st-stats');
    const rs = this.selRanges();
    const single = rs.length === 1 && rs[0][0] === rs[0][2] && rs[0][1] === rs[0][3];
    if (single) { st.replaceChildren(); return; }
    try {
      const s = await api('stats', { sheet: this.grid.sheetId, ranges: rs });
      const show = this.prefs.stats || { average: true, count: true, sum: true };
      const parts = [];
      if (show.average && s.average !== undefined) parts.push(['Average', fmtNum(s.average)]);
      if (show.count && s.count) parts.push(['Count', s.count]);
      if (show.numCount && s.numCount) parts.push(['Numerical Count', s.numCount]);
      if (show.min && s.min !== undefined) parts.push(['Min', fmtNum(s.min)]);
      if (show.max && s.max !== undefined) parts.push(['Max', fmtNum(s.max)]);
      if (show.sum && s.numCount) parts.push(['Sum', fmtNum(s.sum)]);
      st.replaceChildren(...parts.map(([k, v]) => el('span', { text: `${k}: ${v}` })));
    } catch (e) { st.replaceChildren(); }
  }, 150);

  updateContext() {
    if (!this.grid || !this.grid.info) return;
    const [r, c] = this.grid.sel.active;
    const t = this.tableAt(r, c);
    const pv = this.pivotAtSelection();
    const obj = this.objects.selected ? this.objects.get(this.objects.selected) : null;
    const key = JSON.stringify([t && t.name, t && [t.totals, t.bandedRows, t.bandedCols, t.firstCol, t.lastCol, t.style], pv && pv.id, obj && obj.id, obj && obj.type, this.state.recording, this.state.bookProtected, this.sheetProtected(), this.grid.viewMode, this.drawMode]);
    this.ctx = { table: t, pivot: pv, object: obj };
    if (key !== this.ctxKey) { this.ctxKey = key; this.ribbon.render(); }
  }

  onObjectSelection(o) {
    this.updateContext();
    if (o && (o.type === 'chart')) this.ribbon.current = 'chartDesign';
    else if (o) this.ribbon.current = 'shapeFormat';
    else if (['chartDesign', 'shapeFormat'].includes(this.ribbon.current)) this.ribbon.current = 'home';
    this.ribbon.render();
  }

  async gotoCell(sheetId, r, c) {
    if (sheetId && sheetId !== this.grid.sheetId) await this.activateSheet(sheetId);
    this.grid.selectCell(r, c);
  }

  // Name box / Go To navigation: references, names and tables.
  async navigate(text) {
    text = (text || '').trim();
    if (!text) return false;
    const { sheet, ref } = splitSheet(text);
    let target = sheet ? this.sheetByName(sheet) : this.sheet();
    let rc = parseRange(ref);
    if (!rc) {
      const n = this.names.find((x) => x.name.toLowerCase() === text.toLowerCase());
      if (n) {
        const sp = splitSheet(n.formula.replace(/^=/, ''));
        target = sp.sheet ? this.sheetByName(sp.sheet) : this.sheet();
        rc = parseRange(sp.ref);
      }
    }
    if (!rc || !target) return false;
    if (target.id !== this.grid.sheetId) await this.activateSheet(target.id);
    this.grid.setSelection([rc], [rc[0], rc[1]]);
    this.grid.reveal(rc[0], rc[1]);
    return true;
  }

  async sortRegion() {
    const rs = this.selRanges();
    let rect = rs[0];
    if (rect[0] === rect[2] && rect[1] === rect[3]) {
      const reg = await api('region', { sheet: this.grid.sheetId, r: rect[0], c: rect[1] });
      return { rect: reg.rect, header: reg.header };
    }
    if (rect[2] === MAX_ROWS - 1 || rect[3] === MAX_COLS - 1) {
      const used = this.grid.info.used || [0, 0, 0, 0];
      rect = [rect[0], rect[1], Math.min(rect[2], used[2]), Math.min(rect[3], used[3])];
    }
    let header = true;
    for (let c = rect[1]; c <= rect[3]; c++) { const cell = this.grid.cell(rect[0], c); if (!cell || cell.k !== 2) header = false; }
    return { rect, header };
  }

  // ------------------------------------------------------------- editing

  beginEdit(replace, initial, r, c, inFormulaBar, presetText) {
    const g = this.grid;
    if (this.state.readonly) { this.showProtectedView(); return; }
    if (r === undefined) [r, c] = g.sel.active;
    if (this.activeCell && !this.activeCell.editable && r === g.sel.active[0] && c === g.sel.active[1]) {
      toast('The cell you are trying to change is on a protected sheet.', true);
      return;
    }
    if (this.activeCell && this.activeCell.spillOwner && !replace) {
      // Spilled cells show their formula greyed out; editing goes to the owner.
    }
    this.editing = true;
    this.editSheet = g.sheetId;
    this.editCell = [r, c];
    this.pendingWrap = false;
    // The cell's current input, when the cached cell info is for this cell.
    const known = this.activeCell && this.activeKey === g.sheetId + ':' + r + ':' + c;
    const original = presetText !== undefined ? presetText : known ? this.activeCell.input : replace ? null : (g.cell(r, c) || {}).v || '';
    this.editor.begin(replace, initial, r, c, inFormulaBar, original);
    if (presetText !== undefined) { this.editor.box.value = presetText; this.editor.formula.value = presetText; this.editor.update(); }
    document.getElementById('fx-cancel').disabled = false;
    document.getElementById('fx-enter').disabled = false;
    this.hideCellButtons();
    g.render();
  }

  async commitEdit(dir = 'down') {
    if (!this.editing) return;
    const text = this.editor.text;
    const [r, c] = this.editCell;
    const sheet = this.editSheet;
    const g = this.grid;
    const original = this.editor.original;
    const wrap = this.pendingWrap;
    this.editing = false;
    this.editor.end();
    this.setMode('Ready');
    document.getElementById('fx-cancel').disabled = true;
    document.getElementById('fx-enter').disabled = true;
    if (sheet !== g.sheetId) await this.activateSheet(sheet);
    const sel = this.selRanges();
    // Move first, so typing continues in the next cell while the change is sent.
    if (dir !== 'array' && dir !== 'fill' && dir !== 'stay') this.moveAfterEnter(dir);
    g.canvas.focus();
    let res;
    if (dir === 'array') res = await this.exec('set', { sheet, r: sel[0][0], c: sel[0][1], text, arrayRect: sel[0] });
    else if (dir === 'fill') {
      res = await this.exec('set', { sheet, r, c, text });
      if (res) for (const rc of sel) await this.exec('paste', { sheet, src: { sheet, rect: [r, c, r, c] }, rect: rc, what: 'formulas' });
    } else if (text !== original || dir === 'stay') {
      res = await this.exec('set', { sheet, r, c, text });
      if (res && wrap) await this.exec('format', { sheet, ranges: [[r, c, r, c]], patch: { wrap: 1 } });
      if (res && text.startsWith('=')) {
        const m = /^=\s*([A-Z][A-Z0-9.]*)\(/i.exec(text);
        if (m) this.recentFunctions = [m[1].toUpperCase(), ...this.recentFunctions.filter((x) => x !== m[1].toUpperCase())].slice(0, 10);
      }
    }
  }

  moveAfterEnter(dir) {
    const g = this.grid;
    const [r, c] = g.sel.active;
    const rs = g.sel.ranges;
    const rect = rs[rs.length - 1];
    const multi = rs.length === 1 && (rect[0] !== rect[2] || rect[1] !== rect[3]);
    const d = { down: [1, 0], up: [-1, 0], right: [0, 1], left: [0, -1] }[dir];
    if (dir === 'down' && this.prefs.enterMoves === false) return;
    if (multi) {
      // Enter and Tab cycle inside the selection.
      let nr = r + d[0], nc = c + d[1];
      if (nc > rect[3]) { nc = rect[1]; nr++; }
      if (nc < rect[1]) { nc = rect[3]; nr--; }
      if (nr > rect[2]) { nr = rect[0]; nc = dir === 'down' ? (c + 1 > rect[3] ? rect[1] : c + 1) : nc; }
      if (nr < rect[0]) { nr = rect[2]; }
      g.sel = { ranges: rs, active: [nr, nc], anchor: g.sel.anchor };
      g.reveal(nr, nc);
      g.render();
      this.onSelection();
      return;
    }
    const [nr, nc] = g.step(r, c, d[0], d[1]);
    g.selectCell(nr, nc);
  }

  cancelEdit() {
    if (!this.editing) return;
    this.editing = false;
    this.editor.end();
    this.setMode('Ready');
    document.getElementById('formula').value = this.activeCell ? this.activeCell.input : '';
    document.getElementById('fx-cancel').disabled = true;
    document.getElementById('fx-enter').disabled = true;
    this.grid.canvas.focus();
    this.positionCellButtons();
  }

  positionEditor() { if (this.editing) this.editor.position(); }

  setMode(m) { document.getElementById('st-mode').textContent = m; }

  insertText(text) {
    if (this.editing) {
      const t = this.editor.active;
      const s = t.selectionStart;
      t.value = t.value.slice(0, s) + text + t.value.slice(t.selectionEnd);
      t.setSelectionRange(s + text.length, s + text.length);
      this.editor.onInput(t);
      t.focus();
    } else {
      this.beginEdit(false);
      setTimeout(() => this.insertText(text), 0);
    }
  }

  insertFunctionText(name) {
    if (this.editing) {
      const t = this.editor.active;
      if (!t.value.startsWith('=')) { t.value = '=' + t.value; }
      this.insertText(name + '(');
    } else {
      this.beginEdit(true, '=' + name + '(');
      this.editor.update();
    }
  }

  async evaluateSelection(t) {
    const s = t.selectionStart, e = t.selectionEnd;
    const part = s === e ? t.value.replace(/^=/, '') : t.value.slice(s, e);
    try {
      const [r, c] = this.editCell;
      const res = await api('evaluate', { sheet: this.editSheet, r, c, formula: part });
      if (s === e) { t.value = '=' + res.text; }
      else t.value = t.value.slice(0, s) + res.text + t.value.slice(e);
      this.editor.onInput(t);
    } catch (err) { toast(err.message, true); }
  }

  // ---------------------------------------------------------- formatting

  async format(patch) {
    const res = await this.exec('format', { sheet: this.grid.sheetId, ranges: this.selRanges(), patch });
    return res;
  }

  toggle(key) {
    const st = (this.activeCell && this.activeCell.style) || {};
    return this.format({ [key]: st[key] ? 0 : 1 });
  }

  border(preset) {
    this.lastBorder = preset;
    return this.exec('format', { sheet: this.grid.sheetId, ranges: this.selRanges(), border: { preset, style: this.borderStyle, color: this.borderColor } });
  }

  borderMenu() {
    const p = (label, preset) => ({ label, run: () => this.border(preset) });
    return [{ header: 'Borders' }, p('Bottom Border', 'bottom'), p('Top Border', 'top'), p('Left Border', 'left'), p('Right Border', 'right'), '-',
      p('No Border', 'none'), p('All Borders', 'all'), p('Outside Borders', 'outside'), p('Thick Outside Borders', 'thickOutside'), p('Inside Borders', 'inside'), '-',
      p('Bottom Double Border', 'doubleBottom'), p('Thick Bottom Border', 'thickBottom'), p('Top and Bottom Border', 'topBottom'), p('Top and Thick Bottom Border', 'topThickBottom'), p('Top and Double Bottom Border', 'topDoubleBottom'),
      { header: 'Draw Borders' },
      { label: 'Line Color', sub: () => [...THEME_COLORS, '#C00000', '#FF0000', '#FFC000', '#00B050', '#0070C0', '#7030A0'].map((c) => ({ label: c, checked: this.borderColor === c, run: () => { this.borderColor = c; } })) },
      { label: 'Line Style', sub: () => ['thin', 'medium', 'thick', 'dashed', 'dotted', 'double', 'hair', 'dashDot'].map((s) => ({ label: s, checked: this.borderStyle === s, run: () => { this.borderStyle = s; } })) },
      '-', { label: 'More Borders...', run: () => D.formatCells(3) }];
  }

  decimals(delta) {
    const st = (this.activeCell && this.activeCell.style) || {};
    let code = st.fmt || 'General';
    if (code === 'General') {
      const disp = (this.activeCell && this.activeCell.display) || '';
      const m = /\.(\d+)/.exec(disp);
      const k = Math.max(0, (m ? m[1].length : 0) + delta);
      code = k ? '0.' + '0'.repeat(k) : '0';
    } else {
      code = code.split(';').map((sec) => {
        if (/^".*"$/.test(sec) || sec === '@') return sec;
        if (delta > 0) {
          if (/\.0*/.test(sec) && /\.\d*0/.test(sec)) return sec.replace(/(\.0*)(?!.*\.0)/, '$10');
          return sec.replace(/([0#])(?![0#,])(?!.*[0#])/, '$1.0');
        }
        if (/\.0(?![0])/.test(sec)) return sec.replace(/\.0(?![0])/, '');
        return sec.replace(/(\.0*)0(?!.*\.0)/, '$1');
      }).join(';');
    }
    return this.format({ fmt: code });
  }

  cfMenu() {
    const p = (label, kind) => ({ label, run: () => D.cfQuick(kind) });
    const add = (rule) => this.exec('cf', { sheet: this.grid.sheetId, action: 'add', ranges: this.selRanges(), rule });
    const scales = [['Green - Yellow - Red', ['#63BE7B', '#FFEB84', '#F8696B']], ['Red - Yellow - Green', ['#F8696B', '#FFEB84', '#63BE7B']], ['Green - White - Red', ['#63BE7B', '#FFFFFF', '#F8696B']], ['Red - White - Blue', ['#F8696B', '#FFFFFF', '#5A8AC6']], ['White - Green', ['#FFFFFF', '#63BE7B']], ['Green - White', ['#63BE7B', '#FFFFFF']], ['White - Red', ['#FFFFFF', '#F8696B']], ['Yellow - Green', ['#FFEF9C', '#63BE7B']]];
    return [
      { label: 'Highlight Cells Rules', sub: [p('Greater Than...', 'greaterThan'), p('Less Than...', 'lessThan'), p('Between...', 'between'), p('Equal To...', 'equal'), p('Text that Contains...', 'textContains'), p('A Date Occurring...', 'dateOccurring'), p('Duplicate Values...', 'duplicates')] },
      { label: 'Top/Bottom Rules', sub: [p('Top 10 Items...', 'top10'), p('Top 10%...', 'top10pct'), p('Bottom 10 Items...', 'bottom10'), p('Bottom 10%...', 'bottom10pct'), p('Above Average...', 'aboveAvg'), p('Below Average...', 'belowAvg')] },
      { label: 'Data Bars', sub: ['#638EC6', '#63C384', '#FF555A', '#FFB628', '#008AEF', '#D6007B'].map((c) => ({ label: c, run: () => add({ type: 'dataBar', colors: [c], cfvo: [{ type: 'min' }, { type: 'max' }] }) })) },
      { label: 'Color Scales', sub: scales.map(([n, cols]) => ({ label: n, run: () => add({ type: 'colorScale', colors: cols, cfvo: cols.length === 3 ? [{ type: 'min' }, { type: 'percentile', val: '50' }, { type: 'max' }] : [{ type: 'min' }, { type: 'max' }] }) })) },
      { label: 'Icon Sets', sub: [['3TrafficLights1', '3 Traffic Lights'], ['3Arrows', '3 Arrows'], ['3Symbols', '3 Symbols'], ['3Flags', '3 Flags'], ['4TrafficLights', '4 Traffic Lights'], ['5Arrows', '5 Arrows']].map(([s, n]) => ({ label: n, run: () => add({ type: 'iconSet', iconSet: s, cfvo: Array.from({ length: +s[0] }, (_, i) => ({ type: 'percent', val: String(Math.round((i * 100) / +s[0])) })) }) })) },
      '-', { label: 'New Rule...', run: () => D.cfRuleDialog() },
      { label: 'Clear Rules', sub: [{ label: 'Clear Rules from Selected Cells', run: () => this.exec('cf', { sheet: this.grid.sheetId, action: 'clear', ranges: this.selRanges() }) }, { label: 'Clear Rules from Entire Sheet', run: () => this.exec('cf', { sheet: this.grid.sheetId, action: 'clear', all: true }) }] },
      { label: 'Manage Rules...', run: () => D.cfManage() }];
  }

  formatPainter() {
    if (this.painter) { this.painter = null; this.ribbon.update(); return; }
    this.painter = { sheet: this.grid.sheetId, rect: this.selRanges()[0] };
    this.painterPending = false;
    toast('Select the cells to apply the formatting to.');
    this.ribbon.update();
    const once = () => { window.removeEventListener('mouseup', once, true); setTimeout(() => { if (this.painter) this.painterPending = true; this.applyPainter(); }, 80); };
    setTimeout(() => window.addEventListener('mouseup', once, true), 0);
  }

  async applyPainter() {
    if (!this.painter || !this.painterPending) return;
    const p = this.painter;
    this.painter = null;
    this.painterPending = false;
    const dst = this.selRanges()[0];
    await this.exec('paste', { sheet: this.grid.sheetId, src: { sheet: p.sheet, rect: p.rect }, rect: dst, what: 'formats' });
    this.ribbon.update();
  }

  // ----------------------------------------------------------- clipboard

  async copy(cut) {
    const g = this.grid;
    const rs = this.selRanges();
    if (rs.length > 1) { toast('This action does not work on multiple selections.', true); return; }
    this.clip = { sheet: g.sheetId, rect: rs[0], cut };
    g.copyRect = rs[0];
    g.copyRectSheet = g.sheetId;
    g.render();
    try {
      const res = await api('copyText', { sheet: g.sheetId, rect: rs[0] });
      this.clipText = res.text;
      if (navigator.clipboard && window.ClipboardItem) {
        await navigator.clipboard.write([new ClipboardItem({ 'text/plain': new Blob([res.text], { type: 'text/plain' }), 'text/html': new Blob([res.html], { type: 'text/html' }) })]);
      } else if (navigator.clipboard) await navigator.clipboard.writeText(res.text);
    } catch (e) { /* the internal clipboard still works */ }
  }

  async paste() {
    // Prefer the internal clipboard when the system clipboard still holds our copy.
    let text = null;
    try { if (navigator.clipboard && navigator.clipboard.readText) text = await navigator.clipboard.readText(); } catch (e) { text = null; }
    if (this.clip && (text === null || text === this.clipText)) return this.pasteInternal('all');
    if (text !== null) return this.pasteText(text);
    if (this.clip) return this.pasteInternal('all');
    toast('Use Ctrl+V to paste from other programs.');
  }

  async pasteInternal(what, opts = {}) {
    if (!this.clip) { toast('Copy cells first.'); return; }
    const c = this.clip;
    const dst = this.selRanges()[0];
    const res = await this.exec('paste', { sheet: this.grid.sheetId, src: { sheet: c.sheet, rect: c.rect }, rect: dst, what, cut: c.cut && what === 'all', ...opts });
    if (res && c.cut) { this.clip = null; this.grid.copyRect = null; }
    if (res && res.rect) this.grid.setSelection([res.rect], [res.rect[0], res.rect[1]]);
    return res;
  }

  async pasteText(text, html) {
    let rows = null;
    if (html) {
      const doc = new DOMParser().parseFromString(html, 'text/html');
      const table = doc.querySelector('table');
      if (table) rows = [...table.rows].map((tr) => [...tr.cells].map((td) => td.innerText.replace(/\n$/, '')));
    }
    if (!rows) rows = parseTSV(text.replace(/\r?\n$/, ''));
    if (!rows.length) return;
    const [r, c] = this.grid.sel.active;
    const sel = this.selRanges()[0];
    // A single value pasted into a selection fills it.
    if (rows.length === 1 && rows[0].length === 1 && (sel[0] !== sel[2] || sel[1] !== sel[3]) && (sel[2] - sel[0] + 1) * (sel[3] - sel[1] + 1) <= 100000) {
      rows = Array.from({ length: sel[2] - sel[0] + 1 }, () => Array(sel[3] - sel[1] + 1).fill(rows[0][0]));
      return this.exec('setRange', { sheet: this.grid.sheetId, r: sel[0], c: sel[1], values: rows });
    }
    const res = await this.exec('setRange', { sheet: this.grid.sheetId, r, c, values: rows });
    if (res) this.grid.setSelection([[r, c, r + rows.length - 1, c + Math.max(...rows.map((x) => x.length)) - 1]], [r, c]);
    return res;
  }

  // ------------------------------------------------------------- actions

  async clear(what) {
    await this.exec('clear', { sheet: this.grid.sheetId, ranges: this.selRanges(), what });
  }

  async autoSum(fn) {
    const g = this.grid;
    const rs = this.selRanges();
    if (rs[0][0] === rs[0][2] && rs[0][1] === rs[0][3]) {
      const res = await api('autoSum', { sheet: g.sheetId, rect: rs[0], fn });
      this.beginEdit(true, res.formula);
      const t = this.editor.active;
      const open = res.formula.indexOf('(') + 1, close = res.formula.lastIndexOf(')');
      t.setSelectionRange(open, close);
      this.editor.update();
      return;
    }
    await this.exec('autoSum', { sheet: g.sheetId, rect: rs[0], fn });
  }

  async flashFill() {
    const [r, c] = this.grid.sel.active;
    const res = await this.exec('flashFill', { sheet: this.grid.sheetId, r, c });
    if (res) toast(res.filled ? `Flash Fill changed ${res.filled} cell(s).` : 'Flash Fill did not find a pattern to fill.');
  }

  async quickSort(desc) {
    const reg = await this.sortRegion();
    const col = clamp(this.grid.sel.active[1], reg.rect[1], reg.rect[3]);
    await this.exec('sort', { sheet: this.grid.sheetId, rect: reg.rect, keys: [{ col, desc }], header: reg.header });
  }

  async toggleFilter() {
    if (this.grid.filter) return this.exec('filter', { sheet: this.grid.sheetId, action: 'toggle' });
    const reg = await this.sortRegion();
    return this.exec('filter', { sheet: this.grid.sheetId, action: 'toggle', rect: reg.rect });
  }

  async gotoSpecialType(type) {
    const res = await api('gotoSpecial', { sheet: this.grid.sheetId, ranges: this.selRanges(), type });
    if (!res.ranges.length) { toast('No cells were found.'); return; }
    const ranges = res.ranges.slice(0, 2000);
    this.grid.setSelection(ranges, [ranges[0][0], ranges[0][1]]);
  }

  insertDelete(axis, del) {
    const rc = this.selRanges()[0];
    return this.exec('insertDelete', { sheet: this.grid.sheetId, what: axis, at: axis === 'rows' ? rc[0] : rc[1], n: axis === 'rows' ? rc[2] - rc[0] + 1 : rc[3] - rc[1] + 1, delete: del });
  }

  insertRowsOrCells() {
    const rc = this.selRanges()[0];
    if (rc[1] === 0 && rc[3] === MAX_COLS - 1) return this.insertDelete('rows', false);
    if (rc[0] === 0 && rc[2] === MAX_ROWS - 1) return this.insertDelete('cols', false);
    D.insertCells(false);
  }

  deleteRowsOrCells() {
    const rc = this.selRanges()[0];
    if (rc[1] === 0 && rc[3] === MAX_COLS - 1) return this.insertDelete('rows', true);
    if (rc[0] === 0 && rc[2] === MAX_ROWS - 1) return this.insertDelete('cols', true);
    D.insertCells(true);
  }

  hide(axis, hidden) {
    const rc = this.selRanges()[0];
    const a = axis === 'rows' ? rc[0] : rc[1], z = axis === 'rows' ? rc[2] : rc[3];
    // Unhiding a single selected row/column next to hidden ones reveals the hidden neighbours.
    return this.exec('dims', { sheet: this.grid.sheetId, axis, a: hidden ? a : Math.max(0, a - (a === z ? 1 : 0)), z: hidden ? z : z + (a === z ? 1 : 0), hidden });
  }

  async autofit(axis, a, z) {
    const g = this.grid;
    if (a === undefined) {
      const rc = this.selRanges()[0];
      a = axis === 'rows' ? rc[0] : rc[1];
      z = axis === 'rows' ? rc[2] : rc[3];
      if (z - a > 500) z = a + 500;
    }
    const res = await api('measure', { sheet: g.sheetId, axis, a, z });
    const ctx = g.measureCtx;
    const sizes = res.items.map((items, i) => {
      let best = 0;
      for (const [text, stId, other] of items) {
        const st = res.styles[stId] || {};
        ctx.font = g.font(st, 1);
        if (axis === 'cols') best = Math.max(best, ...text.split('\n').map((ln) => ctx.measureText(ln).width + 10 + (st.indent || 0) * 9));
        else {
          const lineH = (st.size || 11) * 96 / 72 * 1.25;
          let lines = text.split('\n').length;
          if (st.wrap) lines = g.wrapLines(text, g.colW(other) / g.zoom - 6, true).length;
          best = Math.max(best, lines * lineH + 5);
        }
      }
      return Math.ceil(best || (axis === 'cols' ? g.defColW() : g.defRowH()));
    });
    await this.exec('dims', { sheet: g.sheetId, axis, a, z, sizes });
  }

  group(delta) {
    const rc = this.selRanges()[0];
    const doit = (axis) => this.exec('group', { sheet: this.grid.sheetId, axis, action: delta > 0 ? 'group' : 'ungroup', a: axis === 'rows' ? rc[0] : rc[1], z: axis === 'rows' ? rc[2] : rc[3] });
    if (rc[1] === 0 && rc[3] === MAX_COLS - 1) return doit('rows');
    if (rc[0] === 0 && rc[2] === MAX_ROWS - 1) return doit('cols');
    const r = D.radio('grp', [['rows', 'Rows'], ['cols', 'Columns']], 'rows');
    D.dialog({ title: delta > 0 ? 'Group' : 'Ungroup', width: 260, body: r, buttons: [{ label: 'OK', primary: true, onClick: () => doit(r.value()) }, { label: 'Cancel' }] });
  }

  detail(show) {
    const [r] = this.grid.sel.active;
    return this.exec('group', { sheet: this.grid.sheetId, axis: 'rows', action: show ? 'show' : 'hide', a: r, z: r });
  }

  printPatch(patch) { return this.exec('sheetMeta', { sheet: this.grid.sheetId, key: 'print', patch }); }
  print() { return (this.grid.info && this.grid.info.meta.print) || {}; }
  viewPatch(patch) { return this.exec('sheetView', { sheet: this.grid.sheetId, patch }); }

  pageBreak(insert) {
    const [r, c] = this.grid.sel.active;
    const br = { rows: [...((this.print().breaks || {}).rows || [])], cols: [...((this.print().breaks || {}).cols || [])] };
    if (insert) { if (r && !br.rows.includes(r)) br.rows.push(r); if (c && !br.cols.includes(c)) br.cols.push(c); }
    else { br.rows = br.rows.filter((x) => x !== r); br.cols = br.cols.filter((x) => x !== c); }
    return this.printPatch({ breaks: br });
  }

  setZoom(z) {
    z = clamp(Math.round(z), 10, 400);
    document.getElementById('zoom').value = z;
    document.getElementById('zoom-val').textContent = z + '%';
    this.grid.zoom = z / 100;
    this.grid.layout();
    this.grid.render();
    this.objects.render();
    clearTimeout(this.zoomTimer);
    this.zoomTimer = setTimeout(() => api('sheetView', { sheet: this.grid.sheetId, patch: { zoom: z } }).then(() => this.grid.refresh()).catch(() => {}), 250);
  }

  zoomToSelection() {
    const g = this.grid;
    const rc = this.selRanges()[0];
    let w = 0, h = 0;
    for (let c = rc[1]; c <= Math.min(rc[3], rc[1] + 200); c++) w += g.colW(c) / g.zoom;
    for (let r = rc[0]; r <= Math.min(rc[2], rc[0] + 500); r++) h += g.rowH(r) / g.zoom;
    const z = Math.floor(Math.min((g.width - g.headerW()) / w, (g.height - g.headerH()) / h) * 100);
    this.setZoom(z);
    g.scrollTo(rc[0], rc[1]);
  }

  async freeze(kind) {
    const g = this.grid;
    if (kind === 'selection' && (g.frozenRows || g.frozenCols)) return this.viewPatch({ freeze: null });
    const [r, c] = g.sel.active;
    if (kind === 'row') return this.viewPatch({ freeze: { rows: g.top + 1, cols: 0 } });
    if (kind === 'col') return this.viewPatch({ freeze: { rows: 0, cols: g.left + 1 } });
    return this.viewPatch({ freeze: { rows: r, cols: c } });
  }

  toggleFormulaBar() {
    this.prefs.hideFormulaBar = !this.prefs.hideFormulaBar;
    document.getElementById('formula-bar').hidden = !!this.prefs.hideFormulaBar;
    this.savePrefs();
    this.ribbon.update();
  }

  objectOrder(to) {
    const id = this.objects.selected;
    if (!id) return;
    return this.exec('object', { sheet: this.grid.sheetId, action: 'order', id, to });
  }

  functionMenu(cat) {
    return this.functions.filter((f) => f.cat === cat).map((f) => ({ label: f.name, run: () => this.insertFunctionText(f.name) }));
  }

  async trace(kind) {
    const g = this.grid;
    const [r, c] = g.sel.active;
    const res = await api('audit', { what: kind, sheet: g.sheetId, r, c });
    if (!res.items.length) { toast(kind === 'precedents' ? 'This cell has no precedents.' : 'No formulas refer to this cell.'); return; }
    const other = [];
    for (const it of res.items) {
      if (it.sheet !== g.sheetId) { other.push(it.text); continue; }
      if (kind === 'precedents') g.arrows.push({ from: it.range, to: [r, c] });
      else g.arrows.push({ from: [r, c, r, c], to: [it.range[0], it.range[1]] });
    }
    if (other.length) toast((kind === 'precedents' ? 'Also refers to: ' : 'Also used by: ') + other.slice(0, 5).join(', '));
    g.render();
  }

  clearArrows() { this.grid.arrows = []; this.grid.render(); }

  async circleInvalid() {
    const res = await api('audit', { what: 'invalid', sheet: this.grid.sheetId });
    this.grid.circles = res.items.slice(0, 255);
    this.grid.render();
    if (!res.items.length) toast('All values meet the validation rules.');
  }

  clearCircles() { this.grid.circles = []; this.grid.render(); }

  async insertPicture() {
    const file = el('input', { type: 'file', accept: 'image/png,image/jpeg,image/gif,image/webp,image/bmp,image/svg+xml' });
    file.addEventListener('change', () => {
      const f = file.files[0];
      if (!f) return;
      if (f.size > 12 * 1024 * 1024) { toast('Pictures must be smaller than 12 MB.', true); return; }
      const rd = new FileReader();
      rd.onload = () => {
        const img = new Image();
        img.onload = () => {
          const scale = Math.min(1, 480 / img.width, 360 / img.height);
          this.objects.add({ type: 'picture', src: rd.result, w: Math.round(img.width * scale) || 200, h: Math.round(img.height * scale) || 150, name: f.name });
        };
        img.onerror = () => toast('The picture could not be read.', true);
        img.src = rd.result;
      };
      rd.readAsDataURL(f);
    });
    file.click();
  }

  // Insert or edit a SmartArt graphic: a layout and an indented outline.
  smartArtDialog(existing) {
    const layout = D.select(Object.entries(SMARTART_LAYOUTS), existing ? existing.layout : 'process');
    const text = el('textarea', { class: 'field', style: { minHeight: '140px', fontFamily: 'Consolas, monospace' } });
    text.value = existing ? existing.text || '' : 'Plan\nBuild\nTest\nRelease';
    const color = el('input', { type: 'color', value: existing ? existing.color || '#4472C4' : '#4472C4' });
    const preview = el('div', { style: { height: '160px', border: '1px solid var(--line)', background: '#fff' } });
    const draw = () => preview.replaceChildren(smartArtSvg({ layout: layout.value, text: text.value, color: color.value, w: 420, h: 160 }));
    for (const x of [layout, text, color]) x.addEventListener('input', draw);
    layout.addEventListener('change', draw);
    draw();
    D.dialog({
      title: existing ? 'Edit SmartArt' : 'Choose a SmartArt Graphic', width: 520,
      body: el('div', { class: 'form' }, ...D.row('Layout', layout), ...D.row('Text', text, 'One item per line. Indent with two spaces for a lower level (Hierarchy and List).'), ...D.row('Color', color), el('label', { text: 'Preview' }), preview),
      buttons: [{ label: 'OK', primary: true, onClick: () => {
        const obj = { layout: layout.value, text: text.value, color: color.value };
        if (existing) return this.objects.update(existing.id, obj);
        return this.objects.add({ type: 'smartart', ...obj, w: 420, h: 240, name: SMARTART_LAYOUTS[layout.value] });
      } }, { label: 'Cancel' }],
    });
  }

  async recommendedChart() {
    const reg = await this.sortRegion();
    const ref = quoteSheet(this.sheet().name) + '!' + rectA1(reg.rect);
    const data = await api('chartData', { sheet: this.grid.sheetId, range: ref });
    const n = data.categories.length, s = data.series.length;
    const m = data.matrix || [];
    const numericFirst = m.length > 1 && typeof m[1][0] === 'number' && !reg.header ? true : m.length > 1 && typeof m[1][0] === 'number' && data.numFmt && /[dmy]/.test(data.numFmt) === false && s >= 1 && typeof m[1][1] === 'number' && m[0].every((x) => typeof x === 'string');
    const type = numericFirst && s >= 1 ? 'scatter' : n > 12 ? 'line' : s === 1 && n <= 6 ? 'pie' : 'column';
    await D2.insertChart(type, ref);
  }

  async pivotChart() {
    const pv = this.pivotAtSelection();
    if (!pv) { toast('Select a cell in a PivotTable first.'); D2.pivotDialog(false); return; }
    await this.objects.add({ type: 'chart', chartType: 'column', pivot: pv.id, w: 480, h: 290, title: pv.name });
  }

  async resizeTable(t) {
    const v = await D.promptBox('Resize Table', 'Select the new data range for your table', rectA1(t.rect));
    if (v === null) return;
    const rc = parseRange(v);
    if (!rc) { toast('The reference is not valid.', true); return; }
    await this.exec('table', { action: 'resize', name: t.name, rect: rc });
  }

  setDraw(tool) {
    this.drawMode = tool;
    if (!tool) this.objects.stopInk();
    else this.objects.startInk(tool, tool === 'highlighter' ? this.hlColor : this.penColor, tool === 'highlighter' ? Math.max(8, this.penWidth * 3) : this.penWidth);
    this.updateContext();
    this.ribbon.update();
  }

  async runScript(name) {
    return this.exec('script', { action: 'run', name });
  }

  async stopRecording() {
    const res = await this.exec('script', { action: 'stop' });
    if (res) toast('Macro recorded.');
  }

  themeColors() {
    const p = (this.bookMeta.theme || {}).palette;
    return p && PALETTES[p] ? ['#FFFFFF', '#000000', '#E7E6E6', '#44546A', ...PALETTES[p].slice(0, 6)] : THEME_COLORS;
  }

  // ------------------------------------------------------- notes/comments

  async editNote() {
    const [r, c] = this.grid.sel.active;
    const cur = this.activeCell && this.activeCell.note ? this.activeCell.note.text : '';
    const t = el('textarea', { class: 'field', style: { minHeight: '100px' } });
    t.value = cur;
    D.dialog({ title: (cur ? 'Edit' : 'New') + ' Note — ' + a1(r, c), width: 360, body: t, buttons: [{ label: 'OK', primary: true, onClick: () => this.exec('note', { sheet: this.grid.sheetId, r, c, text: t.value }) }, { label: 'Cancel' }] });
  }

  deleteNote() {
    const [r, c] = this.grid.sel.active;
    return this.exec('note', { sheet: this.grid.sheetId, r, c, text: null });
  }

  async deleteComment() {
    const cm = this.activeCell && this.activeCell.comment;
    if (!cm) { toast('The active cell has no comment.'); return; }
    await this.exec('comment', { sheet: this.grid.sheetId, action: 'delete', id: cm.id });
  }

  jumpMeta(key, dir) {
    const list = (this.grid.info.meta[key] || []).map((x) => parseRange(x.ref)).filter(Boolean).sort((a, b) => a[0] - b[0] || a[1] - b[1]);
    if (!list.length) { toast(key === 'notes' ? 'There are no notes on this sheet.' : 'There are no comments on this sheet.'); return; }
    const [r, c] = this.grid.sel.active;
    const idx = list.findIndex((x) => x[0] > r || (x[0] === r && x[1] > c));
    let target;
    if (dir > 0) target = idx >= 0 ? list[idx] : list[0];
    else {
      const before = list.filter((x) => x[0] < r || (x[0] === r && x[1] < c));
      target = before.length ? before[before.length - 1] : list[list.length - 1];
    }
    this.grid.selectCell(target[0], target[1]);
    if (key === 'comments') setTimeout(() => this.panes.comments(), 100);
  }

  nextComment(d) { this.jumpMeta('comments', d); }
  nextNote(d) { this.jumpMeta('notes', d); }

  toggleAllNotes() { this.showAllNotes = !this.showAllNotes; this.positionCellButtons(); }

  // Hover tips for notes, comments and links.
  cellHover(r, c, x, y) {
    const key = r + ':' + c;
    if (this.hoverKey === key) return;
    this.hoverKey = key;
    this.hideCellTip();
    const ref = a1(r, c);
    const n = this.grid.noteRefs.get(ref), link = this.grid.links.get(ref);
    if (!n && !link) return;
    this.tipTimer = setTimeout(() => {
      const tip = el('div', { class: 'cell-tip' });
      if (n && n.kind === 'note') tip.append(el('span', { class: 'who', text: n.data.author || '' }), n.data.text || '');
      else if (n) {
        const first = (n.data.thread || [])[0] || {};
        tip.append(el('span', { class: 'who', text: first.author || '' }), first.text || '', (n.data.thread || []).length > 1 ? el('div', { class: 'hint', text: `${n.data.thread.length - 1} more repl${n.data.thread.length > 2 ? 'ies' : 'y'}` }) : '');
      }
      if (link) tip.append(el('div', { text: (link.tip || link.url || link.location) + ' — click to follow' }));
      tip.style.left = x + 14 + 'px';
      tip.style.top = y + 14 + 'px';
      document.body.append(tip);
      this.tip = tip;
    }, 350);
  }

  hideCellTip() {
    clearTimeout(this.tipTimer);
    if (this.tip) { this.tip.remove(); this.tip = null; }
    if (!this.grid || !this.grid.canvas.matches(':hover')) this.hoverKey = null;
  }

  async followLink(link) {
    if (link.location) { if (!(await this.navigate(link.location))) toast('Reference is not valid.', true); return; }
    const url = link.url || '';
    if (/^(https?:|mailto:)/i.test(url)) window.open(url, '_blank', 'noopener,noreferrer');
    else toast('Only web and e-mail links can be opened from the browser.', true);
  }

  // Validation drop-down button, input message and visible notes.
  hideCellButtons(includeList = true) {
    for (const n of this.grid.overlay.querySelectorAll('.dv-button, .input-msg, .note-box' + (includeList ? ', .dv-list' : ''))) n.remove();
  }

  // Re-placed on every redraw; an open validation list stays open while the
  // selection is unchanged.
  positionCellButtons() {
    if (!this.grid || !this.grid.L) return;
    const list = this.grid.overlay.querySelector('.dv-list');
    if (list && list.dataset.cell !== this.grid.sel.active.join(':')) list.remove();
    this.hideCellButtons(false);
    const g = this.grid;
    if (this.showAllNotes) {
      for (const n of g.info.meta.notes || []) {
        const rc = parseRange(n.ref);
        if (!rc) continue;
        const p = g.cellRect(rc[0], rc[1]);
        if (p.x > g.width || p.y > g.height || p.x + p.w < 0 || p.y < 0) continue;
        g.overlay.append(el('div', { class: 'input-msg note-box', style: { left: p.x + p.w + 6 + 'px', top: p.y + 'px' } }, el('b', { text: n.author || '' }), n.text || ''));
      }
    }
    if (this.editing || !this.activeCell) return;
    const [r, c] = g.sel.active;
    const p = g.cellRect(r, c);
    const dv = this.activeCell.validation;
    if (dv && dv.type === 'list' && dv.showDropDown !== false && this.activeCell.list) {
      const btn = el('button', { class: 'dv-button', text: '▾', title: 'Pick from list', style: { left: p.x + p.w + 1 + 'px', top: p.y + p.h - 17 + 'px' } });
      btn.addEventListener('mousedown', (e) => { e.preventDefault(); e.stopPropagation(); this.openDvList(); });
      g.overlay.append(btn);
    }
    if (dv && dv.showInput !== false && (dv.prompt || dv.promptTitle)) {
      g.overlay.append(el('div', { class: 'input-msg', style: { left: p.x + 10 + 'px', top: p.y + p.h + 6 + 'px' } }, dv.promptTitle ? el('b', { text: dv.promptTitle }) : null, dv.prompt || ''));
    }
  }

  openDvList() {
    const g = this.grid;
    const items = (this.activeCell && this.activeCell.list) || [];
    if (!items.length) return;
    const [r, c] = g.sel.active;
    const p = g.cellRect(r, c);
    const list = el('div', { class: 'dv-list', role: 'listbox', 'data-cell': r + ':' + c, style: { left: p.x + 'px', top: p.y + p.h + 'px', minWidth: p.w + 'px' } });
    let idx = Math.max(0, items.indexOf(this.activeCell.display));
    const pick = (v) => { list.remove(); this.exec('set', { sheet: g.sheetId, r, c, text: v }); g.canvas.focus(); };
    items.forEach((v, i) => list.append(el('div', { text: v, class: i === idx ? 'active' : '', onmousedown: (e) => { e.preventDefault(); pick(v); } })));
    g.overlay.append(list);
    const key = (e) => {
      if (!list.isConnected) { document.removeEventListener('keydown', key, true); return; }
      if (e.key === 'ArrowDown' || e.key === 'ArrowUp') { idx = clamp(idx + (e.key === 'ArrowDown' ? 1 : -1), 0, items.length - 1); [...list.children].forEach((x, i) => x.classList.toggle('active', i === idx)); list.children[idx].scrollIntoView({ block: 'nearest' }); }
      else if (e.key === 'Enter') pick(items[idx]);
      else if (e.key !== 'Escape') return;
      else list.remove();
      e.preventDefault();
      e.stopPropagation();
    };
    document.addEventListener('keydown', key, true);
    setTimeout(() => document.addEventListener('mousedown', function close(e) { if (!list.contains(e.target)) { list.remove(); document.removeEventListener('mousedown', close); } }), 0);
  }

  // AutoFilter drop-down.
  async openFilterMenu(col, btn) {
    const g = this.grid;
    const fr = g.filterRect;
    const rel = col - fr[1];
    const spec = (g.filter.columns || []).find((x) => x.col === rel) || null;
    let values;
    try { values = (await api('filterValues', { sheet: g.sheetId, c: col })).values; } catch (e) { toast(e.message, true); return; }
    this.menus.closeAll();
    const menu = el('div', { class: 'menu', style: { width: '260px' } });
    const item = (label, run, iconName) => { const mi = el('div', { class: 'mi' }, iconName ? el('span', { html: icon(iconName) }) : el('span', { style: { width: '16px' } }), el('span', { text: label })); mi.addEventListener('click', () => { this.menus.closeAll(); run(); }); return mi; };
    const header = g.cell(fr[0], col);
    const name = header ? header.v : colName(col);
    menu.append(
      item('Sort A to Z', () => this.exec('sort', { sheet: g.sheetId, rect: fr, keys: [{ col }], header: true }), 'sortaz'),
      item('Sort Z to A', () => this.exec('sort', { sheet: g.sheetId, rect: fr, keys: [{ col, desc: true }], header: true }), 'sortza'),
      el('div', { class: 'sep' }));
    const clearItem = item(`Clear Filter From "${name}"`, () => this.exec('filter', { sheet: g.sheetId, action: 'column', col: rel, spec: null }), 'clearfilter');
    if (!spec) clearItem.classList.add('disabled');
    const numeric = values.length && values.filter((v) => !v.blank).every((v) => !isNaN(parseFloat(v.text.replace(/[,$%]/g, ''))));
    const custom = (op) => {
      const v1 = D.input(''), op2 = D.select([['equal', 'equals'], ['notEqual', 'does not equal'], ['greaterThan', 'is greater than'], ['greaterThanOrEqual', 'is greater than or equal to'], ['lessThan', 'is less than'], ['lessThanOrEqual', 'is less than or equal to']], op);
      const andOr = D.select([['and', 'And'], ['or', 'Or']], 'and');
      const op3 = D.select([['', ''], ['equal', 'equals'], ['notEqual', 'does not equal'], ['greaterThan', 'is greater than'], ['greaterThanOrEqual', 'is greater than or equal to'], ['lessThan', 'is less than'], ['lessThanOrEqual', 'is less than or equal to']], ''), v2 = D.input('');
      D.dialog({
        title: 'Custom AutoFilter', width: 460, body: el('div', { class: 'form' }, el('label', { text: `Show rows where: ${name}` }), el('span'), op2, v1, el('span'), andOr, op3, v2, el('p', { class: 'hint full', text: 'Use ? to represent any single character, * for any series of characters.' })),
        buttons: [{ label: 'OK', primary: true, onClick: () => {
          const c2 = [{ op: op2.value, val: v1.value }];
          if (op3.value) c2.push({ op: op3.value, val: v2.value });
          return this.exec('filter', { sheet: g.sheetId, action: 'column', col: rel, spec: { custom: c2, and: andOr.value === 'and' } });
        } }, { label: 'Cancel' }],
      });
    };
    const sub = el('div', { class: 'mi sub' }, el('span', { style: { width: '16px' } }), el('span', { text: numeric ? 'Number Filters' : 'Text Filters' }));
    sub.addEventListener('mouseenter', () => this.menus.show(sub, numeric ? [
      { label: 'Equals...', run: () => custom('equal') }, { label: 'Does Not Equal...', run: () => custom('notEqual') }, { label: 'Greater Than...', run: () => custom('greaterThan') }, { label: 'Less Than...', run: () => custom('lessThan') },
      { label: 'Top 10...', run: async () => { const n = await D.promptBox('Top 10 AutoFilter', 'Show the top items', '10'); if (n) this.exec('filter', { sheet: g.sheetId, action: 'column', col: rel, spec: { top: { n: +n } } }); } },
      { label: 'Above Average', run: () => this.exec('filter', { sheet: g.sheetId, action: 'column', col: rel, spec: { dynamic: 'aboveAverage' } }) },
      { label: 'Below Average', run: () => this.exec('filter', { sheet: g.sheetId, action: 'column', col: rel, spec: { dynamic: 'belowAverage' } }) },
      { label: 'Custom Filter...', run: () => custom('equal') }] : [
      { label: 'Equals...', run: () => custom('equal') }, { label: 'Does Not Equal...', run: () => custom('notEqual') },
      { label: 'Begins With...', run: async () => { const t = await D.promptBox('Custom AutoFilter', 'Begins with', ''); if (t !== null) this.exec('filter', { sheet: g.sheetId, action: 'column', col: rel, spec: { custom: [{ op: 'equal', val: t + '*' }] } }); } },
      { label: 'Ends With...', run: async () => { const t = await D.promptBox('Custom AutoFilter', 'Ends with', ''); if (t !== null) this.exec('filter', { sheet: g.sheetId, action: 'column', col: rel, spec: { custom: [{ op: 'equal', val: '*' + t } ] } }); } },
      { label: 'Contains...', run: async () => { const t = await D.promptBox('Custom AutoFilter', 'Contains', ''); if (t !== null) this.exec('filter', { sheet: g.sheetId, action: 'column', col: rel, spec: { custom: [{ op: 'equal', val: '*' + t + '*' }] } }); } },
      { label: 'Custom Filter...', run: () => custom('equal') }], 1));
    const search = el('input', { class: 'field', placeholder: 'Search', style: { margin: '4px 0' } });
    const list = el('div', { style: { maxHeight: '220px', overflow: 'auto', border: '1px solid var(--line-2)', padding: '2px 4px' } });
    const chosen = spec && spec.values ? new Set(spec.values.map((v) => v.toLowerCase())) : null;
    const boxes = [];
    const all = el('input', { type: 'checkbox' });
    all.checked = !spec || !spec.values;
    list.append(el('label', { class: 'chk' }, all, el('span', { text: '(Select All)' })));
    for (const v of values) {
      const b = el('input', { type: 'checkbox' });
      b.checked = !spec || (v.blank ? !!spec.blanks : chosen ? chosen.has(v.text.toLowerCase()) : true);
      b.v = v;
      boxes.push(b);
      list.append(el('label', { class: 'chk' }, b, el('span', { text: v.blank ? '(Blanks)' : v.text })));
    }
    all.addEventListener('change', () => boxes.forEach((b) => { if (b.parentElement.style.display !== 'none') b.checked = all.checked; }));
    search.addEventListener('input', () => { const q = search.value.toLowerCase(); boxes.forEach((b) => { b.parentElement.style.display = !q || (b.v.text || '(blanks)').toLowerCase().includes(q) ? '' : 'none'; }); });
    const ok = el('button', { class: 'btn primary small', text: 'OK' });
    ok.addEventListener('click', () => {
      this.menus.closeAll();
      const visible = boxes.filter((b) => b.parentElement.style.display !== 'none');
      const sel = (search.value ? visible : boxes).filter((b) => b.checked);
      if (sel.length === boxes.length && !search.value) { this.exec('filter', { sheet: g.sheetId, action: 'column', col: rel, spec: null }); return; }
      this.exec('filter', { sheet: g.sheetId, action: 'column', col: rel, spec: { values: sel.filter((b) => !b.v.blank).map((b) => b.v.text), blanks: sel.some((b) => b.v.blank) } });
    });
    menu.append(clearItem, sub, search, list, el('div', { style: { display: 'flex', gap: '6px', justifyContent: 'flex-end', marginTop: '6px' } }, ok, el('button', { class: 'btn small', text: 'Cancel', onclick: () => this.menus.closeAll() })));
    this.menus.place(menu, btn);
    this.menus.stack.push(menu);
    search.focus();
  }

  // ------------------------------------------------------------ menus

  contextMenu(e, h) {
    const g = this.grid;
    if (h.area === 'cell' || h.area === 'fill' || h.area === 'border') {
      if (!this.selRanges().some((rc) => rectContains(rc, h.r, h.c))) g.selectCell(h.r, h.c);
    }
    const sid = g.sheetId;
    const common = [
      { label: 'Cut', icon: 'cut', key: 'Ctrl+X', run: () => this.copy(true) },
      { label: 'Copy', icon: 'copy', key: 'Ctrl+C', run: () => this.copy(false) },
      { label: 'Paste', icon: 'paste', key: 'Ctrl+V', run: () => this.paste() },
      { label: 'Paste Special...', run: () => D.pasteSpecial(), disabled: !this.clip }, '-'];
    let items;
    if (h.area === 'colhead' || h.area === 'rowhead') {
      const axis = h.area === 'colhead' ? 'cols' : 'rows';
      items = [...common,
        { label: 'Insert', run: () => this.insertDelete(axis, false) }, { label: 'Delete', run: () => this.insertDelete(axis, true) }, { label: 'Clear Contents', run: () => this.clear('contents') }, '-',
        { label: 'Format Cells...', run: () => D.formatCells(0) }, { label: axis === 'cols' ? 'Column Width...' : 'Row Height...', run: () => D.sizeDialog(axis) },
        { label: 'Hide', run: () => this.hide(axis, true) }, { label: 'Unhide', run: () => this.hide(axis, false) }];
    } else {
      const [r, c] = g.sel.active;
      const cell = g.cell(r, c);
      items = [...common,
        { label: 'Insert...', run: () => D.insertCells(false) }, { label: 'Delete...', run: () => D.insertCells(true) }, { label: 'Clear Contents', run: () => this.clear('contents') }, '-',
        { label: 'Filter', sub: [
          { label: "Filter by Selected Cell's Value", run: async () => { if (!g.filter) await this.toggleFilter(); const fr = g.filterRect; if (fr && cell) this.exec('filter', { sheet: sid, action: 'column', col: c - fr[1], spec: { values: [cell.v] } }); } },
          { label: "Filter by Selected Cell's Color", run: async () => { if (!g.filter) await this.toggleFilter(); const fr = g.filterRect; const st = this.activeCell && this.activeCell.style; if (fr && st && st.fill) this.exec('filter', { sheet: sid, action: 'column', col: c - fr[1], spec: { fillColor: st.fill } }); } },
          { label: 'Reapply', run: () => this.exec('filter', { sheet: sid, action: 'reapply' }) }] },
        { label: 'Sort', sub: [{ label: 'Sort A to Z', icon: 'sortaz', run: () => this.quickSort(false) }, { label: 'Sort Z to A', icon: 'sortza', run: () => this.quickSort(true) }, { label: 'Put Selected Cell Color On Top', run: async () => { const reg = await this.sortRegion(); const st = this.activeCell && this.activeCell.style; if (st && st.fill) this.exec('sort', { sheet: sid, rect: reg.rect, keys: [{ col: c, by: 'fill', color: st.fill }], header: reg.header }); } }, { label: 'Custom Sort...', run: () => D.sortDialog() }] },
        '-',
        { label: 'New Comment', icon: 'newcomment', run: () => this.panes.comments() },
        { label: this.activeCell && this.activeCell.note ? 'Edit Note' : 'New Note', icon: 'note', run: () => this.editNote() },
        ...(this.activeCell && this.activeCell.note ? [{ label: 'Delete Note', run: () => this.deleteNote() }] : []),
        '-',
        { label: 'Format Cells...', key: 'Ctrl+1', run: () => D.formatCells(0) },
        ...(this.activeCell && this.activeCell.list ? [{ label: 'Pick From Drop-down List...', run: () => this.openDvList() }] : []),
        { label: 'Define Name...', run: () => D.nameDialog() },
        { label: this.activeCell && this.activeCell.link ? 'Edit Hyperlink...' : 'Link', icon: 'link', run: () => D.hyperlinkDialog() },
        ...(this.activeCell && this.activeCell.link ? [{ label: 'Remove Hyperlink', run: () => this.exec('link', { sheet: sid, r, c, remove: true }) }] : []),
        ...(this.ctx.table ? ['-', { label: 'Table', sub: [{ label: 'Totals Row', run: () => this.exec('table', { action: 'update', name: this.ctx.table.name, patch: { totals: !this.ctx.table.totals } }) }, { label: 'Convert to Range', run: () => this.exec('table', { action: 'convert', name: this.ctx.table.name }) }] }] : []),
        ...(this.ctx.pivot ? ['-', { label: 'Refresh', icon: 'refresh', run: () => this.exec('pivot', { action: 'refresh', id: this.ctx.pivot.id }) }, { label: 'Show Field List', run: () => this.panes.pivotFields(this.ctx.pivot.id) }] : [])];
    }
    this.menus.show({ x: e.clientX, y: e.clientY }, items);
  }

  objectMenu(e, o) {
    this.menus.show({ x: e.clientX, y: e.clientY }, [
      { label: 'Delete', icon: 'delete', run: () => this.objects.remove(o.id) },
      { label: 'Bring to Front', run: () => this.objectOrder('front') }, { label: 'Send to Back', run: () => this.objectOrder('back') }, '-',
      ...(o.type === 'chart' ? [{ label: 'Change Chart Type...', run: () => D2.chartTypeChange(o) }, { label: 'Select Data...', run: () => D2.selectChartData(o) }, { label: 'Move Chart...', run: () => D2.moveChart(o) }, { label: 'Format Chart...', run: () => this.panes.chartFormat(o.id) }] : []),
      ...(o.type === 'shape' || o.type === 'textbox' ? [{ label: 'Edit Text', run: () => (o.type === 'textbox' ? this.objects.editText(o, this.objects.nodes.get(o.id)) : this.panes.shapeFormat(o.id)) }, { label: 'Format Shape...', run: () => this.panes.shapeFormat(o.id) }] : []),
      ...(o.type === 'control' ? [{ label: 'Assign Macro...', run: () => D2.assignMacro(o) }] : []),
      { label: 'Edit Alt Text...', run: () => D2.altTextDialog(o) }]);
  }

  // --------------------------------------------------------------- sheets

  async activateSheet(id) {
    if (this.editing && !this.editor.isFormula()) await this.commitEdit('stay');
    if (id === this.grid.sheetId) return;
    this.grid.saveViewState();
    this.objects.select(null);
    await api('sheetOp', { action: 'activate', sheet: id }).catch(() => {});
    this.state.active = id;
    await this.grid.loadSheet(id);
    this.renderTabs();
    this.updateContext();
    this.onSelection();
  }

  async addSheet() {
    const res = await this.exec('sheetOp', { action: 'add', index: this.state.sheets.findIndex((s) => s.id === this.grid.sheetId) + 1 });
    return res;
  }

  async deleteSheet(id = this.grid.sheetId) {
    const sh = this.state.sheets.find((s) => s.id === id);
    if (!(await D.confirmBox('Delete Sheet', `Delete "${sh.name}"? This can be undone with Undo.`, 'Delete'))) return;
    await this.exec('sheetOp', { action: 'delete', sheet: id });
  }

  sheetCmd(action, id = this.grid.sheetId) { return this.exec('sheetOp', { action, sheet: id }); }

  async renameSheet(id = this.grid.sheetId) {
    const tab = document.querySelector(`.tab[data-id="${id}"]`);
    if (!tab) return;
    const sh = this.state.sheets.find((s) => s.id === id);
    const inp = el('input', { value: sh.name, 'aria-label': 'Sheet name', maxlength: '31' });
    tab.replaceChildren(inp);
    inp.focus();
    inp.select();
    let done = false;
    const finish = async (save) => {
      if (done) return;
      done = true;
      if (save && inp.value.trim() && inp.value !== sh.name) await this.exec('sheetOp', { action: 'rename', sheet: id, name: inp.value.trim() });
      this.renderTabs();
      this.focusGrid();
    };
    inp.addEventListener('keydown', (e) => { e.stopPropagation(); if (e.key === 'Enter') finish(true); if (e.key === 'Escape') finish(false); });
    inp.addEventListener('blur', () => finish(true));
  }

  moveCopySheet(id = this.grid.sheetId) {
    const list = el('select', { class: 'field', size: 8, style: { height: '150px' } }, ...this.state.sheets.map((s, i) => el('option', { value: String(i), text: s.name })), el('option', { value: String(this.state.sheets.length), text: '(move to end)' }));
    list.value = String(this.state.sheets.findIndex((s) => s.id === id));
    const copy = D.check('Create a copy', false);
    D.dialog({
      title: 'Move or Copy', width: 340, body: el('div', { class: 'form one' }, el('label', { text: 'Before sheet:' }), list, copy),
      buttons: [{ label: 'OK', primary: true, onClick: async () => {
        const to = +list.value;
        if (copy.input.checked) await this.exec('sheetOp', { action: 'copy', sheet: id, index: to });
        else {
          const from = this.state.sheets.findIndex((s) => s.id === id);
          await this.exec('sheetOp', { action: 'move', sheet: id, index: to > from ? to - 1 : to });
        }
      } }, { label: 'Cancel' }],
    });
  }

  unhideSheet() {
    const hidden = this.state.sheets.filter((s) => s.visibility === 1);
    if (!hidden.length) { toast('No sheets are hidden.'); return; }
    const list = el('select', { class: 'field', size: 6, style: { height: '120px' } }, ...hidden.map((s) => el('option', { value: String(s.id), text: s.name })));
    list.selectedIndex = 0;
    D.dialog({ title: 'Unhide', width: 320, body: el('div', { class: 'form one' }, el('label', { text: 'Unhide sheet:' }), list), buttons: [{ label: 'OK', primary: true, onClick: () => this.exec('sheetOp', { action: 'unhide', sheet: +list.value }) }, { label: 'Cancel' }] });
  }

  tabColor(id = this.grid.sheetId) {
    const tab = document.querySelector(`.tab[data-id="${id}"]`) || document.getElementById('tabs');
    this.menus.palette(tab, (c) => this.exec('sheetOp', { action: 'tabColor', sheet: id, color: c }));
  }

  renderTabs() {
    const box = document.getElementById('tabs');
    box.replaceChildren();
    for (const s of this.state.sheets) {
      if (s.visibility !== 0) continue;
      const tab = el('button', { class: 'tab' + (s.id === this.grid.sheetId ? ' active' : ''), role: 'tab', 'aria-selected': String(s.id === this.grid.sheetId), 'data-id': String(s.id), draggable: 'true', title: s.name + (s.protected ? ' (protected)' : '') }, s.name);
      if (s.tabColor) tab.append(el('span', { class: 'tc', style: { background: s.tabColor } }));
      tab.addEventListener('click', () => this.activateSheet(s.id));
      tab.addEventListener('dblclick', () => this.renameSheet(s.id));
      tab.addEventListener('contextmenu', (e) => {
        e.preventDefault();
        this.menus.show({ x: e.clientX, y: e.clientY }, [
          { label: 'Insert Sheet', run: () => this.addSheet() }, { label: 'Delete', run: () => this.deleteSheet(s.id) }, { label: 'Rename', run: () => this.renameSheet(s.id) },
          { label: 'Move or Copy...', run: () => this.moveCopySheet(s.id) }, { label: 'Tab Color...', run: () => this.tabColor(s.id) }, '-',
          { label: 'Hide', run: () => this.sheetCmd('hide', s.id) }, { label: 'Unhide...', run: () => this.unhideSheet(), disabled: !this.state.sheets.some((x) => x.visibility === 1) }, '-',
          { label: s.protected ? 'Unprotect Sheet...' : 'Protect Sheet...', run: async () => { if (s.id !== this.grid.sheetId) await this.activateSheet(s.id); s.protected ? D.unprotectSheet() : D.protectSheetDialog(); } }]);
      });
      tab.addEventListener('dragstart', (e) => { e.dataTransfer.setData('text/x-sheet', String(s.id)); });
      tab.addEventListener('dragover', (e) => { e.preventDefault(); tab.classList.add('drop-before'); });
      tab.addEventListener('dragleave', () => tab.classList.remove('drop-before'));
      tab.addEventListener('drop', (e) => {
        e.preventDefault();
        tab.classList.remove('drop-before');
        const from = +e.dataTransfer.getData('text/x-sheet');
        if (!from || from === s.id) return;
        const fi = this.state.sheets.findIndex((x) => x.id === from), ti = this.state.sheets.findIndex((x) => x.id === s.id);
        this.exec('sheetOp', { action: e.ctrlKey ? 'copy' : 'move', sheet: from, index: e.ctrlKey ? ti : ti > fi ? ti - 1 : ti });
      });
      box.append(tab);
    }
    const active = box.querySelector('.tab.active');
    if (active) active.scrollIntoView({ block: 'nearest', inline: 'nearest' });
  }

  renderTitle() {
    const st = this.state;
    document.getElementById('doc-title').textContent = st.title;
    document.getElementById('doc-state').textContent = st.readonly ? 'Read-only' : st.dirty ? 'Unsaved changes' : st.path ? 'Saved' : '';
    document.title = st.title + ' - Native Sheet';
    document.getElementById('autosave').checked = !!st.autosave;
    const qat = document.getElementById('qat');
    const undo = qat.querySelector('[data-q=undo]'), redo = qat.querySelector('[data-q=redo]');
    if (undo) { undo.disabled = !st.undo.length; undo.title = st.undo.length ? `Undo ${st.undo[0]} (Ctrl+Z)` : "Can't Undo"; }
    if (redo) { redo.disabled = !st.redo.length; redo.title = st.redo.length ? `Redo ${st.redo[0]} (Ctrl+Y)` : "Can't Redo"; }
    document.getElementById('st-rec').hidden = !st.recording;
    const calc = document.getElementById('st-calc');
    calc.textContent = st.circular ? `Circular References: ${st.circular.sheetName}!${st.circular.ref}` : st.calcMode === 'manual' ? 'Calculate' : '';
    calc.className = st.circular || st.calcMode === 'manual' ? 'st-link' : '';
    if (st.readonly) this.showProtectedView();
    for (const [id, mode] of [['vw-normal', 'normal'], ['vw-layout', 'pageLayout'], ['vw-break', 'pageBreak']]) document.getElementById(id).classList.toggle('on', this.grid.viewMode === mode);
    const z = Math.round(this.grid.zoom * 100);
    document.getElementById('zoom').value = z;
    document.getElementById('zoom-val').textContent = z + '%';
  }

  renderChrome() {
    this.renderTitle();
    this.renderTabs();
    const qat = document.getElementById('qat');
    if (!qat.children.length) {
      const b = (q, ic, title, run) => el('button', { 'data-q': q, title, 'aria-label': title, html: icon(ic), onclick: run });
      const undoDrop = el('button', { class: 'drop', text: '▾', title: 'Undo history', 'aria-label': 'Undo history', onclick: (e) => this.menus.show(e.currentTarget, this.state.undo.length ? this.state.undo.map((l, i) => ({ label: l, run: () => this.exec('undo', { steps: i + 1 }) })) : [{ label: 'Nothing to undo', disabled: true }]) });
      const redoDrop = el('button', { class: 'drop', text: '▾', title: 'Redo history', 'aria-label': 'Redo history', onclick: (e) => this.menus.show(e.currentTarget, this.state.redo.length ? this.state.redo.map((l, i) => ({ label: l, run: () => this.exec('undo', { redo: true, steps: i + 1 }) })) : [{ label: 'Nothing to redo', disabled: true }]) });
      qat.append(b('save', 'save', 'Save (Ctrl+S)', () => this.backstage.save()), b('undo', 'undo', 'Undo (Ctrl+Z)', () => this.exec('undo', {})), undoDrop, b('redo', 'redo', 'Redo (Ctrl+Y)', () => this.exec('undo', { redo: true })), redoDrop);
      this.renderTitle();
    }
    for (const [id, ic] of [['vw-normal', 'normalview'], ['vw-layout', 'layoutview'], ['vw-break', 'breakview']]) document.getElementById(id).innerHTML = icon(ic);
    document.getElementById('formula-bar').hidden = !!this.prefs.hideFormulaBar;
  }

  updateAccessStatus(issues) {
    const s = document.getElementById('st-access');
    const errors = issues.filter((i) => i.severity !== 'tip').length;
    s.textContent = errors ? 'Accessibility: Investigate' : 'Accessibility: Good to go';
  }

  // -------------------------------------------------------- co-editing

  async poll() {
    if (document.hidden || !this.grid || !this.grid.info) return;
    try {
      const res = await api('poll', { client: { id: this.clientId, name: this.state.user, sheet: this.grid.sheetId, sel: this.grid.sel.ranges[this.grid.sel.ranges.length - 1] } });
      this.grid.clients = res.clients;
      this.renderPresence(res.clients);
      if (res.version !== this.grid.version && !this.editing && !this.grid.drag && !D.anyDialogOpen()) {
        await this.loadState();
        await this.loadNames();
        await this.loadBookMeta();
        if (!this.state.sheets.some((s) => s.id === this.grid.sheetId)) await this.grid.loadSheet(this.state.active);
        else await this.grid.refresh();
        this.objects.invalidateCharts();
        this.renderTabs();
        this.renderTitle();
        this.onSelection();
      } else if (res.dirty !== this.state.dirty) { this.state.dirty = res.dirty; this.renderTitle(); }
      this.grid.render();
    } catch (e) { /* the server may be busy; try again next tick */ }
  }

  renderPresence(clients) {
    const box = document.getElementById('presence');
    const others = clients.filter((c) => c.id !== this.clientId);
    box.replaceChildren(...others.map((c) => el('span', { class: 'avatar', style: { background: c.color }, title: `${c.name} is editing ${(this.state.sheets.find((s) => s.id === c.sheet) || {}).name || ''}`, text: initials(c.name) })));
  }

  // ------------------------------------------------------------- prefs

  loadPrefs() { try { return JSON.parse(localStorage.getItem('native-sheet-prefs') || '{}'); } catch (e) { return {}; } }
  savePrefs() { try { localStorage.setItem('native-sheet-prefs', JSON.stringify(this.prefs)); } catch (e) { /* storage unavailable */ } }

  setTheme(t, initial) {
    this.theme = t;
    const root = document.documentElement;
    window.pywebview?.api?.theme?.(t);
    if (t === 'system') root.removeAttribute('data-theme');
    else root.setAttribute('data-theme', t === 'colorful' ? 'light' : t);
    if (!initial) { this.prefs.theme = t; this.savePrefs(); if (this.grid) this.grid.render(); }
  }

  focusGrid() { if (this.grid && !this.editing) this.grid.canvas.focus({ preventScroll: true }); }

  // ------------------------------------------------------------- wiring

  wire() {
    const g = this.grid;
    const $ = (id) => document.getElementById(id);
    // Formula bar.
    $('fx-cancel').addEventListener('click', () => this.cancelEdit());
    $('fx-enter').addEventListener('click', () => this.commitEdit('stay'));
    $('fx-insert').addEventListener('click', () => D.insertFunction());
    $('formula-expand').addEventListener('click', () => $('formula-bar').classList.toggle('expanded'));
    const nb = $('namebox');
    nb.addEventListener('focus', () => nb.select());
    nb.addEventListener('keydown', async (e) => {
      e.stopPropagation();
      if (e.key === 'Escape') { this.updateNameBox(); this.focusGrid(); }
      if (e.key !== 'Enter') return;
      const v = nb.value.trim();
      if (await this.navigate(v)) { this.focusGrid(); return; }
      if (/^[A-Za-z_\\][\w.]*$/.test(v)) {
        // Typing a new name defines it for the selection.
        if (await this.exec('name', { action: 'set', name: v, formula: this.selectionRef(true) })) { await this.loadNames(); toast(`Defined name "${v}"`); }
      } else toast('Reference is not valid.', true);
      this.focusGrid();
    });
    $('namebox-drop').addEventListener('click', (e) => this.menus.show(e.currentTarget, this.names.length ? this.names.map((n) => ({ label: n.name, run: () => this.navigate(n.name) })) : [{ label: 'No names defined', disabled: true }]));
    // Title bar.
    $('autosave').addEventListener('change', async (e) => {
      const on = e.target.checked;
      if (on && !this.state.path) { e.target.checked = false; toast('Save the workbook to a file to turn on AutoSave.'); this.backstage.open('saveas'); return; }
      await this.exec('file', { action: 'autosave', on });
    });
    $('btn-comments').addEventListener('click', () => (this.panes.kind === 'comments' ? this.panes.close() : this.panes.comments()));
    $('btn-share').addEventListener('click', () => D2.shareDialog());
    this.wireSearch();
    // Tabs and status bar.
    $('tab-add').addEventListener('click', () => this.addSheet());
    $('tab-prev').addEventListener('click', () => this.cycleSheet(-1));
    $('tab-next').addEventListener('click', () => this.cycleSheet(1));
    $('zoom').addEventListener('input', (e) => this.setZoom(+e.target.value));
    $('zoom-in').addEventListener('click', () => this.setZoom(Math.round(g.zoom * 100) + 10));
    $('zoom-out').addEventListener('click', () => this.setZoom(Math.round(g.zoom * 100) - 10));
    $('zoom-val').addEventListener('click', (e) => this.menus.show(e.currentTarget, [200, 150, 100, 75, 50, 25].map((z) => ({ label: z + '%', run: () => this.setZoom(z) })).concat([{ label: 'Fit Selection', run: () => this.zoomToSelection() }])));
    $('vw-normal').addEventListener('click', () => this.viewPatch({ mode: 'normal' }));
    $('vw-layout').addEventListener('click', () => this.viewPatch({ mode: 'pageLayout' }));
    $('vw-break').addEventListener('click', () => this.viewPatch({ mode: 'pageBreak' }));
    $('st-rec').addEventListener('click', () => this.stopRecording());
    $('st-access').addEventListener('click', () => this.panes.accessibility());
    $('st-calc').addEventListener('click', () => {
      if (this.state.circular) this.navigate(`'${this.state.circular.sheetName.replace(/'/g, "''")}'!${this.state.circular.ref}`);
      else this.exec('calc', { action: 'full' });
    });
    $('statusbar').addEventListener('contextmenu', (e) => {
      e.preventDefault();
      const show = this.prefs.stats || { average: true, count: true, sum: true };
      const tog = (k, label) => ({ label, checked: !!show[k], run: () => { show[k] = !show[k]; this.prefs.stats = show; this.savePrefs(); this.updateStats(); } });
      this.menus.show({ x: e.clientX, y: e.clientY }, [{ header: 'Customize Status Bar' }, tog('average', 'Average'), tog('count', 'Count'), tog('numCount', 'Numerical Count'), tog('min', 'Minimum'), tog('max', 'Maximum'), tog('sum', 'Sum')]);
    });
    // Keyboard and clipboard.
    g.canvas.addEventListener('keydown', (e) => this.onGridKey(e));
    document.addEventListener('keydown', (e) => this.onGlobalKey(e));
    document.addEventListener('paste', (e) => {
      if (this.editing || e.target.closest && e.target.closest('input, textarea, [contenteditable=true]')) return;
      if (D.anyDialogOpen()) return;
      e.preventDefault();
      const text = e.clipboardData.getData('text/plain');
      const html = e.clipboardData.getData('text/html');
      const img = [...e.clipboardData.files].find((f) => f.type.startsWith('image/'));
      if (img) { const rd = new FileReader(); rd.onload = () => this.objects.add({ type: 'picture', src: rd.result, w: 320, h: 240 }); rd.readAsDataURL(img); return; }
      if (this.clip && (text === this.clipText || !text)) this.pasteInternal('all');
      else if (text || html) this.pasteText(text, html);
    });
    document.addEventListener('copy', (e) => {
      if (this.editing || (e.target.closest && e.target.closest('input, textarea, [contenteditable=true]')) || D.anyDialogOpen()) return;
      e.preventDefault();
      this.copy(false);
    });
    document.addEventListener('cut', (e) => {
      if (this.editing || (e.target.closest && e.target.closest('input, textarea, [contenteditable=true]')) || D.anyDialogOpen()) return;
      e.preventDefault();
      this.copy(true);
    });
    // Drag a file onto the window to open it.
    document.addEventListener('dragover', (e) => { if (e.dataTransfer && [...e.dataTransfer.types].includes('Files')) e.preventDefault(); });
    document.addEventListener('drop', async (e) => {
      const f = e.dataTransfer && e.dataTransfer.files[0];
      if (!f) return;
      e.preventDefault();
      if (/\.(xlsx|csv|tsv|txt)$/i.test(f.name)) {
        if (await this.backstage.confirmDiscard()) { try { await upload(f); await this.reloadBook(); } catch (err) { toast(err.message, true); } }
      } else if (/^image\//.test(f.type)) {
        const rd = new FileReader();
        rd.onload = () => this.objects.add({ type: 'picture', src: rd.result, w: 320, h: 240, name: f.name });
        rd.readAsDataURL(f);
      }
    });
    window.addEventListener('beforeunload', (e) => { if (this.state.dirty && this.isLastWindow) { e.preventDefault(); e.returnValue = ''; } });
    // Format painter applies on the next selection.
    g.canvas.addEventListener('mouseup', () => { if (this.painter) { this.painterPending = true; this.applyPainter(); } });
  }

  cycleSheet(d) {
    const vis = this.state.sheets.filter((s) => s.visibility === 0);
    const i = vis.findIndex((s) => s.id === this.grid.sheetId);
    const n = vis[(i + d + vis.length) % vis.length];
    if (n) this.activateSheet(n.id);
  }

  // Search box: commands, functions, sheets and names.
  wireSearch() {
    const input = document.getElementById('search');
    const box = document.getElementById('search-results');
    let items = [], idx = 0;
    const index = () => {
      const out = [];
      const tabsSaved = this.ribbon.current;
      for (const [tab, label] of this.ribbon.tabs()) {
        for (const grp of this.ribbon.groups(tab)) {
          const walk = (it) => {
            if (!it) return;
            if (it.items && Array.isArray(it.items)) { it.items.forEach(walk); return; }
            if (it.label && it.run) out.push({ label: it.label, where: label + ' > ' + grp.label, run: it.run });
            if (Array.isArray(it.menu)) for (const m of it.menu) if (m && m.label && m.run) out.push({ label: m.label, where: label + ' > ' + it.label, run: m.run });
          };
          grp.items.forEach(walk);
          if (grp.launcher) out.push({ label: grp.label + ' Settings', where: label, run: grp.launcher });
        }
      }
      this.ribbon.current = tabsSaved;
      return out;
    };
    let cmdIndex = null;
    const render = () => {
      const q = input.value.trim().toLowerCase();
      if (!q) { box.hidden = true; return; }
      cmdIndex = cmdIndex || index();
      const cmds = cmdIndex.filter((c) => c.label.toLowerCase().includes(q)).slice(0, 10).map((c) => ({ ...c, kind: 'Actions' }));
      const fns = this.functions.filter((f) => f.name.toLowerCase().startsWith(q) || (q.length > 3 && f.desc.toLowerCase().includes(q))).slice(0, 6).map((f) => ({ label: f.name, where: f.cat + ' function', run: () => this.insertFunctionText(f.name), kind: 'Functions' }));
      const sheets = this.state.sheets.filter((s) => s.name.toLowerCase().includes(q)).slice(0, 5).map((s) => ({ label: s.name, where: 'Sheet', run: () => (s.visibility ? this.exec('sheetOp', { action: 'unhide', sheet: s.id }) : this.activateSheet(s.id)), kind: 'Sheets' }));
      const names = this.names.filter((n) => n.name.toLowerCase().includes(q)).slice(0, 5).map((n) => ({ label: n.name, where: n.table ? 'Table' : 'Name', run: () => this.navigate(n.name), kind: 'Names' }));
      const help = [{ label: `Help for "${input.value}"`, where: 'Help', run: () => this.panes.help(), kind: 'Help' }];
      items = [...cmds, ...fns, ...sheets, ...names, ...help];
      idx = 0;
      box.replaceChildren();
      let last = '';
      items.forEach((it, i) => {
        if (it.kind !== last) { box.append(el('div', { class: 'sr-head', text: it.kind })); last = it.kind; }
        box.append(el('div', { class: 'sr' + (i === idx ? ' active' : ''), role: 'option', onmousedown: (e) => { e.preventDefault(); run(i); } }, el('span', { text: it.label }), el('small', { text: it.where })));
      });
      box.hidden = false;
    };
    const run = (i) => {
      const it = items[i];
      box.hidden = true;
      input.value = '';
      input.blur();
      if (it) Promise.resolve(it.run()).catch((e) => toast(e.message, true));
    };
    input.addEventListener('input', render);
    input.addEventListener('focus', () => { cmdIndex = null; render(); });
    input.addEventListener('blur', () => setTimeout(() => { box.hidden = true; }, 150));
    input.addEventListener('keydown', (e) => {
      e.stopPropagation();
      const opts = [...box.querySelectorAll('.sr')];
      if (e.key === 'ArrowDown' || e.key === 'ArrowUp') { e.preventDefault(); idx = clamp(idx + (e.key === 'ArrowDown' ? 1 : -1), 0, opts.length - 1); opts.forEach((o, i) => o.classList.toggle('active', i === idx)); }
      if (e.key === 'Enter') { e.preventDefault(); run(idx); }
      if (e.key === 'Escape') { input.value = ''; box.hidden = true; this.focusGrid(); }
    });
  }

  // Shortcuts that work anywhere (outside text fields).
  onGlobalKey(e) {
    const inField = e.target.closest && e.target.closest('input, textarea, select, [contenteditable=true]');
    if (e.altKey && (e.key === 'q' || e.key === 'Q')) { e.preventDefault(); document.getElementById('search').focus(); return; }
    if (e.ctrlKey && e.key === 'F1') { e.preventDefault(); this.ribbon.toggle(); return; }
    if (e.key === 'F1') { e.preventDefault(); this.panes.help(); return; }
    if (inField || D.anyDialogOpen()) return;
    if (e.ctrlKey && !e.shiftKey && (e.key === 's' || e.key === 'S')) { e.preventDefault(); this.backstage.save(); return; }
    if (e.ctrlKey && (e.key === 'o' || e.key === 'O')) { e.preventDefault(); this.backstage.open('open'); return; }
    if (e.ctrlKey && (e.key === 'n' || e.key === 'N')) { e.preventDefault(); this.backstage.open('new'); return; }
    if (e.ctrlKey && (e.key === 'p' || e.key === 'P')) { e.preventDefault(); this.backstage.open('print'); return; }
    if (e.key === 'F12') { e.preventDefault(); this.backstage.open('saveas'); return; }
    if (this.objects && this.objects.selected && (e.key === 'Delete' || e.key === 'Backspace')) { e.preventDefault(); this.objects.remove(this.objects.selected); return; }
    if (this.drawMode && e.key === 'Escape') { e.preventDefault(); this.setDraw(null); this.focusGrid(); return; }
    if (this.objects && this.objects.selected && e.key === 'Escape') { this.objects.select(null); this.focusGrid(); return; }
    if (e.target === document.body && !this.editing) this.onGridKey(e);
  }

  onGridKey(e) {
    if (this.editing) return;
    const g = this.grid;
    const k = e.key;
    const ctrl = e.ctrlKey || e.metaKey, shift = e.shiftKey, alt = e.altKey;
    const sid = g.sheetId;
    const handled = () => { e.preventDefault(); e.stopPropagation(); };
    const [ar, ac] = g.sel.active;
    // Navigation.
    const arrows = { ArrowUp: [-1, 0], ArrowDown: [1, 0], ArrowLeft: [0, -1], ArrowRight: [0, 1] };
    if (arrows[k] && alt && shift) { handled(); this.group(k === 'ArrowRight' ? 1 : -1); return; }
    if (arrows[k] && alt && k === 'ArrowDown') { handled(); if (this.activeCell && this.activeCell.list) this.openDvList(); return; }
    if (arrows[k]) {
      handled();
      const [dr, dc] = arrows[k];
      const from = shift ? this.selectionCursor() : [ar, ac];
      const go = (r, c) => {
        if (shift) this.extendSelection(r, c);
        else g.selectCell(r, c);
      };
      if (ctrl) api('edge', { sheet: sid, r: from[0], c: from[1], dr, dc }).then((res) => go(res.r, res.c));
      else { const [r, c] = g.step(from[0], from[1], dr, dc); go(r, c); }
      return;
    }
    if (k === 'Tab') { handled(); this.moveAfterEnter(shift ? 'left' : 'right'); return; }
    if (k === 'Enter' && !alt) { handled(); if (ctrl) return; this.moveAfterEnter(shift ? 'up' : 'down'); return; }
    if (k === 'Home') {
      handled();
      if (ctrl) { if (shift) this.extendSelection(g.frozenRows, g.frozenCols); else g.selectCell(g.frozenRows, g.frozenCols); }
      else if (shift) this.extendSelection(ar, 0); else g.selectCell(ar, 0);
      return;
    }
    if (k === 'End' && ctrl) {
      handled();
      const u = g.info.used || [0, 0, 0, 0];
      if (shift) this.extendSelection(u[2], u[3]); else g.selectCell(u[2], u[3]);
      return;
    }
    if (k === 'PageDown' || k === 'PageUp') {
      handled();
      if (ctrl) { this.cycleSheet(k === 'PageDown' ? 1 : -1); return; }
      const vis = g.visibleRect();
      const page = Math.max(1, vis[2] - vis[0]);
      const d = k === 'PageDown' ? page : -page;
      if (alt) { g.scrollTo(g.top, g.left + d); g.selectCell(ar, clamp(ac + d, 0, MAX_COLS - 1)); return; }
      g.scrollTo(g.top + d, g.left);
      g.selectCell(clamp(ar + d, 0, MAX_ROWS - 1), ac);
      return;
    }
    if (k === ' ' && ctrl && shift) { handled(); g.setSelection([[0, 0, MAX_ROWS - 1, MAX_COLS - 1]], [ar, ac]); return; }
    if (k === ' ' && ctrl) { handled(); const rc = this.selRanges()[0]; g.setSelection([[0, rc[1], MAX_ROWS - 1, rc[3]]], [ar, ac]); return; }
    if (k === ' ' && shift) { handled(); const rc = this.selRanges()[0]; g.setSelection([[rc[0], 0, rc[2], MAX_COLS - 1]], [ar, ac]); return; }
    if (ctrl && (k === 'a' || k === 'A') && !shift) {
      handled();
      const rc = this.selRanges()[0];
      if (rc[0] === rc[2] && rc[1] === rc[3]) api('region', { sheet: sid, r: ar, c: ac }).then((res) => {
        if (res.rect[0] === res.rect[2] && res.rect[1] === res.rect[3]) g.setSelection([[0, 0, MAX_ROWS - 1, MAX_COLS - 1]], [ar, ac]);
        else g.setSelection([res.rect], [ar, ac]);
      });
      else g.setSelection([[0, 0, MAX_ROWS - 1, MAX_COLS - 1]], [ar, ac]);
      return;
    }
    // Commands.
    const keyMap = {
      z: () => this.exec('undo', {}), y: () => this.exec('undo', { redo: true }),
      b: () => this.toggle('b'), i: () => this.toggle('i'), u: () => this.toggle('u'), 5: () => this.toggle('s'),
      1: () => D.formatCells(0), d: () => this.exec('fillDir', { sheet: sid, rect: this.selRanges()[0], dir: 'down' }), r: () => this.exec('fillDir', { sheet: sid, rect: this.selRanges()[0], dir: 'right' }),
      e: () => this.flashFill(), t: () => D2.createTableDialog(), l: () => D2.createTableDialog(), k: () => D.hyperlinkDialog(), f: () => D.findReplace(false), h: () => D.findReplace(true), g: () => D.gotoDialog(),
      9: () => this.hide('rows', true), 0: () => this.hide('cols', true), '-': () => this.deleteRowsOrCells(), '`': () => this.viewPatch({ showFormulas: !(g.info.meta.view || {}).showFormulas }),
      ';': () => this.setNow(false), c: () => this.copy(false), x: () => this.copy(true),
    };
    const shiftMap = {
      L: () => this.toggleFilter(), '$': () => this.format({ fmt: '$#,##0.00_);($#,##0.00)' }), '%': () => this.format({ fmt: '0%' }), '#': () => this.format({ fmt: 'd-mmm-yy' }),
      '@': () => this.format({ fmt: 'h:mm AM/PM' }), '!': () => this.format({ fmt: '#,##0.00' }), '~': () => this.format({ fmt: 'General' }), '^': () => this.format({ fmt: '0.00E+00' }),
      ':': () => this.setNow(true), '+': () => this.insertRowsOrCells(), '=': () => this.insertRowsOrCells(), '&': () => this.border('outside'), '_': () => this.border('none'),
      U: () => document.getElementById('formula-bar').classList.toggle('expanded'), F: () => D.formatCells(2), P: () => D.formatCells(2),
    };
    if (ctrl && alt && (k === 'v' || k === 'V')) { handled(); D.pasteSpecial(); return; }
    if (ctrl && shift && shiftMap[k]) { handled(); shiftMap[k](); return; }
    if (ctrl && !alt && keyMap[k.toLowerCase()] && !(shift && k.toLowerCase() === 'z')) {
      if (k.toLowerCase() === 'c' || k.toLowerCase() === 'x') { this.copy(k.toLowerCase() === 'x'); handled(); return; }
      if (k.toLowerCase() === 'v') return; // the paste event handles it
      handled();
      keyMap[k.toLowerCase()]();
      return;
    }
    if (ctrl && (k === 'v' || k === 'V')) return;
    if (alt && k === '=') { handled(); this.autoSum('SUM'); return; }
    if (k === 'F2' && shift && ctrl) { handled(); this.panes.comments(); return; }
    if (k === 'F2' && shift) { handled(); this.editNote(); return; }
    if (k === 'F2') { handled(); this.beginEdit(false); return; }
    if (k === 'F3' && shift) { handled(); D.insertFunction(); return; }
    if (k === 'F3' && ctrl) { handled(); D.nameManager(); return; }
    if (k === 'F4') { handled(); this.repeatLast(); return; }
    if (k === 'F5') { handled(); D.gotoDialog(); return; }
    if (k === 'F7') { handled(); D.workbookStats(); return; }
    if (k === 'F9') { handled(); this.exec('calc', shift ? { action: 'sheet', sheet: sid } : { action: ctrl && alt ? 'full' : 'now' }); return; }
    if (k === 'F11' && shift) { handled(); this.addSheet(); return; }
    if (k === 'Escape') { handled(); if (this.clip) { this.clip = null; g.copyRect = null; g.render(); } if (this.painter) { this.painter = null; this.ribbon.update(); } return; }
    if (k === 'Delete') { handled(); this.clear('contents'); return; }
    if (k === 'Backspace') { handled(); this.beginEdit(true, ''); return; }
    if (k.length === 1 && !ctrl && !alt && !e.metaKey) { handled(); this.beginEdit(true, k); return; }
  }

  // The moving corner of a Shift-extended selection.
  selectionCursor() {
    const g = this.grid;
    const rc = g.sel.ranges[g.sel.ranges.length - 1];
    const [ar, ac] = g.sel.anchor;
    return [rc[0] === ar ? rc[2] : rc[0], rc[1] === ac ? rc[3] : rc[1]];
  }

  extendSelection(r, c) {
    const g = this.grid;
    const [ar, ac] = g.sel.anchor;
    const rc = g.expandMerges([Math.min(ar, r), Math.min(ac, c), Math.max(ar, r), Math.max(ac, c)]);
    g.setSelection([...g.sel.ranges.slice(0, -1), rc], g.sel.active, g.sel.anchor);
    g.reveal(r, c);
  }

  setNow(time) {
    const d = new Date();
    const text = time ? d.toLocaleTimeString('en-US', { hour: 'numeric', minute: '2-digit' }) : `${d.getMonth() + 1}/${d.getDate()}/${d.getFullYear()}`;
    this.beginEdit(true, text);
  }

  // F4 outside editing: repeat the last formatting or structure command on the selection.
  repeatLast() {
    const la = this.lastAction;
    if (!la) return;
    const body = { ...la.body, sheet: this.grid.sheetId };
    if (body.ranges) body.ranges = this.selRanges();
    if (la.cmd === 'insertDelete' && body.what !== 'cells') { const rc = this.selRanges()[0]; body.at = body.what === 'rows' ? rc[0] : rc[1]; }
    if (['format', 'insertDelete', 'merge', 'clear'].includes(la.cmd)) this.exec(la.cmd, body);
  }
}

const app = new App();
window.addEventListener('native-model-sheet', () => app.refreshAll().catch(e => console.error(e)));
window.addEventListener('DOMContentLoaded', () => {
  app.start().catch((e) => {
    document.getElementById('gate').hidden = false;
    document.getElementById('gate-msg').textContent = 'Native Sheet could not start: ' + e.message;
    console.error(e);
  });
});
