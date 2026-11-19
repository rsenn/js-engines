// Generates docs/runtime-module-matrix.fods (flat ODS, opens in LibreOffice; `soffice --headless --convert-to ods` makes .ods).
//   node tools/matrix-sheet.mjs [out.fods]
// Score per cell: 100 proven here .. 70 loads, behaviour untested .. 45 attainable with work .. 25 hard .. 5 serious blocker;
// null = does not make sense (no colour, two-word reason). Edit the DATA below when the status changes.
import { writeFileSync } from 'node:fs';

const COLS = ['QuickJS (native)', 'Bun (N-API)', 'Deno (N-API)', 'Node (N-API)', 'SpiderMonkey (embedded)', 'Browser: wasm', 'Browser: JS shim / Web API', 'Browser: RPC to server'];

const N = (s, t) => [s, t];
const NA = (t) => [null, t];
const OK = N(100, 'works');
const PROVEN = N(100, 'proven');
const IMP = N(75, 'imports, untested');

// module: [what it is, quickjs, bun, deno, node, spidermonkey, wasm, shim, rpc, note]
const sm = (s, t = 'port core API') => N(s, t);
const DATA = {
  stk:         ['STK synths/filters (tick)', OK, PROVEN, PROVEN, PROVEN, sm(45), N(65, 'emscripten PoC planned'), N(30, 'AudioWorklet rewrite'), N(40, 'offline render only'), 'DSP per-sample: JIT gain biggest here'],
  sndobj:      ['SndObj audio library', OK, IMP, IMP, IMP, sm(45), N(60, 'emscripten feasible'), N(30, 'AudioWorklet rewrite'), N(40, 'offline render only'), ''],
  labsound:    ['WebAudio engine (C++)', IMP, IMP, IMP, IMP, sm(35), NA('not wasm'), N(90, 'is WebAudio'), NA('not useful'), 'labsound is WebAudio-shaped: in the browser the same script runs on the native WebAudio, it is never compiled to wasm. The installed .so was broken (lab::IIRFilterNode) until the 2026-11-19 rebuild; now imports on bun/node/deno'],
  aubio:       ['pitch/onset/beat analysis', OK, IMP, IMP, IMP, sm(45), N(60, 'emscripten feasible'), N(30, 'rewrite in JS'), N(55, 'async, offline'), ''],
  soundtouch:  ['time-stretch / pitch', OK, IMP, IMP, IMP, sm(45), N(65, 'emscripten feasible'), N(55, 'JS port exists'), N(55, 'async, offline'), 'LGPL'],
  rubberband:  ['time-stretch / pitch', OK, IMP, IMP, IMP, sm(45), N(60, 'emscripten feasible'), N(50, 'wasm builds exist'), N(55, 'async, offline'), 'GPL: bundle licence'],
  samplerate:  ['sample-rate conversion', OK, IMP, IMP, IMP, sm(45), N(70, 'emscripten feasible'), N(60, 'JS ports exist'), N(55, 'async, offline'), ''],
  sndfile:     ['audio file read/write', OK, IMP, IMP, IMP, sm(45), N(60, 'emscripten + MEMFS'), N(45, 'decodeAudioData only'), N(55, 'async, offline'), 'LGPL'],
  portaudio:   ['audio device I/O', OK, IMP, IMP, IMP, sm(45), NA('no devices'), N(55, 'WebAudio facade'), NA('no devices'), 'blocking read/write only, no callbacks'],
  portmidi:    ['MIDI device I/O', OK, IMP, IMP, IMP, sm(45), NA('no devices'), N(60, 'Web MIDI facade'), NA('no devices'), 'facade planned in TODO 8.5'],
  serial:      ['serial port', OK, IMP, IMP, IMP, sm(45), NA('no devices'), N(45, 'Web Serial, Chromium'), NA('no devices'), ''],
  opencv:      ['computer vision + DNN', OK, PROVEN, PROVEN, PROVEN, sm(40), N(35, 'huge, API differs'), N(35, 'opencv.js differs'), N(60, 'async, coarse calls'), 'Mat/blur/norm and ONNX u2netp DNN identical to QuickJS'],
  nanovg:      ['2D vector graphics (GL)', OK, PROVEN, PROVEN, PROVEN, sm(45), N(80, 'web/ binding exists'), N(80, 'Canvas2D shim'), NA('not useful'), 'pixel dump byte-identical on 4 runtimes; web/ is separate hand-written code'],
  glfw:        ['window + GL context', OK, PROVEN, PROVEN, PROVEN, sm(45), N(70, 'emscripten GLFW'), N(80, 'web/glfw.js shim'), NA('not useful'), 'headless run under xvfb; real display untested'],
  imgui:       ['immediate-mode GUI', N(50, 'unmaintained'), NA('dropped (broken)'), NA('dropped (broken)'), NA('dropped (broken)'), NA('dropped (broken)'), NA('dropped (broken)'), NA('dropped (broken)'), NA('dropped (broken)'), 'user decision: glfw + nanovg are the GUI stack'],
  lws:         ['libwebsockets server/client', OK, N(50, 'imports, loop unproven'), N(50, 'imports, loop unproven'), N(50, 'imports, loop unproven'), sm(25, 'event loop, sockets'), NA('server role'), NA('native fetch/WebSocket'), NA('is the server'), 'JS_LoadModule/JS_EvalFunction stubs throw; Bun-style API on QuickJS is the actual goal'],
  sqlite:      ['SQLite', OK, IMP, IMP, IMP, sm(45), N(60, 'sqlite-wasm exists'), N(60, 'sqlite-wasm exists'), N(60, 'predefined queries'), ''],
  pgsql:       ['PostgreSQL client', OK, IMP, IMP, IMP, sm(45), NA('no raw sockets'), NA('no raw sockets'), N(60, 'server proxy'), ''],
  mysql:       ['MySQL client', OK, IMP, IMP, IMP, sm(45), NA('no raw sockets'), NA('no raw sockets'), N(60, 'server proxy'), ''],
  archive:     ['libarchive', OK, IMP, IMP, IMP, sm(45), N(50, 'emscripten feasible'), N(50, 'JS libs exist'), N(50, 'async'), ''],
  magic:       ['libmagic file types', OK, IMP, IMP, IMP, sm(45), N(45, 'database file needed'), N(45, 'JS sniffers'), N(50, 'async'), ''],
  yaml:        ['YAML parse/write', OK, IMP, IMP, IMP, sm(50), N(65, 'emscripten feasible'), N(80, 'js-yaml exists'), NA('pointless'), ''],
  lexer:       ['tokenizer (qjs-modules)', OK, IMP, IMP, IMP, sm(50), N(65, 'emscripten feasible'), N(50, 'JS rewrite'), NA('pointless'), 'embeds the location class'],
  location:    ['source locations', OK, IMP, IMP, IMP, sm(50), N(65, 'emscripten feasible'), N(55, 'JS rewrite'), NA('pointless'), 'adapter keeps exports alive: fixed a double free'],
  list:        ['linked list', OK, IMP, IMP, IMP, sm(50), N(65, 'emscripten feasible'), N(70, 'JS class easy'), NA('pointless'), ''],
  queue:       ['queue', OK, IMP, IMP, IMP, sm(50), N(65, 'emscripten feasible'), N(70, 'JS class easy'), NA('pointless'), ''],
  repeater:    ['async repeater', OK, IMP, IMP, IMP, sm(50), N(65, 'emscripten feasible'), N(75, 'JS port exists'), NA('pointless'), ''],
  predicate:   ['composable predicates', OK, IMP, IMP, IMP, sm(50), N(65, 'emscripten feasible'), N(65, 'JS rewrite'), NA('pointless'), ''],
  tree_walker: ['object tree walker', OK, IMP, IMP, IMP, sm(50), N(65, 'emscripten feasible'), N(65, 'JS rewrite'), NA('pointless'), ''],
  arraybuffer_sink: ['ArrayBuffer sink', OK, IMP, IMP, IMP, sm(50), N(65, 'emscripten feasible'), N(70, 'JS rewrite'), NA('pointless'), ''],
  pointer:     ['JSON-pointer / raw pointers', OK, IMP, IMP, IMP, sm(35, 'exotic objects'), N(40, 'wasm memory only'), N(50, 'JS rewrite'), NA('pointless'), ''],
  virtual:     ['virtual objects (exotic)', OK, IMP, IMP, IMP, sm(35, 'exotic objects'), N(55, 'emscripten feasible'), N(50, 'Proxy rewrite'), NA('pointless'), ''],
  wasm:        ['WebAssembly runner', OK, NA('native WebAssembly'), NA('native WebAssembly'), NA('native WebAssembly'), NA('native WebAssembly'), NA('native WebAssembly'), NA('native WebAssembly'), NA('pointless'), 'the other runtimes have WebAssembly built in'],
  ffi:         ['libffi calls', OK, NA('own FFI'), NA('own FFI'), N(25, 'crash in JSCallback'), N(20, 'needs libffi bridge'), NA('no native ABI'), NA('no native ABI'), NA('no native ABI'), 'Bun (bun:ffi) and Deno (Deno.dlopen) bring their own FFI'],
};


