// Dialogs for the Insert and Data tabs, what-if analysis, analysis tools,
// queries, macros and objects.

import { api, sessionLink } from './api.js';
import { el, rectA1, colName, parseRange, toast, quoteSheet } from './util.js';
import { dialog, row, input, number, check, select, radio, refInput, tabs, messageBox, confirmBox } from './dialogs.js';
import { CHART_TYPES, chartThumb } from './charts.js';

let app;
export function initDialogs2(a) { app = a; }

// ------------------------------------------------------------------ charts

export function insertChartDialog(family) {
  const families = [...new Set(CHART_TYPES.map((t) => t.family))];
  let chosen = CHART_TYPES.find((t) => t.family === family) || CHART_TYPES[0];
  const famList = el('div', { class: 'listbox', style: { height: '340px' } });
  const tiles = el('div', { class: 'menu-grid', style: { gridTemplateColumns: 'repeat(3, 1fr)' } });
  const name = el('div', { class: 'hint' });
  const showFamily = (f) => {
    [...famList.children].forEach((x) => x.classList.toggle('on', x.textContent === f));
    tiles.replaceChildren(...CHART_TYPES.filter((t) => t.family === f).map((t) => {
      const tile = el('div', { class: 'tile' + (t === chosen ? ' on' : ''), title: t.name }, chartThumb(t.id), el('span', { text: t.name }));
      tile.addEventListener('click', () => { chosen = t; [...tiles.children].forEach((x) => x.style.outline = ''); tile.style.outline = '2px solid var(--accent)'; name.textContent = t.name; });
      tile.addEventListener('dblclick', () => { chosen = t; d.el.querySelector('.btn.primary').click(); });
      return tile;
    }));
  };
  for (const f of families) famList.append(el('div', { class: 'li', text: f, onclick: () => showFamily(f) }));
  showFamily(chosen.family);
  const range = refInput(app.selectionRef(true));
  const d = dialog({
    title: 'Insert Chart', width: 720,
    body: el('div', {}, el('div', { style: { display: 'grid', gridTemplateColumns: '170px 1fr', gap: '12px' } }, famList, el('div', {}, tiles, name)), el('div', { class: 'form', style: { marginTop: '10px' } }, ...row('Data range', range))),
    buttons: [{ label: 'OK', primary: true, onClick: () => insertChart(chosen.id, range.value) }, { label: 'Cancel' }],
  });
}

export async function insertChart(type, range) {
  let ref = range || app.selectionRef(true);
  const rc = app.selRanges()[0];
  if (!range && rc[0] === rc[2] && rc[1] === rc[3]) {
    const reg = await api('region', { sheet: app.grid.sheetId, r: rc[0], c: rc[1] });
    ref = quoteSheet(app.sheet().name) + '!' + rectA1(reg.rect);
  }
  const res = await app.objects.add({ type: 'chart', chartType: type, range: ref, w: 480, h: 290 });
  if (res) app.panes.maybeRefresh();
}

export function chartTypeChange(o) {
  const tiles = el('div', { class: 'menu-grid', style: { gridTemplateColumns: 'repeat(5, 1fr)', maxHeight: '420px', overflow: 'auto' } });
  for (const t of CHART_TYPES) {
    const tile = el('div', { class: 'tile', title: t.name }, chartThumb(t.id), el('span', { text: t.name }));
    tile.addEventListener('click', () => { app.objects.update(o.id, { chartType: t.id }); d.close(); });
    tiles.append(tile);
  }
  const d = dialog({ title: 'Change Chart Type', width: 760, body: tiles, buttons: [{ label: 'Cancel' }] });
}

export function selectChartData(o) {
  const range = refInput(o.range || '');
  const by = radio('cb', [['', 'Automatic'], ['cols', 'Series in columns'], ['rows', 'Series in rows']], o.by || '');
  dialog({
    title: 'Select Data Source', width: 480, body: el('div', { class: 'form' }, ...row('Chart data range', range), ...row('Series', by)),
    buttons: [{ label: 'OK', primary: true, onClick: () => app.objects.update(o.id, { range: range.value, by: by.value() || null, pivot: null }) }, { label: 'Cancel' }],
  });
}

export function moveChart(o) {
  const where = radio('mc', [['sheet', 'New sheet'], ['object', 'Object in']], 'sheet');
  const name = input('Chart1');
  const target = select(app.state.sheets.filter((s) => s.kind === 'work').map((s) => [String(s.id), s.name]), String(app.grid.sheetId));
  dialog({
    title: 'Move Chart', width: 420, body: el('div', { class: 'form' }, ...row('Choose where', where), ...row('New sheet name', name), ...row('Object in', target)),
    buttons: [{
      label: 'OK', primary: true, onClick: async () => {
        const copy = { ...o };
        delete copy.id;
        if (where.value() === 'sheet') {
          const res = await app.exec('sheetOp', { action: 'add', name: name.value, kind: 'chart' });
          if (!res) return true;
          await app.exec('object', { sheet: res.sheet, action: 'add', obj: { ...copy, anchorRef: 'A1', dx: 0, dy: 0 } });
        } else {
          if (+target.value === app.grid.sheetId) return;
          await app.exec('object', { sheet: +target.value, action: 'add', obj: copy });
        }
        await app.exec('object', { sheet: app.grid.sheetId, action: 'delete', ids: [o.id] });
        await app.refreshAll();
      },
    }, { label: 'Cancel' }],
  });
}

