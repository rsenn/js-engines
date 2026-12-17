// bun --preload: makes QuickJS-style sources run on Bun with no environment variables set.
// Bun does not offer bare specifiers to onResolve (`os` is its builtin, `std` and any name an npm package could fill are
// resolved first), so every source is rewritten as it loads: a bare import that names a QuickJS shim (`os`, `std`), a
// native module (`lws`, `lws.so`, `misc`, ...) or a JS library of qjs-modules (`lws/context.js`, `terminal`, `serve`) is
// replaced by the file's absolute path. `quickjs:<name>` (quickjs:os, quickjs:std, quickjs:util, quickjs:repl, ...) names
// the QuickJS module unambiguously; bare `os`, `util`, `repl` and `node:*` stay Bun's builtins, except inside the
// QuickJS JS libraries themselves (written for QuickJS: their `os`, `util`, `assert`, `repl`, `process`, `console` and `path` are
// qjs-modules'). Other names Bun has as builtins (fs, path, child_process...) stay Bun's for phalanx and
// other user code. The library path is QUICKJS_MODULE_PATH when set, else /usr/local/lib/quickjs.
import { existsSync, statSync } from 'node:fs';
import { builtinModules } from 'node:module';
import { dirname, join } from 'node:path';
import { fileURLToPath } from 'node:url';

const here = dirname(fileURLToPath(import.meta.url));
// installed (lib/js-engines/bun/hooks) the shims sit in ../esm, in the repository in build/matrix/esm
const esm = process.env.QJS_ESM_DIR || [join(here, '../esm'), join(here, '../../build/matrix/esm')].find((d) => existsSync(d)) || join(here, '../../build/matrix/esm');
const libPath = (process.env.QUICKJS_MODULE_PATH || '/usr/local/lib/quickjs').split(/[;:]/).filter(Boolean);
const builtin = new Set(builtinModules);
// Node builtin names whose QuickJS library differs in API, so a QuickJS library importing them means qjs-modules' (the
// others, timers, url, events, stream, fs, path..., stay Bun's: their qjs-modules versions sit on QuickJS's os and std)
const quickOwned = new Set(['os', 'util', 'assert', 'repl', 'process', 'console', 'path']);
const re = /(\bfrom\s*|\bimport\s*\(?\s*)(['"])([^'"./#][^'"\n]*)\2/g;
const inLibs = (path) => libPath.some((d) => path.startsWith(`${d}/`));
const isFile = (p) => { try { return statSync(p).isFile(); } catch { return false; } };

function resolve(spec, quick, prefixed) {
  if(spec.startsWith('quickjs:')) return resolve(spec.slice(8), true, true);
  if(/^(node|bun):/.test(spec)) return null;
  const [head] = spec.split('/');
  const name = head.replace(/\.so$/, '');
  if(builtin.has(spec) && !prefixed && !(quick && quickOwned.has(spec))) return null;
  if(spec === head || spec === `${name}.so`) {
    const f = join(esm, `${name}.mjs`);
    if(existsSync(f)) return f;
  }
  for(const d of libPath)
    for(const c of [spec, `${spec}.js`, `${spec}.mjs`, join(spec, 'index.js')]) if(isFile(join(d, c))) return join(d, c);
  return null;
}

// the host's resolver for JS_LoadModule in the N-API adapter (a QuickJS name, as qjsm would see it)
globalThis.qjsResolve = (spec) => resolve(spec, true);

// a computed import(expr) cannot be rewritten in the source: such calls go through a per-file helper (so a relative name
// still resolves against that file) that maps the name at run time
globalThis.qjsSpec = (spec, quick) => (typeof spec === 'string' && resolve(spec, quick)) || spec;
const dyn = /(?<![.\w$])import\s*\(\s*(?!['"])/g;

// source text (an -e argument has no file to load) with the bare imports pointed at their files
globalThis.qjsRewrite = (text, path = '') => {
  const quick = inLibs(path);
  let out = text.replace(re, (m, pre, q, spec) => {
    const f = resolve(spec, quick);
    if(process.env.QJS_BUN_TRACE) console.error('resolve', spec, '->', f);
    return f ? `${pre}${q}${f}${q}` : m;
  });
  if(dyn.test(out)) {
    dyn.lastIndex = 0;
    out = `const __qjsImport = (s, o) => import(globalThis.qjsSpec(s, ${quick}), o);` + out.replace(dyn, '__qjsImport(');
  }
  dyn.lastIndex = 0;
  return out;
};

Bun.plugin({
  name: 'qjs-modules',
  setup(build) {
    build.onLoad({ filter: /\.(m?js)$/ }, async ({ path }) => ({ contents: globalThis.qjsRewrite(await Bun.file(path).text(), path), loader: 'js' }));
  },
});

// the namespaces JS_LoadModule of the N-API adapter must answer synchronously
globalThis.qjsNs = {};
for(const n of ['os', 'std']) globalThis.qjsNs[join(esm, `${n}.mjs`)] = await import(join(esm, `${n}.mjs`));
