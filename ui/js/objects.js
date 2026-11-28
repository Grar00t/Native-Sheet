// Floating objects on a sheet: charts, shapes, text boxes, pictures,
// slicers, timelines, form controls and ink. Objects are anchored to a cell
// (anchorRef) with a pixel offset (dx, dy) and size (w, h) at 100% zoom.

import { api } from './api.js';
import { el, colName, parseRange, toast } from './util.js';
import { renderChart } from './charts.js';

const SVGNS = 'http://www.w3.org/2000/svg';

export const SHAPES = {
  rect: { name: 'Rectangle', path: (w, h) => `M0,0H${w}V${h}H0Z` },
  roundRect: { name: 'Rounded Rectangle', path: (w, h) => { const r = Math.min(w, h) * 0.18; return `M${r},0H${w - r}Q${w},0 ${w},${r}V${h - r}Q${w},${h} ${w - r},${h}H${r}Q0,${h} 0,${h - r}V${r}Q0,0 ${r},0Z`; } },
  ellipse: { name: 'Oval', path: (w, h) => `M0,${h / 2}A${w / 2},${h / 2} 0 1,0 ${w},${h / 2}A${w / 2},${h / 2} 0 1,0 0,${h / 2}Z` },
  triangle: { name: 'Triangle', path: (w, h) => `M${w / 2},0L${w},${h}H0Z` },
  rightTriangle: { name: 'Right Triangle', path: (w, h) => `M0,0L${w},${h}H0Z` },
  diamond: { name: 'Diamond', path: (w, h) => `M${w / 2},0L${w},${h / 2}L${w / 2},${h}L0,${h / 2}Z` },
  pentagon: { name: 'Pentagon', path: (w, h) => `M${w / 2},0L${w},${h * 0.38}L${w * 0.81},${h}H${w * 0.19}L0,${h * 0.38}Z` },
  hexagon: { name: 'Hexagon', path: (w, h) => `M${w * 0.25},0H${w * 0.75}L${w},${h / 2}L${w * 0.75},${h}H${w * 0.25}L0,${h / 2}Z` },
  arrowRight: { name: 'Right Arrow', path: (w, h) => `M0,${h * 0.3}H${w * 0.65}V0L${w},${h / 2}L${w * 0.65},${h}V${h * 0.7}H0Z` },
  arrowLeft: { name: 'Left Arrow', path: (w, h) => `M${w},${h * 0.3}H${w * 0.35}V0L0,${h / 2}L${w * 0.35},${h}V${h * 0.7}H${w}Z` },
  arrowUp: { name: 'Up Arrow', path: (w, h) => `M${w * 0.3},${h}V${h * 0.35}H0L${w / 2},0L${w},${h * 0.35}H${w * 0.7}V${h}Z` },
  arrowDown: { name: 'Down Arrow', path: (w, h) => `M${w * 0.3},0V${h * 0.65}H0L${w / 2},${h}L${w},${h * 0.65}H${w * 0.7}V0Z` },
  star: { name: 'Star: 5 Points', path: (w, h) => { let d = ''; for (let i = 0; i < 10; i++) { const a = -Math.PI / 2 + (i * Math.PI) / 5, r = i % 2 ? 0.4 : 1; d += (i ? 'L' : 'M') + (w / 2 + (w / 2) * r * Math.cos(a)) + ',' + (h / 2 + (h / 2) * r * Math.sin(a)); } return d + 'Z'; } },
  callout: { name: 'Speech Bubble', path: (w, h) => `M0,0H${w}V${h * 0.75}H${w * 0.4}L${w * 0.2},${h}V${h * 0.75}H0Z` },
  line: { name: 'Line', path: (w, h) => `M0,0L${w},${h}`, line: true },
  arrow: { name: 'Line Arrow', path: (w, h) => `M0,0L${w},${h}`, line: true, arrow: true },
  plus: { name: 'Plus', path: (w, h) => `M${w * 0.35},0H${w * 0.65}V${h * 0.35}H${w}V${h * 0.65}H${w * 0.65}V${h}H${w * 0.35}V${h * 0.65}H0V${h * 0.35}H${w * 0.35}Z` },
  heart: { name: 'Heart', path: (w, h) => `M${w / 2},${h}C${w * -0.1},${h * 0.55} ${w * 0.1},${h * -0.15} ${w / 2},${h * 0.22}C${w * 0.9},${h * -0.15} ${w * 1.1},${h * 0.55} ${w / 2},${h}Z` },
  flowProcess: { name: 'Flowchart: Process', path: (w, h) => `M0,0H${w}V${h}H0Z` },
  flowDecision: { name: 'Flowchart: Decision', path: (w, h) => `M${w / 2},0L${w},${h / 2}L${w / 2},${h}L0,${h / 2}Z` },
  flowTerminator: { name: 'Flowchart: Terminator', path: (w, h) => `M${h / 2},0H${w - h / 2}A${h / 2},${h / 2} 0 0,1 ${w - h / 2},${h}H${h / 2}A${h / 2},${h / 2} 0 0,1 ${h / 2},0Z` },
};

