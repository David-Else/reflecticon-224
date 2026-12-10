// The hardware panel on the page: an SVG drawn from the machine's kit::PanelLayout (millimetres;
// kw_panel_layout) and lit from its PanelState (kw_panel), the same data the JUCE editor draws.
// Keys are momentary (pointer down/up; shift-click latches one for chords; computer keys from the
// layout's hotkeys), knobs drag up/down, faders drag along their slot, switches click, encoders turn
// (drag or scroll; each detent is a key press) and push (click). Callbacks:
//   key(id, down)          a panel key
//   param(paramId, value)  a knob or switch bound to a parameter (plain value)
//   input(id, value)       a knob or switch that is a panel input
//   getParam(paramId)      the parameter's plain value now; getInput(id) likewise
// The caller passes the parameter table (for ranges).

const NS = 'http://www.w3.org/2000/svg';
// a knob's travel for its DialStyle, [start, span] in degrees clockwise from 12 o'clock, as the JUCE
// editor's dialStart / dialSpan: DialTop (0) 0 just left of 12 o'clock, 9 at about 10 o'clock (the AMS
// knobs); Dial300 (1) the usual pot, 7 to 5 o'clock. Read through DialMask (3), as the editor does: the bits
// above it are PotStyle (PotSpun, the DP/4's knobs)
const dialArc = (e) => ((e.style & 3) === 1 ? [-150, 300] : [-10, 288]);
// the lettering's faces (kit::LegendFace): CSS family and cap height / em, as kit_panel.cpp's kCuts
const FACES = [["'Kit Geometric'", 0.700], ["'Kit Grotesque'", 0.729], ["'Kit Extended'", 0.686], ["'Kit Condensed'", 0.718]];

// the 5 x 7 character LCD glyphs (shared/core/lcd_font.hpp: the same table): code -> 7 rows, bit 4 the left column
const LCD5X7 = {
  0x20: [0,0,0,0,0,0,0], 0x21: [4,4,4,4,4,0,4], 0x22: [10,10,10,0,0,0,0], 0x23: [10,10,31,10,31,10,10], 0x24: [4,15,20,14,5,30,4], 0x25: [24,25,2,4,8,19,3],
  0x26: [12,18,20,8,21,18,13], 0x27: [12,4,8,0,0,0,0], 0x28: [2,4,8,8,8,4,2], 0x29: [8,4,2,2,2,4,8], 0x2A: [0,4,21,14,21,4,0], 0x2B: [0,4,4,31,4,4,0],
  0x2C: [0,0,0,0,12,4,8], 0x2D: [0,0,0,31,0,0,0], 0x2E: [0,0,0,0,0,12,12], 0x2F: [0,1,2,4,8,16,0], 0x30: [14,17,19,21,25,17,14], 0x31: [4,12,4,4,4,4,14],
  0x32: [14,17,1,2,4,8,31], 0x33: [31,2,4,2,1,17,14], 0x34: [2,6,10,18,31,2,2], 0x35: [31,16,30,1,1,17,14], 0x36: [6,8,16,30,17,17,14], 0x37: [31,1,2,4,8,8,8],
  0x38: [14,17,17,14,17,17,14], 0x39: [14,17,17,15,1,2,12], 0x3A: [0,12,12,0,12,12,0], 0x3B: [0,12,12,0,12,4,8], 0x3C: [2,4,8,16,8,4,2], 0x3D: [0,0,31,0,31,0,0],
  0x3E: [8,4,2,1,2,4,8], 0x3F: [14,17,1,2,4,0,4], 0x40: [14,17,1,13,21,21,14], 0x41: [14,17,17,17,31,17,17], 0x42: [30,17,17,30,17,17,30], 0x43: [14,17,16,16,16,17,14],
  0x44: [28,18,17,17,17,18,28], 0x45: [31,16,16,30,16,16,31], 0x46: [31,16,16,30,16,16,16], 0x47: [14,17,16,23,17,17,15], 0x48: [17,17,17,31,17,17,17], 0x49: [14,4,4,4,4,4,14],
  0x4A: [7,2,2,2,2,18,12], 0x4B: [17,18,20,24,20,18,17], 0x4C: [16,16,16,16,16,16,31], 0x4D: [17,27,21,21,17,17,17], 0x4E: [17,17,25,21,19,17,17], 0x4F: [14,17,17,17,17,17,14],
  0x50: [30,17,17,30,16,16,16], 0x51: [14,17,17,17,21,18,13], 0x52: [30,17,17,30,20,18,17], 0x53: [15,16,16,14,1,1,30], 0x54: [31,4,4,4,4,4,4], 0x55: [17,17,17,17,17,17,14],
  0x56: [17,17,17,17,17,10,4], 0x57: [17,17,17,21,21,21,10], 0x58: [17,17,10,4,10,17,17], 0x59: [17,17,17,10,4,4,4], 0x5A: [31,1,2,4,8,16,31], 0x5B: [14,8,8,8,8,8,14],
  0x5C: [17,10,31,4,31,4,4], 0x5D: [14,2,2,2,2,2,14], 0x5E: [4,10,17,0,0,0,0], 0x5F: [0,0,0,0,0,0,31], 0x60: [8,4,2,0,0,0,0], 0x61: [0,0,14,1,15,17,15],
  0x62: [16,16,22,25,17,17,30], 0x63: [0,0,14,16,16,17,14], 0x64: [1,1,13,19,17,17,15], 0x65: [0,0,14,17,31,16,14], 0x66: [6,9,8,28,8,8,8], 0x67: [0,15,17,17,15,1,14],
  0x68: [16,16,22,25,17,17,17], 0x69: [4,0,12,4,4,4,14], 0x6A: [2,0,6,2,2,18,12], 0x6B: [16,16,18,20,24,20,18], 0x6C: [12,4,4,4,4,4,14], 0x6D: [0,0,26,21,21,17,17],
  0x6E: [0,0,22,25,17,17,17], 0x6F: [0,0,14,17,17,17,14], 0x70: [0,0,30,17,30,16,16], 0x71: [0,0,13,19,15,1,1], 0x72: [0,0,22,25,16,16,16], 0x73: [0,0,14,16,14,1,30],
  0x74: [8,8,28,8,8,9,6], 0x75: [0,0,17,17,17,19,13], 0x76: [0,0,17,17,17,10,4], 0x77: [0,0,17,17,21,21,10], 0x78: [0,0,17,10,4,10,17], 0x79: [0,0,17,17,15,1,14],
  0x7A: [0,0,31,2,4,8,31], 0x7B: [2,4,4,8,4,4,2], 0x7C: [4,4,4,4,4,4,4], 0x7D: [8,4,4,2,4,4,8], 0x7E: [0,4,2,31,2,4,0], 0x7F: [0,4,8,31,8,4,0],
  0xDF: [28,20,28,0,0,0,0], 0xFF: [31,31,31,31,31,31,31],
};