// ------------------------------------------------------------------ tables

export async function createTableDialog(style) {
  const rc = app.selRanges()[0];
  let rect = rc, header = true;
  if (rc[0] === rc[2] && rc[1] === rc[3]) {
    const reg = await api('region', { sheet: app.grid.sheetId, r: rc[0], c: rc[1] });
    rect = reg.rect;
    header = reg.header;
  }
  const where = refInput(rectA1(rect), false);
  const hdr = check('My table has headers', header);
  dialog({
    title: 'Create Table', width: 380, body: el('div', { class: 'form one' }, el('label', { text: 'Where is the data for your table?' }), where, hdr),
    buttons: [{
      label: 'OK', primary: true, onClick: async () => {
        const r = parseRange(where.value);
        if (!r) throw new Error('The reference is not valid.');
        const res = await app.exec('table', { action: 'create', sheet: app.grid.sheetId, rect: r, header: hdr.input.checked, style: style || 'TableStyleMedium2' });
        if (res) app.grid.setSelection([res.rect], [res.rect[0], res.rect[1]]);
      },
    }, { label: 'Cancel' }],
  });
}

// --------------------------------------------------------------- PivotTable

export async function pivotDialog(recommended) {
  const rc = app.selRanges()[0];
  let src = app.selectionRef(true);
  const table = app.tableAt(rc[0], rc[1]);
  if (table) src = table.name;
  else if (rc[0] === rc[2] && rc[1] === rc[3]) {
    const reg = await api('region', { sheet: app.grid.sheetId, r: rc[0], c: rc[1] });
    src = quoteSheet(app.sheet().name) + '!' + rectA1(reg.rect);
  }
  const source = refInput(src);
  const dest = radio('pd', [['new', 'New Worksheet'], ['existing', 'Existing Worksheet']], 'new');
  const loc = refInput('');
  const body = el('div', { class: 'form' }, ...row('Table/Range', source), ...row('Place the PivotTable', dest), ...row('Location', loc));
  dialog({
    title: recommended ? 'Recommended PivotTables' : 'Create PivotTable', width: 520, body,
    buttons: [{
      label: 'OK', primary: true, onClick: async () => {
        const spec = { source: source.value };
        // Recommended: the first text column by the first numeric column.
        const data = await api('chartData', { sheet: app.grid.sheetId, range: source.value }).catch(() => null);
        const header = data && data.matrix ? data.matrix[0] : [];
        spec.cacheFields = header.filter((h) => h !== null).map(String);
        if (recommended && data && data.matrix && data.matrix.length > 1) {
          const second = data.matrix[1];
          const ti = second.findIndex((v) => typeof v === 'string'), ni = second.findIndex((v) => typeof v === 'number');
          if (ti >= 0) spec.rows = [String(header[ti])];
          if (ni >= 0) spec.values = [{ field: String(header[ni]), fn: 'sum' }];
        }
        if (dest.value() === 'existing') {
          const { sheet, ref } = splitTarget(loc.value);
          const r = parseRange(ref);
          if (!r || !sheet) throw new Error('Enter a destination cell such as Sheet1!H2.');
          spec.sheet = sheet.id;
          spec.r = r[0];
          spec.c = r[1];
        }
        const res = await app.exec('pivot', { action: 'create', spec });
        if (!res) return true;
        await app.loadPivots();
        await app.refreshAll();
        app.panes.pivotFields(res.pivot.id);
      },
    }, { label: 'Cancel' }],
  });
}

function splitTarget(text) {
  const t = text.trim();
  const bang = t.lastIndexOf('!');
  let name = bang > 0 ? t.slice(0, bang) : null;
  if (name && name.startsWith("'")) name = name.slice(1, -1).replace(/''/g, "'");
  return { sheet: name ? app.sheetByName(name) : app.sheet(), ref: bang > 0 ? t.slice(bang + 1) : t };
}

// ---------------------------------------------------------------- data tools

export async function removeDuplicatesDialog() {
  const reg = await app.sortRegion();
  const rect = reg.rect;
  const header = check('My data has headers', reg.header);
  const list = el('div', { class: 'listbox', style: { maxHeight: '240px', padding: '4px' } });
  const boxes = [];
  const fill = () => {
    list.replaceChildren();
    boxes.length = 0;
    for (let c = rect[1]; c <= rect[3]; c++) {
      const cell = app.grid.cell(rect[0], c);
      const b = check(header.input.checked && cell ? cell.v : 'Column ' + colName(c), true);
      b.col = c;
      boxes.push(b);
      list.append(b);
    }
  };
  header.input.addEventListener('change', fill);
  fill();
  dialog({
    title: 'Remove Duplicates', width: 420,
    body: el('div', { class: 'form one' }, el('p', { text: 'Select one or more columns that contain duplicates (' + rectA1(rect) + ').' }), el('div', { style: { display: 'flex', gap: '6px' } }, el('button', { class: 'btn small', text: 'Select All', onclick: () => boxes.forEach((b) => { b.input.checked = true; }) }), el('button', { class: 'btn small', text: 'Unselect All', onclick: () => boxes.forEach((b) => { b.input.checked = false; }) })), header, list),
    buttons: [{
      label: 'OK', primary: true, onClick: async () => {
        const cols = boxes.filter((b) => b.input.checked).map((b) => b.col);
        if (!cols.length) throw new Error('Select at least one column.');
        const res = await app.exec('removeDuplicates', { sheet: app.grid.sheetId, rect, cols, header: header.input.checked });
        if (res) messageBox('Remove Duplicates', `${res.removed} duplicate value(s) found and removed; ${res.remaining} unique value(s) remain.`);
      },
    }, { label: 'Cancel' }],
  });
}

