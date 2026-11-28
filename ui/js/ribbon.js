// Ribbon definition and rendering, plus the drop-down menu system.
// Every control maps to a working command; features that need external
// services are not shown.

import { el, STANDARD_COLORS, shade, toast, rectA1, tableStyleInfo } from './util.js';
import { icon } from './icons.js';
import * as D from './dialogs.js';
import * as D2 from './dialogs2.js';
import { SHAPES } from './objects.js';
import { CHART_TYPES, chartThumb, PALETTES } from './charts.js';


// --------------------------------------------------------------- menus

export class Menus {
  constructor(app) {
    this.app = app;
    this.stack = [];
    document.addEventListener('mousedown', (e) => { if (!e.target.closest('.menu')) this.closeAll(); }, true);
    window.addEventListener('blur', () => this.closeAll());
  }

  closeAll() { while (this.stack.length) this.stack.pop().remove(); }

  place(menu, anchor, side) {
    document.body.append(menu);
    const a = anchor instanceof Element ? anchor.getBoundingClientRect() : { left: anchor.x, right: anchor.x, top: anchor.y, bottom: anchor.y };
    const r = menu.getBoundingClientRect();
    let x = side ? a.right - 2 : a.left, y = side ? a.top - 4 : a.bottom + 2;
    if (x + r.width > innerWidth - 4) x = side ? a.left - r.width + 2 : innerWidth - r.width - 4;
    if (y + r.height > innerHeight - 4) y = Math.max(4, side ? innerHeight - r.height - 4 : a.top - r.height - 2);
    menu.style.left = Math.max(4, x) + 'px';
    menu.style.top = Math.max(4, y) + 'px';
  }

  // items: [{label, icon, run, key, sub, checked, disabled}] | '-' | {header}
  show(anchor, items, level = 0) {
    while (this.stack.length > level) this.stack.pop().remove();
    const menu = el('div', { class: 'menu', role: 'menu' });
    for (const it of items) {
      if (!it) continue;
      if (it === '-') { menu.append(el('div', { class: 'sep' })); continue; }
      if (it.header) { menu.append(el('div', { class: 'mh', text: it.header })); continue; }
      if (it.node) { menu.append(it.node); continue; }
      const mi = el('div', { class: 'mi' + (it.sub ? ' sub' : '') + (it.disabled ? ' disabled' : '') + (it.checked ? ' checked' : ''), role: 'menuitem', tabindex: '-1' });
      if (it.icon) mi.append(el('span', { html: icon(it.icon) }));
      else mi.append(el('span', { style: { width: '16px' } }));
      mi.append(el('span', { text: it.label }));
      if (it.key) mi.append(el('span', { class: 'key', text: it.key }));
      if (it.sub) {
        mi.addEventListener('mouseenter', () => this.show(mi, typeof it.sub === 'function' ? it.sub() : it.sub, level + 1));
        mi.addEventListener('click', () => this.show(mi, typeof it.sub === 'function' ? it.sub() : it.sub, level + 1));
      } else {
        mi.addEventListener('mouseenter', () => { while (this.stack.length > level + 1) this.stack.pop().remove(); });
        mi.addEventListener('click', () => { this.closeAll(); if (it.run) Promise.resolve(it.run()).catch((e) => toast(e.message, true)); });
      }
      menu.append(mi);
    }
    menu.addEventListener('keydown', (e) => {
      const list = [...menu.querySelectorAll('.mi:not(.disabled)')];
      const i = list.indexOf(document.activeElement);
      if (e.key === 'ArrowDown') { e.preventDefault(); (list[i + 1] || list[0]).focus(); }
      if (e.key === 'ArrowUp') { e.preventDefault(); (list[i - 1] || list[list.length - 1]).focus(); }
      if (e.key === 'Enter' && i >= 0) { e.preventDefault(); list[i].click(); }
      if (e.key === 'Escape') { e.preventDefault(); this.closeAll(); this.app.focusGrid(); }
    });
    this.place(menu, anchor, level > 0);
    this.stack.push(menu);
    const first = menu.querySelector('.mi:not(.disabled)');
    if (first && !(anchor instanceof Element && anchor.closest && anchor.closest('.menu'))) setTimeout(() => first.focus({ preventScroll: true }), 0);
    return menu;
  }

  palette(anchor, onPick, allowNone = true, noneLabel = 'No Color') {
    this.closeAll();
    const menu = el('div', { class: 'menu' });
    const pal = el('div', { class: 'palette' });
    const theme = this.app.themeColors();
    pal.append(el('div', { class: 'lbl', text: 'Theme Colors' }));
    for (const amt of [0, 0.8, 0.6, 0.4, -0.25, -0.5]) {
      const r = el('div', { class: 'row' });
      for (const c of theme) {
        const col = amt === 0 ? c : shade(c, c === '#FFFFFF' && amt > 0 ? -amt / 4 : c === '#000000' && amt < 0 ? -amt : amt);
        r.append(el('div', { class: 'sw', style: { background: col }, title: col, onclick: () => { this.closeAll(); onPick(col); } }));
      }
      pal.append(r);
    }
    pal.append(el('div', { class: 'lbl', text: 'Standard Colors' }));
    const std = el('div', { class: 'row' });
    for (const c of STANDARD_COLORS) std.append(el('div', { class: 'sw', style: { background: c }, title: c, onclick: () => { this.closeAll(); onPick(c); } }));
    pal.append(std);
    const custom = el('input', { type: 'color', style: { width: '40px', height: '22px', border: '0', padding: '0' } });
    custom.addEventListener('change', () => { this.closeAll(); onPick(custom.value.toUpperCase()); });
    pal.append(el('div', { class: 'lbl', text: 'More Colors' }), el('div', { style: { display: 'flex', gap: '8px', alignItems: 'center' } }, custom, allowNone ? el('button', { class: 'btn small', text: noneLabel, onclick: () => { this.closeAll(); onPick(null); } }) : null));
    menu.append(pal);
    this.place(menu, anchor);
    this.stack.push(menu);
  }

  grid(anchor, tiles, cols = 4) {
    this.closeAll();
    const menu = el('div', { class: 'menu' });
    const g = el('div', { class: 'menu-grid', style: { gridTemplateColumns: `repeat(${cols}, 1fr)` } });
    for (const t of tiles) {
      if (t.header) { g.append(el('div', { class: 'mh', text: t.header, style: { gridColumn: '1 / -1' } })); continue; }
      const tile = el('div', { class: 'tile', title: t.label, onclick: () => { this.closeAll(); t.run(); } });
      if (t.node) tile.append(t.node);
      else if (t.icon) tile.append(el('span', { html: icon(t.icon) }));
      if (t.label && !t.hideLabel) tile.append(el('span', { text: t.label }));
      if (t.style) Object.assign(tile.style, t.style);
      g.append(tile);
    }
    menu.append(g);
    this.place(menu, anchor);
    this.stack.push(menu);
  }
}

// ---------------------------------------------------- style presets

const CELL_STYLES = [
  { header: 'Good, Bad and Neutral' },
  ['Normal', { fill: null, color: null, b: 0, i: 0, fmt: 'General' }],
  ['Bad', { fill: '#FFC7CE', color: '#9C0006' }], ['Good', { fill: '#C6EFCE', color: '#006100' }], ['Neutral', { fill: '#FFEB9C', color: '#9C5700' }],
  { header: 'Data and Model' },
  ['Calculation', { fill: '#F2F2F2', color: '#FA7D00', b: 1, bl: { s: 'thin', c: '#7F7F7F' }, br: { s: 'thin', c: '#7F7F7F' }, bt: { s: 'thin', c: '#7F7F7F' }, bb: { s: 'thin', c: '#7F7F7F' } }],
  ['Check Cell', { fill: '#A5A5A5', color: '#FFFFFF', b: 1, bl: { s: 'double', c: '#3F3F3F' }, br: { s: 'double', c: '#3F3F3F' }, bt: { s: 'double', c: '#3F3F3F' }, bb: { s: 'double', c: '#3F3F3F' } }],
  ['Explanatory', { color: '#7F7F7F', i: 1 }],
  ['Input', { fill: '#FFCC99', color: '#3F3F76', bl: { s: 'thin', c: '#7F7F7F' }, br: { s: 'thin', c: '#7F7F7F' }, bt: { s: 'thin', c: '#7F7F7F' }, bb: { s: 'thin', c: '#7F7F7F' } }],
  ['Linked Cell', { color: '#FA7D00', bb: { s: 'double', c: '#FF8001' } }],
  ['Note', { fill: '#FFFFCC', bl: { s: 'thin', c: '#B2B2B2' }, br: { s: 'thin', c: '#B2B2B2' }, bt: { s: 'thin', c: '#B2B2B2' }, bb: { s: 'thin', c: '#B2B2B2' } }],
  ['Output', { fill: '#F2F2F2', color: '#3F3F3F', b: 1, bl: { s: 'thin', c: '#3F3F3F' }, br: { s: 'thin', c: '#3F3F3F' }, bt: { s: 'thin', c: '#3F3F3F' }, bb: { s: 'thin', c: '#3F3F3F' } }],
  ['Warning Text', { color: '#FF0000' }],
  { header: 'Titles and Headings' },
  ['Heading 1', { b: 1, size: 15, color: '#44546A', bb: { s: 'thick', c: '#4472C4' } }],
  ['Heading 2', { b: 1, size: 13, color: '#44546A', bb: { s: 'thick', c: '#A2B8E1' } }],
  ['Heading 3', { b: 1, size: 11, color: '#44546A', bb: { s: 'medium', c: '#8EA9DB' } }],
  ['Heading 4', { b: 1, color: '#44546A' }],
  ['Title', { size: 18, color: '#44546A', font: 'Calibri Light' }],
  ['Total', { b: 1, bt: { s: 'thin', c: '#4472C4' }, bb: { s: 'double', c: '#4472C4' } }],
  { header: 'Themed Cell Styles' },
  ...['#4472C4', '#ED7D31', '#A5A5A5', '#FFC000', '#5B9BD5', '#70AD47'].flatMap((c, i) => [
    [`20% - Accent${i + 1}`, { fill: shade(c, 0.8) }], [`40% - Accent${i + 1}`, { fill: shade(c, 0.6) }], [`60% - Accent${i + 1}`, { fill: shade(c, 0.4), color: '#FFFFFF' }], [`Accent${i + 1}`, { fill: c, color: '#FFFFFF' }]]),
  { header: 'Number Format' },
  ['Comma', { fmt: '_(* #,##0.00_);_(* (#,##0.00);_(* "-"??_);_(@_)' }], ['Comma [0]', { fmt: '_(* #,##0_);_(* (#,##0);_(* "-"_);_(@_)' }],
  ['Currency', { fmt: '_($* #,##0.00_);_($* (#,##0.00);_($* "-"??_);_(@_)' }], ['Currency [0]', { fmt: '_($* #,##0_);_($* (#,##0);_($* "-"_);_(@_)' }], ['Percent', { fmt: '0%' }],
];

