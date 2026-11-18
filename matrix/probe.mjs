// usage: <node|bun> probe.mjs <qjs-napi.node> <module.so>  ->  "OK name name ..." or "FAIL message"
import { createRequire } from 'node:module';
const [, , adapter, so] = process.argv;
try {
  const m = createRequire(import.meta.url)(adapter).load(so);
  console.log('OK ' + Object.keys(m).join(' '));
} catch (e) {
  console.log('FAIL ' + String(e && e.message).split('\n')[0]);
}
