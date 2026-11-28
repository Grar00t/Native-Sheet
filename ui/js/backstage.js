// File tab: open, save, print, export, properties and account settings.

import { api, upload, downloadFile, quit } from './api.js';
import { el, toast, download, colName } from './util.js';
import { icon } from './icons.js';
import * as D from './dialogs.js';
import * as D2 from './dialogs2.js';

export class Backstage {
  constructor(app) {
    this.app = app;
    this.root = document.getElementById('backstage');
  }

  open(page = 'info') {
    this.root.hidden = false;
    const pages = [['home', 'Home'], ['new', 'New'], ['open', 'Open'], ['info', 'Info'], ['save', 'Save'], ['saveas', 'Save As'], ['download', 'Save a Copy'], ['print', 'Print'], ['share', 'Share'], ['export', 'Export']];
    const nav = el('nav', { class: 'bs-nav' }, el('button', { class: 'back', text: '←', title: 'Back', 'aria-label': 'Back', onclick: () => this.close() }),
      el('div', { class: 'wordmark', text: 'Native Sheet' }));
    const main = el('div', { class: 'bs-main' });
    const show = (p) => {
      [...nav.querySelectorAll('button[data-p]')].forEach((b) => b.classList.toggle('on', b.dataset.p === p));
      main.replaceChildren();
      this['page_' + p](main);
    };
    for (const [id, label] of pages) nav.append(el('button', { 'data-p': id, text: label, onclick: () => (id === 'save' ? this.save() : show(id)) }));
    nav.append(el('div', { class: 'grow' }), el('button', { 'data-p': 'account', text: 'Account', onclick: () => show('account') }), el('button', { text: 'Options', onclick: () => { this.close(); D.optionsDialog(); } }), el('button', { text: 'Close', onclick: () => this.closeWorkbook() }));
    this.root.replaceChildren(nav, main);
    this.root.onkeydown = (e) => { if (e.key === 'Escape') this.close(); };
    show(page);
    nav.querySelector('.back').focus();
  }

  close() { this.root.hidden = true; this.root.replaceChildren(); this.app.focusGrid(); }

  async confirmDiscard() {
    if (!this.app.state.dirty) return true;
    return D.confirmBox('Native Sheet', `Discard the changes to "${this.app.state.title}"?`, 'Discard', 'Cancel');
  }

  page_home(m) {
    m.append(el('h1', { text: 'Good to see you' }));
    this.page_new(m, true);
    m.append(el('h2', { text: 'Recent' }));
    this.recent(m);
  }

  page_new(m, embedded) {
    if (!embedded) m.append(el('h1', { text: 'New' }));
    m.append(el('div', { class: 'bs-tiles' }, el('div', { class: 'bs-tile', onclick: async () => { if (await this.confirmDiscard()) { await this.app.exec('file', { action: 'new' }); await this.app.reloadBook(); this.close(); } } }, el('div', { class: 'thumbnail' }), el('div', { text: 'Blank workbook' }))));
  }

  recent(m) {
    const list = el('div', { class: 'bs-list' });
    const rec = this.app.state.recent || [];
    if (!rec.length) list.append(el('p', { class: 'hint', text: 'Files you open or save appear here.' }));
    for (const p of rec) list.append(el('div', { class: 'row', onclick: () => this.openPath(p) }, el('span', { html: icon('open') , style: { width: '20px' } }), el('div', {}, el('div', { text: p.split(/[\\/]/).pop() }), el('small', { text: p }))));
    m.append(list);
  }

  async openPath(path) {
    if (!(await this.confirmDiscard())) return;
    if (await this.app.exec('file', { action: 'open', path })) { await this.app.reloadBook(); this.close(); }
  }