export const SMARTART_LAYOUTS = { process: 'Basic Process', cycle: 'Basic Cycle', hierarchy: 'Hierarchy', list: 'Vertical List', pyramid: 'Basic Pyramid', matrix: 'Basic Matrix' };

// Parses an outline: one item per line, indentation (2 spaces or a tab) sets the level.
export function parseOutline(text) {
  return String(text || '').split('\n').filter((l) => l.trim()).map((l) => {
    const m = /^(\s*)(.*)$/.exec(l.replace(/\t/g, '  '));
    return { level: Math.floor(m[1].length / 2), text: m[2].trim() };
  });
}

// SmartArt graphics: text items laid out as simple diagrams.
export function smartArtSvg(o) {
  const W = o.w || 420, H = o.h || 240;
  const svg = document.createElementNS(SVGNS, 'svg');
  svg.setAttribute('viewBox', `0 0 ${W} ${H}`);
  const add = (tag, attrs, text) => {
    const e = document.createElementNS(SVGNS, tag);
    for (const [k, v] of Object.entries(attrs)) e.setAttribute(k, v);
    if (text !== undefined) e.textContent = text;
    svg.append(e);
    return e;
  };
  const color = o.color || '#4472C4';
  const items = parseOutline(o.text);
  const top = items.filter((i) => i.level === 0);
  const label = (x, y, w, txt, size = 12, fill = '#fff') => {
    const t = add('text', { x, y, 'text-anchor': 'middle', 'dominant-baseline': 'middle', 'font-size': size, fill, 'font-family': 'Segoe UI, Arial, sans-serif' }, txt.length > w / (size * 0.55) ? txt.slice(0, Math.max(1, Math.floor(w / (size * 0.55)) - 1)) + '…' : txt);
    return t;
  };
  const layout = o.layout || 'process';
  if (!top.length) { label(W / 2, H / 2, W, 'Double-click to add text', 13, '#888'); return svg; }
  if (layout === 'process') {
    const n = top.length, gap = 24, bw = (W - gap * (n - 1) - 20) / n, bh = Math.min(H - 20, 90);
    top.forEach((it, i) => {
      const x = 10 + i * (bw + gap), y = (H - bh) / 2;
      add('rect', { x, y, width: bw, height: bh, rx: 8, fill: color });
      label(x + bw / 2, y + bh / 2, bw, it.text);
      if (i < n - 1) add('path', { d: `M${x + bw + 5},${H / 2 - 7}l${gap - 10},7l${-(gap - 10)},7z`, fill: '#A6A6A6' });
    });
  } else if (layout === 'cycle') {
    const n = top.length, cx = W / 2, cy = H / 2, R = Math.min(W, H) / 2 - 36, r = Math.min(34, (Math.PI * R) / n - 4);
    top.forEach((it, i) => {
      const a = -Math.PI / 2 + (i * 2 * Math.PI) / n, x = cx + R * Math.cos(a), y = cy + R * Math.sin(a);
      const a2 = a + Math.PI / n, ax = cx + R * Math.cos(a2), ay = cy + R * Math.sin(a2);
      add('circle', { cx: ax, cy: ay, r: 4, fill: '#A6A6A6' });
      add('circle', { cx: x, cy: y, r, fill: color });
      label(x, y, r * 2, it.text, 11);
    });
  } else if (layout === 'hierarchy') {
    // Level 0 at the top, children below each parent.
    const tree = [];
    for (const it of items) {
      if (it.level === 0 || !tree.length) tree.push({ ...it, kids: [] });
      else tree[tree.length - 1].kids.push(it);
    }
    const bh = 40, rowGap = (H - bh * 2) / 3;
    const allKids = tree.flatMap((t) => t.kids.map((k) => ({ k, parent: t })));
    const pw = (W - 20) / tree.length;
    tree.forEach((t, i) => {
      const x = 10 + i * pw + pw * 0.1, w = pw * 0.8, y = rowGap;
      add('rect', { x, y, width: w, height: bh, rx: 6, fill: color });
      label(x + w / 2, y + bh / 2, w, t.text);
      t.cx = x + w / 2;
    });
    const kw = allKids.length ? (W - 20) / allKids.length : 0;
    allKids.forEach(({ k, parent }, i) => {
      const x = 10 + i * kw + kw * 0.08, w = kw * 0.84, y = rowGap * 2 + bh;
      add('path', { d: `M${parent.cx},${rowGap + bh}V${rowGap * 1.5 + bh + bh / 2 - 6}H${x + w / 2}V${y}`, fill: 'none', stroke: '#A6A6A6', 'stroke-width': 1.5 });
      add('rect', { x, y, width: w, height: bh, rx: 6, fill: '#fff', stroke: color, 'stroke-width': 2 });
      label(x + w / 2, y + bh / 2, w, k.text, 11, '#222');
    });
  } else if (layout === 'pyramid') {
    const n = top.length, lh = (H - 20) / n;
    top.forEach((it, i) => {
      const y = 10 + i * lh, w1 = ((i) / n) * (W - 40), w2 = ((i + 1) / n) * (W - 40);
      add('path', { d: `M${W / 2 - w1 / 2},${y}H${W / 2 + w1 / 2}L${W / 2 + w2 / 2},${y + lh - 2}H${W / 2 - w2 / 2}Z`, fill: color, opacity: 1 - i * (0.5 / n) });
      label(W / 2, y + lh / 2, w2, it.text);
    });
  } else if (layout === 'matrix') {
    const cells = top.slice(0, 4), bw = (W - 30) / 2, bh = (H - 30) / 2;
    cells.forEach((it, i) => {
      const x = 10 + (i % 2) * (bw + 10), y = 10 + Math.floor(i / 2) * (bh + 10);
      add('rect', { x, y, width: bw, height: bh, rx: 6, fill: color, opacity: 1 - i * 0.15 });
      label(x + bw / 2, y + bh / 2, bw, it.text);
    });
  } else {
    // Vertical list: level 0 bars with their children as bullet text.
    const groups = [];
    for (const it of items) { if (it.level === 0 || !groups.length) groups.push({ ...it, kids: [] }); else groups[groups.length - 1].kids.push(it); }
    const gh = (H - 10) / groups.length;
    groups.forEach((g, i) => {
      const y = 5 + i * gh;
      add('rect', { x: 10, y: y + 2, width: W * 0.32, height: gh - 6, rx: 6, fill: color });
      label(10 + W * 0.16, y + gh / 2, W * 0.32, g.text);
      add('rect', { x: W * 0.32 + 14, y: y + 6, width: W * 0.68 - 26, height: gh - 14, fill: '#EEF2FA', stroke: '#C9D3EA' });
      g.kids.slice(0, 4).forEach((k, j) => add('text', { x: W * 0.32 + 24, y: y + 22 + j * 16, 'font-size': 11, fill: '#222', 'font-family': 'Segoe UI, Arial, sans-serif' }, '• ' + k.text));
    });
  }
  return svg;
}

