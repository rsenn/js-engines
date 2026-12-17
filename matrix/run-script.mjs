// run a qjsm-style script on Bun, Node or Deno: provides scriptArgs, then imports the script (top-level await works)
//   matrix/bin/qjs-run <runtime> matrix/run-script.mjs path/to/script.js [args...]
import { pathToFileURL } from 'node:url';
import { resolve } from 'node:path';
import { format } from 'node:util';
import * as std from 'quickjs:std';

const argv = globalThis.Deno ? Deno.args : process.argv.slice(2);
let [script, ...rest] = argv;
let code;

// qjsm-style `-e CODE [args...]`: a script that may use import() but no static import
if (script === '-e') {
  code = rest.shift();
  script = '[eval]';
}

if (!script) {
  console.error('usage: run-script.mjs script.js|-e CODE [args...]');
  process.exit(2);
}

globalThis.scriptArgs = [script, ...rest];

// qjsm's console.config(opts) returns an options marker that console.log takes as its first/any argument: drop it
class ConsoleConfig { constructor(o) { Object.assign(this, o); } }
console.config ??= (o) => new ConsoleConfig(o);

// qjsm's console writes through std.out.puts / std.err.puts, and a program that draws on the terminal (phalanx's TUI) replaces
// those to see every line it must account for; Bun's own console.log bypasses them, so what it printed was overwritten by the
// next repaint (a resumed session's replay vanished). Same route here, formatted as node does.
for (const [k, fd] of [['log', 'out'], ['info', 'out'], ['debug', 'out'], ['warn', 'err'], ['error', 'err']]) {
  console[k] = (...a) => std[fd].puts(`${format(...a.filter((x) => !(x instanceof ConsoleConfig)))}\n`);
}
// the inspect options of qjsm's console, which its REPL library and phalanx's chat-repl read and change
console.options ??= { depth: null, stringBreakNewline: false, maxArrayLength: 30, maxStringLength: 1024, compact: 1, customInspect: true,
  showHidden: false, showProxy: false, getters: false, reparseable: false, numberBase: 10, hideKeys: [], colors: false, breakLength: null };
for (const k of ['log', 'info', 'warn', 'error', 'debug']) {
  const f = console[k].bind(console);
  console[k] = (...a) => f(...a.filter((x) => !(x instanceof ConsoleConfig)));
}

if (code !== undefined) await (0, eval)(globalThis.qjsRewrite?.(code) ?? code);
else await import(pathToFileURL(resolve(script)).href);
