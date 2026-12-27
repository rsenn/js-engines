// vfs-store-dbi.mjs: keeps the VFS of shish's JS host in an SQLite file
//
//   qjsm only: dbi and sqlite of qjs-modules
//   same contract as shish's web/wasi-host-idb.js: load, save, clear
//
// the guest blocks the only thread, so save() issues every statement before
// it returns. dbi's SQLite driver runs a query when it is called and only the
// error comes later, from flush(). its MySQL and PostgreSQL drivers do not
export async function dbiStore(filename) {
  const { Database } = await import('dbi');
  const db = await Database.connect('sqlite', { filename });
  await db.exec('CREATE TABLE IF NOT EXISTS vfs (rev INTEGER, p TEXT, t TEXT NOT NULL, d BLOB, l TEXT, m INTEGER, PRIMARY KEY (rev, p))');
  const [{ top }] = await (await db.query('SELECT coalesce(max(rev), 0) AS top FROM vfs')).all();
  let rev = Number(top),
    pending = [];

  const run = (sql) => {
    const r = db.exec(sql);
    r.catch(() => {}); // reported by flush()
    pending.push(r);
  };
  // quote() makes X'..' from an ArrayBuffer, but JSON text from a Uint8Array
  const value = (v) => (v === undefined ? 'NULL' : db.quote(v instanceof Uint8Array ? v.slice().buffer : v));

  async function flush() {
    const done = pending;
    pending = [];
    await Promise.all(done);
  }

  return {
    /* the newest saved tree, or null. parents sort before their children */
    async load() {
      const rows = await (await db.query('SELECT p, t, d, l, m FROM vfs WHERE rev = (SELECT max(rev) FROM vfs) ORDER BY p')).all();
      return rows.length ? { v: 1, nodes: rows } : null;
    },

    /*
     * writes the tree as a new revision, then drops the others if that worked
     *
     * no transaction: a COMMIT after a failed INSERT would commit the DELETE,
     * and no result is seen while the guest runs
     */
    save(snap) {
      if(!snap.nodes.length) return;
      const n = ++rev;
      run(`INSERT INTO vfs VALUES ${snap.nodes.map((x) => `(${[n, x.p, x.t, x.d, x.l, x.m].map(value).join(', ')})`).join(', ')}`);
      run(`DELETE FROM vfs WHERE rev <> ${n} AND EXISTS (SELECT 1 FROM vfs WHERE rev = ${n})`);
    },

    async clear() {
      run('DELETE FROM vfs');
      await flush();
    },

    async close() {
      await flush();
      await db.close();
    },
  };
}