export class Objects {
  constructor(app) {
    this.app = app;
    this.layer = document.getElementById('objects');
    this.selected = null;
    this.chartCache = new Map();
    this.nodes = new Map();
    this.ink = null;
    document.addEventListener('mousedown', (e) => {
      if (this.selected && !e.target.closest('.obj') && !e.target.closest('.ribbon') && !e.target.closest('.pane') && !e.target.closest('.menu') && !e.target.closest('.dialog') && !e.target.closest('.ribbon-tabs')) this.select(null);
    });
  }

  list() { return (this.app.grid.info && this.app.grid.info.meta.objects) || []; }

  get(id) { return this.list().find((o) => o.id === id); }

  pos(o) {
    const g = this.app.grid;
    const ref = parseRange(o.anchorRef || 'A1') || [0, 0];
    const z = g.zoom;
    return { x: g.colX(ref[1]) + (o.dx || 0) * z, y: g.rowY(ref[0]) + (o.dy || 0) * z, w: (o.w || 200) * z, h: (o.h || 120) * z };
  }

  // Anchor cell and offset for a pixel position.
  anchorFor(x, y) {
    const g = this.app.grid;
    const L = g.L;
    let r = g.top, c = g.left;
    for (const rw of L.rows) if (y >= rw.y) r = rw.r;
    for (const cl of L.cols) if (x >= cl.x) c = cl.c;
    if (y < L.hh) r = g.top;
    if (x < L.hw) c = g.left;
    const dx = (x - g.colX(c)) / g.zoom, dy = (y - g.rowY(r)) / g.zoom;
    return { anchorRef: colName(c) + (r + 1), dx: Math.round(dx), dy: Math.round(dy) };
  }