const ALPHA14 = [
  0x0000, 0x0006, 0x0202, 0x12CE, 0x12ED, 0x0C24, 0x2359, 0x0400, 0x2400, 0x0900, 0x3FC0, 0x12C0, 0x0800, 0x00C0, 0x0000, 0x0C00,
  0x0C3F, 0x0006, 0x00DB, 0x008F, 0x00E6, 0x2069, 0x00FD, 0x0007, 0x00FF, 0x00EF, 0x1200, 0x0A00, 0x2400, 0x00C8, 0x0900, 0x1083,
  0x02BB, 0x00F7, 0x128F, 0x0039, 0x120F, 0x00F9, 0x0071, 0x00BD, 0x00F6, 0x1209, 0x001E, 0x2470, 0x0038, 0x0536, 0x2136, 0x003F,
  0x00F3, 0x203F, 0x20F3, 0x00ED, 0x1201, 0x003E, 0x0C30, 0x2836, 0x2D00, 0x1500, 0x0C09, 0x0039, 0x2100, 0x000F, 0x0C03, 0x0008];
const SEG14 = [[1.3, 1, 8.7, 1], [9, 1.4, 9, 6.6], [9, 7.4, 9, 12.6], [1.3, 13, 8.7, 13], [1, 7.4, 1, 12.6], [1, 1.4, 1, 6.6],
  [1.4, 7, 4.6, 7], [5.4, 7, 8.6, 7], [1.6, 1.8, 4.5, 6.3], [5, 1.5, 5, 6.5], [8.4, 1.8, 5.5, 6.3], [4.5, 7.7, 1.6, 12.2],
  [5, 7.5, 5, 12.5], [5.5, 7.7, 8.4, 12.2]];

const hex = (argb, fb) => '#' + ((argb || fb) & 0xffffff).toString(16).padStart(6, '0');
// JUCE's Colour::brighter / darker / getPerceivedBrightness on an ARGB number, for parts the editor shades that way
const rgb = (argb) => [(argb >> 16) & 255, (argb >> 8) & 255, argb & 255];
const hex3 = (c) => '#' + c.map((v) => Math.trunc(v).toString(16).padStart(2, '0')).join('');
const brighter = (argb, k) => hex3(rgb(argb).map((v) => 255 - (255 - v) / (1 + k)));
const darker = (argb, k) => hex3(rgb(argb).map((v) => v / (1 + k)));
const perceived = (argb) => Math.hypot(...rgb(argb).map((v, i) => v / 255 * Math.sqrt([0.241, 0.691, 0.068][i])));
// n radial strokes from radius r0 to r1 round (cx, cy), as one path (a knob's flutes, an encoder's grip)
function spokes(cx, cy, r0, r1, n) {
  let d = '';
  for (let i = 0; i < n; i++) {
    const s = Math.sin(i * 2 * Math.PI / n), c = -Math.cos(i * 2 * Math.PI / n);
    d += `M${(cx + s * r0).toFixed(3)} ${(cy + c * r0).toFixed(3)}L${(cx + s * r1).toFixed(3)} ${(cy + c * r1).toFixed(3)}`;
  }
  return d;
}
function el(tag, attrs, parent) {
  const e = document.createElementNS(NS, tag);
  for (const [k, v] of Object.entries(attrs)) e.setAttribute(k, v);
  if (parent) parent.append(e);
  return e;
}

export class Panel {
  constructor(layout, params, cb) {
    this.L = layout;
    this.params = params;
    this.cb = cb;
    this.down = new Set();
    this.latched = new Set();
    this.kbd = new Map();   // KeyboardEvent.code -> key id
    this.leds = [];         // [{e: element, id}]
    this.digits = [];       // [{segs: [paths], id}]
    this.alphas = [];       // [{cells: [[lines]], id, count}]
    this.keys = new Map();  // key id -> group
    this.knobs = [];        // [{g, e, get, set}]
    this.switches = [];
    this.svg = el('svg', { viewBox: `0 0 ${layout.width} ${layout.height}`, class: 'hwpanel', role: 'group', 'aria-label': 'front panel' });
    this.defs = el('defs', {}, this.svg);   // gradients made for this layout's colours (grad)
    this.draw();
    this.onKeyDown = (ev) => this.keyboard(ev, true);
    this.onKeyUp = (ev) => this.keyboard(ev, false);
    addEventListener('keydown', this.onKeyDown);
    addEventListener('keyup', this.onKeyUp);
    addEventListener('blur', () => this.releaseAll());
  }

  destroy() {
    this.releaseAll();
    removeEventListener('keydown', this.onKeyDown);
    removeEventListener('keyup', this.onKeyUp);
    this.svg.remove();
  }

