// qjs-modules (unmodified, the web-portable subset) compiled to WASM by qjs-api-wrap/emscripten.mk and run under node:
// they use the parts of the QuickJS C API that qjs-sound does not (Promise capabilities, BigInt, lre_*, own property names)
import { createRequire } from 'node:module';
import assert from 'node:assert/strict';
import path from 'node:path';
const require = createRequire(import.meta.url);
const M = await require(path.resolve(process.argv[2]))();
const q = (n) => M.qjsLoad(n);

// deep: own property names, get/set/clone/equals
const deep = q('deep');
const o = { a: { b: [1, 2, { c: 3 }] }, d: 'x' };
assert.equal(deep.get(o, ['a', 'b', 2, 'c']), 3, 'deep.get');
deep.set(o, ['a', 'b', 2, 'c'], 4);
assert.equal(o.a.b[2].c, 4, 'deep.set');
const cl = deep.clone(o);
assert.notEqual(cl, o); assert.ok(deep.equals(cl, o), 'deep.clone/equals');

// Pointer
const { Pointer } = q('pointer');
const ptr = new Pointer(['a', 'b', 0]);
assert.equal(ptr.length, 3, 'Pointer length');

// Repeater: Promise capabilities (JS_NewPromiseCapability) and async iteration
const { Repeater } = q('repeater');
const r = new Repeater(async (push, stop) => { for (let i = 0; i < 3; i++) await push(i); stop(); });
const got = [];
for await (const v of r) got.push(v);
assert.deepEqual(got, [0, 1, 2], 'Repeater yields through promises');

// predicate: regexp through lre_exec (libregexp compiled in) and the arithmetic predicates
const P = q('predicate');
const re = P.regexp(/b+/);
assert.ok(re('abbc'), 'regexp predicate matches');
assert.ok(!re('ac'), 'regexp predicate rejects');
assert.equal(P.add(1, 2)(3), 3, 'add predicate (same value as native qjsm)');

// path
const pa = q('path');
assert.equal(pa.basename('/a/b/c.txt'), 'c.txt');
assert.equal(pa.extname('x/y.tar.gz'), '.gz');
assert.equal(pa.normalize('/a/./b/../c'), '/a/c');

// list, queue
const { List } = q('list');
const l = new List([1, 2, 3]);
assert.equal([...l].join(), '1,2,3', 'List iterates');
const { Queue } = q('queue');
const qu = new Queue();
assert.ok(qu, 'Queue constructs');

// lexer
const { Lexer } = q('lexer');
assert.ok(Lexer, 'Lexer exported');

// inspect
const { inspect } = q('inspect');
const s = inspect({ a: 1, b: [1, 2], c: 10n });
assert.ok(typeof s === 'string' && s.includes('a') && s.includes('10'), 'inspect: ' + s);

console.log('PASS', JSON.stringify(M.qjsStats()));
