/* gen-wav: write a test recording, a short melody of plain sine notes with a
 * pause between them, as 16-bit mono wav at 44100 Hz (dsp-report.js reads it)
 *
 *   qjs-sm examples/gen-wav.js OUT.wav
 */
import * as std from 'std';

const SR = 44100;
const notes = [[69, 0.5], [72, 0.5], [76, 0.5], [79, 0.5], [76, 0.5], [72, 0.5], [69, 1]]; // midi, seconds
const pause = 0.08;
const out = [];

for(const [midi, secs] of notes) {
  const f = 440 * 2 ** ((midi - 69) / 12), n = Math.round(secs * SR);

  for(let i = 0; i < n; i++) {
    const env = Math.min(1, i / 200, (n - i) / 400); // short attack and release, no clicks

    out.push(Math.round(0.6 * env * Math.sin((2 * Math.PI * f * i) / SR) * 32767));
  }
  for(let i = 0; i < pause * SR; i++) out.push(0);
}

const bytes = out.length * 2, buf = new ArrayBuffer(44 + bytes), dv = new DataView(buf);
const tag = (o, s) => [...s].forEach((c, i) => dv.setUint8(o + i, c.charCodeAt(0)));

tag(0, 'RIFF'); dv.setUint32(4, 36 + bytes, true); tag(8, 'WAVE'); tag(12, 'fmt ');
dv.setUint32(16, 16, true); dv.setUint16(20, 1, true); dv.setUint16(22, 1, true);
dv.setUint32(24, SR, true); dv.setUint32(28, SR * 2, true); dv.setUint16(32, 2, true); dv.setUint16(34, 16, true);
tag(36, 'data'); dv.setUint32(40, bytes, true);
out.forEach((v, i) => dv.setInt16(44 + i * 2, v, true));

const f = std.open(scriptArgs[1] ?? 'melody.wav', 'wb');
f.write(buf, 0, buf.byteLength);
f.close();
console.log('wrote', scriptArgs[1] ?? 'melody.wav', out.length, 'samples');
