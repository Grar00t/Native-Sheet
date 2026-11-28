// Dialog framework and the dialogs for cell formatting, editing, formulas,
// review and page setup.

import { api } from './api.js';
import { el, a1, rectA1, colName, parseRange, splitSheet, THEME_COLORS, STANDARD_COLORS, shade, toast } from './util.js';

let app;
export function initDialogs(a) { app = a; }

// ------------------------------------------------------------- framework

const open = [];

export function dialog({ title, body, buttons = [], width, onClose, modal = true, help }) {
  const layer = document.getElementById('layer');
  const back = modal ? el('div', { class: 'modal-back' }) : null;
  const box = el('div', { class: 'dialog', role: 'dialog', 'aria-modal': modal ? 'true' : 'false', 'aria-label': title, tabindex: '-1' });
  if (width) box.style.width = width + 'px';
  const close = () => {
    box.remove();
    if (back) back.remove();
    const i = open.indexOf(api_);
    if (i >= 0) open.splice(i, 1);
    if (onClose) onClose();
    if (!open.length) app.focusGrid();
  };
  const head = el('div', { class: 'dh' }, el('h2', { text: title }), help ? el('button', { title: 'Help', text: '?', onclick: help }) : null, el('button', { title: 'Close', 'aria-label': 'Close', text: '✕', onclick: close }));
  const err = el('div', { class: 'err', role: 'alert' });
  const foot = el('div', { class: 'df' });
  const api_ = { el: box, close, error: (m) => { err.textContent = m || ''; }, foot };
  for (const b of buttons) {
    const btn = el('button', { class: 'btn' + (b.primary ? ' primary' : '') + (b.left ? ' left' : ''), text: b.label });
    btn.addEventListener('click', async () => {
      if (!b.onClick) { close(); return; }
      btn.disabled = true;
      try {
        const keep = await b.onClick(api_);
        if (keep !== true) close();
      } catch (e) {
        api_.error(e.message);
      } finally { btn.disabled = false; }
    });
    if (b.id) btn.id = b.id;
    foot.append(btn);
  }
  box.append(head, el('div', { class: 'db' }, body, err), buttons.length ? foot : null);
  if (back) layer.append(back);
  layer.append(box);
  // Centre, then allow dragging by the title.
  requestAnimationFrame(() => {
    const r = box.getBoundingClientRect();
    box.style.left = Math.max(8, (innerWidth - r.width) / 2) + 'px';
    box.style.top = Math.max(8, (innerHeight - r.height) / 3) + 'px';
    const first = box.querySelector('.db input:not([type=hidden]):not([disabled]), .db select, .db textarea, .db button') || box.querySelector('.df .btn.primary') || box;
    first.focus();
  });
  head.addEventListener('mousedown', (e) => {
    if (e.target.tagName === 'BUTTON') return;
    const r = box.getBoundingClientRect();
    const dx = e.clientX - r.left, dy = e.clientY - r.top;
    const move = (ev) => { box.style.left = ev.clientX - dx + 'px'; box.style.top = Math.max(0, ev.clientY - dy) + 'px'; };
    const up = () => { removeEventListener('mousemove', move); removeEventListener('mouseup', up); };
    addEventListener('mousemove', move);
    addEventListener('mouseup', up);
  });
  box.addEventListener('keydown', (e) => {
    e.stopPropagation();
    if (e.key === 'Escape') { e.preventDefault(); close(); }
    if (e.key === 'Tab' && modal) {
      // Keep focus inside a modal dialog: wrap at either end.
      const items = [...box.querySelectorAll('input, select, textarea, button, [tabindex="0"]')].filter((n) => !n.disabled && n.offsetParent !== null);
      if (!items.length) { e.preventDefault(); return; }
      const first = items[0], last = items[items.length - 1];
      if (e.shiftKey && (document.activeElement === first || document.activeElement === box)) { e.preventDefault(); last.focus(); }
      else if (!e.shiftKey && document.activeElement === last) { e.preventDefault(); first.focus(); }
    }
    if (e.key === 'Enter' && e.target.tagName !== 'TEXTAREA' && e.target.tagName !== 'BUTTON' && !e.target.classList.contains('noenter')) {
      const primary = foot.querySelector('.btn.primary');
      if (primary) { e.preventDefault(); primary.click(); }
    }
  });
  open.push(api_);
  return api_;
}

export function anyDialogOpen() { return open.length > 0; }

export function confirmBox(title, message, okLabel = 'OK', cancelLabel = 'Cancel') {
  return new Promise((resolve) => {
    let result = false;
    dialog({
      title, body: el('p', { text: message, style: { maxWidth: '460px', whiteSpace: 'pre-wrap' } }),
      buttons: [{ label: okLabel, primary: true, onClick: () => { result = true; } }, { label: cancelLabel }],
      onClose: () => resolve(result),
    });
  });
}

export function messageBox(title, message) {
  return new Promise((resolve) => dialog({ title, body: el('p', { text: message, style: { maxWidth: '480px', whiteSpace: 'pre-wrap' } }), buttons: [{ label: 'OK', primary: true }], onClose: resolve }));
}

export function promptBox(title, label, value = '', opts = {}) {
  return new Promise((resolve) => {
    let result = null;
    const input = el('input', { class: 'field', value, type: opts.password ? 'password' : 'text' });
    dialog({
      title, body: el('div', { class: 'form one' }, el('label', { text: label }), input, opts.hint ? el('div', { class: 'hint', text: opts.hint }) : null),
      buttons: [{ label: 'OK', primary: true, onClick: () => { result = input.value; } }, { label: 'Cancel' }],
      onClose: () => resolve(result),
    });
  });
}

// ---- form helpers ----

export function row(label, control, hint) {
  return [el('label', { text: label }), hint ? el('div', {}, control, el('div', { class: 'hint', text: hint })) : control];
}
export function input(value = '', attrs = {}) { return el('input', { class: 'field', value: value ?? '', ...attrs }); }
export function number(value, attrs = {}) { return el('input', { class: 'field', type: 'number', value: value ?? '', ...attrs }); }
export function check(label, checked, attrs = {}) {
  const box = el('input', { type: 'checkbox', ...attrs });
  box.checked = !!checked;
  const l = el('label', { class: 'chk' }, box, el('span', { text: label }));
  l.input = box;
  return l;
}
export function select(options, value, attrs = {}) {
  const s = el('select', { class: 'field', ...attrs }, ...options.map((o) => {
    const [v, t] = Array.isArray(o) ? o : [o, o];
    return el('option', { value: v, text: t });
  }));
  if (value !== undefined) s.value = value;
  return s;
}
export function radio(name, options, value) {
  const wrap = el('div', { style: { display: 'flex', flexDirection: 'column', gap: '4px' } });
  for (const [v, t] of options) {
    const r = el('input', { type: 'radio', name, value: v });
    r.checked = v === value;
    wrap.append(el('label', { class: 'chk' }, r, el('span', { text: t })));
  }
  wrap.value = () => (wrap.querySelector('input:checked') || {}).value;
  return wrap;
}

// A reference box prefilled from the selection, with a button that takes
// the current selection.
export function refInput(value, withSheet = true) {
  const inp = el('input', { class: 'field ref', value: value ?? '', spellcheck: 'false' });
  const btn = el('button', { class: 'btn small', type: 'button', title: 'Use the current selection', text: 'Selection' });
  btn.addEventListener('click', () => { inp.value = app.selectionRef(withSheet); inp.focus(); });
  const wrap = el('div', { style: { display: 'flex', gap: '4px' } }, inp, btn);
  wrap.input = inp;
  Object.defineProperty(wrap, 'value', { get: () => inp.value.trim(), set: (v) => { inp.value = v; } });
  return wrap;
}

export function tabs(list) {
  const bar = el('div', { class: 'dtabs', role: 'tablist' });
  const body = el('div');
  const show = (i) => {
    [...bar.children].forEach((b, k) => { b.classList.toggle('on', k === i); b.setAttribute('aria-selected', k === i); });
    body.replaceChildren(list[i].body);
  };
  list.forEach((t, i) => bar.append(el('button', { type: 'button', role: 'tab', text: t.label, onclick: () => show(i) })));
  show(0);
  const w = el('div', {}, bar, body);
  w.show = show;
  return w;
}

export function colorPicker(value, onPick, allowNone = true) {
  const wrap = el('div', { class: 'palette' });
  wrap.append(el('div', { class: 'lbl', text: 'Theme Colors' }));
  for (const amt of [0, 0.8, 0.6, 0.4, -0.25, -0.5]) {
    const r = el('div', { class: 'row' });
    for (const c of THEME_COLORS) {
      const col = amt === 0 ? c : shade(c, c === '#FFFFFF' && amt > 0 ? -amt / 4 : c === '#000000' && amt < 0 ? -amt : amt);
      r.append(el('div', { class: 'sw', style: { background: col }, title: col, onclick: () => onPick(col) }));
    }
    wrap.append(r);
  }
  wrap.append(el('div', { class: 'lbl', text: 'Standard Colors' }));
  const std = el('div', { class: 'row' });
  for (const c of STANDARD_COLORS) std.append(el('div', { class: 'sw', style: { background: c }, title: c, onclick: () => onPick(c) }));
  wrap.append(std);
  const custom = el('input', { type: 'color', value: value && value.startsWith('#') ? value.slice(0, 7) : '#000000', style: { width: '40px', height: '22px', border: '0', padding: '0' } });
  custom.addEventListener('change', () => onPick(custom.value.toUpperCase()));
  wrap.append(el('div', { class: 'lbl', text: 'More Colors' }), el('div', { style: { display: 'flex', gap: '8px', alignItems: 'center' } }, custom, allowNone ? el('button', { class: 'btn small', text: 'No Color', onclick: () => onPick(null) }) : null));
  return wrap;
}

// ------------------------------------------------------- number formats

export const NUMBER_CATEGORIES = ['General', 'Number', 'Currency', 'Accounting', 'Date', 'Time', 'Percentage', 'Fraction', 'Scientific', 'Text', 'Special', 'Custom'];
const DATE_FORMATS = ['m/d/yyyy', 'dddd, mmmm d, yyyy', 'yyyy-mm-dd', 'd-mmm', 'd-mmm-yy', 'dd-mmm-yy', 'mmm-yy', 'mmmm-yy', 'mmmm d, yyyy', 'm/d/yy h:mm AM/PM', 'm/d/yy h:mm', 'mmmmm', 'mmmmm-yy', 'd-mmm-yyyy'];
const TIME_FORMATS = ['h:mm:ss AM/PM', 'h:mm AM/PM', 'h:mm', 'h:mm:ss', '[h]:mm:ss', 'mm:ss.0', 'm/d/yy h:mm'];
const SPECIAL_FORMATS = [['00000', 'Zip Code'], ['00000-0000', 'Zip Code + 4'], ['[<=9999999]###-####;(###) ###-####', 'Phone Number'], ['000-00-0000', 'Social Security Number']];
const CUSTOM_FORMATS = ['General', '0', '0.00', '#,##0', '#,##0.00', '#,##0;-#,##0', '#,##0;[Red]-#,##0', '#,##0.00;[Red]-#,##0.00', '$#,##0;($#,##0)', '$#,##0.00;[Red]($#,##0.00)', '0%', '0.00%', '0.00E+00', '##0.0E+0', '# ?/?', '# ??/??', 'm/d/yyyy', 'd-mmm-yy', 'mmm-yy', 'h:mm AM/PM', 'h:mm:ss', '[h]:mm:ss', 'mm:ss', '@', '_($* #,##0_);_($* (#,##0);_($* "-"_);_(@_)', '_($* #,##0.00_);_($* (#,##0.00);_($* "-"??_);_(@_)'];

