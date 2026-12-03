// QuickJS's test_point.js against examples/point.c compiled to WASM by qjs-api-wrap/emscripten.mk, run under node.
// usage: node point.mjs <em-point.js>
import { createRequire } from 'node:module';
import path from 'node:path';

const require = createRequire(import.meta.url);
const M = await require(path.resolve(process.argv[2]))();
const { Point } = M.qjsLoad('point');

function assert(b, str) {
  if (!b) throw Error('assertion failed: ' + str);
}

class ColorPoint extends Point {
  constructor(x, y, color) {
    super(x, y);
    this.color = color;
  }
  get_color() {
    return this.color;
  }
}

const pt = new Point(2, 3);
assert(pt.x === 2, 'x');
assert(pt.y === 3, 'y');
pt.x = 4;
assert(pt.x === 4, 'x set');
assert(pt.norm() == 5, 'norm');
assert(Object.prototype.toString.call(pt) !== undefined, 'tostring');

const pt2 = new ColorPoint(2, 3, 0xffffff);
assert(pt2.x === 2, 'subclass x');
assert(pt2.color === 0xffffff, 'color');
assert(pt2.get_color() === 0xffffff, 'get_color');
assert(pt2 instanceof Point, 'instanceof');

let threw = false;
try { Point(1, 2); } catch (e) { threw = true; }
assert(threw, 'Point() without new throws');

console.log('PASS norm=' + new Point(3, 4).norm());
