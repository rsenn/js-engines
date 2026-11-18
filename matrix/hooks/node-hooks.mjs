import { existsSync } from 'node:fs';
import { pathToFileURL } from 'node:url';

const dir = process.env.QJS_ESM_DIR;

export async function resolve(specifier, context, next) {
  if (dir && /^[A-Za-z0-9_-]+$/.test(specifier)) {
    const p = `${dir}/${specifier}.mjs`;
    if (existsSync(p)) return { url: pathToFileURL(p).href, shortCircuit: true };
  }
  return next(specifier, context);
}