// ---- measured results (matrix/tests/sweep.sh -> build/matrix/results.tsv): override the estimates for QuickJS/Bun/Deno/Node
import { existsSync, readFileSync } from 'node:fs';
const RESULTS = 'build/matrix/results.tsv';
// module -> [suite, test files]; a module may list several suites. Modules without an entry have no unit test anywhere (a gap).
const TESTMAP = {
  archive: [['qjs-modules', ['test-archive.js']]], arraybuffer_sink: [['qjs-modules', ['test-arraybuffer-sink.js']]],
  list: [['qjs-modules', ['test-list.js']]], location: [['qjs-modules', ['test-location.js']]], magic: [['qjs-modules', ['test-magic.js']]],
  mysql: [['qjs-modules', ['test-mysql.js']]], pgsql: [['qjs-modules', ['test-pgsql.js']]], pointer: [['qjs-modules', ['test-pointer.js']]],
  predicate: [['qjs-modules', ['test-predicate.js']]], queue: [['qjs-modules', ['test-queue.js']]], repeater: [['qjs-modules', ['test-repeater.js']]],
  serial: [['qjs-modules', ['test-serial.js']]], sqlite: [['qjs-modules', ['test-sqlite.js']]], tree_walker: [['qjs-modules', ['test-tree-walker.js']]],
  virtual: [['qjs-modules', ['test-virtual.js']]], wasm: [['qjs-modules', ['test-wasm.js']]], yaml: [['qjs-modules', ['test-yaml.js']]],
  lexer: [['qjs-modules', ['test-lexer.js', 'test-lexer-bnf.js', 'test-lexer-comments.js', 'test-lexer-cpp.js', 'test-lexer-ecmascript.js', 'test-lexer-reader.js', 'test-lexer-shell.js', 'test-lex.js']]],
  stk: [['qjs-sound', ['stk-tostringtag-order.js']]],
  portaudio: [['qjs-sound', ['portaudio-pastream-buffer-format.js', 'portaudio-pastream-getters.js', 'portaudio-pastream-reopen-after-close.js']]],
  nanovg: [['qjs-nanovg', ['render.js']]], glfw: [['qjs-nanovg', ['render.js']]],
  opencv: [['qjs-opencv', ['test_morphology_3.js', 'test_rotated_rect.js', 'test_barcode.js']]],
};
const measured = new Map(); // "suite/file/runtime" -> [ok, fail]
if (existsSync(RESULTS))
  for (const l of readFileSync(RESULTS, 'utf8').trim().split('\n')) {
    const [suite, file, rt, ok, fail] = l.split('\t');
    measured.set(`${suite}/${file}/${rt}`, [+ok, +fail]);
  }
