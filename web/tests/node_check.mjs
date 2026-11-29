// node web/tests/node_check.mjs ID ROM_DIR [seconds]: the page's machine module in Node, through the
// same C API the AudioWorklet uses. Boots from the ROM folder, sets the defaults, renders noise at
// 48 kHz in 128-frame blocks, checks the output, prints readouts and speed.
// It runs as the worklet does: an AudioWorklet has no `performance`, only `currentTime`, so both are
// set up that way before the module loads (worklet.mjs then supplies the clock the module needs), and
// the hardware panel is read and a key pressed while audio runs.
import fs from 'node:fs';
import path from 'node:path';
import { fileURLToPath } from 'node:url';
import { Machine } from '../page/machine.mjs';

const wall = performance;          // for timing the run
delete globalThis.performance;     // as in an AudioWorkletGlobalScope
globalThis.currentTime = 0;        // its audio clock, in seconds
await import('../page/worklet.mjs');

const [id, dir, secs = '5'] = process.argv.slice(2);
const here = path.dirname(fileURLToPath(import.meta.url));
const create = (await import(path.join(here, '..', 'page', 'machines', id + '.js'))).default;
const m = await Machine.load(create);
const files = fs.readdirSync(dir).filter((f) => fs.statSync(path.join(dir, f)).isFile())
  .map((f) => ({ name: f, bytes: new Uint8Array(fs.readFileSync(path.join(dir, f))) }));
const rec = m.recognise(files);
console.log(m.info.name + ': ' + rec.describe);
let fails = 0;
const check = (ok, what) => { console.log(`  ${ok ? 'ok  ' : 'FAIL'} ${what}`); if (!ok) fails++; };
check(rec.complete, 'ROMs recognised');
const err = m.boot(files, 48000);
check(!err, 'boots' + (err ? ': ' + err : ''));
if (err) process.exit(1);
m.setParams(m.info.params.map((p) => p.def));
let seed = 1;
const rnd = () => ((seed = (seed * 1103515245 + 12345) >>> 0) / 2 ** 32 - 0.5) * 0.2;
const n = 128, blocks = Math.round(Number(secs) * 48000 / n);
const inL = new Float32Array(n), inR = new Float32Array(n), outL = new Float32Array(n), outR = new Float32Array(n);
let e = 0, finite = true;
const layout = m.panelLayout();
const key = layout && layout.elements.find((el) => el.k === 'key');
let panelErr = '', panels = 0;
const t0 = wall.now();
for (let k = 0; k < blocks; k++) {
  for (let i = 0; i < n; i++) { inL[i] = k < blocks / 2 ? rnd() : 0; inR[i] = inL[i]; }
  m.process(inL, inR, outL, outR, n);
  globalThis.currentTime = (k + 1) * n / 48000;
  if (layout && k % 12 === 0 && !panelErr) {   // the worklet reads the panel ~30 times a second
    try {
      if (key && k === 120) m.panelKey(key.id, true);
      if (key && k === 240) m.panelKey(key.id, false);
      panels += m.panel().valid ? 1 : 0;
    } catch (ex) { panelErr = String(ex); }
  }
  for (let i = 0; i < n; i++) { e += outL[i] * outL[i] + outR[i] * outR[i]; finite &&= Number.isFinite(outL[i] + outR[i]); }
}
const s = (wall.now() - t0) / 1000;
// a NaN and an infinity in the input (an upstream node gone wrong) count as silence: the output
// stays finite then and after, so the machine is not left stuck
let sane = true;
for (let k = 0; k < 40; k++) {
  for (let i = 0; i < n; i++) { inL[i] = rnd(); inR[i] = inL[i]; }
  if (k === 2) { inL[5] = NaN; inR[5] = NaN; inL[70] = Infinity; inR[71] = -Infinity; }
  m.process(inL, inR, outL, outR, n);
  for (let i = 0; i < n; i++) sane &&= Number.isFinite(outL[i]) && Number.isFinite(outR[i]);
}
check(finite && e > 1e-6, `output finite and not silent (energy ${e.toExponential(2)})`);
check(sane, 'NaN and infinite input samples: the output stays finite');
if (layout) check(!panelErr && panels > 0, `the panel reads and takes a key without \`performance\`${panelErr ? ': ' + panelErr : ` (${panels} reads)`}`);
const r = m.readouts();
check(r.param.length === m.info.params.length, `readouts for ${r.param.length} params; panel "${r.panel}"`);
console.log(`  latency ${m.latency()} samples; ${secs} s in ${s.toFixed(2)} s = ${(Number(secs) / s).toFixed(1)}x real time; ${m.presets().length} presets`);
process.exit(fails ? 1 : 0);