  page_open(m) {
    m.append(el('h1', { text: 'Open' }));
    const fileIn = el('input', { type: 'file', accept: '.xlsx,.csv,.tsv,.txt', hidden: true });
    fileIn.addEventListener('change', async () => {
      const f = fileIn.files[0];
      if (!f || !(await this.confirmDiscard())) return;
      try { await upload(f); await this.app.reloadBook(); this.close(); } catch (e) { toast(e.message, true); }
    });
    m.append(el('div', { style: { display: 'flex', gap: '8px', marginBottom: '12px' } }, el('button', { class: 'btn primary', text: 'Upload from this device...', onclick: () => fileIn.click() }), fileIn),
      el('p', { class: 'hint', text: 'Uploaded files open in Protected View. Files opened from a folder below are saved back to the same place.' }));
    m.append(el('h2', { text: 'Recent' }));
    this.recent(m);
    m.append(el('h2', { text: 'Browse this computer' }));
    this.browser(m, (path) => this.openPath(path));
  }

  // Folder browser backed by the listDir command.
  browser(m, onFile, saveName) {
    const pathIn = el('input', { class: 'field', style: { flex: 1 } });
    const list = el('div', { class: 'bs-list', style: { maxHeight: '46vh', overflow: 'auto', border: '1px solid var(--line-2)', borderRadius: '6px' } });
    let sep = '/';
    const load = async (path) => {
      try {
        const res = await api('listDir', { path });
        sep = res.sep;
        pathIn.value = res.path;
        const up = res.path.replace(/[\\/][^\\/]*[\\/]?$/, '') || sep;
        list.replaceChildren(el('div', { class: 'row', onclick: () => load(up) }, el('span', { text: '..' }), el('small', { text: 'Parent folder' })),
          ...res.entries.map((e) => el('div', { class: 'row', onclick: () => { const full = res.path.replace(/[\\/]$/, '') + sep + e.name; if (e.dir) load(full); else if (saveName) saveName.value = e.name; else onFile(full); } },
            el('span', { html: icon(e.dir ? 'open' : 'new'), style: { width: '20px' } }), el('span', { text: e.name }), e.size !== undefined ? el('small', { text: Math.ceil(e.size / 1024) + ' KB' }) : null)));
      } catch (err) { list.replaceChildren(el('p', { class: 'err', text: err.message })); }
    };
    pathIn.addEventListener('keydown', (e) => { if (e.key === 'Enter') load(pathIn.value); });
    m.append(el('div', { style: { display: 'flex', gap: '6px', marginBottom: '6px' } }, pathIn, el('button', { class: 'btn', text: 'Go', onclick: () => load(pathIn.value) })), list);
    const st = this.app.state;
    load(st.path ? st.path.replace(/[\\/][^\\/]*$/, '') : '');
    return { folder: () => pathIn.value, sep: () => sep };
  }

  async save() {
    const st = this.app.state;
    if (!st.path || !/\.xlsx$/i.test(st.path)) { this.open('saveas'); return; }
    if (await this.app.exec('file', { action: 'save' })) { toast('Saved to ' + st.path); this.close(); }
  }

  page_saveas(m, copy) {
    m.append(el('h1', { text: copy ? 'Save a Copy' : 'Save As' }));
    const st = this.app.state;
    const name = el('input', { class: 'field', value: (st.title || 'Book1') + '.xlsx', style: { flex: 1 } });
    const type = el('select', { class: 'field', style: { width: '220px' } }, el('option', { value: 'xlsx', text: 'Workbook (*.xlsx)' }), el('option', { value: 'csv', text: 'CSV UTF-8 (*.csv) - active sheet' }), el('option', { value: 'tsv', text: 'Text (Tab delimited) (*.tsv)' }));
    type.addEventListener('change', () => { name.value = name.value.replace(/\.[^.]*$/, '') + '.' + type.value; });
    const b = this.browser(m, () => {}, name);
    m.append(el('div', { style: { display: 'flex', gap: '6px', marginTop: '10px' } }, name, type, el('button', { class: 'btn primary', text: 'Save', onclick: async () => {
      const path = b.folder().replace(/[\\/]$/, '') + b.sep() + name.value;
      if (await this.app.exec('file', { action: copy ? 'saveCopy' : 'saveAs', path })) { toast('Saved to ' + path); await this.app.loadState(); this.close(); }
    } })));
    m.append(el('p', { class: 'hint', text: 'CSV and text formats keep only the values of the active sheet.' }));
  }