export function buildFormat(cat, o) {
  const dec = o.decimals > 0 ? '.' + '0'.repeat(o.decimals) : '';
  const sym = o.symbol || '$';
  switch (cat) {
    case 'General': return 'General';
    case 'Number': {
      const base = (o.thousands ? '#,##0' : '0') + dec;
      return o.negative === 1 ? `${base};[Red]${base}` : o.negative === 2 ? `${base}_);(${base})` : o.negative === 3 ? `${base}_);[Red](${base})` : base;
    }
    case 'Currency': {
      const base = `${sym}#,##0${dec}`;
      return o.negative === 1 ? `${base};[Red]${base}` : o.negative === 2 ? `${base}_);(${base})` : o.negative === 3 ? `${base}_);[Red](${base})` : base;
    }
    case 'Accounting': return `_(${sym}* #,##0${dec}_);_(${sym}* (#,##0${dec});_(${sym}* "-"${o.decimals ? '?'.repeat(o.decimals) : ''}_);_(@_)`;
    case 'Percentage': return '0' + dec + '%';
    case 'Scientific': return '0' + (dec || '.00').slice(0, Math.max(1, o.decimals + 1)) + 'E+00';
    case 'Fraction': return o.fraction || '# ?/?';
    case 'Text': return '@';
    default: return o.code || 'General';
  }
}