  press(id, down) {
    if (down === this.down.has(id)) return;
    if (down) this.down.add(id); else this.down.delete(id);
    this.cb.key(id, down);
    this.keys.get(id)?.classList.toggle('down', down);
  }
  releaseAll() {
    for (const id of [...this.down]) this.press(id, false);
    this.latched.clear();
    this.kbd.clear();
    for (const g of this.keys.values()) g.classList.remove('latched');
  }

  keyboard(ev, down) {
    if (!this.svg.isConnected || this.svg.closest('[hidden]')) return;
    const t = ev.target;
    if (t && (t.tagName === 'INPUT' || t.tagName === 'SELECT' || t.tagName === 'TEXTAREA')) return;
    if (!down) {
      const id = this.kbd.get(ev.code);
      if (id === undefined) return;
      this.kbd.delete(ev.code);
      if (![...this.kbd.values()].includes(id)) this.press(id, false);
      ev.preventDefault();
      return;
    }
    if (ev.metaKey || ev.ctrlKey || ev.altKey) return;
    if (this.kbd.has(ev.code)) { ev.preventDefault(); return; }   // auto-repeat
    const k = ev.key.length === 1 ? ev.key.toLowerCase() : ev.key;
    for (const e of this.L.elements) {
      if (e.k !== 'key' || !e.hotkey) continue;
      const hit = e.hotkey === 'UP' ? k === 'ArrowUp' : e.hotkey === 'DOWN' ? k === 'ArrowDown'
        : [...e.hotkey].some((c) => (c === '\r' ? k === 'Enter' : c === k));
      if (!hit) continue;
      this.kbd.set(ev.code, e.id);
      this.press(e.id, true);
      ev.preventDefault();
      return;
    }
  }

  // the lettering, in the faces the plugins carry (shared/fonts, loaded by style.css): code = face * 1000 + weight
  // (kit::lettering), 0 = the layout's printed legends' (key: its key caps'); cap = cap height in mm; tracking = an
  // element's extra letter spacing (em), added to the layout's
  font(cap, code = 0, key = false, tracking = 0) {
    const L = this.L;
    if (!code) code = key ? (L.keyLettering || (L.lettering || 0) * 1000 + 500) : (L.lettering || 0) * 1000 + (L.weight || 500);
    const [family, capRatio] = FACES[Math.min(3, Math.floor(code / 1000))];
    const f = { 'font-size': (cap / capRatio).toFixed(2), 'white-space': 'pre', 'font-family': family, 'font-weight': code % 1000 };
    if ((L.tracking || 0) + tracking) f['letter-spacing'] = `${(L.tracking || 0) + tracking}em`;
    return f;
  }

  // a linear gradient from c0 to c1 over the shape's box, top to bottom (diag: top left to bottom right), as a fill
  grad(c0, c1, diag = false) {
    const id = `kitG${diag ? 'd' : 'v'}${c0.slice(1)}${c1.slice(1)}`;
    if (!this.defs.querySelector('#' + id)) {
      const g = el('linearGradient', { id, x1: 0, y1: 0, x2: diag ? 1 : 0, y2: 1 }, this.defs);
      el('stop', { offset: '0%', 'stop-color': c0 }, g);
      el('stop', { offset: '100%', 'stop-color': c1 }, g);
    }
    return `url(#${id})`;
  }

  draw() {
    const L = this.L, s = this.svg, ink = hex(L.ink);
    el('rect', { x: 0, y: 0, width: L.width, height: L.height, rx: 0.8, fill: hex(L.face) }, s);
    const ledInKey = new Set();
    for (const e of L.elements) {
      if (e.k !== 'key') continue;
      for (const l of L.elements) {
        const cx = l.x + l.w / 2, cy = l.y + l.h / 2;
        if (l.k === 'led' && cx > e.x && cx < e.x + e.w && cy > e.y && cy < e.y + e.h) ledInKey.add(l);
      }
    }
    for (const e of L.elements) {
      switch (e.k) {
        case 'hole':
          if (e.style === 0) el('rect', { x: e.x, y: e.y, width: e.w, height: e.h, rx: e.h / 2, fill: '#050505', stroke: '#3a3a3a', 'stroke-width': 0.2 }, s);
          else el('circle', { cx: e.x + e.w / 2, cy: e.y + e.h / 2, r: e.w / 2, fill: '#2a2a2a', stroke: '#111', 'stroke-width': 0.3 }, s);
          break;
        case 'frame':
          if (e.style === 1) el('rect', { x: e.x, y: e.y, width: e.w, height: e.h, rx: 0.5, fill: hex(e.colour, 0xb0b0b0) }, s);
          else el('rect', { x: e.x, y: e.y, width: e.w, height: e.h, rx: 0.4, fill: 'none', stroke: ink, 'stroke-width': 0.32 }, s);
          break;
        case 'path': el('path', { d: e.text, fill: hex(e.colour, L.ink) }, s); break;
        case 'window':
          el('rect', { x: e.x - 0.6, y: e.y - 0.6, width: e.w + 1.2, height: e.h + 1.2, rx: 0.4, fill: '#070303' }, s);
          el('rect', { x: e.x, y: e.y, width: e.w, height: e.h, fill: '#1e0707' }, s);
          break;
        case 'text': {
          const anchor = e.style === 1 ? 'start' : e.style === 2 ? 'end' : 'middle';
          const t = el('text', { x: e.x, y: e.y, fill: hex(e.colour, L.ink), 'text-anchor': anchor, 'dominant-baseline': 'central', ...this.font(e.size || 2.1, e.font, false, e.tracking || 0) }, s);
          t.textContent = e.text;
          break;
        }
        case 'led':   // a two-colour LED (colour2) is lit in its second colour by leds[id + 1]
          if (!ledInKey.has(e)) this.leds.push({ e: this.led(s, e), id: e.id, c2: e.colour2 ? [hex(e.colour, 0xff2a1a), hex(e.colour2, 0x3fbf4a)] : null });
          break;
        case 'digit': this.digit(s, e); break;
        case 'alpha': this.alpha(s, e); break;
        case 'key': this.key(s, e, L.elements.filter((l) => ledInKey.has(l) && l.x + l.w / 2 > e.x && l.x + l.w / 2 < e.x + e.w && l.y + l.h / 2 > e.y && l.y + l.h / 2 < e.y + e.h)); break;
        case 'pot': this.pot(s, e); break;
        case 'switch': this.toggle(s, e); break;
        case 'fader': this.fader(s, e); break;
        case 'encoder': this.encoder(s, e); break;
      }
    }
  }

