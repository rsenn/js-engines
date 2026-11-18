// bun --preload: Bun resolves `os` to its builtin and cannot override it (build.module() refuses), so sources that import
// the QuickJS `os` get that import rewritten to the shim's path as they load (std and the native modules go through
// NODE_PATH, see bin/qjs-run)
const dir = process.env.QJS_ESM_DIR;
const re = /(from\s*|import\s*\(?\s*)(['"])os\2/g;

Bun.plugin({
  name: 'qjs-os',
  setup(build) {
    build.onLoad({ filter: /\.(m?js)$/ }, async ({ path }) => {
      const text = await Bun.file(path).text();
      return { contents: text.replace(re, `$1$2${dir}/os.mjs$2`), loader: 'js' };
    });
  },
});