export function textToColumnsDialog() {
  const kind = radio('tk', [['delimited', 'Delimited: characters such as commas or tabs separate each field'], ['fixed', 'Fixed width: fields are aligned in columns with spaces']], 'delimited');
  const tab = check('Tab', true), semi = check('Semicolon', false), comma = check('Comma', false), space = check('Space', false), other = check('Other', false);
  const otherCh = input('', { maxlength: 1, style: { width: '40px' } });
  const consecutive = check('Treat consecutive delimiters as one', false);
  const qualifier = select([['"', '"'], ["'", "'"], ['', '{none}']], '"');
  const widths = input('', { placeholder: 'Field widths, e.g. 5, 10, 8' });
  const dest = refInput(app.selectionRef(false), false);
  dialog({
    title: 'Convert Text to Columns', width: 520,
    body: el('div', { class: 'form' }, ...row('Data type', kind), el('label', { text: 'Delimiters' }), el('div', { style: { display: 'flex', flexWrap: 'wrap', gap: '8px', alignItems: 'center' } }, tab, semi, comma, space, other, otherCh), el('span'), consecutive, ...row('Text qualifier', qualifier), ...row('Fixed widths', widths), ...row('Range', dest)),
    buttons: [{
      label: 'Finish', primary: true, onClick: async () => {
        let d = '';
        if (tab.input.checked) d += '\t';
        if (semi.input.checked) d += ';';
        if (comma.input.checked) d += ',';
        if (space.input.checked) d += ' ';
        if (other.input.checked && otherCh.value) d += otherCh.value;
        const r = parseRange(dest.value);
        if (!r) throw new Error('The range is not valid.');
        const body = { sheet: app.grid.sheetId, rect: r, delimiters: d || '\t', consecutive: consecutive.input.checked, qualifier: qualifier.value };
        if (kind.value() === 'fixed') {
          body.widths = widths.value.split(/[,\s]+/).map(Number).filter((x) => x > 0);
          if (!body.widths.length) throw new Error('Enter the field widths.');
        }
        await app.exec('textToColumns', body);
      },
    }, { label: 'Cancel' }],
  });
}

export async function subtotalDialog() {
  const reg = await app.sortRegion();
  const rect = reg.rect;
  const names = [];
  for (let c = rect[1]; c <= rect[3]; c++) { const cell = app.grid.cell(rect[0], c); names.push([String(c), cell ? cell.v : 'Column ' + colName(c)]); }
  const group = select(names, names[0][0]);
  const fn = select([['9', 'Sum'], ['3', 'Count'], ['1', 'Average'], ['4', 'Max'], ['5', 'Min'], ['6', 'Product'], ['2', 'Count Numbers'], ['7', 'StdDev'], ['8', 'StdDevp'], ['10', 'Var'], ['11', 'Varp']], '9');
  const list = el('div', { class: 'listbox', style: { maxHeight: '160px', padding: '4px' } });
  const boxes = names.map(([c, n], i) => { const b = check(n, i === names.length - 1); b.col = +c; list.append(b); return b; });
  const replace = check('Replace current subtotals', true), below = check('Summary below data', true);
  dialog({
    title: 'Subtotal', width: 420,
    body: el('div', { class: 'form one' }, el('label', { text: 'At each change in:' }), group, el('label', { text: 'Use function:' }), fn, el('label', { text: 'Add subtotal to:' }), list, replace, below, el('p', { class: 'hint', text: 'Sort the data by the grouping column first.' })),
    buttons: [
      { label: 'Remove All', left: true, onClick: () => app.exec('subtotal', { sheet: app.grid.sheetId, rect, remove: true }) },
      { label: 'OK', primary: true, onClick: () => app.exec('subtotal', { sheet: app.grid.sheetId, rect, groupCol: +group.value, fn: +fn.value, cols: boxes.filter((b) => b.input.checked).map((b) => b.col), replace: replace.input.checked, below: below.input.checked }) },
      { label: 'Cancel' }],
  });
}

export function consolidateDialog() {
  const fn = select([['9', 'Sum'], ['2', 'Count'], ['1', 'Average'], ['4', 'Max'], ['5', 'Min'], ['6', 'Product'], ['7', 'StdDev'], ['10', 'Var']], '9');
  const ref = refInput('');
  const list = el('select', { class: 'field', size: 6, style: { height: '110px' } });
  const top = check('Top row', true), left = check('Left column', true);
  dialog({
    title: 'Consolidate', width: 480,
    body: el('div', { class: 'form one' }, el('label', { text: 'Function' }), fn, el('label', { text: 'Reference' }), ref,
      el('div', { style: { display: 'flex', gap: '6px' } }, el('button', { class: 'btn small', text: 'Add', onclick: () => { if (ref.value) { list.append(el('option', { text: ref.value })); ref.value = ''; } } }), el('button', { class: 'btn small', text: 'Delete', onclick: () => { if (list.selectedIndex >= 0) list.remove(list.selectedIndex); } })),
      el('label', { text: 'All references' }), list, el('label', { text: 'Use labels in' }), top, left, el('p', { class: 'hint', text: 'The result is written at the active cell.' })),
    buttons: [{
      label: 'OK', primary: true, onClick: async () => {
        const refs = [...list.options].map((o) => o.text);
        if (!refs.length) throw new Error('Add at least one reference.');
        const [r, c] = app.grid.sel.active;
        await app.exec('consolidate', { sheet: app.grid.sheetId, r, c, refs, fn: +fn.value, top: top.input.checked, left: left.input.checked });
      },
    }, { label: 'Cancel' }],
  });
}