  led(parent, e) {
    if (e.style === 1) {   // a bar: its lens fills the rectangle
      el('rect', { x: e.x - 0.25, y: e.y - 0.25, width: e.w + 0.5, height: e.h + 0.5, rx: 0.25, fill: '#080808' }, parent);
      const g = el('g', { class: 'led', style: `--c:${hex(e.colour, 0xff2a1a)}` }, parent);
      el('rect', { x: e.x - e.h * 0.6, y: e.y - e.h * 0.6, width: e.w + e.h * 1.2, height: e.h * 2.2, rx: e.h * 0.6, class: 'glow' }, g);
      el('rect', { x: e.x, y: e.y, width: e.w, height: e.h, rx: 0.25, class: 'lens' }, g);
      return g;
    }
    const cx = e.x + e.w / 2, cy = e.y + e.h / 2, r = e.w / 2;
    el('circle', { cx, cy, r: r + 0.35, fill: '#080808' }, parent);
    const g = el('g', { class: e.style === 2 ? 'led clear' : 'led', style: `--c:${hex(e.colour, 0xff2a1a)}` }, parent);
    el('circle', { cx, cy, r: r * 1.9, class: 'glow' }, g);
    el('circle', { cx, cy, r, class: 'lens' }, g);
    el('circle', { cx: cx - r * 0.25, cy: cy - r * 0.25, r: r * 0.35, class: 'hi' }, g);
    return g;
  }

  digit(parent, e) {
    const sx = e.w / 12, sy = e.h / 18, t = 1.55, gp = 0.28, slant = 0.12;
    const P = (x, y) => `${(e.x + (x + (18 - y) * slant) * sx).toFixed(3)},${(e.y + y * sy).toFixed(3)}`;
    const h = (x0, x1, y) => `M${P(x0, y)} L${P(x0 + t / 2, y - t / 2)} L${P(x1 - t / 2, y - t / 2)} L${P(x1, y)} L${P(x1 - t / 2, y + t / 2)} L${P(x0 + t / 2, y + t / 2)}Z`;
    const v = (x, y0, y1) => `M${P(x, y0)} L${P(x + t / 2, y0 + t / 2)} L${P(x + t / 2, y1 - t / 2)} L${P(x, y1)} L${P(x - t / 2, y1 - t / 2)} L${P(x - t / 2, y0 + t / 2)}Z`;
    const g = el('g', { class: 'digit', style: `--c:${hex(e.colour, 0xff2a1a)}` }, parent);
    let paths;   // [bit, d]
    if (e.style === 1) paths = [[6, h(0.6, 9.4, 9)], [1, v(5, 3.2, 9 - gp)], [1, v(5, 9 + gp, 14.8)]];
    else {
      const c = P(10.9, 17).split(',').map(Number);
      paths = [[0, h(1 + gp, 9 - gp, 1)], [1, v(9, 1 + gp, 9 - gp)], [2, v(9, 9 + gp, 17 - gp)], [3, h(1 + gp, 9 - gp, 17)],
        [4, v(1, 9 + gp, 17 - gp)], [5, v(1, 1 + gp, 9 - gp)], [6, h(1 + gp, 9 - gp, 9)],
        [7, `M${c[0] - 0.85 * sx},${c[1]} a${0.85 * sx},${0.85 * sx} 0 1,0 ${1.7 * sx},0 a${0.85 * sx},${0.85 * sx} 0 1,0 ${-1.7 * sx},0`]];
    }
    this.digits.push({ id: e.id, segs: paths.map(([bit, d]) => ({ bit, p: el('path', { d }, g) })) });
  }

  alpha(parent, e) {
    const n = Math.max(1, e.count), cw = e.w / n, cells = [];
    if (e.style & 2) {   // a character LCD (AlphaLcd): 5 x 8 dot cells, 5.9 dot pitches a cell, as kit_panel.cpp draws it
      const g = el('g', { class: 'lcd', style: `--c:${hex(e.colour, 0xff2a1a)}` }, parent);
      const px = cw / 5.9, py = e.h / 8;
      for (let i = 0; i < n; i++) {
        const x0 = e.x + cw * i + (cw - 5 * px) / 2, dots = [];
        for (let y = 0; y < 8; y++)
          for (let x = 0; x < 5; x++) dots.push(el('rect', { x: x0 + x * px, y: e.y + y * py, width: px * 0.96, height: py * 0.96 }, g));
        cells.push(dots);
      }
      this.alphas.push({ id: Math.max(0, e.id), cells, lcd: true });
      return;
    }
    const g = el('g', { class: 'alpha', style: `--c:${hex(e.colour, 0xff2a1a)}` }, parent);
    for (let i = 0; i < n; i++) {
      const x0 = e.x + cw * i + cw * 0.12, w = cw * 0.76, sx = w / 10, sy = e.h / 14;
      const P = (x, y) => [x0 + (x + (14 - y) * 0.1) * sx, e.y + y * sy];
      const segs = SEG14.map(([a, b, c, d]) => {
        const [x1, y1] = P(a, b), [x2, y2] = P(c, d);
        return el('line', { x1, y1, x2, y2, 'stroke-width': Math.max(0.25, sx * 1.05), 'stroke-linecap': 'round' }, g);
      });
      if (e.style & 1) {   // a decimal point, lit by a '.' after the cell's character
        const [cx, cy] = P(10.6, 13);
        segs.dp = el('line', { x1: cx, y1: cy, x2: cx, y2: cy, 'stroke-width': Math.max(0.3, sx * 1.4), 'stroke-linecap': 'round' }, g);
      }
      cells.push(segs);
    }
    this.alphas.push({ id: Math.max(0, e.id), cells, dots: (e.style & 1) !== 0 });
  }