function tableStyleTile(name, run) {
  const info = tableStyleInfo(name);
  const svg = el('div', { style: { width: '56px', height: '40px', display: 'grid', gridTemplateRows: 'repeat(5, 1fr)' } });
  for (let r = 0; r < 5; r++) {
    let bg = '#fff';
    if (r === 0) bg = info.kind === 'Light' ? '#fff' : info.kind === 'Dark' ? (info.color === '#000000' ? '#000' : shade(info.color, -0.5)) : info.color;
    else if (r % 2) bg = info.kind === 'Dark' ? shade(info.color, -0.25) : shade(info.color, info.kind === 'Light' ? 0.85 : 0.8);
    const cell = el('div', { style: { background: bg, borderBottom: info.kind === 'Light' && r === 0 ? `1px solid ${info.color}` : '' } });
    svg.append(cell);
  }
  return { node: svg, label: name.replace('TableStyle', ''), hideLabel: true, run };
}

// ------------------------------------------------------------- ribbon

export class Ribbon {
  constructor(app) {
    this.app = app;
    this.tabsEl = document.getElementById('ribbon-tabs');
    this.body = document.getElementById('ribbon');
    this.current = 'home';
    this.controls = [];
    this.collapsed = false;
    let pending = false;
    new ResizeObserver(() => {
      if (pending) return;
      pending = true;
      requestAnimationFrame(() => { pending = false; this.fit(); });
    }).observe(this.body);
    this.body.addEventListener('scroll', () => this.markOverflow(), { passive: true });
  }

  // Groups with large buttons are compacted from the right (large buttons
  // become one-line icon and label rows) until the ribbon fits. Whatever
  // still does not fit scrolls, with a fade marking the hidden part.
  fit() {
    const groups = [...this.body.querySelectorAll('.rgroup')];
    for (const g of groups) g.classList.remove('compact');
    for (let i = groups.length - 1; i >= 0 && this.body.scrollWidth > this.body.clientWidth + 1; i--) {
      if (groups[i].querySelector('.rbtn.large')) groups[i].classList.add('compact');
    }
    this.markOverflow();
  }

  markOverflow() {
    const b = this.body;
    b.classList.toggle('more-right', b.scrollLeft + b.clientWidth < b.scrollWidth - 2);
    b.classList.toggle('more-left', b.scrollLeft > 2);
  }

  tabs() {
    const a = this.app;
    const t = [
      ['home', 'Home'], ['insert', 'Insert'], ['pagelayout', 'Page Layout'], ['formulas', 'Formulas'], ['data', 'Data'], ['review', 'Review'],
      ['view', 'View'], ['draw', 'Draw'], ['automate', 'Automate'], ['developer', 'Developer'], ['help', 'Help'],
    ];
    if (a.ctx.table) t.push(['tableDesign', 'Table Design', true]);
    if (a.ctx.pivot) t.push(['pivotAnalyze', 'PivotTable Analyze', true], ['pivotDesign', 'Design', true]);
    if (a.ctx.object && a.ctx.object.type === 'chart') t.push(['chartDesign', 'Chart Design', true]);
    if (a.ctx.object && a.ctx.object.type !== 'chart') t.push(['shapeFormat', a.ctx.object.type === 'picture' ? 'Picture Format' : 'Shape Format', true]);
    return t;
  }

  render() {
    const tabs = this.tabs();
    if (!tabs.some((x) => x[0] === this.current)) this.current = 'home';
    this.tabsEl.replaceChildren(el('button', { class: 'file-tab', text: 'File', onclick: () => this.app.backstage.open() }),
      ...tabs.map(([id, label, ctx]) => el('button', {
        role: 'tab', class: ctx ? 'ctx-tab' : '', 'aria-selected': String(id === this.current), text: label,
        onclick: () => { this.current = id; if (this.collapsed) this.toggle(); else this.render(); },
        ondblclick: () => this.toggle(),
      })),
      el('span', { class: 'spacer' }),
      el('button', { class: 'ribbon-toggle', title: this.collapsed ? 'Pin the ribbon (Ctrl+F1)' : 'Collapse the ribbon (Ctrl+F1)', 'aria-controls': 'ribbon', 'aria-expanded': String(!this.collapsed), text: this.collapsed ? 'Show ribbon' : 'Hide ribbon', onclick: () => this.toggle() }));
    this.controls = [];
    const groups = this.groups(this.current);
    this.body.replaceChildren(...groups.map((g) => this.group(g)));
    this.body.scrollLeft = 0;
    this.update();
    this.fit();
  }

  toggle() {
    this.collapsed = !this.collapsed;
    this.body.classList.toggle('collapsed', this.collapsed);
    this.body.classList.remove('floating');
    this.render();
    this.app.grid.resize();
  }

  group(g) {
    const body = el('div', { class: 'rgroup-body' });
    for (const it of g.items) body.append(this.control(it));
    const label = el('div', { class: 'rgroup-label' }, el('span', { text: g.label }));
    if (g.launcher) label.append(el('button', { class: 'launcher', title: g.label + ' settings', text: '↘', onclick: g.launcher }));
    return el('div', { class: 'rgroup', role: 'group', 'aria-label': g.label }, body, label);
  }

  control(it) {
    if (it.type === 'col') return el('div', { class: 'rcol' }, ...it.items.map((x) => this.control({ size: 'small', ...x })));
    if (it.type === 'row') return el('div', { class: 'rrow' }, ...it.items.map((x) => this.control({ size: 'icon', ...x })));
    if (it.type === 'node') return it.node();
    if (it.type === 'gallery') return this.gallery(it);
    const large = it.size === 'large' || it.type === 'big';
    const iconOnly = it.size === 'icon';
    const btn = el('button', { class: 'rbtn' + (large ? ' large' : '') + (iconOnly ? ' icon-only' : ''), title: (it.title || it.label) + (it.key ? ` (${it.key})` : ''), 'aria-label': it.label });
    if (it.icon) btn.append(el('span', { html: icon(it.icon), style: { display: 'contents' } }));
    const lab = !iconOnly && it.label ? el('span', { class: 'lab', text: it.label }) : null;
    if (lab) btn.append(lab);
    if (it.color) {
      btn.classList.add('swatch-btn');
      const bar = el('span', { class: 'bar' });
      btn.append(bar);
      it.bar = bar;
    }
    const entry = { it, btn };
    this.controls.push(entry);
    if (it.menu && !it.run) {
      // On a large button the caret follows the label text, so a two-line
      // label does not push it into the group name below.
      const caret = el('span', { class: 'caret', text: '▾', 'aria-hidden': 'true' });
      if (large && lab) lab.append('\u00a0', caret);
      else btn.append(caret);
      btn.addEventListener('click', () => this.openMenu(btn, it));
      return btn;
    }
    btn.addEventListener('click', () => { Promise.resolve(it.run()).catch((e) => toast(e.message, true)); });
    if (it.menu) {
      const drop = el('button', { class: 'rbtn drop', title: it.label + ' options', 'aria-label': it.label + ' options', text: '▾' });
      drop.addEventListener('click', () => this.openMenu(drop, it));
      return el('div', { class: 'split' + (large ? ' large' : '') }, btn, drop);
    }
    return btn;
  }

  openMenu(anchor, it) {
    const items = typeof it.menu === 'function' ? it.menu(anchor) : it.menu;
    if (items) this.app.menus.show(anchor, items);
  }

  gallery(it) {
    const box = el('div', { class: 'gallery' });
    const items = el('div', { class: 'items' });
    for (const g of it.items().slice(0, 8)) {
      const cell = el('div', { class: 'item', title: g.label, text: g.label, onclick: g.run });
      if (g.style) Object.assign(cell.style, g.style);
      items.append(cell);
    }
    box.append(items, el('button', { class: 'more', title: 'More', text: '▾', onclick: (e) => it.more(e.currentTarget) }));
    return box;
  }