// ---------------------------------------------------------------- what-if

export function goalSeekDialog() {
  const set = refInput(app.selectionRef(true)), to = input(''), by = refInput('');
  dialog({
    title: 'Goal Seek', width: 380, body: el('div', { class: 'form' }, ...row('Set cell', set), ...row('To value', to), ...row('By changing cell', by)),
    buttons: [{
      label: 'OK', primary: true, onClick: async () => {
        if (to.value === '' || isNaN(+to.value)) throw new Error('Enter a number to reach.');
        const res = await app.exec('goalSeek', { set: set.value, value: +to.value, by: by.value });
        if (res) messageBox('Goal Seek Status', `Goal Seeking with cell ${set.value} found a solution.\n\nTarget value: ${to.value}\nCurrent value: ${res.result}\nChanging cell: ${res.value}`);
      },
    }, { label: 'Cancel' }],
  });
}

export function dataTableDialog() {
  const rowIn = refInput(''), colIn = refInput('');
  dialog({
    title: 'Data Table', width: 380,
    body: el('div', { class: 'form' }, ...row('Row input cell', rowIn), ...row('Column input cell', colIn), el('p', { class: 'hint full', text: 'Select the table first: the formula(s) in the top row or left column and the input values beside them. Results are written as values.' })),
    buttons: [{ label: 'OK', primary: true, onClick: () => app.exec('dataTable', { sheet: app.grid.sheetId, rect: app.selRanges()[0], rowInput: rowIn.value, colInput: colIn.value }) }, { label: 'Cancel' }],
  });
}

export function scenarioManager() {
  const list = el('select', { class: 'field', size: 8, style: { height: '150px' } });
  const info = el('div', { class: 'hint' });
  const fill = () => {
    const sc = app.bookMeta.scenarios || [];
    list.replaceChildren(...sc.map((s) => el('option', { value: s.name, text: s.name })));
    if (!sc.length) info.textContent = 'No scenarios defined. Choose Add to add scenarios.';
  };
  list.addEventListener('change', () => {
    const s = (app.bookMeta.scenarios || []).find((x) => x.name === list.value);
    info.textContent = s ? `Changing cells: ${s.cells}\nValues: ${s.values.join(', ')}${s.comment ? '\nComment: ' + s.comment : ''}` : '';
    info.style.whiteSpace = 'pre-wrap';
  });
  fill();
  const edit = (s) => {
    const name = input(s ? s.name : ''), cells = refInput(s ? s.cells : app.selectionRef(true)), comment = input(s ? s.comment : 'Created by ' + app.state.user), values = input(s ? s.values.join(', ') : '');
    dialog({
      title: s ? 'Edit Scenario' : 'Add Scenario', width: 460,
      body: el('div', { class: 'form' }, ...row('Scenario name', name), ...row('Changing cells', cells), ...row('Values', values, 'Comma-separated, in reading order. Leave empty to use the current values.'), ...row('Comment', comment)),
      buttons: [{
        label: 'OK', primary: true, onClick: async () => {
          const vals = values.value.trim() ? values.value.split(',').map((x) => x.trim()) : undefined;
          if (await app.exec('scenario', { action: s ? 'update' : 'add', name: name.value, cells: cells.value, values: vals, comment: comment.value })) { await app.loadBookMeta(); fill(); }
        },
      }, { label: 'Cancel' }],
    });
  };
  dialog({
    title: 'Scenario Manager', width: 520,
    body: el('div', { style: { display: 'grid', gridTemplateColumns: '1fr 120px', gap: '10px' } }, el('div', {}, list, info),
      el('div', { style: { display: 'flex', flexDirection: 'column', gap: '6px' } },
        el('button', { class: 'btn', text: 'Add...', onclick: () => edit() }),
        el('button', { class: 'btn', text: 'Delete', onclick: async () => { if (list.value && (await app.exec('scenario', { action: 'delete', name: list.value }))) { await app.loadBookMeta(); fill(); } } }),
        el('button', { class: 'btn', text: 'Edit...', onclick: () => { const s = (app.bookMeta.scenarios || []).find((x) => x.name === list.value); if (s) edit(s); } }),
        el('button', { class: 'btn', text: 'Summary...', onclick: async () => {
          const result = await (await import('./dialogs.js')).promptBox('Scenario Summary', 'Result cells', app.selectionRef(true));
          if (result !== null) await app.exec('scenario', { action: 'summary', result });
        } }))),
    buttons: [{ label: 'Show', onClick: async () => { if (list.value) await app.exec('scenario', { action: 'show', name: list.value }); return true; } }, { label: 'Close', primary: true }],
  });
}

