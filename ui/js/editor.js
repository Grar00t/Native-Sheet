// In-cell and formula bar editing: point mode for references, coloured
// reference highlights, function autocomplete and argument tips.

import { el, a1, colName, rectA1, parseRange, splitSheet, quoteSheet, MAX_ROWS, MAX_COLS, clamp } from './util.js';

const REF_COLORS = ['#3366CC', '#CC3333', '#7A3FA0', '#2E8B57', '#D4720B', '#B03A82', '#0F7C8C', '#8A6D0B'];
// A reference token: optional sheet, then A1, A1:B2, A:B or 1:2.
const REF_RE = /(?:(?:'(?:[^']|'')+'|[A-Za-z_][\w.]*)!)?(?:\$?[A-Za-z]{1,3}\$?\d{1,7}(?::\$?[A-Za-z]{1,3}\$?\d{1,7})?|\$?[A-Za-z]{1,3}:\$?[A-Za-z]{1,3}|\$?\d{1,7}:\$?\d{1,7})(?![\w(])/g;

export class Editor {
  constructor(app) {
    this.app = app;
    this.box = el('textarea', { class: 'cell-editor', spellcheck: 'true', 'aria-label': 'Cell editor', autocomplete: 'off' });
    this.box.hidden = true;
    app.grid.overlay.append(this.box);
    this.formula = document.getElementById('formula');
    this.active = null; // the textarea being typed in
    this.mode = 'enter'; // enter | edit | point
    this.cell = null;
    this.original = '';
    this.acList = null;
    this.acIndex = 0;
    this.tip = null;
    this.pointRef = null; // {start, end} of the reference inserted by pointing
    for (const t of [this.box, this.formula]) {
      t.addEventListener('input', () => this.onInput(t));
      t.addEventListener('keydown', (e) => this.onKey(e, t));
      t.addEventListener('click', () => { this.pointRef = null; this.mode = this.mode === 'enter' ? 'edit' : this.mode; this.update(); });
      t.addEventListener('keyup', (e) => { if (['ArrowLeft', 'ArrowRight', 'Home', 'End'].includes(e.key)) this.update(); });
    }
    this.formula.addEventListener('focus', () => {
      if (!this.app.editing) this.app.beginEdit(false, null, undefined, undefined, true);
    });
  }

  get text() { return this.active ? this.active.value : ''; }

  begin(replace, initial, r, c, inFormulaBar, original) {
    this.cell = [r, c];
    this.original = original;
    this.active = inFormulaBar ? this.formula : this.box;
    this.mode = replace ? 'enter' : 'edit';
    const text = replace ? initial || '' : this.original || '';
    this.box.value = text;
    this.formula.value = text;
    if (!inFormulaBar) {
      this.box.hidden = false;
      this.position();
      this.box.focus();
      const n = text.length;
      this.box.setSelectionRange(n, n);
    } else {
      this.box.hidden = true;
    }
    this.app.setMode(replace ? 'Enter' : 'Edit');
    this.update();
  }

  position() {
    if (this.box.hidden || !this.cell) return;
    const g = this.app.grid;
    const [r, c] = this.cell;
    const rect = g.cellRect(r, c);
    const st = g.style(g.cellStyleId(r, c));
    this.box.style.font = g.font(st);
    this.box.style.left = rect.x - 1 + 'px';
    this.box.style.top = rect.y - 1 + 'px';
    this.box.style.minWidth = rect.w + 2 + 'px';
    this.box.style.minHeight = rect.h + 2 + 'px';
    this.box.style.background = st.fill || '#ffffff';
    this.box.style.color = st.color || '#000000';
    this.box.style.textAlign = st.ha === 'center' ? 'center' : st.ha === 'right' ? 'right' : 'left';
    this.box.classList.toggle('wrap', !!st.wrap);
    this.grow(rect);
  }

  grow(rect) {
    const g = this.app.grid;
    const ctx = g.measureCtx;
    ctx.font = this.box.style.font;
    const lines = this.box.value.split('\n');
    let w = 0;
    for (const ln of lines) w = Math.max(w, ctx.measureText(ln).width);
    const maxW = g.width - (rect ? rect.x : 0) - 10;
    this.box.style.width = clamp(w + 16, rect ? rect.w + 2 : 60, Math.max(60, maxW)) + 'px';
    this.box.style.height = 'auto';
    this.box.style.height = Math.max(rect ? rect.h + 2 : 20, this.box.scrollHeight) + 'px';
  }

