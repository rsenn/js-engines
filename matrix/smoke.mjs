// run through bin/qjs-run: imports every generated module by its bare name
import { readFileSync } from 'node:fs';

const rt = globalThis.Bun ? `bun ${Bun.version}` : globalThis.Deno ? `deno ${Deno.version.deno}` : `node ${process.versions.node}`;
const names = readFileSync(`${process.env.QJS_ESM_DIR}/modules.txt`, 'utf8').split('\n').filter(Boolean);
let ok = 0;
for (const n of names) {
  try {
    const m = await import(n);
    console.log(`  ${n.padEnd(14)} ok  ${Object.keys(m.default).length} exports`);
    ok++;
  } catch (e) {
    console.log(`  ${n.padEnd(14)} FAIL ${String(e && e.message).split('\n')[0]}`);
  }
}
console.log(`${rt}: ${ok}/${names.length} modules`);
process.exit(ok === names.length ? 0 : 1);