  page_download(m) {
    m.append(el('h1', { text: 'Save a Copy' }));
    m.append(el('div', { class: 'bs-tiles' },
      el('div', { class: 'bs-tile', onclick: () => this.download('xlsx') }, el('div', { html: icon('save'), style: { width: '40px', margin: '10px auto' } }), el('div', { text: 'Download a copy (.xlsx)' })),
      el('div', { class: 'bs-tile', onclick: () => this.download('csv') }, el('div', { html: icon('new'), style: { width: '40px', margin: '10px auto' } }), el('div', { text: 'Download as CSV (active sheet)' }))));
    m.append(el('h2', { text: 'Save a copy to a folder' }));
    this.page_saveas(m, true);
    m.querySelectorAll('h1')[1].remove();
  }

  async download(fmt) {
    try {
      const { blob, name } = await downloadFile(fmt);
      download(blob, name);
    } catch (e) { toast(e.message, true); }
  }

  page_export(m) {
    m.append(el('h1', { text: 'Export' }));
    m.append(el('div', { class: 'bs-tiles' },
      el('div', { class: 'bs-tile', onclick: () => this.download('csv') }, el('div', { text: 'CSV (comma delimited)' })),
      el('div', { class: 'bs-tile', onclick: () => this.download('tsv') }, el('div', { text: 'Text (tab delimited)' })),
      el('div', { class: 'bs-tile', onclick: () => this.open('print') }, el('div', { text: 'PDF (use Print and choose "Save as PDF")' }))));
  }

  page_share(m) {
    m.append(el('h1', { text: 'Share' }));
    m.append(el('p', { text: 'Open the workbook in another browser window on this computer to work on it together in real time.' }), el('button', { class: 'btn primary', text: 'Share...', onclick: () => { this.close(); D2.shareDialog(); } }));
  }

  async page_info(m) {
    const st = this.app.state;
    m.append(el('h1', { text: st.title }), el('p', { class: 'hint', text: st.path || 'Not saved to a file yet' }));
    const left = el('div');
    const block = (ic, title, desc, ...actions) => el('div', { class: 'bs-block' }, el('div', { class: 'big', html: icon(ic) }), el('div', {}, el('h2', { text: title, style: { margin: '0 0 4px' } }), el('p', { text: desc, style: { margin: '0 0 8px' } }), ...actions));
    left.append(
      block('protectbook', 'Protect Workbook', st.bookProtected ? 'The workbook structure is locked.' : 'Control what changes people can make to this workbook.',
        el('div', { style: { display: 'flex', gap: '6px', flexWrap: 'wrap' } },
          el('button', { class: 'btn', text: this.app.sheetProtected() ? 'Unprotect Current Sheet' : 'Protect Current Sheet', onclick: () => { this.close(); this.app.sheetProtected() ? D.unprotectSheet() : D.protectSheetDialog(); } }),
          el('button', { class: 'btn', text: st.bookProtected ? 'Unprotect Workbook Structure' : 'Protect Workbook Structure', onclick: () => { this.close(); D.protectWorkbook(); } }))),
      block('errorcheck', 'Inspect Workbook', 'Check for issues before sharing: accessibility problems, hidden sheets and comments.',
        el('div', { style: { display: 'flex', gap: '6px' } }, el('button', { class: 'btn', text: 'Check Accessibility', onclick: () => { this.close(); this.app.panes.accessibility(); } }), el('button', { class: 'btn', text: 'Workbook Statistics', onclick: () => { this.close(); D.workbookStats(); } }))),
      block('recover', 'Version History', 'Each save during this session keeps a version you can restore.', el('button', { class: 'btn', text: 'View Version History', onclick: () => { this.close(); this.app.panes.versions(); } })),
      block('save', 'AutoSave', st.autosave ? 'AutoSave is on: changes are written to the file a few seconds after you stop typing.' : 'Turn on AutoSave from the title bar after saving to a file.'));
    const props = st.props || {};
    const stats = await api('bookStats', { sheet: this.app.grid.sheetId });
    const field = (key, label, placeholder) => {
      const inp = el('input', { value: props[key] || '', placeholder, 'aria-label': label });
      inp.addEventListener('change', () => this.app.exec('props', { patch: { [key]: inp.value || null } }));
      return el('tr', {}, el('td', { text: label }), el('td', {}, inp));
    };
    const right = el('div', {}, el('h2', { text: 'Properties' }), el('table', { class: 'props' },
      el('tr', {}, el('td', { text: 'Size' }), el('td', { text: `${stats.cells} cells, ${stats.formulas} formulas` })),
      field('title', 'Title', 'Add a title'), field('subject', 'Subject', 'Add a subject'), field('keywords', 'Tags', 'Add tags'), field('category', 'Categories', 'Add a category'), field('description', 'Comments', 'Add comments'), field('creator', 'Author', 'Add an author'), field('company', 'Company', 'Add a company'),
      el('tr', {}, el('td', { text: 'Sheets' }), el('td', { text: String(stats.sheets) }))));
    m.append(el('div', { class: 'bs-info' }, left, right));
  }