function guessCategory(code) {
  if (!code || code === 'General') return 'General';
  if (code === '@') return 'Text';
  if (/%/.test(code)) return 'Percentage';
  if (/E[+-]/i.test(code)) return 'Scientific';
  if (/\?\/\?/.test(code)) return 'Fraction';
  if (/_\(.*\*/.test(code)) return 'Accounting';
  if (/[$€£¥]/.test(code)) return 'Currency';
  if (/h|s/.test(code.replace(/"[^"]*"/g, '')) && !/[dy]/.test(code)) return 'Time';
  if (/[dmy]/.test(code.replace(/"[^"]*"/g, ''))) return 'Date';
  if (/^[#0,.]+(;.*)?$/.test(code) || /^#,##0/.test(code)) return 'Number';
  return 'Custom';
}

// ------------------------------------------------------------ Format Cells

export async function formatCells(tab = 0) {
  const info = app.activeCell;
  const st = info ? info.style : {};
  const patch = {};
  let border = null;
  const preview = el('div', { class: 'preview-box' });
  const sample = () => {
    preview.textContent = info && info.display ? info.display : 'AaBbCcYyZz';
    preview.style.fontWeight = (patch.b ?? st.b) ? '700' : '400';
    preview.style.fontStyle = (patch.i ?? st.i) ? 'italic' : 'normal';
    preview.style.fontFamily = patch.font || st.font || 'Calibri';
    preview.style.fontSize = Math.min(28, (patch.size || st.size || 11) * 1.33) + 'px';
    preview.style.color = patch.color !== undefined ? patch.color || '#000' : st.color || '#000';
    preview.style.background = patch.fill !== undefined ? patch.fill || '#fff' : st.fill || '#fff';
    preview.style.textDecoration = ((patch.u ?? st.u) ? 'underline ' : '') + ((patch.s ?? st.s) ? 'line-through' : '');
  };

  // Number
  const cat = select(NUMBER_CATEGORIES, guessCategory(st.fmt));
  const decimals = number(2, { min: 0, max: 30 });
  const thousands = check('Use 1000 Separator (,)', /#,##/.test(st.fmt || ''));
  const symbol = select(['$', '€', '£', '¥', 'None'], '$');
  const negative = select([['0', '-1234.10'], ['1', '1234.10 (red)'], ['2', '(1234.10)'], ['3', '(1234.10) (red)']], '0');
  const typeList = el('select', { class: 'field', size: 8 });
  const code = input(st.fmt || 'General', { class: 'field ref' });
  const numPreview = el('div', { class: 'preview-box' });
  const numOpts = el('div', { class: 'form' });
  const refreshPreview = async () => {
    try {
      const v = info && info.type === 'number' ? info.value : info && info.type === 'text' ? info.display : 1234.1;
      const res = await api('formatValue', { value: v, fmt: code.value });
      numPreview.textContent = res.text;
      numPreview.style.color = res.color || '#000';
    } catch (e) { numPreview.textContent = ''; }
  };
  const updateCode = () => {
    const c = cat.value;
    if (['Date', 'Time', 'Special', 'Custom'].includes(c)) {
      if (typeList.value) code.value = typeList.value;
    } else {
      code.value = buildFormat(c, { decimals: +decimals.value || 0, thousands: thousands.input.checked, symbol: symbol.value === 'None' ? '' : symbol.value, negative: +negative.value, fraction: typeList.value });
    }
    patch.fmt = code.value;
    refreshPreview();
  };
  const layoutNum = () => {
    const c = cat.value;
    numOpts.replaceChildren();
    if (['Number', 'Currency', 'Accounting', 'Percentage', 'Scientific'].includes(c)) numOpts.append(...row('Decimal places', decimals));
    if (c === 'Number') numOpts.append(el('span'), thousands);
    if (c === 'Currency' || c === 'Accounting') numOpts.append(...row('Symbol', symbol));
    if (c === 'Number' || c === 'Currency') numOpts.append(...row('Negative numbers', negative));
    const lists = { Date: DATE_FORMATS, Time: TIME_FORMATS, Special: SPECIAL_FORMATS, Custom: CUSTOM_FORMATS, Fraction: [['# ?/?', 'Up to one digit (1/4)'], ['# ??/??', 'Up to two digits (21/25)'], ['# ???/???', 'Up to three digits'], ['# ?/2', 'As halves'], ['# ?/4', 'As quarters'], ['# ?/8', 'As eighths'], ['# ??/16', 'As sixteenths'], ['# ?/10', 'As tenths'], ['# ??/100', 'As hundredths']] };
    if (lists[c]) {
      typeList.replaceChildren(...lists[c].map((o) => { const [v, t] = Array.isArray(o) ? o : [o, o]; return el('option', { value: v, text: t }); }));
      typeList.value = lists[c].some((o) => (Array.isArray(o) ? o[0] : o) === st.fmt) ? st.fmt : (Array.isArray(lists[c][0]) ? lists[c][0][0] : lists[c][0]);
      numOpts.append(el('label', { text: 'Type' }), typeList);
    }
    if (c === 'Custom') numOpts.append(...row('Format code', code));
    numOpts.append(...row('Sample', numPreview));
    updateCode();
  };
  for (const x of [cat, decimals, symbol, negative, typeList]) x.addEventListener('change', () => (x === cat ? layoutNum() : updateCode()));
  thousands.input.addEventListener('change', updateCode);
  code.addEventListener('input', () => { patch.fmt = code.value; refreshPreview(); });
  const numBody = el('div', { style: { display: 'grid', gridTemplateColumns: '150px 1fr', gap: '12px', minHeight: '260px' } }, el('select', { class: 'field', size: 12, style: { height: 'auto' } }), numOpts);
  numBody.replaceChild(cat, numBody.firstChild);
  cat.size = 12;
  cat.style.height = 'auto';
  layoutNum();
  delete patch.fmt;

  // Alignment
  const ha = select([['general', 'General'], ['left', 'Left (Indent)'], ['center', 'Center'], ['right', 'Right (Indent)'], ['fill', 'Fill'], ['justify', 'Justify'], ['centerContinuous', 'Center Across Selection'], ['distributed', 'Distributed (Indent)']], st.ha || 'general');
  const va = select([['top', 'Top'], ['center', 'Center'], ['bottom', 'Bottom'], ['justify', 'Justify'], ['distributed', 'Distributed']], st.vat || 'bottom');
  const indent = number(st.indent || 0, { min: 0, max: 15 });
  const rot = number(st.rot === 255 ? 0 : st.rot || 0, { min: -90, max: 90 });
  const vertical = check('Vertical text', st.rot === 255);
  const wrap = check('Wrap text', st.wrap);
  const shrink = check('Shrink to fit', st.shrink);
  const merge = check('Merge cells', !!(info && info.merge));
  ha.addEventListener('change', () => { patch.ha = ha.value; });
  va.addEventListener('change', () => { patch.vat = va.value; });
  indent.addEventListener('change', () => { patch.indent = +indent.value; });
  rot.addEventListener('change', () => { patch.rot = +rot.value; });
  vertical.input.addEventListener('change', () => { patch.rot = vertical.input.checked ? 255 : +rot.value; });
  wrap.input.addEventListener('change', () => { patch.wrap = wrap.input.checked ? 1 : 0; });
  shrink.input.addEventListener('change', () => { patch.shrink = shrink.input.checked ? 1 : 0; });
  const alignBody = el('div', { class: 'form' }, ...row('Horizontal', ha), ...row('Vertical', va), ...row('Indent', indent), ...row('Orientation (degrees)', rot), el('span'), vertical, el('h3', { class: 'full', text: 'Text control' }), el('span'), wrap, el('span'), shrink, el('span'), merge);

  // Font
  const fonts = ['Calibri', 'Arial', 'Segoe UI', 'Times New Roman', 'Georgia', 'Verdana', 'Tahoma', 'Courier New', 'Consolas', 'Cambria', 'Garamond', 'Trebuchet MS', 'Helvetica'];
  const font = select(fonts.includes(st.font) ? fonts : [st.font || 'Calibri', ...fonts], st.font || 'Calibri');
  const fstyle = select([['0', 'Regular'], ['1', 'Italic'], ['2', 'Bold'], ['3', 'Bold Italic']], String((st.b ? 2 : 0) + (st.i ? 1 : 0)));
  const fsize = select([8, 9, 10, 11, 12, 14, 16, 18, 20, 22, 24, 26, 28, 36, 48, 72].map(String), String(st.size || 11));
  const underline = select([['0', 'None'], ['1', 'Single'], ['2', 'Double']], String(st.u || 0));
  const strike = check('Strikethrough', st.s);
  const superscript = check('Superscript', st.va === 1);
  const subscript = check('Subscript', st.va === 2);
  let fontColor = st.color || null;
  const colorBtn = el('button', { class: 'btn small', type: 'button', text: 'Color', style: { borderBottom: `4px solid ${fontColor || '#000'}` } });
  colorBtn.addEventListener('click', () => app.menus.palette(colorBtn, (c) => { fontColor = c; patch.color = c; colorBtn.style.borderBottomColor = c || '#000'; sample(); }));
  font.addEventListener('change', () => { patch.font = font.value; sample(); });
  fstyle.addEventListener('change', () => { patch.b = +fstyle.value >= 2 ? 1 : 0; patch.i = +fstyle.value % 2; sample(); });
  fsize.addEventListener('change', () => { patch.size = +fsize.value; sample(); });
  underline.addEventListener('change', () => { patch.u = +underline.value; sample(); });
  strike.input.addEventListener('change', () => { patch.s = strike.input.checked ? 1 : 0; sample(); });
  superscript.input.addEventListener('change', () => { if (superscript.input.checked) subscript.input.checked = false; patch.va = superscript.input.checked ? 1 : 0; });
  subscript.input.addEventListener('change', () => { if (subscript.input.checked) superscript.input.checked = false; patch.va = subscript.input.checked ? 2 : 0; });
  const fontBody = el('div', { class: 'form' }, ...row('Font', font), ...row('Font style', fstyle), ...row('Size', fsize), ...row('Underline', underline), ...row('Color', colorBtn), el('span'), strike, el('span'), superscript, el('span'), subscript, el('label', { text: 'Preview' }), preview);

  // Border
  let lineStyle = 'thin', lineColor = '#000000';
  const styles = ['thin', 'medium', 'thick', 'dashed', 'dotted', 'double', 'hair', 'mediumDashed', 'dashDot'];
  const styleSel = select(styles, 'thin');
  styleSel.addEventListener('change', () => { lineStyle = styleSel.value; });
  const bColor = el('button', { class: 'btn small', type: 'button', text: 'Line color', style: { borderBottom: '4px solid #000' } });
  bColor.addEventListener('click', () => app.menus.palette(bColor, (c) => { lineColor = c || '#000000'; bColor.style.borderBottomColor = lineColor; }, false));
  const presetBtn = (label, preset) => el('button', { class: 'btn small', type: 'button', text: label, onclick: () => { border = { preset, style: lineStyle, color: lineColor }; bnote.textContent = 'Will apply: ' + label; } });
  const bnote = el('div', { class: 'hint' });
  const borderBody = el('div', { class: 'form' },
    ...row('Line style', styleSel), ...row('Color', bColor),
    el('label', { text: 'Presets' }), el('div', { style: { display: 'flex', gap: '4px', flexWrap: 'wrap' } }, presetBtn('None', 'none'), presetBtn('Outline', 'outside'), presetBtn('Inside', 'inside'), presetBtn('All', 'all')),
    el('label', { text: 'Border' }), el('div', { style: { display: 'flex', gap: '4px', flexWrap: 'wrap' } }, presetBtn('Top', 'top'), presetBtn('Bottom', 'bottom'), presetBtn('Left', 'left'), presetBtn('Right', 'right'), presetBtn('Diagonal up', 'diagUp'), presetBtn('Diagonal down', 'diagDown')),
    el('span'), bnote);

  // Fill
  const fillPal = colorPicker(st.fill, (c) => { patch.fill = c; sample(); fillNote.textContent = c ? 'Fill: ' + c : 'No fill'; });
  const fillNote = el('div', { class: 'hint' });
  const fillBody = el('div', {}, fillPal, fillNote);

  // Protection
  const locked = check('Locked', st.locked !== 0);
  const hidden = check('Hidden', !!st.hidden);
  locked.input.addEventListener('change', () => { patch.locked = locked.input.checked ? 1 : 0; });
  hidden.input.addEventListener('change', () => { patch.hidden = hidden.input.checked ? 1 : 0; });
  const protBody = el('div', { class: 'form one' }, locked, hidden, el('p', { class: 'hint', text: 'Locking cells or hiding formulas has no effect until you protect the worksheet (Review tab, Protect Sheet).' }));

  const t = tabs([{ label: 'Number', body: numBody }, { label: 'Alignment', body: alignBody }, { label: 'Font', body: fontBody }, { label: 'Border', body: borderBody }, { label: 'Fill', body: fillBody }, { label: 'Protection', body: protBody }]);
  t.show(tab);
  sample();
  dialog({
    title: 'Format Cells', body: t, width: 620,
    buttons: [{
      label: 'OK', primary: true, onClick: async () => {
        const ranges = app.selRanges();
        if (Object.keys(patch).length) await app.exec('format', { sheet: app.grid.sheetId, ranges, patch });
        if (border) await app.exec('format', { sheet: app.grid.sheetId, ranges, border });
        if (merge.input.checked !== !!(info && info.merge)) await app.exec('merge', { sheet: app.grid.sheetId, ranges, mode: merge.input.checked ? 'merge' : 'unmerge' });
      },
    }, { label: 'Cancel' }],
  });
}

// --------------------------------------------------- insert/delete cells

export function insertCells(del) {
  const opts = del ? [['up', 'Shift cells up'], ['left', 'Shift cells left'], ['rows', 'Entire row'], ['cols', 'Entire column']] : [['down', 'Shift cells down'], ['right', 'Shift cells right'], ['rows', 'Entire row'], ['cols', 'Entire column']];
  const r = radio('ins', opts, opts[0][0]);
  dialog({
    title: del ? 'Delete' : 'Insert', body: r,
    buttons: [{
      label: 'OK', primary: true, onClick: async () => {
        const v = r.value();
        const rc = app.selRanges()[0];
        if (v === 'rows') await app.exec('insertDelete', { sheet: app.grid.sheetId, what: 'rows', at: rc[0], n: rc[2] - rc[0] + 1, delete: del });
        else if (v === 'cols') await app.exec('insertDelete', { sheet: app.grid.sheetId, what: 'cols', at: rc[1], n: rc[3] - rc[1] + 1, delete: del });
        else await app.exec('insertDelete', { sheet: app.grid.sheetId, what: 'cells', rect: rc, shift: v, delete: del });
      },
    }, { label: 'Cancel' }],
  });
}

export function sizeDialog(axis, isDefault) {
  const g = app.grid;
  const rc = app.selRanges()[0];
  const cur = axis === 'rows' ? g.rowH(rc[0]) / g.zoom : g.colW(rc[1]) / g.zoom;
  // Column widths are entered in characters of the default font (7px each).
  const inChars = axis === 'cols';
  const val = number(inChars ? +(Math.max(0, cur - 5) / 7).toFixed(2) : +(cur * 0.75).toFixed(2), { step: 'any', min: 0 });
  dialog({
    title: isDefault ? 'Standard Width' : axis === 'rows' ? 'Row Height' : 'Column Width',
    body: el('div', { class: 'form' }, ...row(isDefault ? 'Standard column width' : axis === 'rows' ? 'Row height (points)' : 'Column width (characters)', val)),
    buttons: [{
      label: 'OK', primary: true, onClick: async () => {
        const v = +val.value;
        if (!(v >= 0) || v > (inChars ? 255 : 409)) throw new Error(inChars ? 'Enter a width from 0 to 255.' : 'Enter a height from 0 to 409.');
        const px = inChars ? Math.round(v * 7 + 5) : Math.round(v / 0.75);
        if (isDefault) await app.exec('dims', { sheet: g.sheetId, axis: 'cols', a: 0, z: 0, default: px });
        else await app.exec('dims', { sheet: g.sheetId, axis, a: axis === 'rows' ? rc[0] : rc[1], z: axis === 'rows' ? rc[2] : rc[3], size: v === 0 ? 0 : px, hidden: v === 0 });
      },
    }, { label: 'Cancel' }],
  });
}

// ---------------------------------------------------------- find/replace

export function findReplace(replaceTab) {
  const what = input(app.lastFind || '');
  const repl = input('');
  const within = select([['sheet', 'Sheet'], ['workbook', 'Workbook']], 'sheet');
  const by = select([['rows', 'By Rows'], ['cols', 'By Columns']], 'rows');
  const lookIn = select([['formulas', 'Formulas'], ['values', 'Values']], 'values');
  const matchCase = check('Match case', false);
  const entire = check('Match entire cell contents', false);
  const results = el('div', { class: 'listbox', style: { height: '150px', marginTop: '8px' } });
  const status = el('div', { class: 'hint' });
  let matches = [], idx = -1;
  const query = () => ({ query: what.value, matchCase: matchCase.input.checked, entire: entire.input.checked, lookIn: lookIn.value, byCols: by.value === 'cols', within: within.value, sheet: app.grid.sheetId });
  const findAll = async () => {
    app.lastFind = what.value;
    const res = await api('find', query());
    matches = res.matches;
    idx = -1;
    results.replaceChildren(...matches.slice(0, 2000).map((m, i) => el('div', { class: 'li', text: `${m.sheetName}!${a1(m.r, m.c)}   ${m.text}`, onclick: () => { idx = i; go(); } })));
    status.textContent = matches.length + ' cell(s) found';
    return matches;
  };
  const go = async () => {
    const m = matches[idx];
    if (!m) return;
    [...results.children].forEach((x, i) => x.classList.toggle('on', i === idx));
    await app.gotoCell(m.sheet, m.r, m.c);
  };
  const findNext = async () => {
    if (!matches.length || app.lastFind !== what.value) await findAll();
    if (!matches.length) { status.textContent = 'Nothing found to match.'; return; }
    idx = (idx + 1) % matches.length;
    await go();
  };
  const form = el('div', { class: 'form' }, ...row('Find what', what), ...(replaceTab ? row('Replace with', repl) : []), ...row('Within', within), ...row('Search', by), ...row('Look in', lookIn), el('span'), matchCase, el('span'), entire);
  dialog({
    title: replaceTab ? 'Find and Replace' : 'Find', body: el('div', {}, form, results, status), width: 520, modal: false,
    buttons: [
      ...(replaceTab ? [{
        label: 'Replace All', onClick: async () => {
          const res = await app.exec('replace', { ...query(), replacement: repl.value });
          if (res) status.textContent = `${res.replaced} replacement(s) made.`;
          matches = [];
          return true;
        },
      }, {
        label: 'Replace', onClick: async () => {
          const m = matches[idx];
          if (m) {
            const cell = await api('cell', { sheet: m.sheet, r: m.r, c: m.c });
            const re = new RegExp(what.value.replace(/[.*+?^${}()|[\]\\]/g, '\\$&'), matchCase.input.checked ? '' : 'i');
            const next = entire.input.checked ? repl.value : cell.input.replace(re, repl.value);
            await app.exec('set', { sheet: m.sheet, r: m.r, c: m.c, text: next });
          }
          matches = [];
          await findNext();
          return true;
        },
      }] : []),
      { label: 'Find All', onClick: async () => { await findAll(); return true; } },
      { label: 'Find Next', primary: true, onClick: async () => { await findNext(); return true; } },
      { label: 'Close' },
    ],
  });
}

// ------------------------------------------------------------------ Go To

export function gotoDialog() {
  const list = el('div', { class: 'listbox', style: { height: '160px' } });
  const ref = input('');
  for (const n of app.names) list.append(el('div', { class: 'li', text: n.name, onclick: () => { ref.value = n.name; } }));
  dialog({
    title: 'Go To', body: el('div', { class: 'form one' }, el('label', { text: 'Go to' }), list, el('label', { text: 'Reference' }), ref), width: 380,
    buttons: [{ label: 'Special...', left: true, onClick: () => { gotoSpecial(); } }, { label: 'OK', primary: true, onClick: async () => { if (!(await app.navigate(ref.value))) throw new Error('Reference is not valid.'); } }, { label: 'Cancel' }],
  });
}

export function gotoSpecial() {
  const r = radio('gs', [['notes', 'Notes and comments'], ['constants', 'Constants'], ['formulas', 'Formulas'], ['errors', 'Formulas with errors'], ['blanks', 'Blanks'], ['currentRegion', 'Current region'], ['lastCell', 'Last cell'], ['visible', 'Visible cells only'], ['cf', 'Conditional formats'], ['validation', 'Data validation']], 'constants');
  dialog({
    title: 'Go To Special', body: r,
    buttons: [{
      label: 'OK', primary: true, onClick: async () => {
        const res = await api('gotoSpecial', { sheet: app.grid.sheetId, ranges: app.selRanges(), type: r.value() });
        if (!res.ranges.length) throw new Error('No cells were found.');
        const ranges = res.ranges.slice(0, 2000);
        app.grid.setSelection(ranges, [ranges[0][0], ranges[0][1]]);
        app.grid.reveal(ranges[0][0], ranges[0][1]);
      },
    }, { label: 'Cancel' }],
  });
}

// -------------------------------------------------------------------- Sort

export async function sortDialog() {
  const reg = await app.sortRegion();
  const rect = reg.rect;
  const header = check('My data has headers', reg.header);
  const matchCase = check('Case sensitive', false);
  const ltr = check('Sort left to right', false);
  const levels = el('div', { style: { display: 'flex', flexDirection: 'column', gap: '6px' } });
  const colOptions = () => {
    const out = [];
    if (ltr.input.checked) for (let r = rect[0]; r <= rect[2]; r++) out.push([String(r), 'Row ' + (r + 1)]);
    else for (let c = rect[1]; c <= rect[3]; c++) {
      const cell = app.grid.cell(rect[0], c);
      out.push([String(c), header.input.checked && cell ? cell.v : 'Column ' + colName(c)]);
    }
    return out;
  };
  const addLevel = (k) => {
    const col = select(colOptions(), String(k ? k.col : ltr.input.checked ? rect[0] : rect[1]));
    const on = select([['value', 'Cell Values'], ['fill', 'Cell Color'], ['font', 'Font Color']], k ? k.by : 'value');
    const order = select([['asc', 'Smallest to Largest / A to Z'], ['desc', 'Largest to Smallest / Z to A'], ['custom', 'Custom List...']], k && k.desc ? 'desc' : 'asc');
    const color = el('input', { type: 'color', value: '#FFFF00', style: { width: '36px' } });
    const custom = input('', { placeholder: 'Comma-separated order, e.g. Low, Medium, High' });
    const del = el('button', { class: 'btn small', type: 'button', text: 'Delete', onclick: () => line.remove() });
    const line = el('div', { style: { display: 'grid', gridTemplateColumns: '1fr 120px 1fr 40px 60px', gap: '6px', alignItems: 'center' } }, col, on, order, color, del);
    const extra = el('div', {}, custom);
    extra.hidden = true;
    order.addEventListener('change', () => { extra.hidden = order.value !== 'custom'; });
    on.addEventListener('change', () => { color.style.visibility = on.value === 'value' ? 'hidden' : 'visible'; });
    color.style.visibility = 'hidden';
    line.read = () => ({ col: +col.value, desc: order.value === 'desc', by: on.value, color: color.value.toUpperCase(), custom: order.value === 'custom' ? custom.value.split(',').map((x) => x.trim()).filter(Boolean) : undefined });
    const wrap = el('div', {}, line, extra);
    wrap.read = line.read;
    levels.append(wrap);
  };
  addLevel();
  const refresh = () => { const old = [...levels.children].map((l) => l.read()); levels.replaceChildren(); old.forEach((k) => addLevel(k)); };
  header.input.addEventListener('change', refresh);
  ltr.input.addEventListener('change', () => { levels.replaceChildren(); addLevel(); });
  dialog({
    title: 'Sort', width: 640,
    body: el('div', {}, el('div', { style: { display: 'flex', gap: '8px', marginBottom: '10px', alignItems: 'center' } },
      el('button', { class: 'btn small', type: 'button', text: '+ Add Level', onclick: () => addLevel() }),
      el('span', { class: 'hint', text: 'Range ' + rectA1(rect) }), el('span', { style: { flex: 1 } }), header, matchCase, ltr), levels),
    buttons: [{
      label: 'OK', primary: true, onClick: async () => {
        const keys = [...levels.children].map((l) => l.read());
        if (!keys.length) throw new Error('Add at least one sort level.');
        await app.exec('sort', { sheet: app.grid.sheetId, rect, keys, header: header.input.checked, leftToRight: ltr.input.checked, matchCase: matchCase.input.checked });
      },
    }, { label: 'Cancel' }],
  });
}

// ------------------------------------------------- conditional formatting

const CF_PRESETS = [
  ['Light Red Fill with Dark Red Text', { fill: '#FFC7CE', color: '#9C0006' }],
  ['Yellow Fill with Dark Yellow Text', { fill: '#FFEB9C', color: '#9C5700' }],
  ['Green Fill with Dark Green Text', { fill: '#C6EFCE', color: '#006100' }],
  ['Light Red Fill', { fill: '#FFC7CE' }],
  ['Red Text', { color: '#9C0006' }],
  ['Red Border', { fill: null, color: '#C00000', b: 1 }],
];

export function cfQuick(kind) {
  const defs = {
    greaterThan: ['Greater Than', 'Format cells that are GREATER THAN:', { type: 'cellIs', operator: 'greaterThan' }],
    lessThan: ['Less Than', 'Format cells that are LESS THAN:', { type: 'cellIs', operator: 'lessThan' }],
    between: ['Between', 'Format cells that are BETWEEN:', { type: 'cellIs', operator: 'between' }],
    equal: ['Equal To', 'Format cells that are EQUAL TO:', { type: 'cellIs', operator: 'equal' }],
    textContains: ['Text That Contains', 'Format cells that contain the text:', { type: 'containsText' }],
    dateOccurring: ['A Date Occurring', 'Format cells that contain a date occurring:', { type: 'timePeriod' }],
    duplicates: ['Duplicate Values', 'Format cells that contain:', { type: 'duplicateValues' }],
    top10: ['Top 10 Items', 'Format cells that rank in the TOP:', { type: 'top10', rank: 10 }],
    top10pct: ['Top 10%', 'Format cells that rank in the TOP (percent):', { type: 'top10', rank: 10, percent: true }],
    bottom10: ['Bottom 10 Items', 'Format cells that rank in the BOTTOM:', { type: 'top10', rank: 10, bottom: true }],
    bottom10pct: ['Bottom 10%', 'Format cells that rank in the BOTTOM (percent):', { type: 'top10', rank: 10, bottom: true, percent: true }],
    aboveAvg: ['Above Average', 'Format cells that are ABOVE AVERAGE', { type: 'aboveAverage', above: true }],
    belowAvg: ['Below Average', 'Format cells that are BELOW AVERAGE', { type: 'aboveAverage', above: false }],
  };
  const [title, label, base] = defs[kind];
  const v1 = input(''), v2 = input('');
  const period = select([['yesterday', 'Yesterday'], ['today', 'Today'], ['tomorrow', 'Tomorrow'], ['last7Days', 'In the last 7 days'], ['lastWeek', 'Last week'], ['thisWeek', 'This week'], ['nextWeek', 'Next week'], ['lastMonth', 'Last month'], ['thisMonth', 'This month'], ['nextMonth', 'Next month']], 'today');
  const dupe = select([['duplicateValues', 'Duplicate'], ['uniqueValues', 'Unique']], 'duplicateValues');
  const rank = number(10, { min: 1, max: 1000 });
  const preset = select(CF_PRESETS.map((p, i) => [String(i), p[0]]), '0');
  const body = el('div', { class: 'form one' }, el('label', { text: label }));
  if (base.type === 'cellIs' || base.type === 'containsText') body.append(v1);
  if (base.operator === 'between') body.append(el('label', { text: 'and' }), v2);
  if (base.type === 'timePeriod') body.append(period);
  if (base.type === 'duplicateValues') body.append(dupe);
  if (base.type === 'top10') body.append(rank);
  body.append(el('label', { text: 'with' }), preset);
  dialog({
    title, body, width: 420,
    buttons: [{
      label: 'OK', primary: true, onClick: async () => {
        const rule = { ...base, style: { ...CF_PRESETS[+preset.value][1] } };
        if (base.type === 'cellIs') { rule.formula1 = toFormulaArg(v1.value); if (base.operator === 'between') rule.formula2 = toFormulaArg(v2.value); }
        if (base.type === 'containsText') rule.text = v1.value;
        if (base.type === 'timePeriod') rule.timePeriod = period.value;
        if (base.type === 'duplicateValues') rule.type = dupe.value;
        if (base.type === 'top10') rule.rank = +rank.value;
        await app.exec('cf', { sheet: app.grid.sheetId, action: 'add', ranges: app.selRanges(), rule });
      },
    }, { label: 'Cancel' }],
  });
}

function toFormulaArg(v) {
  v = v.trim();
  if (v.startsWith('=')) return v.slice(1);
  if (v === '' || !isNaN(+v)) return v || '0';
  if (parseRange(v) || splitSheet(v).sheet) return v;
  return '"' + v.replace(/"/g, '""') + '"';
}

export function cfRuleDialog(existing, index) {
  const r = existing || {};
  const type = select([['cellIs', 'Format only cells that contain a value'], ['expression', 'Use a formula to determine which cells to format'], ['colorScale', 'Format all cells based on their values: color scale'], ['dataBar', 'Format all cells based on their values: data bar'], ['iconSet', 'Format all cells based on their values: icon set'], ['top10', 'Format only top or bottom ranked values'], ['aboveAverage', 'Format only values above or below average'], ['duplicateValues', 'Format only unique or duplicate values'], ['containsText', 'Format cells that contain text'], ['containsBlanks', 'Format blank cells'], ['containsErrors', 'Format cells with errors']], r.type === 'uniqueValues' ? 'duplicateValues' : r.type === 'notContainsText' || r.type === 'beginsWith' || r.type === 'endsWith' ? 'containsText' : r.type || 'cellIs');
  const sqref = refInput(r.sqref || app.selRanges().map(rectA1).join(' '), false);
  const op = select([['between', 'between'], ['notBetween', 'not between'], ['equal', 'equal to'], ['notEqual', 'not equal to'], ['greaterThan', 'greater than'], ['lessThan', 'less than'], ['greaterThanOrEqual', 'greater than or equal to'], ['lessThanOrEqual', 'less than or equal to']], r.operator || 'greaterThan');
  const f1 = input(r.formula1 || ''), f2 = input(r.formula2 || '');
  const textOp = select([['containsText', 'containing'], ['notContainsText', 'not containing'], ['beginsWith', 'beginning with'], ['endsWith', 'ending with']], ['notContainsText', 'beginsWith', 'endsWith'].includes(r.type) ? r.type : 'containsText');
  const txt = input(r.text || '');
  const scaleN = select([['2', '2-Color Scale'], ['3', '3-Color Scale']], String((r.colors || []).length === 2 ? 2 : 3));
  const cMin = el('input', { type: 'color', value: (r.colors || [])[0] || '#F8696B' }), cMid = el('input', { type: 'color', value: (r.colors || [])[1] || '#FFEB84' }), cMax = el('input', { type: 'color', value: (r.colors || []).slice(-1)[0] || '#63BE7B' });
  const barColor = el('input', { type: 'color', value: r.color || '#638EC6' });
  const iconSet = select(['3TrafficLights1', '3Arrows', '3Symbols', '3Flags', '4TrafficLights', '5Arrows'], r.iconSet || '3TrafficLights1');
  const reverse = check('Reverse icon order', r.reverse);
  const showValue = check('Show icon only', r.showValue === false);
  const topBottom = select([['top', 'Top'], ['bottom', 'Bottom']], r.bottom ? 'bottom' : 'top');
  const rank = number(r.rank || 10, { min: 1 });
  const pct = check('% of the selected range', r.percent);
  const above = select([['above', 'above'], ['below', 'below'], ['eqAbove', 'equal or above'], ['eqBelow', 'equal or below']], r.above === false ? (r.equal ? 'eqBelow' : 'below') : r.equal ? 'eqAbove' : 'above');
  const dupe = select([['duplicateValues', 'duplicate'], ['uniqueValues', 'unique']], r.type === 'uniqueValues' ? 'uniqueValues' : 'duplicateValues');
  const stop = check('Stop If True', r.stopIfTrue);
  const style = { ...(r.style || {}) };
  const sampleBox = el('div', { class: 'preview-box', text: 'AaBbCcYyZz' });
  const paintSample = () => { sampleBox.style.background = style.fill || '#fff'; sampleBox.style.color = style.color || '#000'; sampleBox.style.fontWeight = style.b ? 700 : 400; sampleBox.style.fontStyle = style.i ? 'italic' : 'normal'; };
  paintSample();
  const fmtBtn = el('button', { class: 'btn small', type: 'button', text: 'Format...' });
  fmtBtn.addEventListener('click', () => {
    const pal = el('div');
    const bold = check('Bold', style.b), ital = check('Italic', style.i);
    let fill = style.fill, color = style.color;
    pal.append(el('h3', { text: 'Fill' }), colorPicker(fill, (c) => { fill = c; }), el('h3', { text: 'Font color' }), colorPicker(color, (c) => { color = c; }), bold, ital);
    dialog({ title: 'Format Cells', body: pal, buttons: [{ label: 'OK', primary: true, onClick: () => { style.fill = fill; style.color = color; style.b = bold.input.checked ? 1 : 0; style.i = ital.input.checked ? 1 : 0; paintSample(); } }, { label: 'Cancel' }] });
  });
  const specific = el('div', { class: 'form' });
  const layout = () => {
    specific.replaceChildren();
    const t = type.value;
    const needsStyle = !['colorScale', 'dataBar', 'iconSet'].includes(t);
    if (t === 'cellIs') specific.append(...row('Cell value', op), ...row('Value', f1), ...row('and', f2));
    if (t === 'expression') specific.append(...row('Formula', f1, 'For example =A1>B1 (references are relative to the first cell of the range)'));
    if (t === 'containsText') specific.append(...row('Text', textOp), ...row('', txt));
    if (t === 'colorScale') specific.append(...row('Style', scaleN), ...row('Minimum', cMin), ...row('Midpoint', cMid), ...row('Maximum', cMax));
    if (t === 'dataBar') specific.append(...row('Bar color', barColor));
    if (t === 'iconSet') specific.append(...row('Icon style', iconSet), el('span'), reverse, el('span'), showValue);
    if (t === 'top10') specific.append(...row('Rank', topBottom), ...row('', rank), el('span'), pct);
    if (t === 'aboveAverage') specific.append(...row('Values that are', above));
    if (t === 'duplicateValues') specific.append(...row('Format all', dupe));
    if (needsStyle) specific.append(el('label', { text: 'Preview' }), el('div', { style: { display: 'flex', gap: '8px' } }, sampleBox, fmtBtn));
    specific.append(el('span'), stop);
    f2.parentElement && (f2.previousSibling.hidden = f2.hidden = !(op.value === 'between' || op.value === 'notBetween'));
  };
  type.addEventListener('change', layout);
  op.addEventListener('change', layout);
  layout();
  dialog({
    title: existing ? 'Edit Formatting Rule' : 'New Formatting Rule', width: 600,
    body: el('div', { class: 'form one' }, el('label', { text: 'Select a rule type' }), type, el('label', { text: 'Applies to' }), sqref, el('h3', { text: 'Edit the rule description' }), specific),
    buttons: [{
      label: 'OK', primary: true, onClick: async () => {
        const t = type.value;
        const rule = { type: t, sqref: sqref.value.replace(/\$/g, '') };
        if (t === 'cellIs') { rule.operator = op.value; rule.formula1 = toFormulaArg(f1.value); if (op.value.endsWith('etween')) rule.formula2 = toFormulaArg(f2.value); }
        if (t === 'expression') rule.formula1 = f1.value.replace(/^=/, '');
        if (t === 'containsText') { rule.type = textOp.value; rule.text = txt.value; }
        if (t === 'colorScale') { rule.colors = scaleN.value === '2' ? [cMin.value, cMax.value] : [cMin.value, cMid.value, cMax.value]; rule.cfvo = scaleN.value === '2' ? [{ type: 'min' }, { type: 'max' }] : [{ type: 'min' }, { type: 'percentile', val: '50' }, { type: 'max' }]; }
        if (t === 'dataBar') { rule.colors = [barColor.value]; rule.cfvo = [{ type: 'min' }, { type: 'max' }]; }
        if (t === 'iconSet') {
          const n = +iconSet.value[0];
          rule.iconSet = iconSet.value;
          rule.cfvo = Array.from({ length: n }, (_, i) => ({ type: 'percent', val: String(Math.round((i * 100) / n)) }));
          if (reverse.input.checked) rule.reverse = true;
          if (showValue.input.checked) rule.showValue = false;
        }
        if (t === 'top10') { rule.rank = +rank.value; rule.bottom = topBottom.value === 'bottom'; rule.percent = pct.input.checked; }
        if (t === 'aboveAverage') { rule.above = above.value.toLowerCase().includes('above'); rule.equal = above.value.startsWith('eq'); }
        if (t === 'duplicateValues') rule.type = dupe.value;
        if (!['colorScale', 'dataBar', 'iconSet'].includes(t)) rule.style = { ...style };
        if (stop.input.checked) rule.stopIfTrue = true;
        if (!rule.sqref) throw new Error('Enter the range the rule applies to.');
        if (existing) await app.exec('cf', { sheet: app.grid.sheetId, action: 'update', index, rule: { ...rule, priority: existing.priority } });
        else await app.exec('cf', { sheet: app.grid.sheetId, action: 'add', rule });
        if (manageOpen) manageOpen();
      },
    }, { label: 'Cancel' }],
  });
}

let manageOpen = null;
export function cfManage() {
  const list = el('table', { class: 'dt' });
  let current = -1;
  const scope = select([['sel', 'Current Selection'], ['sheet', 'This Worksheet']], 'sel');
  const describe = (r) => {
    switch (r.type) {
      case 'cellIs': return `Cell value ${r.operator} ${r.formula1}${r.formula2 ? ' and ' + r.formula2 : ''}`;
      case 'expression': return 'Formula: =' + r.formula1;
      case 'colorScale': return 'Graded color scale';
      case 'dataBar': return 'Data bar';
      case 'iconSet': return 'Icon set ' + (r.iconSet || '');
      case 'top10': return `${r.bottom ? 'Bottom' : 'Top'} ${r.rank}${r.percent ? '%' : ''}`;
      case 'aboveAverage': return r.above ? 'Above average' : 'Below average';
      case 'containsText': return `Cell value contains "${r.text}"`;
      default: return r.type;
    }
  };
  const fill = () => {
    const rules = app.grid.info.meta.cf || [];
    const sel = app.selRanges();
    const rows = rules.map((r, i) => ({ r, i })).filter(({ r }) => scope.value === 'sheet' || sel.some((s) => r.sqref.split(' ').some((part) => { const rc = parseRange(part); return rc && rc[0] <= s[2] && rc[2] >= s[0] && rc[1] <= s[3] && rc[3] >= s[1]; })))
      .sort((a, b) => (a.r.priority || 0) - (b.r.priority || 0));
    list.replaceChildren(el('tr', {}, el('th', { text: 'Rule (applied in order shown)' }), el('th', { text: 'Format' }), el('th', { text: 'Applies to' }), el('th', { text: 'Stop If True' })),
      ...rows.map(({ r, i }) => {
        const sw = el('span', { text: 'AaBbCc', style: { background: (r.style && r.style.fill) || '#fff', color: (r.style && r.style.color) || '#000', padding: '0 6px' } });
        const tr = el('tr', { class: i === current ? 'on' : '', onclick: () => { current = i; fill(); } }, el('td', { text: describe(r) }), el('td', {}, sw), el('td', { text: r.sqref }), el('td', { text: r.stopIfTrue ? 'Yes' : '' }));
        tr.addEventListener('dblclick', () => cfRuleDialog(r, i));
        return tr;
      }));
  };
  scope.addEventListener('change', fill);
  manageOpen = async () => { await app.grid.refresh(); fill(); };
  fill();
  dialog({
    title: 'Conditional Formatting Rules Manager', width: 720, onClose: () => { manageOpen = null; },
    body: el('div', {}, el('div', { style: { display: 'flex', gap: '6px', marginBottom: '8px', alignItems: 'center' } },
      el('span', { text: 'Show rules for' }), scope,
      el('button', { class: 'btn small', text: 'New Rule...', onclick: () => cfRuleDialog() }),
      el('button', { class: 'btn small', text: 'Edit Rule...', onclick: () => { const r = (app.grid.info.meta.cf || [])[current]; if (r) cfRuleDialog(r, current); } }),
      el('button', { class: 'btn small', text: 'Delete Rule', onclick: async () => { if (current >= 0) { await app.exec('cf', { sheet: app.grid.sheetId, action: 'delete', index: current }); current = -1; await manageOpen(); } } }),
      el('button', { class: 'btn small', text: '▲', title: 'Move up', onclick: async () => { if (current >= 0) { await app.exec('cf', { sheet: app.grid.sheetId, action: 'move', index: current, dir: -1 }); await manageOpen(); } } }),
      el('button', { class: 'btn small', text: '▼', title: 'Move down', onclick: async () => { if (current >= 0) { await app.exec('cf', { sheet: app.grid.sheetId, action: 'move', index: current, dir: 1 }); await manageOpen(); } } })),
    el('div', { style: { maxHeight: '320px', overflow: 'auto' } }, list)),
    buttons: [{ label: 'Close', primary: true }],
  });
}

// ---------------------------------------------------------- data validation

export async function validationDialog() {
  const info = app.activeCell || {};
  const v = info.validation || {};
  const allow = select([['any', 'Any value'], ['whole', 'Whole number'], ['decimal', 'Decimal'], ['list', 'List'], ['date', 'Date'], ['time', 'Time'], ['textLength', 'Text length'], ['custom', 'Custom']], v.type || 'any');
  const op = select([['between', 'between'], ['notBetween', 'not between'], ['equal', 'equal to'], ['notEqual', 'not equal to'], ['greaterThan', 'greater than'], ['lessThan', 'less than'], ['greaterThanOrEqual', 'greater than or equal to'], ['lessThanOrEqual', 'less than or equal to']], v.operator || 'between');
  const f1 = input(v.type === 'list' && v.formula1 && v.formula1.startsWith('"') ? v.formula1.slice(1, -1) : v.formula1 || '');
  const f2 = input(v.formula2 || '');
  const blank = check('Ignore blank', v.allowBlank !== false);
  const dropdown = check('In-cell dropdown', v.showDropDown !== false);
  const settings = el('div', { class: 'form' });
  const layout = () => {
    settings.replaceChildren(...row('Allow', allow), el('span'), blank);
    const t = allow.value;
    if (t === 'list') settings.append(el('span'), dropdown, ...row('Source', f1, 'Separate items with commas, or enter a range such as =$A$1:$A$5'));
    else if (t === 'custom') settings.append(...row('Formula', f1, 'For example =ISNUMBER(A1)'));
    else if (t !== 'any') {
      settings.append(...row('Data', op), ...row(op.value.endsWith('etween') ? 'Minimum' : 'Value', f1));
      if (op.value.endsWith('etween')) settings.append(...row('Maximum', f2));
    }
  };
  allow.addEventListener('change', layout);
  op.addEventListener('change', layout);
  layout();
  const showIn = check('Show input message when cell is selected', v.showInput !== false);
  const inTitle = input(v.promptTitle || ''), inMsg = el('textarea', { class: 'field' });
  inMsg.value = v.prompt || '';
  const showErr = check('Show error alert after invalid data is entered', v.showError !== false);
  const errStyle = select([['stop', 'Stop'], ['warning', 'Warning'], ['information', 'Information']], v.errorStyle || 'stop');
  const errTitle = input(v.errorTitle || ''), errMsg = el('textarea', { class: 'field' });
  errMsg.value = v.error || '';
  const t = tabs([
    { label: 'Settings', body: settings },
    { label: 'Input Message', body: el('div', { class: 'form' }, el('span'), showIn, ...row('Title', inTitle), ...row('Input message', inMsg)) },
    { label: 'Error Alert', body: el('div', { class: 'form' }, el('span'), showErr, ...row('Style', errStyle), ...row('Title', errTitle), ...row('Error message', errMsg)) },
  ]);
  dialog({
    title: 'Data Validation', body: t, width: 520,
    buttons: [
      { label: 'Clear All', left: true, onClick: async () => { await app.exec('validation', { sheet: app.grid.sheetId, ranges: app.selRanges(), rule: null }); } },
      {
        label: 'OK', primary: true, onClick: async () => {
          const type = allow.value;
          const rule = { type, allowBlank: blank.input.checked };
          if (type === 'list') {
            const src = f1.value.trim();
            rule.formula1 = src.startsWith('=') ? src.slice(1) : '"' + src.replace(/"/g, '') + '"';
            rule.showDropDown = dropdown.input.checked;
          } else if (type === 'custom') rule.formula1 = f1.value.replace(/^=/, '');
          else if (type !== 'any') {
            rule.operator = op.value;
            const conv = (x) => {
              x = x.trim().replace(/^=/, '');
              // Typed dates and times become DATEVALUE/TIMEVALUE formulas.
              if ((type === 'date' || type === 'time') && x && isNaN(+x) && !parseRange(x) && !/[()]/.test(x))
                return (type === 'date' ? 'DATEVALUE("' : 'TIMEVALUE("') + x.replace(/"/g, '') + '")';
              return x;
            };
            rule.formula1 = conv(f1.value);
            if (op.value.endsWith('etween')) rule.formula2 = conv(f2.value);
            if (!rule.formula1) throw new Error('Enter a value.');
          }
          if (inTitle.value || inMsg.value) { rule.promptTitle = inTitle.value; rule.prompt = inMsg.value; }
          rule.showInput = showIn.input.checked;
          rule.showError = showErr.input.checked;
          rule.errorStyle = errStyle.value;
          if (errTitle.value) rule.errorTitle = errTitle.value;
          if (errMsg.value) rule.error = errMsg.value;
          await app.exec('validation', { sheet: app.grid.sheetId, ranges: app.selRanges(), rule: type === 'any' ? null : rule });
        },
      }, { label: 'Cancel' }],
  });
}

// ------------------------------------------------------------------ names

export function nameDialog(existing) {
  const n = existing || {};
  const name = input(n.name || '');
  const scope = select([['0', 'Workbook'], ...app.state.sheets.map((s) => [String(s.id), s.name])], String(n.scope || 0));
  const comment = el('textarea', { class: 'field', style: { minHeight: '40px' } });
  comment.value = n.comment || '';
  const refers = refInput(n.formula ? '=' + n.formula : '=' + app.selectionRef(true));
  if (!existing) {
    const cell = app.grid.cell(app.grid.sel.active[0], app.grid.sel.active[1] - 1);
    if (cell && cell.k === 2) name.value = cell.v.replace(/\s+/g, '_').replace(/[^\w.]/g, '');
  }
  dialog({
    title: existing ? 'Edit Name' : 'New Name', width: 480,
    body: el('div', { class: 'form' }, ...row('Name', name), ...row('Scope', scope), ...row('Comment', comment), ...row('Refers to', refers)),
    buttons: [{
      label: 'OK', primary: true, onClick: async () => {
        const body = { action: 'set', name: name.value.trim(), scope: +scope.value, formula: refers.value, comment: comment.value };
        if (existing) body.old = { name: existing.name, scope: existing.scope };
        if (!(await app.exec('name', body))) return true;
        await app.loadNames();
        if (nameManagerRefresh) nameManagerRefresh();
      },
    }, { label: 'Cancel' }],
  });
}

let nameManagerRefresh = null;
export function nameManager() {
  const table = el('table', { class: 'dt' });
  let cur = null;
  const filter = select([['all', 'All'], ['wb', 'Names scoped to workbook'], ['ws', 'Names scoped to worksheet'], ['tables', 'Table names']], 'all');
  const fill = () => {
    const list = app.names.filter((n) => filter.value === 'all' || (filter.value === 'tables' ? n.table : filter.value === 'wb' ? !n.table && !n.scope : !n.table && n.scope));
    table.replaceChildren(el('tr', {}, el('th', { text: 'Name' }), el('th', { text: 'Value' }), el('th', { text: 'Refers To' }), el('th', { text: 'Scope' }), el('th', { text: 'Comment' })),
      ...list.map((n) => {
        const tr = el('tr', { class: cur === n ? 'on' : '', onclick: () => { cur = n; fill(); } }, el('td', { text: n.name }), el('td', { text: n.value || '' }), el('td', { text: '=' + n.formula }), el('td', { text: n.scopeName }), el('td', { text: n.comment || '' }));
        tr.addEventListener('dblclick', () => { if (!n.table) nameDialog(n); });
        return tr;
      }));
  };
  nameManagerRefresh = fill;
  fill();
  filter.addEventListener('change', fill);
  dialog({
    title: 'Name Manager', width: 760, onClose: () => { nameManagerRefresh = null; },
    body: el('div', {}, el('div', { style: { display: 'flex', gap: '6px', marginBottom: '8px' } },
      el('button', { class: 'btn small', text: 'New...', onclick: () => nameDialog() }),
      el('button', { class: 'btn small', text: 'Edit...', onclick: () => { if (cur && !cur.table) nameDialog(cur); } }),
      el('button', { class: 'btn small', text: 'Delete', onclick: async () => { if (cur && !cur.table && (await app.exec('name', { action: 'delete', name: cur.name, scope: cur.scope }))) { cur = null; await app.loadNames(); fill(); } } }),
      el('span', { style: { flex: 1 } }), el('span', { text: 'Filter' }), filter),
    el('div', { style: { maxHeight: '340px', overflow: 'auto' } }, table)),
    buttons: [{ label: 'Close', primary: true }],
  });
}

export function createFromSelection() {
  const top = check('Top row', true), left = check('Left column', false), bottom = check('Bottom row', false), right = check('Right column', false);
  dialog({
    title: 'Create Names from Selection', body: el('div', { class: 'form one' }, el('p', { text: 'Create names from values in the:' }), top, left, bottom, right),
    buttons: [{
      label: 'OK', primary: true, onClick: async () => {
        const res = await app.exec('name', { action: 'fromSelection', sheet: app.grid.sheetId, rect: app.selRanges()[0], top: top.input.checked, left: left.input.checked, bottom: bottom.input.checked, right: right.input.checked });
        if (res) { toast(res.created + ' name(s) created'); await app.loadNames(); }
      },
    }, { label: 'Cancel' }],
  });
}

// --------------------------------------------------------- Insert Function

export function insertFunction(category) {
  const search = input('', { placeholder: 'Type a description of what you want to do' });
  const cats = ['Most Recently Used', 'All', ...[...new Set(app.functions.map((f) => f.cat))].sort()];
  const cat = select(cats, category || 'All');
  const list = el('select', { class: 'field', size: 12, style: { height: '220px' } });
  const desc = el('div', { class: 'fn-desc' });
  const fill = () => {
    const q = search.value.trim().toLowerCase();
    let fns = app.functions;
    if (cat.value === 'Most Recently Used') fns = app.recentFunctions.map((n) => app.functions.find((f) => f.name === n)).filter(Boolean);
    else if (cat.value !== 'All') fns = fns.filter((f) => f.cat === cat.value);
    if (q) fns = app.functions.filter((f) => f.name.toLowerCase().includes(q) || f.desc.toLowerCase().includes(q));
    list.replaceChildren(...fns.map((f) => el('option', { value: f.name, text: f.name })));
    list.selectedIndex = 0;
    show();
  };
  const show = () => {
    const f = app.functions.find((x) => x.name === list.value);
    desc.replaceChildren(...(f ? [el('b', { text: `${f.name}(${f.args})` }), el('div', { text: f.desc, style: { marginTop: '6px' } })] : []));
  };
  search.addEventListener('input', fill);
  cat.addEventListener('change', () => { search.value = ''; fill(); });
  list.addEventListener('change', show);
  fill();
  const go = () => {
    const f = list.value;
    if (!f) return;
    app.recentFunctions = [f, ...app.recentFunctions.filter((x) => x !== f)].slice(0, 10);
    app.insertFunctionText(f);
  };
  list.addEventListener('dblclick', () => { go(); d.close(); });
  const d = dialog({
    title: 'Insert Function', width: 560,
    body: el('div', { class: 'form one' }, el('label', { text: 'Search for a function' }), search, el('label', { text: 'Or select a category' }), cat, el('label', { text: 'Select a function' }), list, desc),
    buttons: [{ label: 'OK', primary: true, onClick: go }, { label: 'Cancel' }],
  });
}

// ------------------------------------------------------------- hyperlinks

export function hyperlinkDialog() {
  const info = app.activeCell || {};
  const link = info.link || {};
  const kind = select([['url', 'Existing web page or file address'], ['place', 'Place in This Document'], ['email', 'E-mail Address']], link.location ? 'place' : (link.url || '').startsWith('mailto:') ? 'email' : 'url');
  const display = input(info.display || '');
  const addr = input(link.url && !link.url.startsWith('mailto:') ? link.url : '', { placeholder: 'https://' });
  const email = input(link.url && link.url.startsWith('mailto:') ? link.url.slice(7) : '');
  const place = refInput(link.location || '');
  const tip = input(link.tip || '');
  const form = el('div', { class: 'form' });
  const layout = () => {
    form.replaceChildren(...row('Link to', kind), ...row('Text to display', display));
    if (kind.value === 'url') form.append(...row('Address', addr));
    if (kind.value === 'place') form.append(...row('Cell reference', place, 'For example Sheet2!A1 or a defined name'));
    if (kind.value === 'email') form.append(...row('E-mail address', email));
    form.append(...row('ScreenTip', tip));
  };
  kind.addEventListener('change', layout);
  layout();
  const [r, c] = app.grid.sel.active;
  dialog({
    title: link.url || link.location ? 'Edit Hyperlink' : 'Insert Hyperlink', width: 520, body: form,
    buttons: [
      ...(link.url || link.location ? [{ label: 'Remove Link', left: true, onClick: () => app.exec('link', { sheet: app.grid.sheetId, r, c, remove: true }) }] : []),
      {
        label: 'OK', primary: true, onClick: async () => {
          const body = { sheet: app.grid.sheetId, r, c, text: display.value, tip: tip.value || undefined };
          if (kind.value === 'url') { let u = addr.value.trim(); if (u && !/^[a-z]+:/i.test(u)) u = 'https://' + u; body.url = u; }
          if (kind.value === 'email') body.url = 'mailto:' + email.value.trim();
          if (kind.value === 'place') body.location = place.value;
          await app.exec('link', body);
        },
      }, { label: 'Cancel' }],
  });
}

// ------------------------------------------------------------------ symbol

export function symbolDialog() {
  const ranges = [['Latin-1', 0xa1, 0xff], ['Greek', 0x391, 0x3c9], ['Arrows', 0x2190, 0x21ff], ['Math', 0x2200, 0x22ff], ['Currency', 0x20a0, 0x20bf], ['Box drawing', 0x2500, 0x257f], ['Shapes', 0x25a0, 0x25ff], ['Symbols', 0x2600, 0x26ff], ['Punctuation', 0x2010, 0x205e]];
  const set = select(ranges.map((r, i) => [String(i), r[0]]), '0');
  const grid = el('div', { style: { display: 'grid', gridTemplateColumns: 'repeat(16, 28px)', gap: '2px', maxHeight: '260px', overflow: 'auto' } });
  const code = el('div', { class: 'hint' });
  let chosen = '';
  const fill = () => {
    const [, a, b] = ranges[+set.value];
    grid.replaceChildren();
    for (let cp = a; cp <= b; cp++) {
      const ch = String.fromCodePoint(cp);
      grid.append(el('button', { class: 'btn small', style: { minWidth: '28px', padding: '0', fontSize: '15px' }, text: ch, title: 'U+' + cp.toString(16).toUpperCase().padStart(4, '0'), onclick: () => { chosen = ch; code.textContent = 'Selected ' + ch + '  U+' + cp.toString(16).toUpperCase().padStart(4, '0'); }, ondblclick: () => { chosen = ch; d.el.querySelector('.btn.primary').click(); } }));
    }
  };
  set.addEventListener('change', fill);
  fill();
  const d = dialog({
    title: 'Symbol', width: 560, body: el('div', { class: 'form one' }, el('div', { style: { display: 'flex', gap: '6px', alignItems: 'center' } }, el('span', { text: 'Subset' }), set), grid, code),
    buttons: [{ label: 'Insert', primary: true, onClick: () => { if (chosen) app.insertText(chosen); } }, { label: 'Close' }],
  });
}

// -------------------------------------------------------------- protection

export function protectSheetDialog() {
  const pw = input('', { type: 'password' });
  const pw2 = input('', { type: 'password' });
  const opts = [['selectLockedCells', 'Select locked cells', true], ['selectUnlockedCells', 'Select unlocked cells', true], ['formatCells', 'Format cells'], ['formatColumns', 'Format columns'], ['formatRows', 'Format rows'], ['insertColumns', 'Insert columns'], ['insertRows', 'Insert rows'], ['insertHyperlinks', 'Insert hyperlinks'], ['deleteColumns', 'Delete columns'], ['deleteRows', 'Delete rows'], ['sort', 'Sort'], ['autoFilter', 'Use AutoFilter'], ['pivotTables', 'Use PivotTable & PivotChart'], ['objects', 'Edit objects']];
  const boxes = opts.map(([k, l, on]) => [k, check(l, on)]);
  dialog({
    title: 'Protect Sheet', width: 420,
    body: el('div', { class: 'form one' }, el('label', { text: 'Password to unprotect sheet (optional)' }), pw, el('label', { text: 'Reenter password' }), pw2, el('label', { text: 'Allow all users of this worksheet to:' }), el('div', { class: 'listbox', style: { maxHeight: '200px', padding: '4px' } }, ...boxes.map((b) => b[1]))),
    buttons: [{
      label: 'OK', primary: true, onClick: async () => {
        if (pw.value !== pw2.value) throw new Error('The passwords do not match.');
        const allow = {};
        for (const [k, b] of boxes) allow[k] = b.input.checked;
        await app.exec('protect', { action: 'sheet', sheet: app.grid.sheetId, password: pw.value, allow });
      },
    }, { label: 'Cancel' }],
  });
}

export async function unprotectSheet() {
  const info = app.grid.info.meta.protection || {};
  let pw = '';
  if (info.hasPassword) { pw = await promptBox('Unprotect Sheet', 'Password', '', { password: true }); if (pw === null) return; }
  await app.exec('protect', { action: 'unsheet', sheet: app.grid.sheetId, password: pw });
}

export async function protectWorkbook() {
  if (app.state.bookProtected) {
    const pw = await promptBox('Unprotect Workbook', 'Password', '', { password: true });
    if (pw !== null) await app.exec('protect', { action: 'unbook', password: pw });
    return;
  }
  const pw = input('', { type: 'password' }), pw2 = input('', { type: 'password' });
  dialog({
    title: 'Protect Structure and Windows', width: 380,
    body: el('div', { class: 'form one' }, el('p', { class: 'hint', text: 'Protecting the structure prevents adding, deleting, moving, renaming, hiding and unhiding sheets.' }), el('label', { text: 'Password (optional)' }), pw, el('label', { text: 'Reenter password' }), pw2),
    buttons: [{ label: 'OK', primary: true, onClick: async () => { if (pw.value !== pw2.value) throw new Error('The passwords do not match.'); await app.exec('protect', { action: 'book', password: pw.value }); } }, { label: 'Cancel' }],
  });
}

export function allowEditRanges() {
  const prot = app.grid.info.meta.protection || {};
  const list = el('table', { class: 'dt' });
  let cur = -1;
  const fill = () => {
    const ranges = (app.grid.info.meta.protection || {}).allowRanges || [];
    list.replaceChildren(el('tr', {}, el('th', { text: 'Title' }), el('th', { text: 'Refers to cells' }), el('th', { text: 'Password' })), ...ranges.map((r, i) => el('tr', { class: i === cur ? 'on' : '', onclick: () => { cur = i; fill(); } }, el('td', { text: r.title }), el('td', { text: r.ref }), el('td', { text: r.hasPassword ? 'Yes' : 'No' }))));
  };
  fill();
  const locked = !!prot.enabled;
  dialog({
    title: 'Allow Users to Edit Ranges', width: 520,
    body: el('div', {}, locked ? el('p', { class: 'hint', text: 'Unprotect the sheet to add or remove ranges. Ranges with a password can be unlocked below.' }) : null, list,
      el('div', { style: { display: 'flex', gap: '6px', marginTop: '8px' } },
        el('button', { class: 'btn small', text: 'New...', disabled: locked, onclick: () => {
          const title = input('Range' + (((prot.allowRanges || []).length) + 1)), ref = refInput(app.selectionRef(false), false), pw = input('', { type: 'password' });
          dialog({ title: 'New Range', body: el('div', { class: 'form' }, ...row('Title', title), ...row('Refers to cells', ref), ...row('Range password', pw)), buttons: [{ label: 'OK', primary: true, onClick: async () => { await app.exec('protect', { action: 'allowRange', sheet: app.grid.sheetId, title: title.value, ref: ref.value.replace(/\$/g, ''), password: pw.value }); fill(); } }, { label: 'Cancel' }] });
        } }),
        el('button', { class: 'btn small', text: 'Delete', disabled: locked, onclick: async () => { if (cur >= 0) { await app.exec('protect', { action: 'allowRange', sheet: app.grid.sheetId, remove: true, index: cur }); cur = -1; fill(); } } }),
        el('button', { class: 'btn small', text: 'Unlock...', disabled: !locked, onclick: async () => { if (cur < 0) return; const pw = await promptBox('Unlock Range', 'Password', '', { password: true }); if (pw !== null && (await app.exec('protect', { action: 'unlockRange', sheet: app.grid.sheetId, index: cur, password: pw }))) toast('Range unlocked for this session'); } }))),
    buttons: [{ label: 'Close', primary: true }],
  });
}

// --------------------------------------------------------------- page setup

export function pageSetup(tab = 0) {
  const p = { ...(app.grid.info.meta.print || {}) };
  const orient = radio('or', [['portrait', 'Portrait'], ['landscape', 'Landscape']], p.orientation || 'portrait');
  const scaleMode = radio('sc', [['scale', 'Adjust to % normal size'], ['fit', 'Fit to pages']], p.fitWidth || p.fitHeight ? 'fit' : 'scale');
  const scale = number(p.scale || 100, { min: 10, max: 400 });
  const fitW = number(p.fitWidth || 1, { min: 0 }), fitH = number(p.fitHeight || 0, { min: 0 });
  const paper = select([['1', 'Letter (8.5 x 11 in)'], ['5', 'Legal (8.5 x 14 in)'], ['9', 'A4 (210 x 297 mm)'], ['8', 'A3 (297 x 420 mm)'], ['11', 'A5 (148 x 210 mm)']], String(p.paper || 1));
  const m = p.margins || {};
  const mg = { top: number(m.top ?? 0.75, { step: 0.05 }), bottom: number(m.bottom ?? 0.75, { step: 0.05 }), left: number(m.left ?? 0.7, { step: 0.05 }), right: number(m.right ?? 0.7, { step: 0.05 }), header: number(m.header ?? 0.3, { step: 0.05 }), footer: number(m.footer ?? 0.3, { step: 0.05 }) };
  const centerH = check('Center horizontally', p.centerH), centerV = check('Center vertically', p.centerV);
  const header = input(p.header || ''), footer = input(p.footer || '');
  const area = refInput(p.area || '', false), titleRows = input(p.titleRows || '', { placeholder: 'e.g. $1:$1' }), titleCols = input(p.titleCols || '', { placeholder: 'e.g. $A:$A' });
  const grid = check('Gridlines', p.gridlines), headings = check('Row and column headings', p.headings), bw = check('Black and white', p.blackAndWhite);
  const order = radio('po', [['downThenOver', 'Down, then over'], ['overThenDown', 'Over, then down']], p.order || 'downThenOver');
  const t = tabs([
    { label: 'Page', body: el('div', { class: 'form' }, ...row('Orientation', orient), ...row('Scaling', scaleMode), ...row('Percent', scale), ...row('Pages wide', fitW), ...row('Pages tall (0 = automatic)', fitH), ...row('Paper size', paper)) },
    { label: 'Margins', body: el('div', { class: 'form' }, ...row('Top (in)', mg.top), ...row('Bottom (in)', mg.bottom), ...row('Left (in)', mg.left), ...row('Right (in)', mg.right), ...row('Header (in)', mg.header), ...row('Footer (in)', mg.footer), el('span'), centerH, el('span'), centerV) },
    { label: 'Header/Footer', body: el('div', { class: 'form' }, ...row('Header', header, 'Codes: &P page, &N pages, &D date, &T time, &F file, &A sheet. Sections: &L left, &C center, &R right.'), ...row('Footer', footer)) },
    { label: 'Sheet', body: el('div', { class: 'form' }, ...row('Print area', area), ...row('Rows to repeat at top', titleRows), ...row('Columns to repeat at left', titleCols), el('span'), grid, el('span'), headings, el('span'), bw, ...row('Page order', order)) },
  ]);
  t.show(tab);
  dialog({
    title: 'Page Setup', body: t, width: 560,
    buttons: [{
      label: 'OK', primary: true, onClick: async () => {
        const fit = scaleMode.value() === 'fit';
        const patch = {
          orientation: orient.value(), paper: +paper.value, scale: fit ? null : +scale.value, fitWidth: fit ? +fitW.value : null, fitHeight: fit ? +fitH.value : null,
          margins: Object.fromEntries(Object.entries(mg).map(([k, v]) => [k, +v.value])), centerH: centerH.input.checked, centerV: centerV.input.checked,
          header: header.value || null, footer: footer.value || null, area: area.value.replace(/\$/g, '') || null, titleRows: titleRows.value || null, titleCols: titleCols.value || null,
          gridlines: grid.input.checked, headings: headings.input.checked, blackAndWhite: bw.input.checked, order: order.value(),
        };
        await app.exec('sheetMeta', { sheet: app.grid.sheetId, key: 'print', patch });
      },
    }, { label: 'Cancel' }],
  });
}

// ------------------------------------------------------------- misc dialogs

export function seriesDialog() {
  const inWhat = radio('si', [['columns', 'Columns'], ['rows', 'Rows']], app.selRanges()[0][2] > app.selRanges()[0][0] ? 'columns' : 'rows');
  const type = radio('st', [['linear', 'Linear'], ['growth', 'Growth'], ['date', 'Date'], ['autofill', 'AutoFill']], 'linear');
  const unit = radio('su', [['day', 'Day'], ['weekday', 'Weekday'], ['month', 'Month'], ['year', 'Year']], 'day');
  const step = number(1, { step: 'any' }), stop = input('');
  dialog({
    title: 'Series', width: 440,
    body: el('div', { style: { display: 'grid', gridTemplateColumns: '1fr 1fr 1fr', gap: '12px' } }, el('div', {}, el('h3', { text: 'Series in' }), inWhat), el('div', {}, el('h3', { text: 'Type' }), type), el('div', {}, el('h3', { text: 'Date unit' }), unit), el('div', { class: 'form', style: { gridColumn: '1 / -1' } }, ...row('Step value', step), ...row('Stop value', stop))),
    buttons: [{ label: 'OK', primary: true, onClick: () => app.exec('series', { sheet: app.grid.sheetId, rect: app.selRanges()[0], in: inWhat.value(), type: type.value(), unit: unit.value(), step: +step.value, stop: stop.value === '' ? null : +stop.value }) }, { label: 'Cancel' }],
  });
}

export function pasteSpecial() {
  if (!app.clip) { messageBox('Paste Special', 'Copy cells in this workbook first.'); return; }
  const what = radio('pw', [['all', 'All'], ['formulas', 'Formulas'], ['values', 'Values'], ['formats', 'Formats'], ['comments', 'Comments and notes'], ['validation', 'Validation'], ['allNoBorders', 'All except borders'], ['colWidths', 'Column widths'], ['formulasFormats', 'Formulas and number formats'], ['valuesFormats', 'Values and number formats']], 'all');
  const op = radio('po2', [['none', 'None'], ['add', 'Add'], ['sub', 'Subtract'], ['mul', 'Multiply'], ['div', 'Divide']], 'none');
  const skip = check('Skip blanks', false), transpose = check('Transpose', false);
  dialog({
    title: 'Paste Special', width: 480,
    body: el('div', { style: { display: 'grid', gridTemplateColumns: '1fr 1fr', gap: '12px' } }, el('div', {}, el('h3', { text: 'Paste' }), what), el('div', {}, el('h3', { text: 'Operation' }), op, el('div', { style: { marginTop: '12px' } }, skip, transpose))),
    buttons: [{ label: 'Paste Link', left: true, onClick: () => app.pasteInternal('link') }, { label: 'OK', primary: true, onClick: () => app.pasteInternal(what.value(), { op: op.value(), skipBlanks: skip.input.checked, transpose: transpose.input.checked }) }, { label: 'Cancel' }],
  });
}

export function evaluateFormula() {
  const [r, c] = app.grid.sel.active;
  const box = el('div', { class: 'fn-desc', style: { fontFamily: 'Consolas, monospace', minHeight: '80px', whiteSpace: 'pre-wrap' } });
  const label = el('div', { class: 'hint' });
  let steps = [], i = 0;
  const show = () => { box.textContent = steps[i] || ''; label.textContent = `Step ${i + 1} of ${steps.length}`; };
  api('audit', { what: 'evaluate', sheet: app.grid.sheetId, r, c }).then((res) => { steps = res.steps; i = 0; if (!steps.length) box.textContent = 'The active cell does not contain a formula.'; else show(); });
  dialog({
    title: 'Evaluate Formula', width: 560, modal: false,
    body: el('div', { class: 'form one' }, el('div', { text: 'Reference: ' + app.sheet().name + '!' + a1(r, c) }), box, label),
    buttons: [{ label: 'Restart', onClick: () => { i = 0; show(); return true; } }, { label: 'Evaluate', primary: true, onClick: () => { if (i < steps.length - 1) i++; show(); return true; } }, { label: 'Close' }],
  });
}

export async function errorChecking() {
  const res = await api('audit', { what: 'errors', sheet: app.grid.sheetId, workbook: true });
  if (!res.items.length) { messageBox('Error Checking', 'The error check is complete for the entire sheet.'); return; }
  let i = 0;
  const where = el('div', { style: { fontWeight: 600 } }), formula = el('div', { class: 'fn-desc', style: { fontFamily: 'Consolas, monospace' } }), reason = el('p');
  const show = async () => {
    const it = res.items[i];
    where.textContent = `Error in cell ${it.sheetName}!${a1(it.r, it.c)} (${it.error})  ${i + 1} of ${res.items.length}`;
    formula.textContent = it.formula;
    reason.textContent = it.reason;
    await app.gotoCell(it.sheet, it.r, it.c);
  };
  show();
  dialog({
    title: 'Error Checking', width: 520, modal: false, body: el('div', { class: 'form one' }, where, formula, reason),
    buttons: [{ label: 'Show Calculation Steps...', left: true, onClick: () => { evaluateFormula(); return true; } }, { label: 'Previous', onClick: () => { i = (i - 1 + res.items.length) % res.items.length; show(); return true; } }, { label: 'Next', primary: true, onClick: () => { i = (i + 1) % res.items.length; show(); return true; } }, { label: 'Close' }],
  });
}

export function optionsDialog() {
  const st = app.state;
  const user = input(st.user);
  const theme = select([['system', 'Use system setting'], ['colorful', 'Colorful'], ['light', 'White'], ['dark', 'Dark Gray']], app.theme);
  const calc = radio('cm', [['auto', 'Automatic'], ['autoNoTables', 'Automatic except for data tables'], ['manual', 'Manual']], st.calcMode);
  const iter = check('Enable iterative calculation', st.iterative);
  const maxIter = number(st.maxIter, { min: 1, max: 32767 }), maxChange = number(st.maxChange, { step: 'any', min: 0 });
  const after = check('After pressing Enter, move selection down', app.prefs.enterMoves !== false);
  const autoComplete = check('Enable AutoComplete for cell values', app.prefs.autoComplete !== false);
  const t = tabs([
    { label: 'General', body: el('div', { class: 'form' }, ...row('User name', user, 'Shown on comments, notes and the change history'), ...row('Office Theme', theme)) },
    { label: 'Formulas', body: el('div', { class: 'form' }, el('label', { text: 'Workbook Calculation' }), calc, el('span'), iter, ...row('Maximum Iterations', maxIter), ...row('Maximum Change', maxChange)) },
    { label: 'Advanced', body: el('div', { class: 'form one' }, after, autoComplete) },
  ]);
  dialog({
    title: 'Options', body: t, width: 520,
    buttons: [{
      label: 'OK', primary: true, onClick: async () => {
        if (user.value.trim() && user.value.trim() !== st.user) await app.exec('file', { action: 'user', name: user.value.trim() });
        await app.exec('calc', { action: 'settings', mode: calc.value(), iterative: iter.input.checked, maxIter: +maxIter.value, maxChange: +maxChange.value });
        app.setTheme(theme.value);
        app.prefs.enterMoves = after.input.checked;
        app.prefs.autoComplete = autoComplete.input.checked;
        app.savePrefs();
      },
    }, { label: 'Cancel' }],
  });
}

export async function workbookStats() {
  const s = await api('bookStats', { sheet: app.grid.sheetId });
  const rowsT = [['Current sheet', ''], ['End of sheet', s.lastCell || '(empty)'], ['Cells with data', s.sheetCells], ['Formulas', s.sheetFormulas], ['Workbook', ''], ['Sheets', s.sheets], ['Cells with data', s.cells], ['Formulas', s.formulas], ['Tables', s.tables], ['PivotTables', s.pivots], ['Charts', s.charts], ['Other objects', s.objects - s.charts], ['Defined names', s.names], ['Queries', s.queries], ['Notes', s.notes], ['Comments', s.comments]];
  dialog({ title: 'Workbook Statistics', body: el('table', { class: 'dt' }, ...rowsT.map(([k, v]) => el('tr', {}, v === '' ? el('th', { text: k, colspan: '2' }) : el('td', { text: k }), v === '' ? null : el('td', { class: 'num', text: String(v) })))), buttons: [{ label: 'OK', primary: true }] });
}