  key(parent, e, leds) {
    const g = el('g', { class: `key k${e.style}`, tabindex: -1 }, parent);
    if (e.style === 3) g.style.setProperty('--cap', hex(e.colour, 0xdcdcd8));
    const printed = e.style === 4;   // a flat membrane key: the layout's artwork under it is its face
    if (!printed) el('rect', { x: e.x + 0.25, y: e.y + 0.65, width: e.w - 0.5, height: e.h - 0.5, rx: 0.5, class: 'shadow' }, g);
    const body = el('g', { class: 'body' }, g);
    if (printed) el('rect', { x: e.x, y: e.y, width: e.w, height: e.h, rx: 0.5, class: 'cap' }, body);
    else el('rect', { x: e.x + 0.25, y: e.y + 0.25, width: e.w - 0.5, height: e.h - 0.5, rx: 0.5, class: 'cap' }, body);
    if (e.style === 0) el('rect', { x: e.x + 0.25, y: e.y + 0.25, width: e.w - 0.5, height: (e.h - 0.5) * 0.42, rx: 0.5, class: 'slope' }, body);
    if (e.text) {
      const t = el('text', { x: e.x + e.w / 2, y: e.y + e.h / 2 + 0.2, 'text-anchor': 'middle', 'dominant-baseline': 'central', class: 'legend', ...this.font(e.size > 0 ? e.size : e.h * (e.style === 1 ? 0.58 : 0.35), e.font, true) }, body);
      if (printed) t.style.fill = hex(e.colour, 0x1a1a1a);
      t.textContent = e.text;
    }
    for (const l of leds) this.leds.push({ e: this.led(body, l), id: l.id, c2: l.colour2 ? [hex(l.colour, 0xff2a1a), hex(l.colour2, 0x3fbf4a)] : null });
    if (e.hotkey) el('title', {}, g).textContent = 'key: ' + e.hotkey.replace('\r', 'Return');
    g.addEventListener('pointerdown', (ev) => {
      ev.preventDefault();
      if (ev.shiftKey || this.latched.has(e.id)) {
        const on = !this.latched.has(e.id);
        if (on) this.latched.add(e.id); else this.latched.delete(e.id);
        g.classList.toggle('latched', on);
        this.press(e.id, on);
        return;
      }
      g.setPointerCapture(ev.pointerId);
      this.press(e.id, true);
      const up = () => { g.removeEventListener('pointerup', up); g.removeEventListener('pointercancel', up); this.press(e.id, false); };
      g.addEventListener('pointerup', up);
      g.addEventListener('pointercancel', up);
    });
    this.keys.set(e.id, g);
  }

  range(e) {
    if (e.param) {
      const p = this.params.find((q) => q.id === e.param);
      return p ? { min: p.min, max: p.max, def: p.def, name: p.name } : null;
    }
    const i = this.L.inputs.find((q) => q.id === e.id);
    return i ? { min: i.min, max: i.max, def: i.def, name: i.name } : null;
  }
  value(e) { return e.param ? this.cb.getParam(e.param) : this.cb.getInput(e.id); }
  setValue(e, v) { if (e.param) this.cb.param(e.param, v); else this.cb.input(e.id, v); }