const RT = ['qjsm', 'bun', 'deno', 'node'];
const sums = (mod, rt) => {
  let ok = 0, tot = 0, any = false;
  for (const [suite, files] of TESTMAP[mod] ?? []) for (const f of files) {
    const m = measured.get(`${suite}/${f}/${rt}`);
    if (m) { any = true; ok += m[0]; tot += m[0] + m[1]; }
  }
  return any ? [ok, tot] : null;
};
const measuredNote = new Map();
for (const mod of Object.keys(DATA)) {
  const ref = sums(mod, 'qjsm');
  if (!ref || ref[0] === 0) continue;           // no baseline: keep the estimate
  const d = DATA[mod];
  RT.forEach((rt, i) => {
    const m = sums(mod, rt);
    if (!m) return;
    const ratio = Math.min(1, m[0] / ref[0]);
    const score = ratio >= 1 ? 100 : Math.max(5, Math.round(ratio * 90));
    d[1 + i] = [score, ratio >= 1 ? `${m[0]}/${ref[0]} tests pass` : `${m[0]}/${ref[0]} tests pass`];
  });
  measuredNote.set(mod, `unit tests (${TESTMAP[mod].map(([s, f]) => `${s}: ${f.length} file${f.length > 1 ? 's' : ''}`).join('; ')}); score = passed / passed on qjsm`);
}