  // Refreshes toggle and enabled states from the active cell.
  update() {
    const st = (this.app.activeCell && this.app.activeCell.style) || {};
    for (const { it, btn } of this.controls) {
      if (it.on) btn.classList.toggle('on', !!it.on(st));
      if (it.enabled) btn.disabled = !it.enabled();
      if (it.bar) it.bar.style.background = it.color() || 'transparent';
      if (it.sync) it.sync(st);
    }
  }

  // ---------------------------------------------------------- definitions

  groups(tab) {
    const a = this.app;
    const sid = () => a.grid.sheetId;
    const fmt = (patch) => a.format(patch);
    switch (tab) {
      case 'home': return [
        { label: 'Clipboard', items: [
          { type: 'big', label: 'Paste', icon: 'paste', run: () => a.paste(), menu: () => [
            { label: 'Paste', icon: 'paste', run: () => a.paste(), key: 'Ctrl+V' },
            { label: 'Values', run: () => a.pasteInternal('values') }, { label: 'Formulas', run: () => a.pasteInternal('formulas') },
            { label: 'Formatting', run: () => a.pasteInternal('formats') }, { label: 'Transpose', run: () => a.pasteInternal('all', { transpose: true }) },
            { label: 'Keep Column Widths', run: () => a.pasteInternal('colWidths') }, { label: 'Paste Link', run: () => a.pasteInternal('link') },
            '-', { label: 'Paste Special...', run: () => D.pasteSpecial(), key: 'Ctrl+Alt+V' }] },
          { type: 'col', items: [
            { label: 'Cut', icon: 'cut', run: () => a.copy(true), key: 'Ctrl+X' },
            { label: 'Copy', icon: 'copy', run: () => a.copy(false), key: 'Ctrl+C' },
            { label: 'Format Painter', icon: 'painter', run: () => a.formatPainter(), on: () => !!a.painter, title: 'Copy formatting to another place' }] }] },
        { label: 'Font', launcher: () => D.formatCells(2), items: [
          { type: 'node', node: () => {
            const fonts = el('select', { class: 'rsel font', title: 'Font', 'aria-label': 'Font' }, ...['Calibri', 'Calibri Light', 'Arial', 'Segoe UI', 'Times New Roman', 'Georgia', 'Verdana', 'Tahoma', 'Courier New', 'Consolas', 'Cambria', 'Garamond', 'Trebuchet MS'].map((f) => el('option', { text: f, value: f })));
            fonts.addEventListener('change', () => fmt({ font: fonts.value }));
            const size = el('select', { class: 'rsel size', title: 'Font Size', 'aria-label': 'Font Size' }, ...[8, 9, 10, 11, 12, 14, 16, 18, 20, 22, 24, 26, 28, 36, 48, 72].map((s) => el('option', { text: String(s), value: String(s) })));
            size.addEventListener('change', () => fmt({ size: +size.value }));
            this.controls.push({ it: { sync: (st) => { if (st.font && ![...fonts.options].some((o) => o.value === st.font)) fonts.append(el('option', { text: st.font, value: st.font })); fonts.value = st.font || 'Calibri'; size.value = String(st.size || 11); } }, btn: fonts });
            const row1 = el('div', { class: 'rrow' }, fonts, size, this.control({ size: 'icon', label: 'Increase Font Size', icon: 'fonts', run: () => fmt({ sizeDelta: 1 }) }), this.control({ size: 'icon', label: 'Decrease Font Size', icon: 'fonts', run: () => fmt({ sizeDelta: -1 }) }));
            const row2 = el('div', { class: 'rrow' },
              this.control({ size: 'icon', label: 'Bold', icon: 'bold', key: 'Ctrl+B', run: () => a.toggle('b'), on: (st) => st.b }),
              this.control({ size: 'icon', label: 'Italic', icon: 'italic', key: 'Ctrl+I', run: () => a.toggle('i'), on: (st) => st.i }),
              this.control({ size: 'icon', label: 'Underline', icon: 'underline', key: 'Ctrl+U', run: () => a.toggle('u'), on: (st) => st.u, menu: [{ label: 'Underline', icon: 'underline', run: () => fmt({ u: 1 }) }, { label: 'Double Underline', icon: 'dunderline', run: () => fmt({ u: 2 }) }] }),
              this.control({ size: 'icon', label: 'Strikethrough', icon: 'strike', key: 'Ctrl+5', run: () => a.toggle('s'), on: (st) => st.s }),
              this.control({ size: 'icon', label: 'Borders', icon: 'borders', run: () => a.border(a.lastBorder || 'bottom'), menu: () => a.borderMenu() }),
              this.control({ size: 'icon', label: 'Fill Color', icon: 'fill', color: () => a.lastFill, run: () => fmt({ fill: a.lastFill }), menu: (anchor) => { a.menus.palette(anchor, (c) => { a.lastFill = c || a.lastFill; fmt({ fill: c }); }, true, 'No Fill'); } }),
              this.control({ size: 'icon', label: 'Font Color', icon: 'fontcolor', color: () => a.lastColor, run: () => fmt({ color: a.lastColor }), menu: (anchor) => { a.menus.palette(anchor, (c) => { a.lastColor = c || a.lastColor; fmt({ color: c }); }, true, 'Automatic'); } }));
            return el('div', { class: 'rcol', style: { gap: '4px' } }, row1, row2);
          } }] },
        { label: 'Alignment', launcher: () => D.formatCells(1), items: [
          { type: 'node', node: () => el('div', { class: 'rcol', style: { gap: '4px' } },
            el('div', { class: 'rrow' },
              this.control({ size: 'icon', label: 'Top Align', icon: 'alignt', run: () => fmt({ vat: 'top' }), on: (st) => st.vat === 'top' }),
              this.control({ size: 'icon', label: 'Middle Align', icon: 'alignm', run: () => fmt({ vat: 'center' }), on: (st) => st.vat === 'center' }),
              this.control({ size: 'icon', label: 'Bottom Align', icon: 'alignb', run: () => fmt({ vat: 'bottom' }), on: (st) => !st.vat || st.vat === 'bottom' }),
              this.control({ size: 'icon', label: 'Orientation', icon: 'orient', menu: [
                { label: 'Angle Counterclockwise', run: () => fmt({ rot: 45 }) }, { label: 'Angle Clockwise', run: () => fmt({ rot: -45 }) },
                { label: 'Vertical Text', run: () => fmt({ rot: 255 }) }, { label: 'Rotate Text Up', run: () => fmt({ rot: 90 }) }, { label: 'Rotate Text Down', run: () => fmt({ rot: -90 }) },
                { label: 'Horizontal', run: () => fmt({ rot: 0 }) }, '-', { label: 'Format Cell Alignment...', run: () => D.formatCells(1) }] }),
              this.control({ size: 'small', label: 'Wrap Text', icon: 'wrap', run: () => a.toggle('wrap'), on: (st) => st.wrap })),
            el('div', { class: 'rrow' },
              this.control({ size: 'icon', label: 'Align Left', icon: 'alignl', run: () => fmt({ ha: 'left' }), on: (st) => st.ha === 'left' }),
              this.control({ size: 'icon', label: 'Center', icon: 'alignc', run: () => fmt({ ha: 'center' }), on: (st) => st.ha === 'center' }),
              this.control({ size: 'icon', label: 'Align Right', icon: 'alignr', run: () => fmt({ ha: 'right' }), on: (st) => st.ha === 'right' }),
              this.control({ size: 'icon', label: 'Decrease Indent', icon: 'indentdec', run: () => fmt({ indentDelta: -1 }) }),
              this.control({ size: 'icon', label: 'Increase Indent', icon: 'indentinc', run: () => fmt({ indentDelta: 1 }) }),
              this.control({ size: 'small', label: 'Merge & Center', icon: 'merge', run: () => a.exec('merge', { sheet: sid(), ranges: a.selRanges(), mode: 'center' }), menu: [
                { label: 'Merge & Center', run: () => a.exec('merge', { sheet: sid(), ranges: a.selRanges(), mode: 'center' }) },
                { label: 'Merge Across', run: () => a.exec('merge', { sheet: sid(), ranges: a.selRanges(), mode: 'across' }) },
                { label: 'Merge Cells', run: () => a.exec('merge', { sheet: sid(), ranges: a.selRanges(), mode: 'merge' }) },
                { label: 'Unmerge Cells', run: () => a.exec('merge', { sheet: sid(), ranges: a.selRanges(), mode: 'unmerge' }) }] }))) }] },
        { label: 'Number', launcher: () => D.formatCells(0), items: [
          { type: 'node', node: () => {
            const sel = el('select', { class: 'rsel fmt', title: 'Number Format', 'aria-label': 'Number Format' }, ...[['General', 'General'], ['0.00', 'Number'], ['$#,##0.00', 'Currency'], ['_($* #,##0.00_);_($* (#,##0.00);_($* "-"??_);_(@_)', 'Accounting'], ['m/d/yyyy', 'Short Date'], ['dddd, mmmm d, yyyy', 'Long Date'], ['h:mm:ss AM/PM', 'Time'], ['0.00%', 'Percentage'], ['# ?/?', 'Fraction'], ['0.00E+00', 'Scientific'], ['@', 'Text'], ['custom', 'More Number Formats...']].map(([v, t]) => el('option', { value: v, text: t })));
            sel.addEventListener('change', () => { if (sel.value === 'custom') D.formatCells(0); else fmt({ fmt: sel.value }); });
            this.controls.push({ it: { sync: (st) => { const v = st.fmt || 'General'; sel.value = [...sel.options].some((o) => o.value === v) ? v : 'General'; } }, btn: sel });
            return el('div', { class: 'rcol', style: { gap: '4px' } }, sel, el('div', { class: 'rrow' },
              this.control({ size: 'icon', label: 'Accounting Number Format', icon: 'currency', run: () => fmt({ fmt: '_($* #,##0.00_);_($* (#,##0.00);_($* "-"??_);_(@_)' }), menu: [
                { label: '$ English (United States)', run: () => fmt({ fmt: '_($* #,##0.00_);_($* (#,##0.00);_($* "-"??_);_(@_)' }) },
                { label: '£ English (United Kingdom)', run: () => fmt({ fmt: '_([$£-809]* #,##0.00_);_([$£-809]* (#,##0.00);_([$£-809]* "-"??_);_(@_)' }) },
                { label: '€ Euro', run: () => fmt({ fmt: '_([$€-x-euro2] * #,##0.00_);_([$€-x-euro2] * (#,##0.00);_([$€-x-euro2] * "-"??_);_(@_)' }) },
                { label: '¥ Japanese', run: () => fmt({ fmt: '_([$¥-411]* #,##0_);_([$¥-411]* (#,##0);_([$¥-411]* "-"_);_(@_)' }) },
                '-', { label: 'More Accounting Formats...', run: () => D.formatCells(0) }] }),
              this.control({ size: 'icon', label: 'Percent Style', icon: 'percent', key: 'Ctrl+Shift+%', run: () => fmt({ fmt: '0%' }) }),
              this.control({ size: 'icon', label: 'Comma Style', icon: 'comma', run: () => fmt({ fmt: '_(* #,##0.00_);_(* (#,##0.00);_(* "-"??_);_(@_)' }) }),
              this.control({ size: 'icon', label: 'Increase Decimal', icon: 'incdec', run: () => a.decimals(1) }),
              this.control({ size: 'icon', label: 'Decrease Decimal', icon: 'decdec', run: () => a.decimals(-1) })));
          } }] },
        { label: 'Styles', items: [
          { type: 'big', label: 'Conditional Formatting', icon: 'condfmt', menu: () => a.cfMenu() },
          { type: 'big', label: 'Format as Table', icon: 'table', menu: (anchor) => { a.menus.grid(anchor, this.tableStyleTiles((s) => D2.createTableDialog(s)), 7); } },
          { type: 'big', label: 'Cell Styles', icon: 'cellstyles', menu: (anchor) => { a.menus.grid(anchor, this.cellStyleTiles(), 6); } }] },
        { label: 'Cells', items: [
          { type: 'big', label: 'Insert', icon: 'insert', run: () => a.insertRowsOrCells(), menu: [
            { label: 'Insert Cells...', run: () => D.insertCells(false) }, { label: 'Insert Sheet Rows', run: () => a.insertDelete('rows', false) },
            { label: 'Insert Sheet Columns', run: () => a.insertDelete('cols', false) }, { label: 'Insert Sheet', icon: 'insertsheet', run: () => a.addSheet() }] },
          { type: 'big', label: 'Delete', icon: 'delete', run: () => a.deleteRowsOrCells(), menu: [
            { label: 'Delete Cells...', run: () => D.insertCells(true) }, { label: 'Delete Sheet Rows', run: () => a.insertDelete('rows', true) },
            { label: 'Delete Sheet Columns', run: () => a.insertDelete('cols', true) }, { label: 'Delete Sheet', run: () => a.deleteSheet() }] },
          { type: 'big', label: 'Format', icon: 'format', menu: () => [
            { header: 'Cell Size' }, { label: 'Row Height...', run: () => D.sizeDialog('rows') }, { label: 'AutoFit Row Height', run: () => a.autofit('rows') },
            { label: 'Column Width...', run: () => D.sizeDialog('cols') }, { label: 'AutoFit Column Width', run: () => a.autofit('cols') }, { label: 'Default Width...', run: () => D.sizeDialog('cols', true) },
            { header: 'Visibility' }, { label: 'Hide & Unhide', sub: [
              { label: 'Hide Rows', run: () => a.hide('rows', true), key: 'Ctrl+9' }, { label: 'Hide Columns', run: () => a.hide('cols', true), key: 'Ctrl+0' }, { label: 'Hide Sheet', run: () => a.sheetCmd('hide') },
              { label: 'Unhide Rows', run: () => a.hide('rows', false) }, { label: 'Unhide Columns', run: () => a.hide('cols', false) }, { label: 'Unhide Sheet...', run: () => a.unhideSheet() }] },
            { header: 'Organize Sheets' }, { label: 'Rename Sheet', run: () => a.renameSheet() }, { label: 'Move or Copy Sheet...', run: () => a.moveCopySheet() },
            { label: 'Tab Color...', run: () => a.tabColor() },
            { header: 'Protection' }, { label: a.sheetProtected() ? 'Unprotect Sheet...' : 'Protect Sheet...', icon: 'protectsheet', run: () => (a.sheetProtected() ? D.unprotectSheet() : D.protectSheetDialog()) },
            { label: 'Lock Cell', checked: a.activeCell && a.activeCell.locked, run: () => fmt({ locked: a.activeCell && a.activeCell.locked ? 0 : 1 }) },
            { label: 'Format Cells...', run: () => D.formatCells(0), key: 'Ctrl+1' }] }] },
        { label: 'Editing', items: [
          { type: 'col', items: [
            { label: 'AutoSum', icon: 'autosum', key: 'Alt+=', run: () => a.autoSum('SUM'), menu: ['SUM', 'AVERAGE', 'COUNT', 'MAX', 'MIN'].map((f) => ({ label: { SUM: 'Sum', AVERAGE: 'Average', COUNT: 'Count Numbers', MAX: 'Max', MIN: 'Min' }[f], run: () => a.autoSum(f) })).concat(['-', { label: 'More Functions...', run: () => D.insertFunction() }]) },
            { label: 'Fill', icon: 'filldown', menu: [
              { label: 'Down', run: () => a.exec('fillDir', { sheet: sid(), rect: a.selRanges()[0], dir: 'down' }), key: 'Ctrl+D' }, { label: 'Right', run: () => a.exec('fillDir', { sheet: sid(), rect: a.selRanges()[0], dir: 'right' }), key: 'Ctrl+R' },
              { label: 'Up', run: () => a.exec('fillDir', { sheet: sid(), rect: a.selRanges()[0], dir: 'up' }) }, { label: 'Left', run: () => a.exec('fillDir', { sheet: sid(), rect: a.selRanges()[0], dir: 'left' }) },
              { label: 'Series...', run: () => D.seriesDialog() }, { label: 'Flash Fill', run: () => a.flashFill(), key: 'Ctrl+E' }] },
            { label: 'Clear', icon: 'clear', menu: [
              { label: 'Clear All', run: () => a.clear('all') }, { label: 'Clear Formats', run: () => a.clear('formats') }, { label: 'Clear Contents', run: () => a.clear('contents'), key: 'Del' },
              { label: 'Clear Comments and Notes', run: () => a.clear('comments') }, { label: 'Clear Hyperlinks', run: () => a.clear('links') }] }] },
          { type: 'big', label: 'Sort & Filter', icon: 'sortfilter', menu: () => [
            { label: 'Sort A to Z', icon: 'sortaz', run: () => a.quickSort(false) }, { label: 'Sort Z to A', icon: 'sortza', run: () => a.quickSort(true) },
            { label: 'Custom Sort...', run: () => D.sortDialog() }, '-',
            { label: 'Filter', icon: 'filter', run: () => a.toggleFilter(), key: 'Ctrl+Shift+L', checked: !!a.grid.filter },
            { label: 'Clear', icon: 'clearfilter', run: () => a.exec('filter', { sheet: sid(), action: 'clear' }), disabled: !a.grid.filterActive() },
            { label: 'Reapply', icon: 'reapply', run: () => a.exec('filter', { sheet: sid(), action: 'reapply' }), disabled: !a.grid.filter }] },
          { type: 'big', label: 'Find & Select', icon: 'find', menu: () => [
            { label: 'Find...', icon: 'find', run: () => D.findReplace(false), key: 'Ctrl+F' }, { label: 'Replace...', run: () => D.findReplace(true), key: 'Ctrl+H' },
            { label: 'Go To...', icon: 'goto', run: () => D.gotoDialog(), key: 'Ctrl+G' }, { label: 'Go To Special...', run: () => D.gotoSpecial() }, '-',
            ...[['formulas', 'Formulas'], ['notes', 'Comments & Notes'], ['cf', 'Conditional Formatting'], ['constants', 'Constants'], ['validation', 'Data Validation']].map(([t, l]) => ({ label: l, run: () => a.gotoSpecialType(t) })),
            '-', { label: 'Select Objects', icon: 'select', run: () => a.panes.selectionPane() }, { label: 'Selection Pane...', run: () => a.panes.selectionPane() }] }] },
      ];
      case 'insert': return [
        { label: 'Tables', items: [
          { type: 'big', label: 'PivotTable', icon: 'pivot', run: () => D2.pivotDialog(false), menu: [{ label: 'From Table/Range', run: () => D2.pivotDialog(false) }] },
          { type: 'big', label: 'Recommended PivotTables', icon: 'recpivot', run: () => D2.pivotDialog(true) },
          { type: 'big', label: 'Table', icon: 'table', key: 'Ctrl+T', run: () => D2.createTableDialog() }] },
        { label: 'Illustrations', items: [
          { type: 'big', label: 'Pictures', icon: 'picture', run: () => a.insertPicture() },
          { type: 'big', label: 'SmartArt', icon: 'smartart', run: () => a.smartArtDialog() },
          { type: 'big', label: 'Shapes', icon: 'shapes', menu: (anchor) => { a.menus.grid(anchor, Object.entries(SHAPES).map(([k, v]) => ({ label: v.name, node: shapeThumb(k), hideLabel: true, run: () => a.objects.add({ type: 'shape', shape: k, w: SHAPES[k].line ? 160 : 140, h: SHAPES[k].line ? 80 : 90, fill: '#4472C4', stroke: '#2F5597' }) })), 6); } }] },
        { label: 'Charts', launcher: () => D2.insertChartDialog(), items: [
          { type: 'big', label: 'Recommended Charts', icon: 'combo', run: () => a.recommendedChart() },
          { type: 'row', items: [
            this.chartFam('Column', 'column', ['column', 'columnStacked', 'columnStacked100']),
            this.chartFam('Line', 'line', ['line', 'lineMarkers', 'lineStacked', 'area', 'areaStacked', 'areaStacked100']),
            this.chartFam('Pie', 'pie', ['pie', 'doughnut']),
            this.chartFam('Bar', 'bar', ['bar', 'barStacked', 'barStacked100'])] },
          { type: 'row', items: [
            this.chartFam('Hierarchy', 'treemap', ['treemap', 'sunburst']),
            this.chartFam('Statistic', 'histogram', ['histogram', 'pareto', 'boxWhisker']),
            this.chartFam('Scatter', 'scatter', ['scatter', 'scatterLines', 'bubble']),
            this.chartFam('Waterfall, Funnel, Stock, Surface, Radar', 'waterfall', ['waterfall', 'funnel', 'stock', 'contour', 'radar', 'radarFilled'])] },
          { type: 'row', items: [this.chartFam('Combo', 'combo', ['combo', 'comboSecondary']), { label: 'All Charts', icon: 'chartsheet', run: () => D2.insertChartDialog() }] },
          { type: 'big', label: 'PivotChart', icon: 'chartsheet', run: () => a.pivotChart() }] },
        { label: 'Sparklines', items: [
          { type: 'col', items: [{ label: 'Line', icon: 'sparkline', run: () => D2.sparklineDialog('line') }, { label: 'Column', icon: 'sparkcol', run: () => D2.sparklineDialog('column') }, { label: 'Win/Loss', icon: 'winloss', run: () => D2.sparklineDialog('winloss') }] }] },
        { label: 'Filters', items: [
          { type: 'big', label: 'Slicer', icon: 'slicer', run: () => D2.slicerDialog(false) },
          { type: 'big', label: 'Timeline', icon: 'timeline', run: () => D2.slicerDialog(true) }] },
        { label: 'Links', items: [{ type: 'big', label: 'Link', icon: 'link', key: 'Ctrl+K', run: () => D.hyperlinkDialog() }] },
        { label: 'Comments', items: [{ type: 'big', label: 'Comment', icon: 'newcomment', run: () => a.panes.comments() }] },
        { label: 'Text', items: [
          { type: 'big', label: 'Text Box', icon: 'textbox', run: () => a.objects.add({ type: 'textbox', text: 'Text', w: 160, h: 60 }) },
          { type: 'big', label: 'Header & Footer', icon: 'printtitles', run: () => D.pageSetup(2) },
          { type: 'big', label: 'Symbol', icon: 'symbol', run: () => D.symbolDialog() }] },
      ];
      case 'pagelayout': return [
        { label: 'Themes', items: [
          { type: 'big', label: 'Colors', icon: 'colors', menu: () => Object.keys(PALETTES).map((p) => ({ label: p[0].toUpperCase() + p.slice(1), checked: (a.bookMeta.theme || {}).palette === p, run: () => a.exec('props', { key: 'theme', patch: { palette: p } }).then(() => a.loadBookMeta()).then(() => a.objects.invalidateCharts()) })) }] },
        { label: 'Page Setup', launcher: () => D.pageSetup(0), items: [
          { type: 'big', label: 'Margins', icon: 'margins', menu: () => [
            { label: 'Normal', run: () => a.printPatch({ margins: { top: 0.75, bottom: 0.75, left: 0.7, right: 0.7, header: 0.3, footer: 0.3 } }) },
            { label: 'Wide', run: () => a.printPatch({ margins: { top: 1, bottom: 1, left: 1, right: 1, header: 0.5, footer: 0.5 } }) },
            { label: 'Narrow', run: () => a.printPatch({ margins: { top: 0.75, bottom: 0.75, left: 0.25, right: 0.25, header: 0.3, footer: 0.3 } }) },
            { label: 'Custom Margins...', run: () => D.pageSetup(1) }] },
          { type: 'big', label: 'Orientation', icon: 'orientation', menu: () => [{ label: 'Portrait', checked: (a.print().orientation || 'portrait') === 'portrait', run: () => a.printPatch({ orientation: 'portrait' }) }, { label: 'Landscape', checked: a.print().orientation === 'landscape', run: () => a.printPatch({ orientation: 'landscape' }) }] },
          { type: 'big', label: 'Size', icon: 'size', menu: () => [[1, 'Letter'], [5, 'Legal'], [9, 'A4'], [8, 'A3'], [11, 'A5']].map(([n, l]) => ({ label: l, checked: (a.print().paper || 1) === n, run: () => a.printPatch({ paper: n }) })) },
          { type: 'big', label: 'Print Area', icon: 'printarea', menu: [{ label: 'Set Print Area', run: () => a.printPatch({ area: rectA1(a.selRanges()[0]) }) }, { label: 'Clear Print Area', run: () => a.printPatch({ area: null }) }] },
          { type: 'big', label: 'Breaks', icon: 'breaks', menu: [{ label: 'Insert Page Break', run: () => a.pageBreak(true) }, { label: 'Remove Page Break', run: () => a.pageBreak(false) }, { label: 'Reset All Page Breaks', run: () => a.printPatch({ breaks: null }) }] },
          { type: 'big', label: 'Print Titles', icon: 'printtitles', run: () => D.pageSetup(3) }] },
        { label: 'Scale to Fit', launcher: () => D.pageSetup(0), items: [
          { type: 'col', items: [
            { label: 'Width: ' + (a.print().fitWidth ? a.print().fitWidth + ' page(s)' : 'Automatic'), menu: () => [0, 1, 2, 3].map((n) => ({ label: n ? n + ' page(s)' : 'Automatic', run: () => a.printPatch({ fitWidth: n || null, scale: null }) })) },
            { label: 'Height: ' + (a.print().fitHeight ? a.print().fitHeight + ' page(s)' : 'Automatic'), menu: () => [0, 1, 2, 3].map((n) => ({ label: n ? n + ' page(s)' : 'Automatic', run: () => a.printPatch({ fitHeight: n || null, scale: null }) })) },
            { label: 'Scale: ' + (a.print().scale || 100) + '%', menu: () => [50, 75, 90, 100, 110, 125, 150].map((n) => ({ label: n + '%', run: () => a.printPatch({ scale: n, fitWidth: null, fitHeight: null }) })) }] }] },
        { label: 'Sheet Options', launcher: () => D.pageSetup(3), items: [
          { type: 'col', items: [
            { label: 'Gridlines: View', on: () => a.grid.showGrid, run: () => a.viewPatch({ gridlines: !a.grid.showGrid }) },
            { label: 'Gridlines: Print', on: () => a.print().gridlines, run: () => a.printPatch({ gridlines: !a.print().gridlines }) }] },
          { type: 'col', items: [
            { label: 'Headings: View', on: () => a.grid.showHeadings, run: () => a.viewPatch({ headings: !a.grid.showHeadings }) },
            { label: 'Headings: Print', on: () => a.print().headings, run: () => a.printPatch({ headings: !a.print().headings }) }] }] },
        { label: 'Arrange', items: [
          { type: 'col', items: [
            { label: 'Bring Forward', run: () => a.objectOrder('forward'), enabled: () => !!a.objects.selected },
            { label: 'Send Backward', run: () => a.objectOrder('backward'), enabled: () => !!a.objects.selected },
            { label: 'Selection Pane', run: () => a.panes.selectionPane() }] }] },
      ];
      case 'formulas': return [
        { label: 'Function Library', items: [
          { type: 'big', label: 'Insert Function', icon: 'fx', key: 'Shift+F3', run: () => D.insertFunction() },
          { type: 'big', label: 'AutoSum', icon: 'autosum', run: () => a.autoSum('SUM'), menu: ['SUM', 'AVERAGE', 'COUNT', 'MAX', 'MIN'].map((f) => ({ label: f, run: () => a.autoSum(f) })) },
          { type: 'big', label: 'Recently Used', icon: 'fx', menu: () => (a.recentFunctions.length ? a.recentFunctions : ['SUM', 'AVERAGE', 'IF', 'XLOOKUP', 'COUNTIF']).map((f) => ({ label: f, run: () => a.insertFunctionText(f) })) },
          ...[['Financial', 'Financial'], ['Logical', 'Logical'], ['Text', 'Text'], ['Date & Time', 'Date & Time'], ['Lookup & Reference', 'Lookup & Reference'], ['Math & Trig', 'Math & Trig']].map(([label, cat]) => ({ type: 'big', label, icon: 'fx', menu: () => a.functionMenu(cat) })),
          { type: 'big', label: 'More Functions', icon: 'fx', menu: () => ['Statistical', 'Engineering', 'Information', 'Database', 'Compatibility', 'Web'].filter((c) => a.functions.some((f) => f.cat === c)).map((c) => ({ label: c, sub: () => a.functionMenu(c) })) }] },
        { label: 'Defined Names', items: [
          { type: 'big', label: 'Name Manager', icon: 'names', key: 'Ctrl+F3', run: () => D.nameManager() },
          { type: 'col', items: [
            { label: 'Define Name', icon: 'defname', run: () => D.nameDialog() },
            { label: 'Use in Formula', menu: () => a.names.length ? a.names.map((n) => ({ label: n.name, run: () => a.insertText(n.name) })) : [{ label: 'No names defined', disabled: true }] },
            { label: 'Create from Selection', run: () => D.createFromSelection() }] }] },
        { label: 'Formula Auditing', items: [
          { type: 'col', items: [
            { label: 'Trace Precedents', icon: 'traceprec', run: () => a.trace('precedents') },
            { label: 'Trace Dependents', icon: 'tracedep', run: () => a.trace('dependents') },
            { label: 'Remove Arrows', icon: 'noarrows', run: () => a.clearArrows() }] },
          { type: 'col', items: [
            { label: 'Show Formulas', icon: 'showformulas', key: 'Ctrl+`', on: () => (a.grid.info.meta.view || {}).showFormulas, run: () => a.viewPatch({ showFormulas: !(a.grid.info.meta.view || {}).showFormulas }) },
            { label: 'Error Checking', icon: 'errorcheck', run: () => D.errorChecking() },
            { label: 'Evaluate Formula', icon: 'evaluate', run: () => D.evaluateFormula() }] },
          { type: 'big', label: 'Watch Window', icon: 'watch', run: () => a.panes.watch() }] },
        { label: 'Calculation', items: [
          { type: 'big', label: 'Calculation Options', icon: 'calcopts', menu: () => [['auto', 'Automatic'], ['autoNoTables', 'Automatic Except for Data Tables'], ['manual', 'Manual']].map(([m, l]) => ({ label: l, checked: a.state.calcMode === m, run: () => a.exec('calc', { action: 'settings', mode: m }) })) },
          { type: 'col', items: [
            { label: 'Calculate Now', icon: 'calcnow', key: 'F9', run: () => a.exec('calc', { action: 'full' }) },
            { label: 'Calculate Sheet', icon: 'calcnow', key: 'Shift+F9', run: () => a.exec('calc', { action: 'sheet', sheet: sid() }) }] }] },
      ];
      case 'data': return [
        ...(window.pywebview?.api?.studio ? [{ label: 'Desktop analysis', items: [
          { type: 'big', label: 'Data sources', icon: 'getdata', run: () => window.pywebview.api.studio('query') },
          { type: 'col', items: [
            { label: 'Data model', icon: 'table', run: () => window.pywebview.api.studio('model') },
            { label: 'Workbook audit', icon: 'traceprec', run: () => window.pywebview.api.studio('audit') },
            { label: '3D Maps', icon: 'chart', run: () => window.pywebview.api.studio('maps') }] }] }] : []),
        { label: 'Get & Transform Data', items: [
          { type: 'big', label: 'Get Data', icon: 'getdata', menu: [
            { label: 'From Text/CSV...', run: () => D2.getData('csv') }, { label: 'From JSON...', run: () => D2.getData('json') },
            { label: 'From Table/Range', run: () => D2.getData('range') }, { label: 'Enter Data...', run: () => D2.getData('paste') }, { label: 'Blank Query', run: () => D2.getData('blank') }] },
          { type: 'col', items: [
            { label: 'From Text/CSV', icon: 'getdata', run: () => D2.getData('csv') },
            { label: 'From Table/Range', icon: 'table', run: () => D2.getData('range') }] }] },
        { label: 'Queries & Connections', items: [
          { type: 'big', label: 'Refresh All', icon: 'refresh', run: () => a.exec('query', { action: 'refreshAll' }).then(() => a.objects.invalidateCharts()) },
          { type: 'col', items: [{ label: 'Queries & Connections', icon: 'queries', run: () => a.panes.queries() }] }] },
        { label: 'Sort & Filter', items: [
          { type: 'col', items: [{ label: 'Sort A to Z', icon: 'sortaz', size: 'icon', run: () => a.quickSort(false) }, { label: 'Sort Z to A', icon: 'sortza', size: 'icon', run: () => a.quickSort(true) }] },
          { type: 'big', label: 'Sort', icon: 'sortfilter', run: () => D.sortDialog() },
          { type: 'big', label: 'Filter', icon: 'filter', run: () => a.toggleFilter(), on: () => !!a.grid.filter },
          { type: 'col', items: [
            { label: 'Clear', icon: 'clearfilter', run: () => a.exec('filter', { sheet: sid(), action: 'clear' }), enabled: () => a.grid.filterActive() },
            { label: 'Reapply', icon: 'reapply', run: () => a.exec('filter', { sheet: sid(), action: 'reapply' }), enabled: () => !!a.grid.filter }] }] },
        { label: 'Data Tools', items: [
          { type: 'big', label: 'Text to Columns', icon: 'texttocols', run: () => D2.textToColumnsDialog() },
          { type: 'col', items: [
            { label: 'Flash Fill', icon: 'flashfill', key: 'Ctrl+E', run: () => a.flashFill() },
            { label: 'Remove Duplicates', icon: 'removedup', run: () => D2.removeDuplicatesDialog() },
            { label: 'Data Validation', icon: 'validation', run: () => D.validationDialog(), menu: [{ label: 'Data Validation...', run: () => D.validationDialog() }, { label: 'Circle Invalid Data', run: () => a.circleInvalid() }, { label: 'Clear Validation Circles', run: () => a.clearCircles() }] }] },
          { type: 'big', label: 'Consolidate', icon: 'consolidate', run: () => D2.consolidateDialog() }] },
        { label: 'Forecast', items: [
          { type: 'big', label: 'What-If Analysis', icon: 'whatif', menu: [{ label: 'Scenario Manager...', run: () => D2.scenarioManager() }, { label: 'Goal Seek...', run: () => D2.goalSeekDialog() }, { label: 'Data Table...', run: () => D2.dataTableDialog() }] },
          { type: 'big', label: 'Forecast Sheet', icon: 'forecast', run: () => D2.forecastDialog() }] },
        { label: 'Outline', items: [
          { type: 'big', label: 'Group', icon: 'group', run: () => a.group(1), menu: [{ label: 'Group...', run: () => a.group(1) }, { label: 'Auto Outline', run: () => toast('Use Subtotal to build an outline from grouped data.') }] },
          { type: 'big', label: 'Ungroup', icon: 'ungroup', run: () => a.group(-1), menu: [{ label: 'Ungroup...', run: () => a.group(-1) }, { label: 'Clear Outline', run: () => a.exec('group', { sheet: sid(), axis: 'rows', action: 'clear' }) }] },
          { type: 'big', label: 'Subtotal', icon: 'subtotal', run: () => D2.subtotalDialog() },
          { type: 'col', items: [{ label: 'Show Detail', run: () => a.detail(true) }, { label: 'Hide Detail', run: () => a.detail(false) }] }] },
        { label: 'Analyze', items: [
          { type: 'big', label: 'Data Analysis', icon: 'analysis', run: () => D2.dataAnalysisDialog() },
          { type: 'big', label: 'Solver', icon: 'solver', run: () => D2.solverDialog() }] },
      ];
      case 'review': return [
        { label: 'Proofing', items: [{ type: 'big', label: 'Workbook Statistics', icon: 'workbookstats', run: () => D.workbookStats() }] },
        { label: 'Accessibility', items: [{ type: 'big', label: 'Check Accessibility', icon: 'accessibility', run: () => a.panes.accessibility() }] },
        { label: 'Comments', items: [
          { type: 'big', label: 'New Comment', icon: 'newcomment', key: 'Ctrl+Shift+F2', run: () => a.panes.comments() },
          { type: 'col', items: [
            { label: 'Delete', icon: 'delete', run: () => a.deleteComment() },
            { label: 'Previous', run: () => a.nextComment(-1) },
            { label: 'Next', run: () => a.nextComment(1) }] },
          { type: 'big', label: 'Show Comments', icon: 'comment', run: () => a.panes.comments() }] },
        { label: 'Notes', items: [{ type: 'big', label: 'Notes', icon: 'note', menu: () => [
          { label: a.activeCell && a.activeCell.note ? 'Edit Note' : 'New Note', run: () => a.editNote(), key: 'Shift+F2' },
          { label: 'Delete Note', run: () => a.deleteNote(), disabled: !(a.activeCell && a.activeCell.note) },
          { label: 'Previous Note', run: () => a.nextNote(-1) }, { label: 'Next Note', run: () => a.nextNote(1) },
          { label: 'Show All Notes', checked: a.showAllNotes, run: () => a.toggleAllNotes() }] }] },
        { label: 'Protect', items: [
          { type: 'big', label: a.sheetProtected() ? 'Unprotect Sheet' : 'Protect Sheet', icon: 'protectsheet', run: () => (a.sheetProtected() ? D.unprotectSheet() : D.protectSheetDialog()) },
          { type: 'big', label: a.state.bookProtected ? 'Unprotect Workbook' : 'Protect Workbook', icon: 'protectbook', run: () => D.protectWorkbook() },
          { type: 'big', label: 'Allow Edit Ranges', icon: 'allowedit', run: () => D.allowEditRanges() }] },
        { label: 'Changes', items: [
          { type: 'big', label: 'Show Changes', icon: 'changes', run: () => a.panes.changes() },
          { type: 'big', label: 'Version History', icon: 'recover', run: () => a.panes.versions() }] },
      ];
      case 'view': return [
        { label: 'Workbook Views', items: [
          { type: 'big', label: 'Normal', icon: 'normalview', on: () => a.grid.viewMode === 'normal', run: () => a.viewPatch({ mode: 'normal' }) },
          { type: 'big', label: 'Page Break Preview', icon: 'breakview', on: () => a.grid.viewMode === 'pageBreak', run: () => a.viewPatch({ mode: 'pageBreak' }) },
          { type: 'big', label: 'Page Layout', icon: 'layoutview', on: () => a.grid.viewMode === 'pageLayout', run: () => a.viewPatch({ mode: 'pageLayout' }) }] },
        { label: 'Show', items: [
          { type: 'col', items: [
            { label: 'Gridlines', on: () => a.grid.showGrid, run: () => a.viewPatch({ gridlines: !a.grid.showGrid }) },
            { label: 'Formula Bar', on: () => !a.prefs.hideFormulaBar, run: () => a.toggleFormulaBar() },
            { label: 'Headings', on: () => a.grid.showHeadings, run: () => a.viewPatch({ headings: !a.grid.showHeadings }) }] }] },
        { label: 'Zoom', items: [
          { type: 'big', label: 'Zoom', icon: 'zoom', menu: () => [10, 25, 50, 75, 100, 125, 150, 200, 300, 400].map((z) => ({ label: z + '%', checked: Math.round(a.grid.zoom * 100) === z, run: () => a.setZoom(z) })) },
          { type: 'big', label: '100%', icon: 'zoom100', run: () => a.setZoom(100) },
          { type: 'big', label: 'Zoom to Selection', icon: 'zoomsel', run: () => a.zoomToSelection() }] },
        { label: 'Window', items: [
          { type: 'big', label: 'New Window', icon: 'newwin', run: () => window.open(location.href.split('#')[0], '_blank', 'noopener') },
          { type: 'big', label: 'Freeze Panes', icon: 'freeze', menu: () => [
            { label: (a.grid.frozenRows || a.grid.frozenCols) ? 'Unfreeze Panes' : 'Freeze Panes', run: () => a.freeze('selection') },
            { label: 'Freeze Top Row', run: () => a.freeze('row') }, { label: 'Freeze First Column', run: () => a.freeze('col') }] },
          { type: 'col', items: [{ label: 'Switch Sheets', menu: () => a.state.sheets.filter((s) => s.visibility === 0).map((s) => ({ label: s.name, checked: s.id === sid(), run: () => a.activateSheet(s.id) })) }] }] },
        { label: 'Macros', items: [{ type: 'big', label: 'Macros', icon: 'macros', run: () => D2.macrosDialog(), menu: () => [{ label: 'View Macros', run: () => D2.macrosDialog() }, a.state.recording ? { label: 'Stop Recording', run: () => a.stopRecording() } : { label: 'Record Macro...', run: () => D2.recordMacroDialog() }] }] },
      ];
      case 'draw': return [
        { label: 'Drawing Tools', items: [
          { type: 'big', label: 'Select', icon: 'select', on: () => !a.drawMode, run: () => a.setDraw(null) },
          { type: 'big', label: 'Pen', icon: 'pen', on: () => a.drawMode === 'pen', run: () => a.setDraw('pen'), menu: (anchor) => a.menus.palette(anchor, (c) => { a.penColor = c || '#000000'; a.setDraw('pen'); }, false) },
          { type: 'big', label: 'Highlighter', icon: 'highlighter', on: () => a.drawMode === 'highlighter', run: () => a.setDraw('highlighter'), menu: (anchor) => a.menus.palette(anchor, (c) => { a.hlColor = c || '#FFFF00'; a.setDraw('highlighter'); }, false) },
          { type: 'big', label: 'Eraser', icon: 'eraser', on: () => a.drawMode === 'eraser', run: () => a.setDraw('eraser') }] },
        { label: 'Thickness', items: [{ type: 'col', items: [1, 3, 6].map((w) => ({ label: w + ' pt', on: () => a.penWidth === w, run: () => { a.penWidth = w; if (a.drawMode) a.setDraw(a.drawMode); else this.update(); } })) }] },
      ];
      case 'automate': return [
        { label: 'Scripting Tools', items: [
          { type: 'big', label: 'New Script', icon: 'newscript', run: () => a.panes.codeEditor() },
          { type: 'big', label: 'All Scripts', icon: 'script', run: () => D2.macrosDialog() },
          { type: 'big', label: a.state.recording ? 'Stop Recording' : 'Record Actions', icon: a.state.recording ? 'stoprec' : 'record', run: () => (a.state.recording ? a.stopRecording() : D2.recordMacroDialog()) }] },
      ];
      case 'developer': return [
        { label: 'Code', items: [
          { type: 'big', label: 'Code Editor', icon: 'script', run: () => a.panes.codeEditor() },
          { type: 'big', label: 'Macros', icon: 'macros', run: () => D2.macrosDialog() },
          { type: 'col', items: [
            a.state.recording ? { label: 'Stop Recording', icon: 'stoprec', run: () => a.stopRecording() } : { label: 'Record Macro', icon: 'record', run: () => D2.recordMacroDialog() }] }] },
        { label: 'Controls', items: [
          { type: 'big', label: 'Insert', icon: 'button', menu: [{ label: 'Button', icon: 'button', run: () => D2.controlDialog('button') }, { label: 'Check Box', icon: 'checkbox', run: () => D2.controlDialog('checkbox') }, { label: 'Combo Box', icon: 'combo2', run: () => D2.controlDialog('combo') }] },
          { type: 'big', label: 'Properties', icon: 'properties', run: () => { const o = a.ctx.object; if (o && o.type === 'control') D2.assignMacro(o); else toast('Select a control first (Ctrl+click it).'); } }] },
      ];
      case 'help': return [
        { label: 'Help', items: [
          { type: 'big', label: 'Help', icon: 'help', key: 'F1', run: () => a.panes.help() },
          { type: 'big', label: 'Keyboard Shortcuts', icon: 'keyboard', run: () => a.panes.help() },
          { type: 'big', label: 'Script Commands', icon: 'script', run: () => a.panes.help('api') }] },
      ];
      case 'tableDesign': {
        const t = a.ctx.table;
        const patch = (p) => a.exec('table', { action: 'update', name: t.name, patch: p }).then(() => a.updateContext());
        return [
          { label: 'Properties', items: [{ type: 'node', node: () => {
            const nm = el('input', { class: 'rsel', value: t.name, title: 'Table Name', 'aria-label': 'Table Name', style: { width: '120px' } });
            nm.addEventListener('change', () => patch({ name: nm.value }));
            return el('div', { class: 'rcol', style: { gap: '4px' } }, el('span', { text: 'Table Name:' }), nm, this.control({ size: 'small', label: 'Resize Table', icon: 'resize', run: () => a.resizeTable(t) }));
          } }] },
          { label: 'Tools', items: [{ type: 'col', items: [
            { label: 'Summarize with PivotTable', icon: 'pivot', run: () => D2.pivotDialog(false) },
            { label: 'Remove Duplicates', icon: 'removedup', run: () => D2.removeDuplicatesDialog() },
            { label: 'Convert to Range', icon: 'convert', run: async () => { if (await D.confirmBox('Convert to Range', 'Do you want to convert the table to a normal range?')) await a.exec('table', { action: 'convert', name: t.name }); } }] },
            { type: 'big', label: 'Insert Slicer', icon: 'slicer', run: () => toast('Slicers filter PivotTables: summarize the table with a PivotTable, then insert a slicer.') }] },
          { label: 'Table Style Options', items: [
            { type: 'col', items: [{ label: 'Header Row', on: () => t.header !== false, run: () => toast('Tables always have a header row in this version.') }, { label: 'Total Row', on: () => t.totals, run: () => patch({ totals: !t.totals }) }, { label: 'Banded Rows', on: () => t.bandedRows, run: () => patch({ bandedRows: !t.bandedRows }) }] },
            { type: 'col', items: [{ label: 'First Column', on: () => t.firstCol, run: () => patch({ firstCol: !t.firstCol }) }, { label: 'Last Column', on: () => t.lastCol, run: () => patch({ lastCol: !t.lastCol }) }, { label: 'Banded Columns', on: () => t.bandedCols, run: () => patch({ bandedCols: !t.bandedCols }) }] }] },
          { label: 'Table Styles', items: [{ type: 'big', label: 'Quick Styles', icon: 'table', menu: (anchor) => { a.menus.grid(anchor, this.tableStyleTiles((s) => patch({ style: s })), 7); } }] },
        ];
      }
      case 'pivotAnalyze': {
        const pv = a.ctx.pivot;
        return [
          { label: 'PivotTable', items: [{ type: 'node', node: () => el('div', { class: 'rcol' }, el('span', { text: 'Name: ' + pv.name }), this.control({ size: 'small', label: 'Options', icon: 'properties', run: () => a.panes.pivotFields(pv.id) })) }] },
          { label: 'Filter', items: [{ type: 'col', items: [{ label: 'Insert Slicer', icon: 'slicer', run: () => D2.slicerDialog(false) }, { label: 'Insert Timeline', icon: 'timeline', run: () => D2.slicerDialog(true) }] }] },
          { label: 'Data', items: [
            { type: 'big', label: 'Refresh', icon: 'refresh', run: () => a.exec('pivot', { action: 'refresh', id: pv.id }).then(() => a.objects.invalidateCharts()), menu: [{ label: 'Refresh', run: () => a.exec('pivot', { action: 'refresh', id: pv.id }) }, { label: 'Refresh All', run: () => a.exec('pivot', { action: 'refreshAll' }) }] },
            { type: 'big', label: 'Change Data Source', icon: 'selectdata', run: async () => { const s = await D.promptBox('Change PivotTable Data Source', 'Table/Range', pv.source); if (s) await a.exec('pivot', { action: 'update', id: pv.id, patch: { source: s } }); } }] },
          { label: 'Actions', items: [{ type: 'big', label: 'Delete', icon: 'delete', run: async () => { if (await D.confirmBox('Delete PivotTable', `Delete ${pv.name}?`)) { await a.exec('pivot', { action: 'delete', id: pv.id }); await a.loadPivots(); a.updateContext(); } } }] },
          { label: 'Calculations', items: [{ type: 'big', label: 'Fields, Items & Sets', icon: 'fx', run: () => a.panes.calcField(pv, (patch) => a.exec('pivot', { action: 'update', id: pv.id, patch })) }] },
          { label: 'Tools', items: [{ type: 'big', label: 'PivotChart', icon: 'chartsheet', run: () => a.pivotChart() }] },
          { label: 'Show', items: [{ type: 'big', label: 'Field List', icon: 'queries', run: () => a.panes.pivotFields(pv.id) }] },
        ];
      }
      case 'pivotDesign': {
        const pv = a.ctx.pivot;
        const patch = (p) => a.exec('pivot', { action: 'update', id: pv.id, patch: p }).then(() => a.loadPivots()).then(() => a.updateContext());
        return [{ label: 'Layout', items: [
          { type: 'big', label: 'Subtotals', icon: 'subtotal', menu: [{ label: 'Do Not Show Subtotals', run: () => patch({ subtotals: false }) }, { label: 'Show All Subtotals', run: () => patch({ subtotals: true }) }] },
          { type: 'big', label: 'Grand Totals', icon: 'autosum', menu: [{ label: 'Off for Rows and Columns', run: () => patch({ grandRows: false, grandCols: false }) }, { label: 'On for Rows and Columns', run: () => patch({ grandRows: true, grandCols: true }) }, { label: 'On for Rows Only', run: () => patch({ grandRows: false, grandCols: true }) }, { label: 'On for Columns Only', run: () => patch({ grandRows: true, grandCols: false }) }] },
          { type: 'big', label: 'Report Layout', icon: 'layout', menu: [{ label: 'Show in Compact Form', run: () => patch({ layout: 'compact' }) }, { label: 'Show in Tabular Form', run: () => patch({ layout: 'tabular' }) }] }] }];
      }
      case 'chartDesign': {
        const o = a.ctx.object;
        const upd = (p) => a.objects.update(o.id, p);
        return [
          { label: 'Chart Layouts', items: [{ type: 'big', label: 'Add Chart Element', icon: 'addelement', menu: [
            { label: 'Chart Title', sub: [{ label: 'None', run: () => upd({ showTitle: false }) }, { label: 'Above Chart', run: () => upd({ showTitle: true }) }] },
            { label: 'Axis Titles', sub: [{ label: 'Primary Horizontal...', run: async () => { const t = await D.promptBox('Axis Title', 'Horizontal axis title', o.xTitle || ''); if (t !== null) upd({ xTitle: t || null }); } }, { label: 'Primary Vertical...', run: async () => { const t = await D.promptBox('Axis Title', 'Vertical axis title', o.yTitle || ''); if (t !== null) upd({ yTitle: t || null }); } }] },
            { label: 'Data Labels', sub: [{ label: 'None', run: () => upd({ dataLabels: false }) }, { label: 'Show', run: () => upd({ dataLabels: true }) }] },
            { label: 'Gridlines', sub: [{ label: 'Primary Major', checked: o.gridlines !== false, run: () => upd({ gridlines: o.gridlines === false }) }] },
            { label: 'Legend', sub: ['none', 'right', 'top', 'left', 'bottom'].map((p) => ({ label: p[0].toUpperCase() + p.slice(1), checked: (o.legend || 'bottom') === p, run: () => upd({ legend: p }) })) },
            { label: 'Trendline', sub: [{ label: 'None', run: () => upd({ trendline: false }) }, { label: 'Linear', run: () => upd({ trendline: true }) }] }] },
            { type: 'big', label: 'Change Colors', icon: 'colors', menu: Object.keys(PALETTES).map((p) => ({ label: p, run: () => upd({ palette: p }) })) }] },
          { label: 'Data', items: [
            { type: 'big', label: 'Switch Row/Column', icon: 'switchrc', run: () => upd({ by: o.by === 'rows' ? 'cols' : 'rows' }) },
            { type: 'big', label: 'Select Data', icon: 'selectdata', run: () => D2.selectChartData(o) }] },
          { label: 'Type', items: [{ type: 'big', label: 'Change Chart Type', icon: 'column', run: () => D2.chartTypeChange(o) }] },
          { label: 'Location', items: [{ type: 'big', label: 'Move Chart', icon: 'movechart', run: () => D2.moveChart(o) }] },
          { label: 'Accessibility', items: [{ type: 'big', label: 'Alt Text', icon: 'accessibility', run: () => D2.altTextDialog(o) }, { type: 'big', label: 'Format Pane', icon: 'properties', run: () => a.panes.chartFormat(o.id) }] },
        ];
      }
      case 'shapeFormat': {
        const o = a.ctx.object;
        const upd = (p) => a.objects.update(o.id, p);
        return [
          { label: 'Shape Styles', items: [
            { type: 'big', label: 'Fill', icon: 'fill', menu: (anchor) => a.menus.palette(anchor, (c) => upd({ fill: c || 'transparent' }), true, 'No Fill') },
            { type: 'big', label: 'Outline', icon: 'borders', menu: (anchor) => a.menus.palette(anchor, (c) => upd({ stroke: c || 'transparent' }), true, 'No Outline') },
            { type: 'big', label: 'Text Color', icon: 'fontcolor', menu: (anchor) => a.menus.palette(anchor, (c) => upd({ color: c || '#000000' }), false) },
            { type: 'big', label: 'Format Pane', icon: 'properties', run: () => a.panes.shapeFormat(o.id) }] },
          { label: 'Accessibility', items: [{ type: 'big', label: 'Alt Text', icon: 'accessibility', run: () => D2.altTextDialog(o) }] },
          { label: 'Arrange', items: [{ type: 'col', items: [
            { label: 'Bring to Front', run: () => a.objectOrder('front') }, { label: 'Send to Back', run: () => a.objectOrder('back') }, { label: 'Selection Pane', run: () => a.panes.selectionPane() }] },
            ...(o.type === 'control' ? [{ type: 'big', label: 'Assign Macro', icon: 'macros', run: () => D2.assignMacro(o) }] : [])] },
        ];
      }
      default: return [];
    }
  }