  page_account(m) {
    m.append(el('h1', { text: 'Account' }));
    const st = this.app.state;
    const name = el('input', { class: 'field', value: st.user, style: { width: '260px' } });
    const theme = el('select', { class: 'field', style: { width: '260px' } }, ...[['system', 'Use system setting'], ['colorful', 'Colorful'], ['light', 'White'], ['dark', 'Dark Gray']].map(([v, t]) => el('option', { value: v, text: t })));
    theme.value = this.app.theme;
    theme.addEventListener('change', () => this.app.setTheme(theme.value));
    m.append(el('div', { class: 'form', style: { maxWidth: '520px' } },
      el('label', { text: 'User name' }), el('div', { style: { display: 'flex', gap: '6px' } }, name, el('button', { class: 'btn', text: 'Apply', onclick: async () => { if (await this.app.exec('file', { action: 'user', name: name.value.trim() })) toast('Name updated'); } })),
      el('label', { text: 'Office Theme' }), theme));
    m.append(el('h2', { text: 'About Native Sheet' }), el('p', { text: 'A self-contained spreadsheet that runs on this computer: a C engine with its own formula language, file formats and local web interface.' }));
  }

  async closeWorkbook() {
    if (this.app.state.dirty) {
      const save = await D.confirmBox('Native Sheet', `Do you want to save the changes you made to "${this.app.state.title}"?`, 'Save', "Don't Save");
      if (save) { await this.save(); if (this.app.state.dirty) return; }
    }
    if (await D.confirmBox('Close', 'Stop the Native Sheet server and close this window?', 'Close', 'Cancel')) {
      await quit().catch(() => {});
      document.body.replaceChildren(el('div', { class: 'gate' }, el('div', { class: 'gate-box' }, el('h1', { text: 'Native Sheet' }), el('p', { text: 'The server has stopped. You can close this tab.' }))));
    }
  }

  // ------------------------------------------------------------- print

  async page_print(m) {
    m.append(el('h1', { text: 'Print' }));
    const sheets = this.app.state.sheets.filter((s) => s.visibility === 0 && s.kind === 'work');
    const what = el('select', { class: 'field' }, el('option', { value: 'active', text: 'Print Active Sheet' }), el('option', { value: 'all', text: 'Print Entire Workbook' }), el('option', { value: 'selection', text: 'Print Selection' }));
    const preview = el('div', { class: 'print-preview' });
    const status = el('div', { class: 'hint' });
    const build = async () => {
      preview.replaceChildren(el('p', { text: 'Preparing pages...' }));
      const list = what.value === 'all' ? sheets : [this.app.sheet()];
      const pages = [];
      for (const sh of list) pages.push(...(await this.buildPages(sh, what.value === 'selection' ? this.app.selRanges()[0] : null)));
      preview.replaceChildren(...pages);
      status.textContent = pages.length + ' page(s)';
      return pages;
    };
    what.addEventListener('change', build);
    m.append(el('div', { class: 'print-wrap' },
      el('div', { class: 'form one' }, el('button', { class: 'btn primary', text: 'Print', style: { height: '44px' }, onclick: async () => { const pages = await build(); this.printPages(pages); } }),
        el('label', { text: 'Settings' }), what,
        el('button', { class: 'btn', text: 'Page Setup...', onclick: () => { this.close(); D.pageSetup(0); } }), status,
        el('p', { class: 'hint', text: 'Choose "Save as PDF" in the print dialog to export a PDF.' })),
      preview));
    build();
  }