  pot(parent, e) {
    const cx = e.x + e.w / 2, cy = e.y + e.h / 2, r = e.w / 2, rg = this.range(e);
    const [a0, span] = dialArc(e), cap = e.size || 2.2;   // size: numeral cap height
    const legend = (deg, R, s) => {
      const a = deg * Math.PI / 180;
      const t = el('text', { x: cx + Math.sin(a) * R, y: cy - Math.cos(a) * R, fill: hex(this.L.ink), 'text-anchor': 'middle', 'dominant-baseline': 'central', ...this.font(cap, e.font, false, e.tracking || 0) }, parent);
      t.textContent = s;
      return t;
    };
    const bar = e.text.indexOf('|');
    if (bar >= 0) {   // "low|high": a label at each end of the travel, moved outward by 0.3 of (its width + 1 mm)
      [e.text.slice(0, bar), e.text.slice(bar + 1)].forEach((s, i) => {
        const t = legend(a0 + span * i, r + 0.6 * cap + 1, s);
        t.setAttribute('dx', i ? 0.3 : -0.3);
        t.style.transformBox = 'fill-box';   // so the percentage is of the text's own width
        t.style.transform = `translateX(${i ? 30 : -30}%)`;
      });
    } else {   // one numeral per character, spread evenly over the travel
      const n = e.text.length;
      for (let i = 0; n >= 2 && i < n; i++) legend(a0 + span * i / (n - 1), r + 0.75 * cap + 0.8, e.text[i]);
    }
    const g = el('g', { class: 'knob' }, parent);
    const turns = [];   // the parts that go round with the knob
    if (e.colour) {   // a matte coloured cap on a finely fluted black body, as the JUCE editor's KnobLook draws it
      el('circle', { cx, cy: cy + r * 0.08, r, fill: 'rgba(0,0,0,0.35)' }, g);
      el('circle', { cx, cy, r, fill: this.grad('#262626', '#0c0c0c') }, g);
      turns.push(el('path', { d: spokes(cx, cy, r * 0.9, r * 0.98, 48), stroke: 'rgba(58,58,58,0.5)', 'stroke-width': Math.max(0.1, r * 0.02) }, g));
      el('circle', { cx, cy, r: r * 0.76, fill: this.grad(brighter(e.colour, 0.06), darker(e.colour, 0.12)), stroke: 'rgba(0,0,0,0.35)', 'stroke-width': Math.max(0.1, r * 0.024) }, g);
      turns.push(el('line', { x1: cx, y1: cy - r * 0.1, x2: cx, y2: cy - r * 0.72, stroke: perceived(e.colour) > 0.6 ? '#2a2a2a' : '#f4f4f0', 'stroke-width': Math.max(0.3, r * 0.09), 'stroke-linecap': 'round' }, g));
    } else {   // the chrome knob
      el('circle', { cx, cy: cy + r * 0.1, r, fill: 'rgba(0,0,0,0.45)' }, g);
      el('circle', { cx, cy, r, fill: 'url(#kitKnobSkirt)', stroke: '#555', 'stroke-width': 0.15 }, g);
      el('circle', { cx, cy, r: r * 0.66, fill: 'url(#kitKnobCap)', stroke: '#58595a', 'stroke-width': 0.2 }, g);
      turns.push(el('line', { x1: cx, y1: cy - r * 0.16, x2: cx, y2: cy - r * 0.66, stroke: '#202020', 'stroke-width': Math.max(0.3, r * 0.08), 'stroke-linecap': 'round' }, g));
    }
    if (rg) el('title', {}, g).textContent = rg.name;
    const show = () => {
      if (!rg) return;
      const f = (this.value(e) - rg.min) / (rg.max - rg.min || 1);
      for (const t of turns) t.setAttribute('transform', `rotate(${a0 + span * Math.min(1, Math.max(0, f))} ${cx} ${cy})`);
    };
    g.addEventListener('pointerdown', (ev) => {
      if (!rg) return;
      ev.preventDefault();
      g.setPointerCapture(ev.pointerId);
      const y0 = ev.clientY, v0 = this.value(e);
      const move = (m) => {
        const v = Math.min(rg.max, Math.max(rg.min, v0 + (y0 - m.clientY) / 220 * (rg.max - rg.min) * (m.shiftKey ? 0.2 : 1)));
        this.setValue(e, v);
        show();
      };
      const up = () => { g.removeEventListener('pointermove', move); g.removeEventListener('pointerup', up); };
      g.addEventListener('pointermove', move);
      g.addEventListener('pointerup', up);
    });
    g.addEventListener('dblclick', () => { if (rg) { this.setValue(e, rg.def); show(); } });
    this.knobs.push(show);
    show();
  }

  // an endless encoder, as the JUCE editor's EncoderKnob: one detent (8 px of drag up or down, a wheel's notch)
  // is a press of key id (counter-clockwise) or id + 1; a click without turning pushes it (key id + 2) if
  // style has EncoderPush (1). EncoderDimple (2): a smooth dome with a finger dimple, no pointer. colour = its cap
  encoder(parent, e) {
    const cx = e.x + e.w / 2, cy = e.y + e.h / 2, d = Math.min(e.w, e.h) / 1.1, r = d / 2;   // room for the shadow
    const col = e.colour || 0xff1c1c1c, push = (e.style & 1) !== 0;
    const g = el('g', { class: 'encoder' }, parent);
    el('title', {}, g).textContent = e.text + (push ? ': drag or scroll to turn, click to push' : ': drag or scroll to turn');
    let pos = 0, show;   // detents turned; drawn as 24 a turn
    if (e.style & 2) {
      el('circle', { cx, cy: cy + d * 0.03, r, fill: 'rgba(0,0,0,0.5)' }, g);
      el('circle', { cx, cy, r, fill: this.grad(brighter(col, 0.7), darker(col, 0.6), true) }, g);
      el('circle', { cx, cy, r: r - d * 0.045, fill: this.grad(brighter(col, 0.15), darker(col, 0.45)) }, g);
      const dim = el('circle', { r: d * 0.19, fill: this.grad(darker(col, 0.8), brighter(col, 0.4)), stroke: 'rgba(255,255,255,0.07)', 'stroke-width': Math.max(0.12, d * 0.008) }, g);
      show = () => {   // the dimple at rest left of centre, a little low
        const a = pos * Math.PI / 12 - Math.PI * 0.58;
        dim.setAttribute('cx', cx + Math.sin(a) * d * 0.21);
        dim.setAttribute('cy', cy - Math.cos(a) * d * 0.21);
      };
    } else {
      el('circle', { cx, cy: cy + d * 0.05, r, fill: 'rgba(0,0,0,0.45)' }, g);
      el('circle', { cx, cy, r, fill: this.grad(brighter(col, 0.25), darker(col, 0.5)) }, g);
      const t = el('g', {}, g);
      el('path', { d: spokes(cx, cy, d * 0.43, d * 0.49, 36), stroke: 'rgba(0,0,0,0.35)', 'stroke-width': Math.max(0.12, d * 0.015) }, t);
      el('line', { x1: cx, y1: cy - d * 0.18, x2: cx, y2: cy - d * 0.38, stroke: '#e8e8e4', 'stroke-width': Math.max(0.2, d * 0.05) }, t);
      show = () => t.setAttribute('transform', `rotate(${pos * 15} ${cx} ${cy})`);
    }
    show();
    const tap = (id) => { this.press(id, true); this.press(id, false); };
    const turn = (n) => {
      for (let i = 0; i < Math.abs(n); i++) tap(e.id + (n > 0 ? 1 : 0));
      pos += n;
      show();
    };
    g.addEventListener('pointerdown', (ev) => {
      ev.preventDefault();
      g.setPointerCapture(ev.pointerId);
      const x0 = ev.clientX, y0 = ev.clientY;
      let done = 0, turned = false;
      const move = (m) => {
        const px = y0 - m.clientY - done * 8;
        if (Math.abs(px) < 8) return;
        const n = Math.trunc(px / 8);
        done += n;
        turned = true;
        turn(n);
      };
      const up = (u) => {
        g.removeEventListener('pointermove', move);
        g.removeEventListener('pointerup', up);
        g.removeEventListener('pointercancel', up);
        if (u.type === 'pointerup' && push && !turned && Math.hypot(u.clientX - x0, u.clientY - y0) < 4) tap(e.id + 2);
      };
      g.addEventListener('pointermove', move);
      g.addEventListener('pointerup', up);
      g.addEventListener('pointercancel', up);
    });
    // a mouse wheel's notch (a line step, or a big pixel step) is one detent; a trackpad's small steps
    // turn by their pixels at the drag's rate
    let wheel = 0;
    g.addEventListener('wheel', (ev) => {
      ev.preventDefault();
      const dy = -ev.deltaY;   // up = clockwise
      if (!dy) return;
      if (ev.deltaMode !== 0 || Math.abs(dy) >= 50) { turn(dy > 0 ? 1 : -1); return; }
      wheel += dy / 8;
      const n = Math.trunc(wheel);
      wheel -= n;
      if (n) turn(n);
    }, { passive: false });
  }