// score -> colour: 100 green, 70 yellow, 45 orange, 25 red, 5 deep red
const STOPS = [[100, [87, 187, 138]], [85, [150, 205, 120]], [70, [255, 214, 102]], [45, [244, 162, 89]], [25, [224, 102, 102]], [5, [140, 20, 20]]];
function colour(s) {
  for (let i = 0; i < STOPS.length - 1; i++) {
    const [a, ca] = STOPS[i], [b, cb] = STOPS[i + 1];
    if (s <= a && s >= b) {
      const t = (a - s) / (a - b);
      return ca.map((v, k) => Math.round(v + (cb[k] - v) * t));
    }
  }
  return s > 100 ? STOPS[0][1] : STOPS.at(-1)[1];
}
const hex = (c) => '#' + c.map((v) => v.toString(16).padStart(2, '0')).join('');
const esc = (s) => String(s).replace(/&/g, '&amp;').replace(/</g, '&lt;').replace(/>/g, '&gt;');

const styles = new Map(); // hex -> style name
function cellStyle(s) {
  const c = colour(s), h = hex(c);
  if (!styles.has(h)) styles.set(h, { name: `c${styles.size}`, dark: c[0] * 0.3 + c[1] * 0.6 + c[2] * 0.1 < 90 });
  return styles.get(h).name;
}
const cell = (text, style) => `<table:table-cell${style ? ` table:style-name="${style}"` : ''} office:value-type="string"><text:p>${esc(text)}</text:p></table:table-cell>`;
const row = (cells) => `<table:table-row>${cells.join('')}</table:table-row>`;

const rows = [];
rows.push(row([cell('Module', 'head'), cell('What it is', 'head'), ...COLS.map((c) => cell(c, 'head')), cell('Notes', 'head')]));
for (const [name, d] of Object.entries(DATA)) {
  const [what, ...cs] = d, note = cs.pop();
  rows.push(row([cell(name, 'name'), cell(what, 'plain'), ...cs.map(([s, t]) => cell(t, s == null ? 'na' : cellStyle(s))), cell([note, measuredNote.get(name)].filter(Boolean).join(' | '), 'plain')]));
}

