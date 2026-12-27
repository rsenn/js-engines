// run by qjs-txiki before the script, and by txiki in every worker: load each module of the module path under
// its bare name, so that `import ... from 'ffi'` finds it
import { load } from './load.js';

const path = tjs.env.QJS_TXIKI_MODULE_PATH || import.meta.dirname + '/modules';
const only = tjs.env.QJS_TXIKI_MODULES?.split(',');
const seen = new Set();

for (const dir of path.split(/[:;]/).filter(Boolean)) {
    const files = [];

    try {
        for await (const { name } of await tjs.readDir(dir)) {
            files.push(name);
        }
    } catch {
        continue;
    }

    for (const file of files.sort()) {
        const name = file.slice(0, -3);

        if (!file.endsWith('.so') || seen.has(name) || (only && !only.includes(name))) {
            continue;
        }

        seen.add(name);

        try {
            load(`${dir}/${file}`, name);
        } catch (e) {
            console.error(`qjs-txiki: ${dir}/${file}: ${e.message}`);
        }
    }
}