  // a slide pot: vertical when h > w (top = max), else horizontal (right = max); the cap is the
  // short side by 0.75 of it, and its centre stops half a cap from each end (as the JUCE editor draws it)
  fader(parent, e) {
    const vert = e.h > e.w, sh = vert ? e.w : e.h, cap = sh * 0.75, rg = this.range(e);
    const len = (vert ? e.h : e.w) - cap, slot = Math.max(0.25, sh * 0.09);
    const g = el('g', { class: 'fader' }, parent);
    if (vert) el('rect', { x: e.x + e.w / 2 - slot / 2, y: e.y + cap * 0.3, width: slot, height: e.h - cap * 0.6, rx: slot / 2, fill: '#050505' }, g);
    else el('rect', { x: e.x + cap * 0.3, y: e.y + e.h / 2 - slot / 2, width: e.w - cap * 0.6, height: slot, rx: slot / 2, fill: '#050505' }, g);
    const knob = el('g', {}, g);
    const cw = vert ? e.w : cap, ch = vert ? cap : e.h;
    el('rect', { x: 0, y: sh * 0.06, width: cw, height: ch, rx: sh * 0.06, fill: 'rgba(0,0,0,0.45)' }, knob);
    el('rect', { x: 0, y: 0, width: cw, height: ch, rx: sh * 0.06, fill: 'url(#kitFaderCap)', stroke: '#4a4a4a', 'stroke-width': Math.max(0.1, sh * 0.015) }, knob);
    for (let i = -2; i <= 2; i++) {
      const t = i * cap * 0.12;
      if (vert) el('line', { x1: 0.2, y1: ch / 2 + t, x2: cw - 0.2, y2: ch / 2 + t, stroke: '#050505', 'stroke-width': Math.max(0.1, cap * 0.03) }, knob);
      else el('line', { x1: cw / 2 + t, y1: 0.2, x2: cw / 2 + t, y2: ch - 0.2, stroke: '#050505', 'stroke-width': Math.max(0.1, cap * 0.03) }, knob);
    }
    if (rg) el('title', {}, g).textContent = rg.name;
    const frac = () => rg ? Math.min(1, Math.max(0, (this.value(e) - rg.min) / (rg.max - rg.min || 1))) : 0;
    const show = () => {
      const f = frac();
      if (vert) knob.setAttribute('transform', `translate(${e.x} ${e.y + (1 - f) * len})`);
      else knob.setAttribute('transform', `translate(${e.x + f * len} ${e.y})`);
    };
    g.addEventListener('pointerdown', (ev) => {
      if (!rg) return;
      ev.preventDefault();
      g.setPointerCapture(ev.pointerId);
      const box = this.svg.getBoundingClientRect(), px = box.width / this.L.width;   // screen px per mm
      const p0 = vert ? ev.clientY : ev.clientX, f0 = frac();
      const move = (m) => {
        const d = ((vert ? p0 - m.clientY : m.clientX - p0) / px) / (len || 1) * (m.shiftKey ? 0.2 : 1);
        this.setValue(e, rg.min + Math.min(1, Math.max(0, f0 + d)) * (rg.max - rg.min));
        show();
      };
      const up = () => { g.removeEventListener('pointermove', move); g.removeEventListener('pointerup', up); };
      g.addEventListener('pointermove', move);
      g.addEventListener('pointerup', up);
    });
    g.addEventListener('dblclick', () => { if (rg) { this.setValue(e, rg.def); show(); } });
    this.knobs.push(show);
    show();
  }

  toggle(parent, e) {
    const cx = e.x + e.w / 2, cy = e.y + e.h / 2;
    const g = el('g', { class: 'switch' + (e.param || e.id >= 0 ? ' live' : '') }, parent);
    if (e.style >= 2) { this.slide(g, e); return; }
    // sized from the element, as the JUCE editor draws it
    const len = e.h * 0.4, wid = e.w * 0.24;
    el('circle', { cx, cy, r: e.w * 0.3, fill: 'url(#kitNut)' }, g);
    el('circle', { cx, cy, r: e.w * 0.185, fill: '#3a3a38' }, g);
    const lever = el('rect', { x: cx - wid / 2, width: wid, height: len, rx: wid * 0.45, fill: 'url(#kitLever)' }, g);
    const tip = el('circle', { cx, r: wid * 0.625, fill: '#f8f8f6' }, g);
    const rg = this.range(e);
    if (rg) el('title', {}, g).textContent = rg.name;
    const show = () => {
      const on = (e.param || e.id >= 0) ? this.value(e) > 0.5 : e.style === 1;
      const upPos = on === (e.style === 1);
      lever.setAttribute('y', upPos ? cy - len * 0.95 : cy - len * 0.05);
      tip.setAttribute('cy', upPos ? cy - len * 0.95 + wid / 2 : cy + len * 0.95 - wid / 2);
    };
    g.addEventListener('click', () => {
      if (!(e.param || e.id >= 0)) return;
      this.setValue(e, this.value(e) > 0.5 ? 0 : 1);
      show();
    });
    this.switches.push(show);
    show();
  }