  chartFam(label, iconName, types) {
    return {
      label, icon: iconName, title: 'Insert ' + label + ' Chart',
      menu: (anchor) => { this.app.menus.grid(anchor, types.map((t) => ({ label: CHART_TYPES.find((x) => x.id === t).name, node: chartThumb(t), run: () => D2.insertChart(t) })).concat([{ label: 'More Charts...', icon: 'chartsheet', run: () => D2.insertChartDialog() }]), 3); },
    };
  }

  tableStyleTiles(run) {
    const tiles = [];
    for (const kind of ['Light', 'Medium', 'Dark']) {
      tiles.push({ header: kind });
      const n = kind === 'Medium' ? 28 : kind === 'Light' ? 21 : 11;
      for (let i = 1; i <= n; i++) { const name = `TableStyle${kind}${i}`; tiles.push(tableStyleTile(name, () => run(name))); }
    }
    return tiles;
  }

  cellStyleTiles() {
    return CELL_STYLES.map((s) => {
      if (s.header) return s;
      const [name, patch] = s;
      const st = { background: patch.fill || '#fff', color: patch.color || '#000', fontWeight: patch.b ? '700' : '400', fontStyle: patch.i ? 'italic' : 'normal', fontSize: '11px' };
      return { label: name, style: st, run: () => this.app.format({ fill: null, color: null, b: 0, i: 0, bl: null, br: null, bt: null, bb: null, ...patch }) };
    });
  }
}

function shapeThumb(kind) {
  const svg = document.createElementNS('http://www.w3.org/2000/svg', 'svg');
  svg.setAttribute('viewBox', '-2 -2 44 34');
  const p = document.createElementNS('http://www.w3.org/2000/svg', 'path');
  p.setAttribute('d', SHAPES[kind].path(40, 30));
  p.setAttribute('fill', SHAPES[kind].line ? 'none' : '#4472C4');
  p.setAttribute('stroke', '#2F5597');
  p.setAttribute('stroke-width', '1.5');
  svg.append(p);
  return svg;
}