const legend = [
  [100, 'works / proven here (identical results to QuickJS)'],
  [75, 'loads and registers, behaviour not tested yet'],
  [65, 'attainable: known recipe, work needed (emscripten, port, shim)'],
  [45, 'attainable with real effort or an API difference'],
  [30, 'hard: big redesign or partial semantics'],
  [20, 'serious blocker: crash or missing foundation'],
  [5, 'near impossible'],
];
const lrows = [row([cell('Colour scale', 'head'), cell('Meaning', 'head')]), ...legend.map(([s, t]) => row([cell(`${s}`, cellStyle(s)), cell(t, 'plain')])),
  row([cell('', 'plain'), cell('', 'plain')]),
  row([cell('(no colour)', 'na'), cell('does not make sense: the two-word reason is in the cell', 'plain')]),
  row([cell('', 'plain'), cell('', 'plain')]),
  row([cell('Status date', 'name'), cell('2026-11-18; generated by tools/matrix-sheet.mjs (edit DATA there, not the sheet)', 'plain')]),
  row([cell('Proven', 'name'), cell('stk, opencv (Mat, blur, ONNX DNN), nanovg+glfw (render dump) byte-identical on QuickJS, Bun, Deno, Node; 31 of 34 modules import on Bun, Node, Deno', 'plain')]),
  row([cell('SpiderMonkey', 'name'), cell('only the point.c-level proof of concept runs; the 16-function core milestone is not ported (TODO section 7), so every module is "port core API"', 'plain')]),
  row([cell('Embedded V8/JSC', 'name'), cell('not separate columns: Deno is V8 and Bun is JSC through N-API; the embedded shims (v8/jsc) are old hand-written wrappers to be retired', 'plain')]),
  row([cell('Browser columns', 'name'), cell('wasm = emscripten build of the real module (TODO 10.2); JS shim = existing Web API or JS reimplementation; RPC = call executed on the server (async only, TODO 10.4)', 'plain')]),
];


// ---- Tests sheet: where is the test for each module, per runtime counts; gaps listed
const trows = [row(['Module', 'Test suite', 'File', ...RT.map((r) => r), 'Status'].map((t) => cell(t, 'head')))];
for (const mod of Object.keys(DATA)) {
  const entries = TESTMAP[mod];
  if (!entries) {
    const why = DATA[mod][1][1] === 'works' && DATA[mod][2][0] == null ? '' : '';
    trows.push(row([cell(mod, 'name'), cell('(none)', 'plain'), cell('', 'plain'), ...RT.map(() => cell('', 'plain')), cell('GAP: no unit test in any qjs-* project (see TODO section 12: adopt a suite or write one)', 'plain')]));
    continue;
  }
  for (const [suite, files] of entries) for (const f of files) {
    const cells = RT.map((rt) => { const m = measured.get(`${suite}/${f}/${rt}`); return m ? cell(`${m[0]}/${m[0] + m[1]}`, 'plain') : cell('not run', 'na'); });
    trows.push(row([cell(mod, 'name'), cell(suite, 'plain'), cell(f, 'plain'), ...cells, cell('', 'plain')]));
  }
}
// ---- Targets sheet: platforms wanted by the user (estimates [K] except the host)
const TARGETS = [
  ['x86_64 Linux (this machine)', [100, 'qjsm: native'], [100, 'Bun 1.4.2: measured'], [100, 'Deno: measured'], [100, 'Node 23: measured'], [35, 'PoC only'], 'measured here'],
  ['Raspberry Pi 4 (aarch64-linux-gnu)', [75, 'cmake cross/native build'], [65, 'linux-arm64 Bun exists'], [65, 'linux-arm64 Deno exists'], [80, 'Node available'], [40, 'own aarch64 build (long)'], 'wanted target; nothing built yet; JSValue box trick is the same on 64-bit ARM; ALSA for portaudio/portmidi'],
  ['Termux (aarch64-linux-android)', [70, 'cmake in Termux'], [20, 'no official Android Bun'], [20, 'unofficial on Android'], [75, 'pkg nodejs'], [30, 'bionic build, long'], 'wanted target; bionic libc, no X11: nanovg needs EGL/GLES; audio via OpenSL/AAudio (portaudio?)'],
];
const grow = [row(['Platform', 'qjsm bundle', 'Bun bundle', 'Deno bundle', 'Node bundle', 'SpiderMonkey bundle', 'Notes'].map((t) => cell(t, 'head')))];
for (const [name, ...cs] of TARGETS) {
  const note = cs.pop();
  grow.push(row([cell(name, 'name'), ...cs.map(([sc, t]) => cell(t, cellStyle(sc))), cell(note, 'plain')]));
}
grow.push(row([cell('', 'plain')]));
grow.push(row([cell('Wanted (user): a qjsm, a Bun and a SpiderMonkey bundle on each target platform. Scores for Pi 4 and Termux are estimates from general knowledge, not measurements.', 'plain')]));