  // a horizontal slide switch (style 2: left is on, 3: right is on), as the JUCE editor draws it
  slide(g, e) {
    el('rect', { x: e.x, y: e.y, width: e.w, height: e.h, rx: 0.3, fill: '#050505', stroke: '#34363a', 'stroke-width': 0.12 }, g);
    const sw = e.w * 0.52, kh = e.h * 0.9;
    const knob = el('g', {}, g);
    el('rect', { x: 0, y: e.y + (e.h - kh) / 2, width: sw, height: kh, rx: 0.25, fill: '#2c2d30' }, knob);
    for (let i = 1; i < 7; i++)
      el('rect', { x: sw * i / 7 - 0.06, y: e.y + e.h * 0.2, width: 0.12, height: e.h * 0.6, fill: '#0a0a0b' }, knob);
    const rg = this.range(e);
    if (rg) el('title', {}, g).textContent = rg.name;
    const show = () => {
      const on = (e.param || e.id >= 0) ? this.value(e) > 0.5 : false;
      const left = on === (e.style === 2);
      knob.setAttribute('transform', `translate(${left ? e.x : e.x + e.w - sw} 0)`);
    };
    g.addEventListener('click', () => {
      if (!(e.param || e.id >= 0)) return;
      this.setValue(e, this.value(e) > 0.5 ? 0 : 1);
      show();
    });
    this.switches.push(show);
    show();
  }

  // a parameter or input changed elsewhere (easy mode, adopt, presets)
  sync() { for (const f of this.knobs) f(); for (const f of this.switches) f(); }

  update(st) {
    const valid = !!st.valid;
    const level = (id) => (valid && id >= 0 && st.leds && id < st.leds.length ? st.leds[id] / 255 : 0);
    for (const { e, id, c2 } of this.leds) {
      let lv = level(id);
      if (c2 && id >= 0) {   // the brighter of its two colours shows
        const lv2 = level(id + 1);
        e.style.setProperty('--c', lv2 > lv ? c2[1] : c2[0]);
        lv = Math.max(lv, lv2);
      }
      e.style.setProperty('--lv', lv);
      e.classList.toggle('on', lv > 0);
    }
    for (const d of this.digits) {
      const v = valid && st.digits ? st.digits[d.id] || 0 : 0;
      for (const s of d.segs) s.p.classList.toggle('on', !!(v >> s.bit & 1));
    }
    for (const a of this.alphas) {
      const txt = valid && st.alpha ? st.alpha : '';
      let at = a.id;
      if (a.lcd) {
        a.cells.forEach((dots, i) => {
          const code = a.id + i < txt.length ? txt.charCodeAt(a.id + i) & 0xff : 32, rows = LCD5X7[code];
          dots.forEach((d, k) => d.classList.toggle('on', k < 35 ? !!(rows && rows[k / 5 | 0] >> (4 - k % 5) & 1) : code === 0xff));
        });
        continue;
      }
      a.cells.forEach((cell) => {
        let ch = at < txt.length ? txt.charCodeAt(at++) : 32, dp = false;
        if (a.dots && ch === 46) { ch = 32; dp = true; }
        else if (a.dots && txt.charCodeAt(at) === 46) { dp = true; at++; }
        if (ch >= 97 && ch <= 122) ch -= 32;
        const bits = ch >= 32 && ch < 96 ? ALPHA14[ch - 32] : 0;
        cell.forEach((ln, k) => ln.classList.toggle('on', !!(bits >> k & 1)));
        if (cell.dp) cell.dp.classList.toggle('on', dp);
      });
    }
    const held = new Set(st.held || []);
    for (const [id, g] of this.keys) g.classList.toggle('driver', held.has(id));
    const locked = new Set(st.locked || []);
    for (const [id, g] of this.keys) g.classList.toggle('locked', locked.has(id));
  }
}

// gradients shared by every panel (once per page)
export function panelDefs() {
  if (document.getElementById('kitPanelDefs')) return;
  const svg = el('svg', { id: 'kitPanelDefs', width: 0, height: 0, style: 'position:absolute' });
  const defs = el('defs', {}, svg);
  const rg = el('radialGradient', { id: 'kitKnobSkirt', cx: '35%', cy: '30%', r: '80%' }, defs);
  el('stop', { offset: '0%', 'stop-color': '#e6e6e2' }, rg);
  el('stop', { offset: '100%', 'stop-color': '#6c6d6e' }, rg);
  const cg = el('linearGradient', { id: 'kitKnobCap', x1: 0, y1: 0, x2: 1, y2: 1 }, defs);
  el('stop', { offset: '0%', 'stop-color': '#f4f4f2' }, cg);
  el('stop', { offset: '100%', 'stop-color': '#9a9b9c' }, cg);
  const ng = el('linearGradient', { id: 'kitNut', x1: 0, y1: 0, x2: 1, y2: 1 }, defs);
  el('stop', { offset: '0%', 'stop-color': '#c8c8c4' }, ng);
  el('stop', { offset: '100%', 'stop-color': '#5a5a58' }, ng);
  const fg = el('linearGradient', { id: 'kitFaderCap', x1: 0, y1: 0, x2: 0, y2: 1 }, defs);
  el('stop', { offset: '0%', 'stop-color': '#3a3a3a' }, fg);
  el('stop', { offset: '100%', 'stop-color': '#101010' }, fg);
  const lg = el('linearGradient', { id: 'kitLever', x1: 0, y1: 0, x2: 1, y2: 0 }, defs);
  el('stop', { offset: '0%', 'stop-color': '#f0f0ee' }, lg);
  el('stop', { offset: '100%', 'stop-color': '#7a7a78' }, lg);
  document.body.prepend(svg);
}