export function solverDialog() {
  const saved = app.bookMeta.solver || {};
  const obj = refInput(saved.objective || app.selectionRef(true));
  const goal = radio('sg', [['max', 'Max'], ['min', 'Min'], ['value', 'Value Of']], saved.goal || 'max');
  const target = number(saved.value || 0, { step: 'any' });
  const vars = refInput(saved.vars || '');
  const cons = el('select', { class: 'field', size: 6, style: { height: '120px' } });
  const list = [...(saved.constraints || [])];
  const fillCons = () => cons.replaceChildren(...list.map((c, i) => el('option', { value: String(i), text: `${c.ref} ${c.op} ${c.op === 'int' || c.op === 'bin' ? '' : c.rhs}` })));
  fillCons();
  const nonneg = check('Make Unconstrained Variables Non-Negative', saved.nonneg !== false);
  const method = select([['grg', 'GRG Nonlinear'], ['simplex', 'Simplex LP'], ['evolutionary', 'Evolutionary']], saved.method || 'grg');
  const report = check('Create an Answer Report', false);
  const addCon = (existing, index) => {
    const ref = refInput(existing ? existing.ref : ''), op = select(['<=', '=', '>=', 'int', 'bin'], existing ? existing.op : '<='), rhs = input(existing ? existing.rhs : '');
    dialog({
      title: existing ? 'Change Constraint' : 'Add Constraint', width: 520,
      body: el('div', { style: { display: 'grid', gridTemplateColumns: '1fr 70px 1fr', gap: '6px' } }, ref, op, rhs),
      buttons: [{
        label: 'OK', primary: true, onClick: () => {
          if (!ref.value) throw new Error('Enter a cell reference.');
          const c = { ref: ref.value, op: op.value, rhs: rhs.value || '0' };
          if (existing) list[index] = c; else list.push(c);
          fillCons();
        },
      }, { label: 'Cancel' }],
    });
  };
  dialog({
    title: 'Solver Parameters', width: 600,
    body: el('div', { class: 'form' }, ...row('Set Objective', obj), ...row('To', el('div', { style: { display: 'flex', gap: '10px', alignItems: 'center' } }, goal, target)), ...row('By Changing Variable Cells', vars),
      el('label', { text: 'Subject to the Constraints' }), el('div', {}, cons, el('div', { style: { display: 'flex', gap: '6px', marginTop: '4px' } },
        el('button', { class: 'btn small', text: 'Add', onclick: () => addCon() }),
        el('button', { class: 'btn small', text: 'Change', onclick: () => { const i = cons.selectedIndex; if (i >= 0) addCon(list[i], i); } }),
        el('button', { class: 'btn small', text: 'Delete', onclick: () => { const i = cons.selectedIndex; if (i >= 0) { list.splice(i, 1); fillCons(); } } }),
        el('button', { class: 'btn small', text: 'Reset All', onclick: () => { list.length = 0; fillCons(); } }))),
      el('span'), nonneg, ...row('Select a Solving Method', method), el('span'), report,
      el('p', { class: 'hint full', text: 'Simplex LP solves linear problems exactly (with integer and binary constraints by branch and bound). GRG Nonlinear minimises a penalised objective for smooth problems. Evolutionary searches within the bounds you set with constraints.' })),
    buttons: [{
      label: 'Solve', primary: true, onClick: async () => {
        const spec = { objective: obj.value, goal: goal.value(), value: +target.value, vars: vars.value, constraints: list, nonneg: nonneg.input.checked, method: method.value, report: report.input.checked };
        const res = await app.exec('solver', { spec });
        if (!res) return true;
        const r = res.result;
        const ok = r.status === 'optimal' || r.status === 'converged';
        await app.loadBookMeta();
        const keep = await confirmBox('Solver Results', `${r.message}\n\nObjective: ${r.objective}`, ok ? 'Keep Solver Solution' : 'OK', ok ? 'Restore Original Values' : 'Close');
        if (ok && !keep) await app.exec('undo', {});
        if (r.reportSheet) await app.refreshAll();
      },
    }, { label: 'Close' }],
  });
}

export function forecastDialog() {
  const rc = app.selRanges()[0];
  const tl = refInput(quoteSheet(app.sheet().name) + '!' + rectA1([rc[0], rc[1], rc[2], rc[1]]));
  const vals = refInput(quoteSheet(app.sheet().name) + '!' + rectA1([rc[0], Math.min(rc[3], rc[1] + 1), rc[2], Math.min(rc[3], rc[1] + 1)]));
  const end = input('');
  const ci = number(95, { min: 1, max: 99 });
  const season = select([['0', 'Detect automatically'], ['1', 'None'], ['4', '4'], ['7', '7'], ['12', '12'], ['24', '24'], ['52', '52']], '0');
  dialog({
    title: 'Create Forecast Worksheet', width: 480,
    body: el('div', { class: 'form' }, ...row('Timeline range', tl), ...row('Values range', vals), ...row('Forecast end', end, 'A timeline value (number or date serial); empty = one third of the history'), ...row('Confidence interval (%)', ci), ...row('Seasonality', season)),
    buttons: [{
      label: 'Create', primary: true, onClick: async () => {
        const spec = { timeline: tl.value, values: vals.value, confidence: +ci.value / 100, seasonality: +season.value };
        if (end.value.trim()) spec.end = isNaN(+end.value) ? (await api('formatValue', { value: end.value, fmt: '0' })).text * 1 : +end.value;
        const res = await app.exec('analysis', { kind: 'forecast', spec });
        if (res) await app.refreshAll();
      },
    }, { label: 'Cancel' }],
  });
}

