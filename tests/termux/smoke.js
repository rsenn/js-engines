/* smoke.js: functional smoke test of the Termux stack on the device (qjsm).
 *
 *   QUICKJS_MODULE_PATH=<lib/quickjs>:<lib/.../quickjs> qjsm smoke.js [WAV]
 *
 * One line per check, `PASS name` or `FAIL name: reason`; exit code 1 on a failure.
 * WAV: a 16-bit mono 44100 Hz file (examples/gen-wav.js writes one), default $TMPDIR/melody.wav.
 */
import * as std from 'std';
import * as os from 'os';

let failed = 0;
const pass = name => console.log('PASS', name);
const fail = (name, e) => { failed++; console.log('FAIL', name + ':', String(e && e.message || e).slice(0, 160)); };
const check = (name, cond, what) => (cond ? pass(name) : fail(name, what));

const wav = scriptArgs[1] || (std.getenv('TMPDIR') || '.') + '/melody.wav';

/* sndfile: read the wav back */
try {
  const sf = await import('sndfile');
  const f = new sf.SndFile(wav, sf.SFM_READ);
  const buf = new Float32Array(4096);
  const n = f.read(buf);
  let peak = 0;
  for(let i = 0; i < buf.length; i++) peak = Math.max(peak, Math.abs(buf[i]));
  check('sndfile read', f.samplerate === 44100 && f.channels === 1 && Number(f.frames) > 100000 && n > 0 && peak > 0.1,
    `sr ${f.samplerate} ch ${f.channels} frames ${f.frames} read ${n} peak ${peak}`);
  f.close();
} catch(e) { fail('sndfile read', e); }

/* samplerate: 1 kHz sine 44100 -> 48000 keeps the energy and scales the length */
try {
  const sr = await import('samplerate');
  const c = new sr.SampleRateConverter(sr.SRC_SINC_FASTEST, 1);
  const N = 8192, input = new Float32Array(N);
  for(let i = 0; i < N; i++) input[i] = Math.sin(2 * Math.PI * 1000 * i / 44100);
  const out = c.process(input, 48000 / 44100, true);
  let e = 0;
  for(let i = 1000; i < out.length - 1000; i++) e += out[i] * out[i];
  const rms = Math.sqrt(e / (out.length - 2000));
  check('samplerate 44100->48000', Math.abs(out.length / N - 48000 / 44100) < 0.02 && Math.abs(rms - Math.SQRT1_2) < 0.02,
    `length ratio ${out.length / N} rms ${rms}`);
} catch(e) { fail('samplerate 44100->48000', e); }

/* ffi: call libc through dlsym */
try {
  const { CFunction, dlsym, RTLD_DEFAULT } = await import('ffi');
  const abs = new CFunction({ ptr: dlsym(RTLD_DEFAULT, 'abs'), args: ['i32'], returns: 'i32' });
  check('ffi libc abs', abs(-42) === 42, 'abs(-42) = ' + abs(-42));
} catch(e) { fail('ffi libc abs', e); }

/* opencv: draw, edge detect, ArUco marker round trip */
try {
  const cv = await import('opencv');
  const img = new cv.Mat(120, 160, cv.CV_8UC1, new cv.Scalar(0));
  cv.rectangle(img, new cv.Point(20, 20), new cv.Point(90, 80), new cv.Scalar(255), -1);
  const edges = new cv.Mat();
  cv.Canny(img, edges, 50, 150);
  check('opencv canny', cv.countNonZero(edges) > 100, 'edge pixels ' + cv.countNonZero(edges));

  const dict = cv.getPredefinedDictionary(cv.DICT_4X4_50);
  const marker = dict.generateImageMarker(7, 120);
  const canvas = new cv.Mat();
  cv.copyMakeBorder(marker, canvas, 60, 60, 60, 60, cv.BORDER_CONSTANT, new cv.Scalar(255));
  const det = new cv.aruco.ArucoDetector(dict);
  const res = det.detectMarkers(canvas);
  const ids = res.ids && res.ids.data32S ? Array.from(res.ids.data32S) : [];
  check('opencv aruco detect', ids.length == 1 && ids[0] == 7, 'ids ' + JSON.stringify(ids));
} catch(e) { fail('opencv', e); }

/* lws: an in-process HTTP server and client, one request (needs the node-compat 'globals', see BUGS misc-module-no-futimes-on-android) */
console.log('RUN lws loopback');
const watchdog = os.setTimeout(() => { fail('lws loopback', 'did not complete in 10 s (module load or request hung)'); std.exit(1); }, 10000);
try {
  const { serve, Response } = await import('serve.js');
  const { fetch } = await import('fetch.js');
  const port = 18931;
  serve({ port, hostname: '127.0.0.1', fetch: () => new Response('hello from lws') });
  const r = await fetch(`http://127.0.0.1:${port}/`);
  const t = await r.text();
  check('lws loopback', t === 'hello from lws' && r.status === 200, `status ${r.status} body ${t}`);
} catch(e) { fail('lws loopback', e); }
os.clearTimeout(watchdog);

std.exit(failed ? 1 : 0);