const styleXml = [...styles].map(([h, s]) => `<style:style style:name="${s.name}" style:family="table-cell"><style:table-cell-properties fo:background-color="${h}" fo:border="0.5pt solid #ffffff" style:vertical-align="middle" fo:wrap-option="wrap"/><style:text-properties fo:color="${s.dark ? '#ffffff' : '#222222'}"/></style:style>`).join('');

const doc = `<?xml version="1.0" encoding="UTF-8"?>
<office:document xmlns:office="urn:oasis:names:tc:opendocument:xmlns:office:1.0" xmlns:style="urn:oasis:names:tc:opendocument:xmlns:style:1.0" xmlns:text="urn:oasis:names:tc:opendocument:xmlns:text:1.0" xmlns:table="urn:oasis:names:tc:opendocument:xmlns:table:1.0" xmlns:fo="urn:oasis:names:tc:opendocument:xmlns:xsl-fo-compatible:1.0" office:version="1.2" office:mimetype="application/vnd.oasis.opendocument.spreadsheet">
<office:automatic-styles>
<style:style style:name="colw" style:family="table-column"><style:table-column-properties style:column-width="3.4cm"/></style:style>
<style:style style:name="colname" style:family="table-column"><style:table-column-properties style:column-width="3.2cm"/></style:style>
<style:style style:name="colwhat" style:family="table-column"><style:table-column-properties style:column-width="5cm"/></style:style>
<style:style style:name="colnote" style:family="table-column"><style:table-column-properties style:column-width="9cm"/></style:style>
<style:style style:name="head" style:family="table-cell"><style:table-cell-properties fo:background-color="#2b2b2b" fo:wrap-option="wrap" style:vertical-align="middle"/><style:text-properties fo:color="#ffffff" fo:font-weight="bold"/></style:style>
<style:style style:name="name" style:family="table-cell"><style:table-cell-properties fo:wrap-option="wrap" style:vertical-align="middle"/><style:text-properties fo:font-weight="bold"/></style:style>
<style:style style:name="plain" style:family="table-cell"><style:table-cell-properties fo:wrap-option="wrap" style:vertical-align="middle"/></style:style>
<style:style style:name="na" style:family="table-cell"><style:table-cell-properties fo:wrap-option="wrap" fo:border="0.5pt solid #dddddd" style:vertical-align="middle"/><style:text-properties fo:color="#888888" fo:font-style="italic"/></style:style>
${styleXml}
</office:automatic-styles>
<office:body><office:spreadsheet>
<table:table table:name="Runtime x module"><table:table-column table:style-name="colname"/><table:table-column table:style-name="colwhat"/><table:table-column table:style-name="colw" table:number-columns-repeated="${COLS.length}"/><table:table-column table:style-name="colnote"/>${rows.join('')}</table:table>
<table:table table:name="Tests"><table:table-column table:style-name="colname"/><table:table-column table:style-name="colname"/><table:table-column table:style-name="colwhat"/><table:table-column table:style-name="colw" table:number-columns-repeated="4"/><table:table-column table:style-name="colnote"/>${trows.join('')}</table:table>
<table:table table:name="Targets"><table:table-column table:style-name="colwhat"/><table:table-column table:style-name="colw" table:number-columns-repeated="5"/><table:table-column table:style-name="colnote"/>${grow.join('')}</table:table>
<table:table table:name="Legend and notes"><table:table-column table:style-name="colname"/><table:table-column table:style-name="colnote"/>${lrows.join('')}</table:table>
</office:spreadsheet></office:body></office:document>
`;

const out = process.argv[2] ?? 'docs/runtime-module-matrix.fods';
writeFileSync(out, doc);
console.log(`${out}: ${Object.keys(DATA).length} modules x ${COLS.length} runtimes`);