const TOOLS = [
  ['anova1', 'Anova: Single Factor'], ['anova2', 'Anova: Two-Factor Without Replication'], ['correlation', 'Correlation'], ['covariance', 'Covariance'],
  ['descriptive', 'Descriptive Statistics'], ['expSmoothing', 'Exponential Smoothing'], ['ftest', 'F-Test Two-Sample for Variances'], ['fourier', 'Fourier Analysis'],
  ['histogram', 'Histogram'], ['movingAverage', 'Moving Average'], ['random', 'Random Number Generation'], ['rank', 'Rank and Percentile'],
  ['regression', 'Regression'], ['sampling', 'Sampling'], ['ttestPaired', 't-Test: Paired Two Sample for Means'], ['ttestEqual', 't-Test: Two-Sample Assuming Equal Variances'],
  ['ttestUnequal', 't-Test: Two-Sample Assuming Unequal Variances'], ['ztest', 'z-Test: Two Sample for Means'],
];

export function dataAnalysisDialog() {
  const list = el('select', { class: 'field', size: 12, style: { height: '240px' } }, ...TOOLS.map(([v, t]) => el('option', { value: v, text: t })));
  list.selectedIndex = 4;
  list.addEventListener('dblclick', () => { d.close(); toolDialog(list.value); });
  const d = dialog({ title: 'Data Analysis', width: 420, body: el('div', { class: 'form one' }, el('label', { text: 'Analysis Tools' }), list), buttons: [{ label: 'OK', primary: true, onClick: () => toolDialog(list.value) }, { label: 'Cancel' }] });
}

function toolDialog(tool) {
  const name = TOOLS.find((t) => t[0] === tool)[1];
  const f = {};
  const form = el('div', { class: 'form' });
  const add = (key, label, ctl, hint) => { f[key] = ctl; form.append(...row(label, ctl, hint)); };
  const sel = app.selectionRef(true);
  if (['ttestPaired', 'ttestEqual', 'ttestUnequal', 'ztest', 'ftest'].includes(tool)) {
    add('input1', 'Variable 1 Range', refInput(sel));
    add('input2', 'Variable 2 Range', refInput(''));
    if (tool !== 'ftest') add('hypothesis', 'Hypothesized Mean Difference', number(0, { step: 'any' }));
    if (tool === 'ztest') { add('variance1', 'Variable 1 Variance (known)', number(1, { step: 'any' })); add('variance2', 'Variable 2 Variance (known)', number(1, { step: 'any' })); }
    add('labels', '', check('Labels', false));
    add('alpha', 'Alpha', number(0.05, { step: 'any' }));
  } else if (tool === 'regression') {
    add('y', 'Input Y Range', refInput(''));
    add('x', 'Input X Range', refInput(sel));
    add('labels', '', check('Labels', false));
    add('zeroConstant', '', check('Constant is Zero', false));
    add('confidence', 'Confidence Level (%)', number(95));
    add('residuals', '', check('Residuals', false));
  } else if (tool === 'random') {
    add('variables', 'Number of Variables', number(1, { min: 1 }));
    add('count', 'Number of Random Numbers', number(10, { min: 1 }));
    add('distribution', 'Distribution', select([['uniform', 'Uniform'], ['normal', 'Normal'], ['bernoulli', 'Bernoulli'], ['binomial', 'Binomial'], ['poisson', 'Poisson'], ['discrete', 'Discrete']], 'uniform'));
    add('p1', 'Parameter 1', number(0, { step: 'any' }), 'Uniform: from; Normal: mean; Bernoulli/Binomial: p; Poisson: lambda');
    add('p2', 'Parameter 2', number(1, { step: 'any' }), 'Uniform: to; Normal: standard deviation; Binomial: number of trials');
    add('values', 'Value and Probability Input Range', refInput(''), 'Discrete distribution only');
    add('seed', 'Random Seed', input(''));
  } else {
    add('input', 'Input Range', refInput(sel));
    if (['descriptive', 'correlation', 'covariance', 'anova1'].includes(tool)) add('byRows', 'Grouped By', select([['cols', 'Columns'], ['rows', 'Rows']], 'cols'));
    add('labels', '', check(tool === 'anova2' || tool === 'descriptive' || tool === 'correlation' || tool === 'covariance' || tool === 'anova1' ? 'Labels in First Row' : 'Labels', false));
    if (tool === 'descriptive') add('confidence', 'Confidence Level for Mean (%)', number(95));
    if (tool === 'anova1' || tool === 'anova2') add('alpha', 'Alpha', number(0.05, { step: 'any' }));
    if (tool === 'histogram') { add('bins', 'Bin Range', refInput('')); add('pareto', '', check('Pareto (sorted histogram)', false)); add('cumulative', '', check('Cumulative Percentage', false)); add('chart', '', check('Chart Output', true)); }
    if (tool === 'movingAverage') add('interval', 'Interval', number(3, { min: 2 }));
    if (tool === 'expSmoothing') add('damping', 'Damping factor', number(0.3, { step: 'any' }));
    if (tool === 'sampling') { add('method', 'Sampling Method', select([['periodic', 'Periodic'], ['random', 'Random']], 'random')); add('period', 'Period', number(2, { min: 1 })); add('count', 'Number of Samples', number(10, { min: 1 })); }
    if (tool === 'fourier') add('inverse', '', check('Inverse', false));
  }
  const out = radio('ao', [['sheet', 'New Worksheet Ply'], ['range', 'Output Range']], ['movingAverage', 'expSmoothing'].includes(tool) ? 'range' : 'sheet');
  const outRef = refInput('');
  form.append(...row('Output options', out), ...row('Output Range', outRef));
  dialog({
    title: name, width: 520, body: form,
    buttons: [{
      label: 'OK', primary: true, onClick: async () => {
        const spec = { tool };
        for (const [k, ctl] of Object.entries(f)) {
          if (ctl.input && ctl.input.type === 'checkbox') spec[k] = ctl.input.checked;
          else if (ctl.input) spec[k] = ctl.value;
          else if (ctl.type === 'number') spec[k] = +ctl.value;
          else spec[k] = ctl.value;
        }
        if (spec.byRows !== undefined) spec.byRows = spec.byRows === 'rows';
        if (spec.confidence > 1) spec.confidence /= 100;
        if (spec.seed === '') delete spec.seed;
        else if (spec.seed !== undefined) spec.seed = +spec.seed;
        if (out.value() === 'range') {
          if (!outRef.value) throw new Error('Enter an output range.');
          spec.output = outRef.value;
        }
        const res = await app.exec('analysis', { spec });
        if (res) await app.refreshAll();
      },
    }, { label: 'Cancel' }],
  });
}

