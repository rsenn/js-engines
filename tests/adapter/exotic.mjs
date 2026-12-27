// exotic classes of exotic.so: the same lines on qjsm (the reference) and on Node, Bun and Deno through qjs-napi.node
const napi = !!globalThis.process?.versions?.node;
const so = new URL('../../build/qjs-api-wrap/exotic.so', import.meta.url).pathname;
let ex;
if (napi) {
  const { createRequire } = await import('node:module');
  ex = createRequire(import.meta.url)('../../build/qjs-api-wrap/qjs-napi.node').load(so);
} else {
  ex = await import(so);
}
const { List, Trap, fun, finalized } = ex;

const show = (name, f) => {
  let r;
  try { r = JSON.stringify(f()); } catch (e) { r = 'throws ' + e.constructor.name; }
  console.log(name, r);
};

const l = new List(5, 6, 7);
show('index', () => [l[0], l[2], l[3], l.length]);
show('keys', () => [Object.keys(l), Object.getOwnPropertyNames(l)]);
show('in', () => [0 in l, 3 in l, 'length' in l, 'sum' in l]);
show('descriptor', () => Object.getOwnPropertyDescriptor(l, '1'));
show('method', () => [l.sum(), l instanceof List, Object.getPrototypeOf(l) === List.prototype]);
show('set', () => { l[1] = 60; l[3] = 8; return [l[1], l[3], l.length, l.sum()]; });
show('named', () => { l.tag = 'x'; return [l.tag, Object.keys(l)]; });
show('delete', () => { delete l[0]; return [l[0], l.length, delete l.tag, l.tag === undefined]; });
show('define', () => { Object.defineProperty(l, 'hidden', { value: 3 }); return [l.hidden, Object.keys(l).includes('hidden')]; });
show('read-only', () => { l.length = 1; return l.length; });
show('spread', () => ({ ...l }));
show('hook throws', () => l.boom);
show('inherited', () => { const c = Object.create(l); c[0] = 1; return [c[1], c[0], l[0]]; });

class Sub extends List {
  get first() { return this[0]; }
}
show('subclass', () => { const s = new Sub(9, 8); return [s.first, s.sum(), s instanceof Sub, s instanceof List, Object.keys(s)]; });

const t = new Trap();
show('get', () => [t.abc, t[7], t.self === t, t.receiver === t]);
show('get child', () => { const c = Object.create(t); return [c.receiver === c, c.self === t]; });
show('has', () => ['yes' in t, 'no' in t, 'toString' in t]);
show('set hook', () => { t.a = 1; t.ro = 2; return [t.a, t.ro, Object.keys(t)]; });
show('get throws', () => t.boom);
show('symbol', () => [l[Symbol.iterator], Symbol.iterator in l, Object.getOwnPropertySymbols(l).length]);
show('for-in', () => { const k = []; for (const i in new List(1, 2)) k.push(i); return k; });

const f = fun(Function.prototype);
show('callable', () => [typeof f, f(1, 2, 3), f.virtual, 'virtual' in f]);

// collection: the engine decides when, so only "did any finalizer run" is printed
for (let i = 0; i < 2000; i++) new List(i);
const collect = globalThis.std?.gc ?? globalThis.gc ?? (globalThis.Bun && (() => Bun.gc(true)));
for (let i = 0; i < 10 && !finalized(); i++) {
  collect?.();
  await new Promise(r => (globalThis.setTimeout ?? (f => f()))(r, 10));
}
show('finalizer', () => finalized() > 0);
