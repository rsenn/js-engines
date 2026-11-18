// run a qjsm-style script on Bun, Node or Deno: provides scriptArgs, then imports the script (top-level await works)
//   matrix/bin/qjs-run <runtime> matrix/run-script.mjs path/to/script.js [args...]
import { pathToFileURL } from 'node:url';
import { resolve } from 'node:path';

const argv = globalThis.Deno ? Deno.args : process.argv.slice(2);
const [script, ...rest] = argv;

if (!script) {
  console.error('usage: run-script.mjs script.js [args...]');
  process.exit(2);
}

globalThis.scriptArgs = [script, ...rest];

// qjsm's console.config(opts) returns an options marker that console.log takes as its first/any argument: drop it
class ConsoleConfig { constructor(o) { Object.assign(this, o); } }
console.config ??= (o) => new ConsoleConfig(o);
for (const k of ['log', 'info', 'warn', 'error', 'debug']) {
  const f = console[k].bind(console);
  console[k] = (...a) => f(...a.filter((x) => !(x instanceof ConsoleConfig)));
}

await import(pathToFileURL(resolve(script)).href);