  render() {
    const g = this.app.grid;
    if (!g.info) return;
    const chartSheet = document.getElementById('chart-sheet');
    if (g.info.kind === 'chart') {
      chartSheet.hidden = false;
      const o = this.list().find((x) => x.type === 'chart');
      chartSheet.replaceChildren();
      if (o) {
        const node = this.build(o);
        node.style.position = 'relative';
        chartSheet.append(node);
        requestAnimationFrame(() => this.drawChart(o, node, node.clientWidth, node.clientHeight));
      } else chartSheet.append(el('p', { text: 'This chart sheet has no chart.', style: { margin: '20px' } }));
      return;
    }
    chartSheet.hidden = true;
    const seen = new Set();
    const L = g.L || g.layout();
    this.clipToCells();
    for (const o of this.list()) {
      seen.add(o.id);
      let node = this.nodes.get(o.id);
      const key = JSON.stringify(o);
      if (!node || node.dataset.key !== key) {
        if (node) node.remove();
        node = this.build(o);
        node.dataset.key = key;
        this.nodes.set(o.id, node);
        this.layer.append(node);
        if (o.type === 'chart') this.drawChart(o, node);
      }
      const p = this.pos(o);
      const visible = p.x + p.w > L.hw && p.y + p.h > L.hh && p.x < g.width && p.y < g.height;
      node.style.display = visible || this.selected === o.id ? '' : 'none';
      node.style.left = p.x + 'px';
      node.style.top = p.y + 'px';
      node.style.width = p.w + 'px';
      node.style.height = p.h + 'px';
      if (o.type === 'chart' && node.dataset.size !== `${Math.round(p.w)}x${Math.round(p.h)}`) this.drawChart(o, node);
      node.classList.toggle('selected', this.selected === o.id);
    }
    for (const [id, node] of this.nodes) if (!seen.has(id)) { node.remove(); this.nodes.delete(id); }
    // Order follows the list (later = in front).
    this.list().forEach((o, i) => { const n = this.nodes.get(o.id); if (n) n.style.zIndex = String(i + 1); });
    if (this.selected && !this.get(this.selected)) this.select(null);
  }

  invalidateCharts() {
    this.chartCache.clear();
    for (const o of this.list()) if (o.type === 'chart' || o.type === 'slicer' || o.type === 'timeline') {
      const n = this.nodes.get(o.id);
      if (n) { n.dataset.key = ''; }
    }
    this.render();
  }

