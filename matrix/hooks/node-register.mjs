// node --import this file: makes a bare `import 'stk'` resolve to the generated ESM shim in $QJS_ESM_DIR
import { register } from 'node:module';
register('./node-hooks.mjs', import.meta.url);
