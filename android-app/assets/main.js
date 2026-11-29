// The demo: plain browser Canvas2D code, drawn through qjs-nanovg's canvas2d.js shim (on NanoVG/GLES3). Nothing in the
// drawing code below knows it is not a browser; the two imports are the whole Android specific part.
import './canvas2d-android.js';
import 'canvas2d.js';

const canvas = document.getElementById('canvas');
const ctx = canvas.getContext('2d');

// a finger is a mouse (canvas2d-android.js)
const pointer = { x: 0, y: 0, down: false };
canvas.addEventListener('mousedown', e => Object.assign(pointer, { x: e.clientX, y: e.clientY, down: true }));
canvas.addEventListener('mousemove', e => Object.assign(pointer, { x: e.clientX, y: e.clientY }));
canvas.addEventListener('mouseup', () => (pointer.down = false));

// the shim parses #rgb and rgb(), not hsl()
function hue(h, l = 0.6) {
  const k = n => (n + h / 30) % 12;
  const f = n => Math.round(255 * (l - 0.4 * Math.min(l, 1 - l) * Math.max(-1, Math.min(k(n) - 3, 9 - k(n), 1))));
  return `rgb(${f(0)}, ${f(8)}, ${f(4)})`;
}

function draw(t) {
  const { width: w, height: h } = canvas;
  const s = t / 1000;
  const r = Math.min(w, h) / 2;

  ctx.fillStyle = '#10141c';
  ctx.fillRect(0, 0, w, h);

  // a rotating fan of lines
  ctx.save();
  ctx.translate(w / 2, h / 2);
  ctx.rotate(s * 0.4);
  ctx.lineWidth = Math.max(4, r / 40);
  ctx.lineCap = 'round';
  for(let i = 0; i < 24; i++) {
    ctx.rotate(Math.PI / 12);
    ctx.strokeStyle = hue(i * 15 + s * 40);
    ctx.beginPath();
    ctx.moveTo(r * 0.2, 0);
    ctx.lineTo(r * (0.55 + 0.35 * Math.sin(s * 2 + i * 0.5)), 0);
    ctx.stroke();
  }
  ctx.restore();

  // a rounded panel with a vertical gradient
  const g = ctx.createLinearGradient(0, h - r * 0.5, 0, h - r * 0.1);
  g.addColorStop(0, '#2a6fdb');
  g.addColorStop(1, '#7b2fd0');
  ctx.fillStyle = g;
  ctx.beginPath();
  ctx.roundRect(w * 0.1, h - r * 0.5, w * 0.8, r * 0.4, r * 0.1);
  ctx.fill();

  // a bouncing ball in it
  ctx.fillStyle = '#ffffff';
  ctx.beginPath();
  ctx.arc(w * (0.2 + 0.6 * (0.5 + 0.5 * Math.sin(s * 1.5))), h - r * 0.3, r * 0.06, 0, Math.PI * 2);
  ctx.fill();

  // a ring under the finger
  if(pointer.down) {
    ctx.strokeStyle = 'rgba(255, 140, 60, 0.9)';
    ctx.lineWidth = 6;
    ctx.beginPath();
    ctx.arc(pointer.x, pointer.y, r * 0.15 * (1 + 0.1 * Math.sin(s * 12)), 0, Math.PI * 2);
    ctx.stroke();
  }

  requestAnimationFrame(draw);
}

requestAnimationFrame(draw);
