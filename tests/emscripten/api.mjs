// the C API added for qjs-modules (Promise, BigInt, Eval, JSON, own property names, ...), tested in isolation through apitest.c
import { createRequire } from 'node:module';
import assert from 'node:assert/strict';
import path from 'node:path';
const require = createRequire(import.meta.url);
const M = await require(path.resolve(process.argv[2]))();
const t = M.qjsLoad('apitest');

// BigInt: 64-bit values both ways, signed and unsigned views
assert.deepEqual(t.bigint(5n), [5n, 5n]);
assert.deepEqual(t.bigint(-1n), [-1n, 18446744073709551615n]);
assert.deepEqual(t.bigint(2n ** 63n - 1n), [2n ** 63n - 1n, 2n ** 63n - 1n]);
assert.deepEqual(t.bigint(true), [1n, 1n]);
assert.throws(() => t.bigint(1.5), TypeError);

// JSON
assert.equal(t.json('{"a":[1,2],"b":null}'), JSON.stringify({ a: [1, 2], b: null }, null, 2));
assert.throws(() => t.json('{bad'), SyntaxError);

// Eval
assert.equal(t.eval('1 + 2'), 3);
assert.equal(t.eval('var zz = 7; zz * 2'), 14);
assert.equal(t.eval('6 * 7', true), 42);
assert.throws(() => t.eval('('), SyntaxError);

// JS_EvalFunction consumes its function: no handle may pile up
const h0 = M.qjsStats().handles;
for (let i = 0; i < 1000; i++) t.eval('1', true);
assert.equal(M.qjsStats().handles, h0, 'eval of a compiled function leaks no handle');

// Promise made in C: settled, with its state and result known
const [p1, s1, v1] = t.promise(false, 'ok');
assert.equal(s1, 1); assert.equal(v1, 'ok'); assert.equal(await p1, 'ok');
const [p2, s2, v2] = t.promise(true, 'no');
assert.equal(s2, 2); assert.equal(v2, 'no');
await assert.rejects(p2, (e) => e === 'no');

// constructor / error / own names / Date
const o = { x: 1, y: 2 }; Object.defineProperty(o, 'hidden', { value: 3, enumerable: false });
const [isCtor, isErr, names, date] = t.misc(o, class A {}, new RangeError('r'));
assert.equal(isCtor, true); assert.equal(isErr, true);
assert.deepEqual(names, ['x', 'y']);
assert.equal(t.misc(o, () => 1, {})[0], false, 'an arrow function is no constructor');
assert.equal(t.misc(o, Math.max, {})[0], false, 'neither is a built-in method');
assert.equal(date instanceof Date && date.getTime(), 86400000);

console.log('PASS', JSON.stringify(M.qjsStats()));