// ------------------------------------------------------------------ queries

export function getData(kind) {
  if (kind === 'csv' || kind === 'json') {
    const file = el('input', { type: 'file', accept: kind === 'csv' ? '.csv,.tsv,.txt,text/csv,text/plain' : '.json,application/json' });
    file.addEventListener('change', async () => {
      const f = file.files[0];
      if (!f) return;
      if (f.size > 64 * 1024 * 1024) { toast('The file is larger than 64 MB.', true); return; }
      const text = await f.text();
      const name = f.name.replace(/\.[^.]+$/, '').replace(/[^\w]/g, '_') || 'Query';
      const source = kind === 'csv' ? { type: 'csv', text, delimiter: f.name.endsWith('.tsv') ? '\t' : '' } : { type: 'json', text };
      app.panes.queryEditor({ name, source, steps: kind === 'csv' ? [] : [], load: { enabled: true } }, true);
    });
    file.click();
    return;
  }
  if (kind === 'range') {
    const rc = app.selRanges()[0];
    const t = app.tableAt(rc[0], rc[1]);
    let ref = app.selectionRef(true);
    if (!t && rc[0] === rc[2] && rc[1] === rc[3]) {
      // A single cell means its surrounding data region.
      api('region', { sheet: app.grid.sheetId, r: rc[0], c: rc[1] }).then((reg) => {
        const r2 = quoteSheet(app.sheet().name) + '!' + rectA1(reg.rect);
        app.panes.queryEditor({ name: 'Query', source: { type: 'range', ref: r2, headers: reg.header }, steps: [], load: { enabled: true } }, true);
      });
      return;
    }
    const source = t ? { type: 'table', name: t.name } : { type: 'range', ref, headers: true };
    app.panes.queryEditor({ name: t ? t.name + '_Query' : 'Query', source, steps: [], load: { enabled: true } }, true);
    return;
  }
  if (kind === 'blank') { app.panes.queryEditor({ name: 'Query', source: { type: 'blank' }, steps: [], load: { enabled: true } }, true); return; }
  if (kind === 'paste') {
    const ta = el('textarea', { class: 'field', style: { minHeight: '200px', fontFamily: 'Consolas, monospace' }, placeholder: 'Paste CSV or tab-separated text here' });
    dialog({ title: 'Enter Data', width: 560, body: ta, buttons: [{ label: 'OK', primary: true, onClick: () => app.panes.queryEditor({ name: 'Table', source: { type: 'csv', text: ta.value, delimiter: ta.value.includes('\t') ? '\t' : '' }, steps: [], load: { enabled: true } }, true) }, { label: 'Cancel' }] });
  }
}

// ------------------------------------------------------------------ macros

export function macrosDialog() {
  const list = el('select', { class: 'field', size: 8, style: { height: '160px' } });
  const fill = () => list.replaceChildren(...(app.bookMeta.scripts || []).map((s) => el('option', { value: s.name, text: s.name })));
  fill();
  dialog({
    title: 'Macros', width: 420,
    body: el('div', { class: 'form one' }, el('label', { text: 'Macro name' }), list, el('p', { class: 'hint', text: 'Macros are recorded sequences of workbook commands stored with the file. Edit them in Automate > Code Editor.' })),
    buttons: [
      { label: 'Delete', left: true, onClick: async () => { if (list.value && (await confirmBox('Delete Macro', `Delete the macro "${list.value}"?`))) { await app.exec('script', { action: 'delete', name: list.value }); await app.loadBookMeta(); fill(); } return true; } },
      { label: 'Edit', onClick: () => { if (list.value) app.panes.codeEditor(list.value); } },
      { label: 'Run', primary: true, onClick: () => { if (list.value) return app.runScript(list.value); } },
      { label: 'Close' }],
  });
}

export function recordMacroDialog() {
  const name = input('Macro' + ((app.bookMeta.scripts || []).length + 1));
  const desc = input('');
  dialog({
    title: 'Record Macro', width: 400, body: el('div', { class: 'form' }, ...row('Macro name', name), ...row('Description', desc), el('p', { class: 'hint full', text: 'Every change you make is recorded until you stop recording. Cell references are recorded as absolute references.' })),
    buttons: [{ label: 'OK', primary: true, onClick: () => app.exec('script', { action: 'record', name: name.value.trim() }) }, { label: 'Cancel' }],
  });
}

// --------------------------------------------------------------- sparklines

