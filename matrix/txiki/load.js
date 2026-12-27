// load a QuickJS native module into txiki.js through qjsx.so next to this file
import { dlopen, types, JSCallback } from 'tjs:ffi';

const here = import.meta.dirname;
const shim = dlopen(here + '/qjsx.so', {
    qjsx_load: { args: [ types.pointer, types.string, types.string, types.string ], returns: types.sint },
});

/* afterwards `import` of exactly this name finds the module */
export function load(path, name = path) {
    const probe = new JSCallback(types.void, [], () => {});
    const key = '__qjsx__';
    const rc = shim.symbols.qjsx_load(probe.addr, path, name, key);

    if (rc !== 0) {
        const why = rc === 6 ? 'built for the QuickJS fork, not quickjs-ng' : `qjsx_load() failed: ${rc}`;
        throw new Error(why);
    }

    const ns = globalThis[key];
    delete globalThis[key];
    return ns;
}