  // Lays out one sheet as HTML pages, following the print settings.
  async buildPages(sheet, selection) {
    const info = await api('sheet', { sheet: sheet.id });
    const pr = info.meta.print || {};
    let layout = await api('printLayout', { sheet: sheet.id });
    if (selection) layout = { ...layout, pages: [selection] };
    const rows = new Map(info.rows.map((r) => [r[0], r]));
    const cols = new Map(info.cols.map((c) => [c[0], c]));
    const rh = (r) => { const d = rows.get(r); return d ? (d[2] ? 0 : d[1] || info.defRowH) : info.defRowH; };
    const cw = (c) => { const d = cols.get(c); return d ? (d[2] ? 0 : d[1] || info.defColW) : info.defColW; };
    const out = [];
    const total = layout.pages.length;
    let n = 0;
    for (const p of layout.pages) {
      n++;
      const view = await api('view', { sheet: sheet.id, rect: p });
      const styles = { ...info.styles, ...view.styles };
      const cells = new Map(view.cells.map((c) => [c.r * 16384 + c.c, c]));
      const scale = layout.scale || 1;
      const page = el('div', { class: 'page', style: { width: layout.pageW * 0.6 + 'px', height: layout.pageH * 0.6 + 'px' } });
      const inner = el('div', { style: { position: 'absolute', left: layout.margins.left * 0.6 + 'px', top: layout.margins.top * 0.6 + 'px', transform: `scale(${scale * 0.6})`, transformOrigin: '0 0' } });
      const table = el('table', { style: { borderCollapse: 'collapse', tableLayout: 'fixed', fontFamily: 'Calibri, Carlito, Arial, sans-serif' } });
      const cg = el('colgroup');
      if (pr.headings) cg.append(el('col', { style: { width: '36px' } }));
      for (let c = p[1]; c <= p[3]; c++) cg.append(el('col', { style: { width: cw(c) + 'px' } }));
      table.append(cg);
      if (pr.headings) table.append(el('tr', {}, el('td', {}), ...Array.from({ length: p[3] - p[1] + 1 }, (_, i) => el('td', { text: colName(p[1] + i), style: { textAlign: 'center', background: '#eee', border: '1px solid #bbb', fontSize: '10px' } }))));
      const merges = info.merges.filter((mg) => mg[0] >= p[0] && mg[2] <= p[2] && mg[1] >= p[1] && mg[3] <= p[3]);
      const covered = new Set();
      for (const mg of merges) for (let r = mg[0]; r <= mg[2]; r++) for (let c = mg[1]; c <= mg[3]; c++) if (r !== mg[0] || c !== mg[1]) covered.add(r * 16384 + c);
      for (let r = p[0]; r <= p[2]; r++) {
        const h = rh(r);
        if (!h) continue;
        const tr = el('tr', { style: { height: h + 'px' } });
        if (pr.headings) tr.append(el('td', { text: String(r + 1), style: { textAlign: 'center', background: '#eee', border: '1px solid #bbb', fontSize: '10px' } }));
        for (let c = p[1]; c <= p[3]; c++) {
          if (covered.has(r * 16384 + c)) continue;
          const cell = cells.get(r * 16384 + c);
          const stId = cell ? cell.s : 0;
          const st = styles[stId] || styles[0] || {};
          const td = el('td', { text: cell ? cell.v : '' });
          const mg = merges.find((x) => x[0] === r && x[1] === c);
          if (mg) { td.rowSpan = mg[2] - mg[0] + 1; td.colSpan = mg[3] - mg[1] + 1; }
          const bw = (b) => (b ? `${b.s === 'thick' ? 3 : b.s === 'medium' ? 2 : 1}px ${b.s === 'double' ? 'double' : b.s === 'dashed' ? 'dashed' : b.s === 'dotted' ? 'dotted' : 'solid'} ${b.c || '#000'}` : pr.gridlines ? '1px solid #d0d0d0' : 'none');
          const ha = st.ha && st.ha !== 'general' ? st.ha : cell && cell.k === 1 ? 'right' : cell && (cell.k === 3 || cell.k === 4) ? 'center' : 'left';
          Object.assign(td.style, {
            fontFamily: st.font ? `"${st.font}", Calibri, sans-serif` : '', fontSize: (st.size || 11) * 4 / 3 + 'px', fontWeight: st.b ? '700' : '400', fontStyle: st.i ? 'italic' : 'normal',
            textDecoration: (st.u ? 'underline ' : '') + (st.s ? 'line-through' : ''), color: pr.blackAndWhite ? '#000' : cell && cell.fc ? cell.fc : st.color || '#000',
            background: pr.blackAndWhite ? '#fff' : st.fill || '', textAlign: ['left', 'center', 'right', 'justify'].includes(ha) ? ha : 'left',
            verticalAlign: st.vat === 'top' ? 'top' : st.vat === 'center' ? 'middle' : 'bottom', whiteSpace: st.wrap ? 'pre-wrap' : 'pre', overflow: 'hidden',
            borderLeft: bw(st.bl), borderRight: bw(st.br), borderTop: bw(st.bt), borderBottom: bw(st.bb), padding: '0 3px', paddingLeft: (st.indent || 0) * 9 + 3 + 'px',
          });
          tr.append(td);
        }
        table.append(tr);
      }
      inner.append(table);
      page.append(inner);
      const hf = (text, top) => {
        if (!text) return null;
        const now = new Date();
        const sub = (s) => s.replace(/&P/g, String(n)).replace(/&N/g, String(total)).replace(/&D/g, now.toLocaleDateString()).replace(/&T/g, now.toLocaleTimeString()).replace(/&F/g, this.app.state.title).replace(/&A/g, sheet.name).replace(/&&/g, '&');
        const parts = { L: '', C: '', R: '' };
        let cur = 'C';
        for (const seg of text.split(/(&[LCR])/)) { if (/^&[LCR]$/.test(seg)) cur = seg[1]; else parts[cur] += seg; }
        const bar = el('div', { class: 'hf', style: top ? { top: (pr.margins ? pr.margins.header || 0.3 : 0.3) * 96 * 0.6 + 'px' } : { bottom: (pr.margins ? pr.margins.footer || 0.3 : 0.3) * 96 * 0.6 + 'px' } }, el('span', { text: sub(parts.L) }), el('span', { text: sub(parts.C) }), el('span', { text: sub(parts.R) }));
        return bar;
      };
      const h = hf(pr.header, true), f = hf(pr.footer, false);
      if (h) page.append(h);
      if (f) page.append(f);
      out.push(page);
    }
    if (!out.length) out.push(el('div', { class: 'page', style: { width: layout.pageW * 0.6 + 'px', height: layout.pageH * 0.6 + 'px' } }, el('p', { text: `${sheet.name}: nothing to print`, style: { padding: '20px', color: '#666' } })));
    return out;
  }

  printPages(pages) {
    let root = document.getElementById('print-root');
    if (!root) { root = el('div', { id: 'print-root' }); document.body.append(root); }
    root.replaceChildren(...pages.map((p) => {
      const c = p.cloneNode(true);
      // Print at full size: undo the 60% preview scale.
      c.style.width = parseFloat(p.style.width) / 0.6 + 'px';
      c.style.height = parseFloat(p.style.height) / 0.6 + 'px';
      const inner = c.firstChild;
      if (inner && inner.style) {
        inner.style.left = parseFloat(inner.style.left) / 0.6 + 'px';
        inner.style.top = parseFloat(inner.style.top) / 0.6 + 'px';
        inner.style.transform = inner.style.transform.replace(/scale\(([\d.]+)\)/, (_, s) => `scale(${(+s / 0.6).toFixed(4)})`);
      }
      for (const hf of c.querySelectorAll('.hf')) {
        if (hf.style.top) hf.style.top = parseFloat(hf.style.top) / 0.6 + 'px';
        if (hf.style.bottom) hf.style.bottom = parseFloat(hf.style.bottom) / 0.6 + 'px';
      }
      c.style.boxShadow = 'none';
      c.style.breakAfter = 'page';
      return c;
    }));
    window.print();
  }
}