export function sparklineDialog(type) {
  const data = refInput(app.selectionRef(false), false);
  const loc = refInput('', false);
  dialog({
    title: 'Create Sparklines', width: 420, body: el('div', { class: 'form' }, ...row('Data Range', data), ...row('Location Range', loc, 'One cell per row (or column) of data')),
    buttons: [{ label: 'OK', primary: true, onClick: () => app.exec('sparkline', { sheet: app.grid.sheetId, action: 'add', type, data: data.value, location: loc.value }) }, { label: 'Cancel' }],
  });
}

// -------------------------------------------------------- slicers/timelines

export async function slicerDialog(timeline) {
  await app.loadPivots();
  const pivots = app.pivots || [];
  if (!pivots.length) { messageBox(timeline ? 'Insert Timeline' : 'Insert Slicers', 'Create a PivotTable first; slicers and timelines filter PivotTables.'); return; }
  const pv = select(pivots.map((p) => [p.id, p.name]), (app.pivotAtSelection() || pivots[0]).id);
  const fields = el('div', { class: 'listbox', style: { maxHeight: '220px', padding: '4px' } });
  let boxes = [];
  const fill = () => {
    const p = pivots.find((x) => x.id === pv.value);
    const names = (p && p.cache && p.cache.fields) || [];
    boxes = names.map((n) => { const b = check(n, false); b.name = n; return b; });
    fields.replaceChildren(...boxes);
  };
  pv.addEventListener('change', fill);
  fill();
  dialog({
    title: timeline ? 'Insert Timeline' : 'Insert Slicers', width: 380, body: el('div', { class: 'form one' }, el('label', { text: 'PivotTable' }), pv, el('label', { text: timeline ? 'Date field' : 'Fields' }), fields),
    buttons: [{
      label: 'OK', primary: true, onClick: async () => {
        const chosen = boxes.filter((b) => b.input.checked).map((b) => b.name);
        if (!chosen.length) throw new Error('Choose at least one field.');
        const p = pivots.find((x) => x.id === pv.value);
        const cacheFields = [...new Set([...(p.cacheFields || []), ...chosen])];
        await app.exec('pivot', { action: 'update', id: p.id, patch: { cacheFields } });
        await app.loadPivots();
        let i = 0;
        for (const field of chosen) {
          const [r, c] = app.grid.sel.active;
          await app.objects.add({ type: timeline ? 'timeline' : 'slicer', pivot: p.id, field, title: field, anchorRef: colName(Math.min(c + 2 + i * 3, 16383)) + (r + 1), w: timeline ? 420 : 180, h: timeline ? 110 : 230 });
          i++;
        }
      },
    }, { label: 'Cancel' }],
  });
}

export function controlDialog(kind) {
  const label = input(kind === 'button' ? 'Button' : kind === 'checkbox' ? 'Check Box' : '');
  const link = refInput('', false);
  const inRange = refInput('', false);
  const macro = select([['', '(none)'], ...(app.bookMeta.scripts || []).map((s) => [s.name, s.name])], '');
  const form = el('div', { class: 'form' });
  if (kind !== 'combo') form.append(...row('Label', label));
  if (kind === 'button') form.append(...row('Assign macro', macro));
  if (kind === 'combo') form.append(...row('Input range', inRange));
  if (kind !== 'button') form.append(...row('Cell link', link));
  dialog({
    title: 'Format Control', width: 420, body: form,
    buttons: [{ label: 'OK', primary: true, onClick: () => app.objects.add({ type: 'control', control: kind, label: label.value, cellLink: link.value || undefined, inputRange: inRange.value || undefined, macro: macro.value || undefined, w: kind === 'combo' ? 140 : 120, h: kind === 'combo' ? 26 : 30 }) }, { label: 'Cancel' }],
  });
}

export function assignMacro(o) {
  const macro = select([['', '(none)'], ...(app.bookMeta.scripts || []).map((s) => [s.name, s.name])], o.macro || '');
  dialog({ title: 'Assign Macro', width: 360, body: el('div', { class: 'form' }, ...row('Macro', macro)), buttons: [{ label: 'OK', primary: true, onClick: () => app.objects.update(o.id, { macro: macro.value || null }) }, { label: 'Cancel' }] });
}

export function altTextDialog(o) {
  const t = el('textarea', { class: 'field' });
  t.value = o.alt || '';
  dialog({ title: 'Alt Text', width: 420, body: el('div', { class: 'form one' }, el('label', { text: 'How would you describe this object to someone who is blind?' }), t), buttons: [{ label: 'OK', primary: true, onClick: () => app.objects.update(o.id, { alt: t.value }) }, { label: 'Cancel' }] });
}

// ------------------------------------------------------------------- share

export function shareDialog() {
  const link = input(sessionLink(), { readonly: true });
  dialog({
    title: 'Share', width: 520,
    body: el('div', { class: 'form one' }, el('p', { text: 'Anyone on this computer who opens this address can edit the workbook with you. Changes appear in every window, and each person’s selection is shown in its own colour.' }), link,
      el('p', { class: 'hint', text: 'The server only accepts connections from this computer (127.0.0.1). The address contains the access token for this session; do not share it outside this computer.' })),
    buttons: [{ label: 'Copy Link', primary: true, onClick: async () => { link.select(); try { await navigator.clipboard.writeText(link.value); toast('Link copied'); } catch (e) { document.execCommand('copy'); } } }, { label: 'Open New Window', onClick: () => { window.open(link.value, '_blank', 'noopener'); } }, { label: 'Close' }],
  });
}