  build(o) {
    const node = el('div', { class: 'obj ' + o.type, role: o.type === 'chart' ? 'img' : null, 'aria-label': o.alt || o.name || o.type, tabindex: '-1' });
    if (o.type === 'chart') {
      node.append(document.createElementNS(SVGNS, 'svg'));
    } else if (o.type === 'shape') {
      const sh = SHAPES[o.shape] || SHAPES.rect;
      const svg = document.createElementNS(SVGNS, 'svg');
      svg.setAttribute('preserveAspectRatio', 'none');
      const W = o.w || 120, H = o.h || 80;
      svg.setAttribute('viewBox', `-2 -2 ${W + 4} ${H + 4}`);
      if (sh.arrow) {
        const defs = document.createElementNS(SVGNS, 'defs');
        const mk = document.createElementNS(SVGNS, 'marker');
        Object.entries({ id: 'ah-' + o.id, viewBox: '0 0 10 10', refX: 9, refY: 5, markerWidth: 6, markerHeight: 6, orient: 'auto' }).forEach(([k, v]) => mk.setAttribute(k, v));
        const tip = document.createElementNS(SVGNS, 'path');
        tip.setAttribute('d', 'M0,0L10,5L0,10Z');
        tip.setAttribute('fill', o.stroke || '#2F5597');
        mk.append(tip);
        defs.append(mk);
        svg.append(defs);
      }
      const p = document.createElementNS(SVGNS, 'path');
      p.setAttribute('d', sh.path(W, H));
      p.setAttribute('fill', sh.line ? 'none' : o.fill || '#4472C4');
      p.setAttribute('stroke', o.stroke || '#2F5597');
      p.setAttribute('stroke-width', o.strokeWidth || 1.5);
      if (sh.arrow) p.setAttribute('marker-end', `url(#ah-${o.id})`);
      svg.append(p);
      node.append(svg);
      if (o.text) {
        const t = el('div', { text: o.text, style: { position: 'absolute', inset: '0', display: 'flex', alignItems: 'center', justifyContent: 'center', textAlign: 'center', color: o.color || '#fff', fontSize: (o.fontSize || 12) + 'px', padding: '4px', pointerEvents: 'none', whiteSpace: 'pre-wrap' } });
        node.append(t);
      }
    } else if (o.type === 'textbox') {
      node.textContent = o.text || '';
      node.style.fontSize = (o.fontSize || 12) * this.app.grid.zoom + 'px';
      if (o.color) node.style.color = o.color;
      if (o.fill) node.style.background = o.fill;
      node.addEventListener('dblclick', () => this.editText(o, node));
    } else if (o.type === 'picture') {
      const img = el('img', { alt: o.alt || '', draggable: 'false' });
      if (/^data:image\//.test(o.src || '')) img.src = o.src;
      node.append(img);
    } else if (o.type === 'smartart') {
      node.append(smartArtSvg(o));
      node.style.background = '#fff';
      node.addEventListener('dblclick', () => this.app.smartArtDialog(o));
    } else if (o.type === 'slicer') {
      this.buildSlicer(o, node);
    } else if (o.type === 'timeline') {
      this.buildTimeline(o, node);
    } else if (o.type === 'control') {
      this.buildControl(o, node);
    } else if (o.type === 'ink') {
      const svg = document.createElementNS(SVGNS, 'svg');
      svg.setAttribute('viewBox', `0 0 ${o.w} ${o.h}`);
      for (const st of o.strokes || []) {
        const p = document.createElementNS(SVGNS, 'polyline');
        p.setAttribute('points', st.points.map((q) => q.join(',')).join(' '));
        p.setAttribute('fill', 'none');
        p.setAttribute('stroke', st.color);
        p.setAttribute('stroke-width', st.width);
        p.setAttribute('stroke-linecap', 'round');
        p.setAttribute('stroke-linejoin', 'round');
        if (st.tool === 'highlighter') p.setAttribute('stroke-opacity', '0.4');
        svg.append(p);
      }
      node.append(svg);
      node.style.pointerEvents = this.app.drawMode ? 'none' : '';
    }
    for (const hcls of ['nw', 'n', 'ne', 'e', 'se', 's', 'sw', 'w']) {
      const hd = el('span', { class: 'handle h-' + hcls });
      hd.hidden = true;
      hd.addEventListener('mousedown', (e) => this.startResize(e, o.id, hcls));
      node.append(hd);
    }
    node.addEventListener('mousedown', (e) => {
      if (e.button !== 0 || e.target.classList.contains('handle')) return;
      if (e.target.closest('.s-item, .t-cell, .s-head button, .control-input, button.ctl')) return;
      if (node.isContentEditable) return;
      if (o.type === 'control' && !e.ctrlKey && this.selected !== o.id) return;
      this.select(o.id);
      this.startMove(e, o.id);
    });
    node.addEventListener('dblclick', () => {
      if (o.type === 'chart') this.app.panes.chartFormat(o.id);
      else if (o.type === 'shape') this.app.panes.shapeFormat(o.id);
    });
    node.addEventListener('contextmenu', (e) => { e.preventDefault(); this.select(o.id); this.app.objectMenu(e, o); });
    return node;
  }

  async drawChart(o, node, wOverride, hOverride) {
    const svg = node.querySelector('svg');
    const p = this.pos(o);
    const w = wOverride || p.w / this.app.grid.zoom, h = hOverride || p.h / this.app.grid.zoom;
    node.dataset.size = `${Math.round(p.w)}x${Math.round(p.h)}`;
    const key = o.id + ':' + this.app.grid.version;
    let data = this.chartCache.get(key);
    if (!data) {
      try {
        data = await api('chartData', { sheet: this.app.grid.sheetId, id: o.id });
        this.chartCache.set(key, data);
      } catch (e) {
        svg.replaceChildren();
        const t = document.createElementNS(SVGNS, 'text');
        t.setAttribute('x', 10);
        t.setAttribute('y', 20);
        t.textContent = e.message;
        svg.append(t);
        return;
      }
    }
    renderChart(svg, o, data, w, h);
  }

  select(id) {
    this.selected = id;
    for (const [oid, node] of this.nodes) {
      node.classList.toggle('selected', oid === id);
      for (const hd of node.querySelectorAll('.handle')) hd.hidden = oid !== id;
    }
    this.app.onObjectSelection(id ? this.get(id) : null);
  }

  startMove(e, id) {
    e.preventDefault();
    const o = this.get(id);
    const node = this.nodes.get(id);
    const start = this.pos(o);
    const sx = e.clientX, sy = e.clientY;
    let moved = false;
    const move = (ev) => {
      const dx = ev.clientX - sx, dy = ev.clientY - sy;
      if (Math.abs(dx) + Math.abs(dy) > 3) moved = true;
      node.style.left = start.x + dx + 'px';
      node.style.top = start.y + dy + 'px';
    };
    const up = (ev) => {
      window.removeEventListener('mousemove', move);
      window.removeEventListener('mouseup', up);
      if (!moved) return;
      const a = this.anchorFor(start.x + ev.clientX - sx, start.y + ev.clientY - sy);
      this.update(id, a);
    };
    window.addEventListener('mousemove', move);
    window.addEventListener('mouseup', up);
  }

  startResize(e, id, dir) {
    e.preventDefault();
    e.stopPropagation();
    const o = this.get(id);
    const node = this.nodes.get(id);
    const z = this.app.grid.zoom;
    const p = this.pos(o);
    const sx = e.clientX, sy = e.clientY;
    let box = { ...p };
    const move = (ev) => {
      const dx = ev.clientX - sx, dy = ev.clientY - sy;
      box = { ...p };
      if (dir.includes('e')) box.w = Math.max(12, p.w + dx);
      if (dir.includes('s')) box.h = Math.max(12, p.h + dy);
      if (dir.includes('w')) { box.w = Math.max(12, p.w - dx); box.x = p.x + p.w - box.w; }
      if (dir.includes('n')) { box.h = Math.max(12, p.h - dy); box.y = p.y + p.h - box.h; }
      if (ev.shiftKey && dir.length === 2) { const ratio = p.w / p.h; box.h = box.w / ratio; }
      Object.assign(node.style, { left: box.x + 'px', top: box.y + 'px', width: box.w + 'px', height: box.h + 'px' });
    };
    const up = () => {
      window.removeEventListener('mousemove', move);
      window.removeEventListener('mouseup', up);
      const a = this.anchorFor(box.x, box.y);
      this.update(id, { ...a, w: Math.round(box.w / z), h: Math.round(box.h / z) });
    };
    window.addEventListener('mousemove', move);
    window.addEventListener('mouseup', up);
  }

  async update(id, patch, transient) {
    await this.app.exec('object', { sheet: this.app.grid.sheetId, action: 'update', id, patch, transient: !!transient });
  }

  async add(obj) {
    const g = this.app.grid;
    if (!obj.anchorRef) {
      const [r, c] = g.sel.active;
      obj.anchorRef = colName(Math.min(c + 1, 16383)) + (r + 1);
    }
    const res = await this.app.exec('object', { sheet: g.sheetId, action: 'add', obj });
    if (res) this.select(res.id);
    return res;
  }

  async remove(id) {
    await this.app.exec('object', { sheet: this.app.grid.sheetId, action: 'delete', ids: [id] });
    this.select(null);
  }

  editText(o, node) {
    node.contentEditable = 'true';
    node.focus();
    const sel = window.getSelection();
    sel.selectAllChildren(node);
    sel.collapseToEnd();
    const done = () => {
      node.contentEditable = 'false';
      node.removeEventListener('blur', done);
      const text = node.innerText;
      if (text !== (o.text || '')) this.update(o.id, { text });
    };
    node.addEventListener('blur', done);
    node.addEventListener('keydown', (e) => { if (e.key === 'Escape') { e.preventDefault(); node.blur(); } e.stopPropagation(); });
  }

  // ---- slicers and timelines ----

  pivot(o) { return (this.app.pivots || []).find((p) => p.id === o.pivot); }

  buildSlicer(o, node) {
    const head = el('div', { class: 's-head' }, el('span', { text: o.title || o.field }));
    const clear = el('button', { title: 'Clear Filter', text: '✕', onclick: (e) => { e.stopPropagation(); this.setSlicer(o, null); } });
    head.append(clear);
    const items = el('div', { class: 's-items', style: { gridTemplateColumns: `repeat(${o.columns || 1}, 1fr)` } });
    node.append(head, items);
    const pv = this.pivot(o);
    if (!pv) { items.append(el('div', { text: 'The PivotTable for this slicer was deleted.' })); return; }
    const all = (pv.cache && pv.cache.items && pv.cache.items[o.field]) || [];
    const flt = (pv.filters || []).find((f) => f.field === o.field);
    const chosen = flt && flt.values ? new Set(flt.values.map((v) => v.toLowerCase())) : null;
    for (const v of all) {
      const on = !chosen || chosen.has(v.toLowerCase());
      items.append(el('button', {
        class: 's-item' + (on ? ' on' : ''), text: v, title: v,
        onclick: (e) => {
          e.stopPropagation();
          let next;
          if (e.ctrlKey || e.metaKey || o.multi) {
            next = new Set(chosen ? chosen : all.map((x) => x.toLowerCase()));
            if (next.has(v.toLowerCase())) next.delete(v.toLowerCase()); else next.add(v.toLowerCase());
            next = all.filter((x) => next.has(x.toLowerCase()));
          } else next = [v];
          this.setSlicer(o, next.length === all.length ? null : next);
        },
      }));
    }
  }

  async setSlicer(o, values) {
    const pv = this.pivot(o);
    if (!pv) return;
    const filters = (pv.filters || []).filter((f) => f.field !== o.field);
    if (values) filters.push({ field: o.field, values });
    await this.app.exec('pivot', { action: 'update', id: pv.id, patch: { filters } });
    await this.app.loadPivots();
    this.invalidateCharts();
  }

  async buildTimeline(o, node) {
    const head = el('div', { class: 's-head' }, el('span', { text: o.title || o.field }));
    head.append(el('button', { title: 'Clear Filter', text: '✕', onclick: (e) => { e.stopPropagation(); this.setTimeline(o, null); } }));
    const track = el('div', { class: 't-track' });
    node.append(head, track);
    const pv = this.pivot(o);
    if (!pv) { track.append(el('div', { text: 'The PivotTable for this timeline was deleted.' })); return; }
    let data;
    try { data = await api('chartData', { range: pv.source }); } catch (e) { return; }
    const m = data.matrix || [];
    const ci = m.length ? m[0].findIndex((h) => String(h).toLowerCase() === String(o.field).toLowerCase()) : -1;
    const dates = m.slice(1).map((r) => r[ci]).filter((v) => typeof v === 'number');
    if (!dates.length) { track.append(el('div', { text: 'No dates in ' + o.field })); return; }
    const toYM = (serial) => { const d = new Date(Date.UTC(1899, 11, 30) + serial * 86400000); return [d.getUTCFullYear(), d.getUTCMonth()]; };
    const fromYM = (y, mo) => (Date.UTC(y, mo, 1) - Date.UTC(1899, 11, 30)) / 86400000;
    let [y, mo] = toYM(Math.min(...dates));
    const [y2, m2] = toYM(Math.max(...dates));
    const flt = (pv.filters || []).find((f) => f.field === o.field);
    const names = ['JAN', 'FEB', 'MAR', 'APR', 'MAY', 'JUN', 'JUL', 'AUG', 'SEP', 'OCT', 'NOV', 'DEC'];
    let guard = 0;
    while ((y < y2 || (y === y2 && mo <= m2)) && guard++ < 600) {
      const from = fromYM(y, mo), to = fromYM(mo === 11 ? y + 1 : y, (mo + 1) % 12) - 1e-9;
      const on = flt && flt.from <= from && flt.to >= to - 1;
      const cell = el('div', { class: 't-cell' + (on ? ' on' : ''), text: names[mo] + (mo === 0 || guard === 1 ? ' ' + y : ''), title: `${names[mo]} ${y}` });
      cell.addEventListener('click', (e) => {
        e.stopPropagation();
        if (e.shiftKey && flt) this.setTimeline(o, { from: Math.min(flt.from, from), to: Math.max(flt.to, to) });
        else this.setTimeline(o, { from, to });
      });
      track.append(cell);
      mo++;
      if (mo === 12) { mo = 0; y++; }
    }
  }

  async setTimeline(o, range) {
    const pv = this.pivot(o);
    if (!pv) return;
    const filters = (pv.filters || []).filter((f) => f.field !== o.field);
    if (range) filters.push({ field: o.field, from: range.from, to: range.to });
    await this.app.exec('pivot', { action: 'update', id: pv.id, patch: { filters } });
    await this.app.loadPivots();
    this.invalidateCharts();
  }

  // ---- form controls ----

  buildControl(o, node) {
    if (o.control === 'button') {
      const b = el('button', { class: 'ctl', text: o.label || 'Button' });
      b.addEventListener('click', (e) => {
        e.stopPropagation();
        if (o.macro) this.app.runScript(o.macro);
        else toast('Assign a macro to this button (right-click > Assign Macro).');
      });
      node.append(b);
    } else if (o.control === 'checkbox') {
      const box = el('input', { type: 'checkbox', class: 'control-input' });
      const link = o.cellLink && parseRange(o.cellLink);
      if (link) {
        const cell = this.app.grid.cell(link[0], link[1]);
        box.checked = !!cell && cell.v === 'TRUE';
      }
      box.addEventListener('change', () => {
        if (!link) return;
        this.app.exec('set', { sheet: this.app.grid.sheetId, r: link[0], c: link[1], text: box.checked ? 'TRUE' : 'FALSE' });
      });
      node.append(el('label', {}, box, el('span', { text: o.label || 'Check Box' })));
    } else if (o.control === 'combo') {
      const sel = el('select', { class: 'control-input field' });
      const link = o.cellLink && parseRange(o.cellLink);
      const fill = async () => {
        if (!o.inputRange) return;
        try {
          const d = await api('chartData', { sheet: this.app.grid.sheetId, range: o.inputRange, by: 'cols' });
          const items = (d.matrix || []).map((r) => r[0]).filter((v) => v !== null);
          sel.replaceChildren(...items.map((v, i) => el('option', { value: String(i + 1), text: String(v) })));
          if (link) { const cell = this.app.grid.cell(link[0], link[1]); if (cell) sel.value = cell.v; }
        } catch (e) { /* range not valid yet */ }
      };
      fill();
      sel.addEventListener('change', () => { if (link) this.app.exec('set', { sheet: this.app.grid.sheetId, r: link[0], c: link[1], text: sel.value }); });
      node.append(sel);
    }
  }

  // ---- ink ----

  // Pointer events cover mouse, pen and touch. The layer captures the
  // pointer, so a stroke ends wherever the button is released, and points
  // are kept inside the cell area, never over the row or column headers.
  startInk(tool, color, width) {
    this.stopInk();
    const g = this.app.grid;
    const layer = el('div', { class: 'ink-layer' + (tool === 'eraser' ? ' eraser' : '') });
    g.wrap.append(layer);
    this.ink = { layer, tool, color, width };
    this.clipToCells();
    let pts = null, svg = null, line = null, pointer = null;
    const at = (e) => {
      const L = g.L || g.layout();
      const r = layer.getBoundingClientRect();
      const x = Math.min(Math.max(e.clientX - r.left, L.hw), layer.clientWidth);
      const y = Math.min(Math.max(e.clientY - r.top, L.hh), layer.clientHeight);
      return [x, y];
    };
    const end = () => {
      if (pointer !== null && layer.hasPointerCapture(pointer)) layer.releasePointerCapture(pointer);
      pointer = null;
    };
    layer.addEventListener('pointerdown', (e) => {
      if (e.button !== 0 || pointer !== null) return;
      e.preventDefault();
      pointer = e.pointerId;
      layer.setPointerCapture(pointer);
      if (tool === 'eraser') { this.eraseAt(e.clientX, e.clientY); return; }
      pts = [at(e)];
      svg = document.createElementNS(SVGNS, 'svg');
      Object.assign(svg.style, { position: 'absolute', inset: '0', width: '100%', height: '100%', pointerEvents: 'none' });
      line = document.createElementNS(SVGNS, 'polyline');
      line.setAttribute('fill', 'none');
      line.setAttribute('stroke', color);
      line.setAttribute('stroke-width', width * g.zoom);
      line.setAttribute('stroke-linecap', 'round');
      if (tool === 'highlighter') line.setAttribute('stroke-opacity', '0.4');
      svg.append(line);
      layer.append(svg);
    });
    layer.addEventListener('pointermove', (e) => {
      if (e.pointerId !== pointer) return;
      if (tool === 'eraser') { this.eraseAt(e.clientX, e.clientY); return; }
      if (!pts) return;
      // Coalesced events keep the points the browser merged between frames,
      // so fast strokes stay curved instead of becoming straight segments.
      const events = e.getCoalescedEvents ? e.getCoalescedEvents() : [];
      for (const ev of events.length ? events : [e]) pts.push(at(ev));
      line.setAttribute('points', pts.map((p) => p.join(',')).join(' '));
    });
    layer.addEventListener('pointercancel', (e) => {
      if (e.pointerId !== pointer) return;
      end();
      if (svg) svg.remove();
      pts = null;
    });
    layer.addEventListener('pointerup', async (e) => {
      if (e.pointerId !== pointer) return;
      end();
      if (!pts) return;
      const z = g.zoom;
      const xs = pts.map((p) => p[0]), ys = pts.map((p) => p[1]);
      const x0 = Math.min(...xs) - width, y0 = Math.min(...ys) - width;
      const w = Math.max(...xs) - x0 + width, h = Math.max(...ys) - y0 + width;
      const a = this.anchorFor(x0, y0);
      const stroke = { tool, color, width, points: pts.map(([x, y]) => [Math.round((x - x0) / z * 10) / 10, Math.round((y - y0) / z * 10) / 10]) };
      pts = null;
      svg.remove();
      if (stroke.points.length < 2) return;
      await this.app.exec('object', { sheet: g.sheetId, action: 'add', obj: { type: 'ink', ...a, w: Math.max(4, Math.round(w / z)), h: Math.max(4, Math.round(h / z)), strokes: [stroke], name: 'Ink' } });
    });
  }

  eraseAt(cx, cy) {
    for (const o of this.list()) {
      if (o.type !== 'ink') continue;
      const n = this.nodes.get(o.id);
      if (!n) continue;
      const r = n.getBoundingClientRect();
      if (cx >= r.left && cx <= r.right && cy >= r.top && cy <= r.bottom && !this.erasing) {
        this.erasing = true;
        this.remove(o.id).finally(() => { this.erasing = false; });
        return;
      }
    }
  }

  stopInk() {
    if (this.ink) { this.ink.layer.remove(); this.ink = null; }
  }

  // Objects and ink are drawn in the cell area only, as in the desktop
  // application: they pass under the row and column headers.
  clipToCells() {
    const L = this.app.grid.L || this.app.grid.layout();
    const clip = `inset(${L.hh}px 0 0 ${L.hw}px)`;
    this.layer.style.clipPath = clip;
    if (this.ink) this.ink.layer.style.clipPath = clip;
  }
}
