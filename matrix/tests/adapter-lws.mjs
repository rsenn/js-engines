// regressions of the N-API adapter seen through lws.so (run: matrix/bin/qjs-bun tests/adapter-lws.mjs):
// a context with a protocols array (the C side iterates it with Symbol.iterator: symbols as property keys), and the
// synchronous JS_LoadModule that the context constructor uses to find os
import { LWSContext } from 'lws';

const c = new LWSContext({ protocols: [{ name: 'http', onHttp() {}, onClosed() {} }], timeoutSecs: 5 });
if(!(c instanceof LWSContext)) { console.log('adapter-lws: no context'); process.exit(1); }
const k = Symbol('k');
const o = { [k]: 1 };
if(o[k] !== 1) { console.log('adapter-lws: symbol key'); process.exit(1); }
console.log('ok');
process.exit(0);