  end() {
    this.box.hidden = true;
    this.active = null;
    this.cell = null;
    this.pointRef = null;
    this.closeAc();
    this.hideTip();
    this.app.grid.highlights = [];
    this.app.grid.render();
  }

  isFormula() { return this.text.startsWith('=') || this.text.startsWith('+') && this.text.length > 1 && /^\+[A-Za-z(]/.test(this.text); }

  // Point mode is possible when the caret follows an operator, '(' or ','.
  canPoint() {
    if (!this.isFormula()) return false;
    const t = this.active.value, pos = this.active.selectionStart;
    if (this.pointRef && this.pointRef.end === pos) return true;
    let i = pos - 1;
    while (i >= 0 && t[i] === ' ') i--;
    return i >= 0 && '=+-*/^&(,<>:;%{'.includes(t[i]);
  }

  onInput(t) {
    const other = t === this.box ? this.formula : this.box;
    other.value = t.value;
    this.pointRef = null;
    if (this.mode === 'point') this.mode = 'enter';
    if (t === this.box) this.position();
    this.update();
    this.autocompleteText();
  }

  // Refreshes highlights, autocomplete and argument tips.
  update() {
    if (!this.active) return;
    const g = this.app.grid;
    g.highlights = [];
    if (this.isFormula()) {
      const t = this.active.value;
      let i = 0;
      for (const m of t.matchAll(REF_RE)) {
        if (this.inString(t, m.index)) continue;
        const { sheet, ref } = splitSheet(m[0]);
        const rc = parseRange(ref);
        if (!rc) continue;
        const sh = sheet ? this.app.sheetByName(sheet) : this.app.sheet();
        g.highlights.push({ rect: rc, color: REF_COLORS[i % REF_COLORS.length], sheet: sh ? sh.id : 0 });
        i++;
      }
      this.functionAutocomplete();
      this.argTip();
    } else {
      this.hideTip();
    }
    g.render();
    this.app.setMode(this.mode === 'point' ? 'Point' : this.mode === 'edit' ? 'Edit' : 'Enter');
  }

  inString(t, pos) {
    let q = false;
    for (let i = 0; i < pos; i++) if (t[i] === '"') q = !q;
    return q;
  }

  // Inserts or replaces the pointed reference at the caret.
  insertRef(text) {
    const t = this.active;
    let start = t.selectionStart, end = t.selectionEnd;
    if (this.pointRef && this.pointRef.end === start) start = this.pointRef.start;
    t.value = t.value.slice(0, start) + text + t.value.slice(end);
    const pos = start + text.length;
    t.setSelectionRange(pos, pos);
    (t === this.box ? this.formula : this.box).value = t.value;
    this.pointRef = { start, end: pos };
    this.mode = 'point';
    if (t === this.box) this.position();
    this.update();
  }

  refText(rc) {
    const g = this.app.grid;
    const home = this.app.editSheet;
    const prefix = g.sheetId !== home ? quoteSheet(this.app.sheet().name) + '!' : '';
    return prefix + rectA1(rc);
  }

  // Grid clicks while editing a formula insert references.
  wantsPointer(h, e) {
    if (!this.canPoint() || h.area === 'outline') return false;
    const g = this.app.grid;
    let rc;
    if (h.area === 'cell' || h.area === 'fill' || h.area === 'border') rc = g.expandMerges([h.r, h.c, h.r, h.c]);
    else if (h.area === 'colhead') rc = [0, h.c, MAX_ROWS - 1, h.c];
    else if (h.area === 'rowhead') rc = [h.r, 0, h.r, MAX_COLS - 1];
    else return false;
    e.preventDefault();
    this.pointAnchor = [rc[0], rc[1]];
    this.insertRef(this.refText(rc));
    const startRc = rc;
    const move = (ev) => {
      const r = g.canvas.getBoundingClientRect();
      const hh = g.hit(ev.clientX - r.left, ev.clientY - r.top);
      if (hh.r === undefined && hh.c === undefined) return;
      let cur;
      if (h.area === 'colhead') cur = [0, Math.min(startRc[1], hh.c ?? startRc[1]), MAX_ROWS - 1, Math.max(startRc[1], hh.c ?? startRc[1])];
      else if (h.area === 'rowhead') cur = [Math.min(startRc[0], hh.r ?? startRc[0]), 0, Math.max(startRc[0], hh.r ?? startRc[0]), MAX_COLS - 1];
      else cur = g.expandMerges([Math.min(startRc[0], hh.r), Math.min(startRc[1], hh.c), Math.max(startRc[2], hh.r), Math.max(startRc[3], hh.c)]);
      this.insertRef(this.refText(cur));
    };
    const up = () => { window.removeEventListener('mousemove', move); window.removeEventListener('mouseup', up); this.active.focus(); };
    window.addEventListener('mousemove', move);
    window.addEventListener('mouseup', up);
    setTimeout(() => this.active && this.active.focus(), 0);
    return true;
  }

  // Arrow keys in point mode move a reference.
  pointKey(e) {
    const g = this.app.grid;
    if (!this.pointCursor || !this.pointRef) this.pointCursor = [...this.cell];
    let [r, c] = this.pointCursor;
    const d = { ArrowUp: [-1, 0], ArrowDown: [1, 0], ArrowLeft: [0, -1], ArrowRight: [0, 1] }[e.key];
    if (!this.pointRef) this.pointAnchor = null;
    [r, c] = g.step(r, c, d[0], d[1]);
    this.pointCursor = [r, c];
    if (e.shiftKey && this.pointAnchor) {
      this.insertRef(this.refText([Math.min(this.pointAnchor[0], r), Math.min(this.pointAnchor[1], c), Math.max(this.pointAnchor[0], r), Math.max(this.pointAnchor[1], c)]));
    } else {
      this.pointAnchor = [r, c];
      this.insertRef(this.refText([r, c, r, c]));
    }
    g.reveal(r, c);
  }

  // F4 cycles $ anchoring of the reference at the caret.
  cycleAbsolute() {
    const t = this.active, v = t.value, pos = t.selectionStart;
    for (const m of v.matchAll(REF_RE)) {
      if (pos < m.index || pos > m.index + m[0].length) continue;
      const { sheet, ref } = splitSheet(m[0]);
      const parts = ref.split(':').map((p) => {
        const mm = /^(\$?)([A-Za-z]{0,3})(\$?)(\d*)$/.exec(p);
        if (!mm) return p;
        const state = (mm[1] ? 2 : 0) + (mm[3] ? 1 : 0); // 3=$A$1 2=$A1 1=A$1 0=A1
        const next = { 0: 3, 3: 1, 1: 2, 2: 0 }[state];
        const cl = mm[2], rw = mm[4];
        return (cl ? ((next & 2) ? '$' : '') + cl : '') + (rw ? ((next & 1) ? '$' : '') + rw : '');
      });
      const rep = (sheet !== null ? quoteSheet(sheet) + '!' : '') + parts.join(':');
      t.value = v.slice(0, m.index) + rep + v.slice(m.index + m[0].length);
      const np = m.index + rep.length;
      t.setSelectionRange(np, np);
      (t === this.box ? this.formula : this.box).value = t.value;
      this.update();
      return;
    }
  }

  onKey(e, t) {
    this.active = t;
    if (this.acList && !this.acList.hidden) {
      if (e.key === 'ArrowDown' || e.key === 'ArrowUp') { e.preventDefault(); this.moveAc(e.key === 'ArrowDown' ? 1 : -1); return; }
      if (e.key === 'Tab' || (e.key === 'Enter' && this.acKind === 'fn')) { e.preventDefault(); this.acceptAc(); return; }
      if (e.key === 'Escape') { e.preventDefault(); this.closeAc(); return; }
    }
    const arrows = ['ArrowUp', 'ArrowDown', 'ArrowLeft', 'ArrowRight'];
    if (e.key === 'Enter') {
      e.preventDefault();
      if (e.altKey) {
        const s = t.selectionStart;
        t.value = t.value.slice(0, s) + '\n' + t.value.slice(t.selectionEnd);
        t.setSelectionRange(s + 1, s + 1);
        this.onInput(t);
        this.app.pendingWrap = true;
        return;
      }
      if (e.ctrlKey && e.shiftKey) { this.app.commitEdit('array'); return; }
      if (e.ctrlKey) { this.app.commitEdit('fill'); return; }
      this.app.commitEdit(e.shiftKey ? 'up' : 'down');
      return;
    }
    if (e.key === 'Tab') { e.preventDefault(); this.app.commitEdit(e.shiftKey ? 'left' : 'right'); return; }
    if (e.key === 'Escape') { e.preventDefault(); this.app.cancelEdit(); return; }
    if (e.key === 'F4') { e.preventDefault(); this.cycleAbsolute(); return; }
    if (e.key === 'F2') { e.preventDefault(); this.mode = this.mode === 'edit' ? 'enter' : 'edit'; this.update(); return; }
    if (e.key === 'F9' && this.isFormula()) { e.preventDefault(); this.app.evaluateSelection(t); return; }
    if (arrows.includes(e.key) && t === this.box) {
      if (this.canPoint() && this.mode !== 'edit') { e.preventDefault(); this.pointKey(e); return; }
      if (this.mode === 'enter' && !this.isFormula()) {
        e.preventDefault();
        this.app.commitEdit({ ArrowUp: 'up', ArrowDown: 'down', ArrowLeft: 'left', ArrowRight: 'right' }[e.key]);
        return;
      }
    }
    if (arrows.includes(e.key)) { this.pointRef = null; if (this.mode === 'point') this.mode = 'edit'; }
  }

  // ---- function and name autocomplete ----

  currentWord() {
    const t = this.active.value, pos = this.active.selectionStart;
    let i = pos;
    while (i > 0 && /[A-Za-z0-9_.\\]/.test(t[i - 1])) i--;
    const word = t.slice(i, pos);
    const before = t.slice(0, i).trimEnd();
    if (!word || !/^[A-Za-z_\\]/.test(word) || this.inString(t, i)) return null;
    if (before && !'=+-*/^&(,<>:;%{ '.includes(before[before.length - 1])) return null;
    if (/^[A-Za-z]{1,3}\d+$/.test(word)) return null;
    return { start: i, end: pos, word };
  }

  functionAutocomplete() {
    const w = this.currentWord();
    if (!w || this.pointRef) { this.closeAc(); return; }
    const up = w.word.toUpperCase();
    const fns = this.app.functions.filter((f) => f.name.startsWith(up)).slice(0, 40).map((f) => ({ label: f.name, detail: f.cat, insert: f.name + '(', desc: f.desc, kind: 'fn' }));
    const names = this.app.names.filter((n) => n.name.toUpperCase().startsWith(up)).slice(0, 20).map((n) => ({ label: n.name, detail: n.table ? 'Table' : 'Name', insert: n.name + (n.table ? '[' : ''), kind: 'name' }));
    const items = [...names, ...fns];
    if (!items.length) { this.closeAc(); return; }
    this.showAc(items, w, 'fn');
  }

  // Text AutoComplete: completes from values above in the same column.
  autocompleteText() {
    if (this.isFormula() || this.mode !== 'enter' || this.active !== this.box) return;
    const t = this.box.value;
    if (!t || this.box.selectionStart !== t.length || /^\d/.test(t)) return;
    const g = this.app.grid, [r, c] = this.cell;
    const seen = new Set();
    for (let rr = r - 1; rr >= Math.max(0, r - 500); rr--) {
      const cell = g.cell(rr, c);
      if (!cell) { if (seen.size && rr < r - 1 && !g.cell(rr - 1, c)) break; continue; }
      if (cell.k === 2 && cell.v.toLowerCase().startsWith(t.toLowerCase())) seen.add(cell.v);
    }
    for (let rr = r + 1; rr <= r + 500; rr++) {
      const cell = g.cell(rr, c);
      if (!cell) break;
      if (cell.k === 2 && cell.v.toLowerCase().startsWith(t.toLowerCase())) seen.add(cell.v);
    }
    const uniq = [...new Set([...seen].map((s) => s.toLowerCase()))];
    if (uniq.length !== 1) return;
    const full = [...seen][0];
    if (full.length <= t.length) return;
    this.box.value = t + full.slice(t.length);
    this.formula.value = this.box.value;
    this.box.setSelectionRange(t.length, full.length);
  }

  showAc(items, w, kind) {
    this.acItems = items;
    this.acWord = w;
    this.acKind = kind;
    this.acIndex = 0;
    if (!this.acList) {
      this.acList = el('div', { class: 'ac-list', role: 'listbox' });
      document.getElementById('layer').append(this.acList);
    }
    this.acList.replaceChildren(...items.map((it, i) => el('div', {
      class: 'ac' + (i === 0 ? ' active' : ''), title: it.desc || '',
      onmousedown: (e) => { e.preventDefault(); this.acIndex = i; this.acceptAc(); },
    }, el('span', { text: it.label }), el('small', { text: it.detail }))));
    this.acList.hidden = false;
    const r = this.active.getBoundingClientRect();
    this.acList.style.position = 'fixed';
    this.acList.style.left = r.left + 'px';
    this.acList.style.top = r.bottom + 2 + 'px';
  }

  moveAc(d) {
    this.acIndex = clamp(this.acIndex + d, 0, this.acItems.length - 1);
    [...this.acList.children].forEach((x, i) => x.classList.toggle('active', i === this.acIndex));
    this.acList.children[this.acIndex].scrollIntoView({ block: 'nearest' });
  }

  acceptAc() {
    const it = this.acItems[this.acIndex];
    const t = this.active, w = this.acWord;
    t.value = t.value.slice(0, w.start) + it.insert + t.value.slice(w.end);
    const pos = w.start + it.insert.length;
    t.setSelectionRange(pos, pos);
    (t === this.box ? this.formula : this.box).value = t.value;
    this.closeAc();
    if (t === this.box) this.position();
    this.update();
    this.closeAc();
  }

  closeAc() { if (this.acList) this.acList.hidden = true; }

  // ---- argument tips ----

  argTip() {
    const t = this.active.value, pos = this.active.selectionStart;
    // Find the innermost unclosed call before the caret.
    const stack = [];
    let q = false;
    for (let i = 0; i < pos; i++) {
      const ch = t[i];
      if (ch === '"') q = !q;
      if (q) continue;
      if (ch === '(') {
        let j = i;
        while (j > 0 && /[A-Za-z0-9_.]/.test(t[j - 1])) j--;
        stack.push({ name: t.slice(j, i).toUpperCase(), arg: 0 });
      } else if (ch === ')') stack.pop();
      else if (ch === ',' && stack.length) stack[stack.length - 1].arg++;
    }
    const top = stack[stack.length - 1];
    const fn = top && this.app.functions.find((f) => f.name === top.name || f.name === '_XLFN.' + top.name);
    if (!fn || !fn.args) { this.hideTip(); return; }
    if (!this.tip) {
      this.tip = el('div', { class: 'arg-tip' });
      document.getElementById('layer').append(this.tip);
    }
    const args = fn.args.split(',').map((s) => s.trim()).filter(Boolean);
    const repeating = args.length && /\.\.\./.test(args[args.length - 1]);
    const cur = repeating && top.arg >= args.length - 1 ? args.length - 1 : top.arg;
    const kids = [fn.name + '('];
    args.forEach((a, i) => { if (i) kids.push(', '); kids.push(i === cur ? el('b', { text: a }) : a); });
    kids.push(')');
    this.tip.replaceChildren(...kids);
    this.tip.hidden = false;
    const r = this.active.getBoundingClientRect();
    this.tip.style.position = 'fixed';
    this.tip.style.left = r.left + 'px';
    this.tip.style.top = r.bottom + 2 + 'px';
    if (this.acList && !this.acList.hidden) this.tip.style.top = r.bottom + 2 + Math.min(220, this.acList.offsetHeight) + 4 + 'px';
  }

  hideTip() { if (this.tip) this.tip.hidden = true; }
}

export { REF_RE, REF_COLORS, a1, colName };
