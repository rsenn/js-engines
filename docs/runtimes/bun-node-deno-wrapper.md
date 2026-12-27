# Bun, Node, Deno: the N-API adapter

`qjs-api-wrap/napi-qjs-wrap.cpp` implements the QuickJS C API on Node-API. It is built as `qjs-napi.node` with
the soname `libquickjs.so.1.4`, so prebuilt modules bind to it.

```
import 'stk'  ->  generated ESM shim  ->  qjs-napi.node  ->  stk.so
```

Unlike the engine wrappers there is no engine inside: the host runtime owns it, and Node-API is the only door.
Snippets are from the adapter unless noted, with cuts marked `...`.

## The box, with a lifetime problem

A `napi_value` is valid only inside one native call. Creating a `napi_ref` for every argument would be costly,
so a box starts out holding the `napi_value` and is promoted only if it is still alive when the call ends:

```c
static void scope_end(napi_env env, size_t mark) {
    for (size_t i = mark; i < g_scoped.size(); i++) {
        Box *b = g_scoped[i];
        if (!b) continue;
        napi_create_reference(env, b->b.cur, 1, &b->b.ref);
        b->b.kind = PERSIST;
        b->b.cur = nullptr;
    }
    g_scoped.resize(mark);
}
```

`JS_FreeValue` on a scoped box just clears its slot in `g_scoped`, so a plain argument costs no reference.

Strings and bigints are not references at all: a string is copied into a `std::string` as UTF-8, and a bigint
into an `int64_t`, which limits bigints to 64 bits.

## Native functions

The dispatcher has the same `cproto` switch as the engine wrappers, framed by the scope bookkeeping:

```c
    size_t mark = g_scoped.size();
    ...
    JSValue jthis = from_napi(env, constructing ? nt : thisv);   /* constructor: this = new_target */
    ...
    scope_end(env, mark);
```

## Constructors

Runtimes do not agree on whether the object returned by a native constructor is used: Bun ignores it. A
constructor is therefore a JavaScript function that calls the native one with `new.target` and returns the
result:

```js
return function(...a){return n.call(this,new.target,...a)}
```

## Classes and finalizers

The class id and opaque pointer are attached to the object with `napi_wrap`, whose finalize callback calls the
class finalizer with a stack box:

```c
    Wrap *w = new Wrap{id, nullptr};
    napi_wrap(env, res, w, wrap_finalize, nullptr, nullptr);
```

A class with a `call` hook needs callable instances, so its object is made as a JavaScript function whose
prototype is then set to the class prototype.

## Exotic classes

Node-API has no property interceptors. An instance of a class with `JSClassExoticMethods` is therefore a `Proxy`
over the object, and the opaque pointer is attached to the proxy. Each trap asks the object first or the hook first
in the order of QuickJS. The `get` trap:

```js
get(t, k, r) {
  if (!own(k)) {
    if (mask & GET) return hook(5, p, k, r);
    const d = virt(k);
    if (d) return 'value' in d ? d.value : d.get && Reflect.apply(d.get, r, []);
  }
  return Reflect.get(t, k, r);
},
```

`hook` is one native function that calls the C hook. `get_own_property`, `get_own_property_names`,
`delete_property`, `define_own_property`, `has_property`, `get_property` and `set_property` are served; the
prototype and extensibility hooks are not. `tests/adapter/exotic.mjs` prints the same lines on qjsm, Node, Bun and
Deno.

Every property access on such an object goes through a trap. Differences from QuickJS come from the rules of
`Proxy`, among them: a virtual property is always reported as configurable, accepting `configurable: false` for
one in `define_own_property` throws, and after `Object.preventExtensions` listing the keys throws a `TypeError`.

## Modules

The host runtime owns ES modules, so the adapter does not load them. A generated shim loads one `.so` and
re-exports it. This is its form, written by `matrix/Makefile`:

```js
import { createRequire } from 'node:module';
const m = createRequire(import.meta.url)('<path>/qjs-napi.node').load('<moddir>/stk.so');
export default m;
export const { SineWave } = m;
```

The export names are found by loading each module once with `matrix/probe.mjs`.

| Runtime | How bare names resolve |
|---|---|
| Node | a resolve hook (`--import matrix/hooks/node-register.mjs`) |
| Deno | an import map (`build/matrix/esm/importmap.json`) |
| Bun | a plugin that rewrites imports (`matrix/hooks/bun-plugin.js`) |

Of the module API, `JS_LoadModule` works through a JavaScript helper that uses `require()` and falls back to
`import()`. `JS_EvalFunction` throws.

## Limits

- `JS_Eval` runs a script (`napi_run_script`); it cannot evaluate a module.
- No bytecode and no object serialization.
- Exotic classes without the prototype and extensibility hooks (see above).
- No interrupt handler and no memory statistics: these symbols are missing, so a module that uses them does not
  load.
- Bigints are limited to 64 bits.
- A call passes on at most 32 arguments.

When a module starts using a new `JS_*` function, the adapter has to follow. `nm -D` on the module and on the
adapter shows what is missing.
