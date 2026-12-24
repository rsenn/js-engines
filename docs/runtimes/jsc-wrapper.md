# JavaScriptCore: the wrapper

`qjs-api-wrap/jsc-qjs-wrap.cpp` implements the QuickJS C API on the public JavaScriptCore C API. That API is
small, so two more pieces fill its holes:

| Piece | Holds |
|---|---|
| `jsc-qjs-wrap.cpp` | the `JS_*` functions, on `JavaScriptCore.h` only |
| `jsc-qjs-glue.cpp` | WebKit internals: ES module hooks and loader, promise state, job drain, full GC |
| `PRELUDE` in the wrapper | what is easier in JavaScript than through the C API |

Snippets are from these files, with cuts marked `...`.

## The box

A box protects one `JSValueRef`. Protection is counted by the engine against a root context that lives as long
as the runtime:

```c
static JSValue box_new(JSContext *ctx, int tag, JSValueRef v) {
    Box *b = new Box;
    ...
    b->b.val = v;
    JSValueProtect(ctx->rt->root, v);
    ...
    return JS_MKPTR(tag, &b->b);
}
```

## The JavaScript prelude

The C API cannot define a property with all its flags, cannot read `new.target`, and has no `Reflect`. Every new
context evaluates a script that returns an object of small functions, and the wrapper calls into it:

```js
...
def(o, k, v, f) { return R.defineProperty(o, k, { value: v, writable: !!(f & 1), enumerable: !!(f & 2), configurable: !!(f & 4) }); },
...
construct: (f, a, nt) => R.construct(f, a, nt),
...
job: f => { Promise.resolve().then(f); },
...
```

`R` is `Reflect`.

## Functions and constructors

A C function is a callback object of one `JSClassRef`, with the record as private data and
`Function.prototype` as prototype. That object cannot see `new.target`, so a constructor is wrapped in a real
JavaScript function that passes it in:

```js
const F = function (...a) {
  const nt = new.target;
  if (nt === undefined && mode === 0) throw new TypeError('must be called with new');
  return nat(nt, this, a);
};
```

`fn_call` unpacks this form: the first argument is `new_target`, the second `this`, the third the argument array.
From there on the C function cannot tell the difference, and `class ColorPoint extends Point` works.

## Classes and finalizers

Each QuickJS class becomes a `JSClassRef` with a finalize callback:

```c
    d.className = ci.name.c_str();
    d.attributes = kJSClassAttributeNoAutomaticPrototype;
    d.finalize = class_finalize;
    if (ci.call) d.callAsFunction = class_call;
    if (ci.exotic) install_exotic(&d, ci.exotic);
    ci.cls = JSClassCreate(&d);
```

As in the other wrappers, the finalizer receives a stack box that only knows the class id and the opaque pointer.
JavaScriptCore aborts when its heap is shut down, so `JS_FreeRuntime` does not tear the VM down, and finalizers
do not run at exit:

```c
    g_alive = false;                          /* the VM is not torn down: JavaScriptCore aborts in Heap::shutDown */
```

## Exceptions

The C API reports an exception through an out parameter. `fail` stores it as the pending exception, and
`rethrow` writes it back when a native function returns `JS_EXCEPTION`:

```c
static JSValueRef rethrow(JSContext *ctx, JSValueRef *exception, const char *dflt) {
    if (ctx->rt->exc) {
        *exception = ctx->rt->exc;
        JSValueProtect(ctx->rt->root, *exception);    /* survives until the engine took it */
        set_pending(ctx, nullptr);
    } else {
        ...
```

## ES modules through the glue

The public API has no modules at all. The glue subclasses `JSGlobalObject` as `QGlobal` and fills in the loader
entries of its method table. It talks to the wrapper through four plain callbacks, so the wrapper never includes
a WebKit header:

```c
struct QGHooks {
    /* import specifier in the module referrer -> canonical module name */
    bool (*resolve)(JSContextRef ctx, const std::string &spec, const std::string &referrer, std::string &out, std::string &err);
    /* canonical module name -> source text */
    bool (*fetch)(JSContextRef ctx, const std::string &name, std::string &src, std::string &err);
    ...
};
```

The engine's fetch hook asks for the source and resolves the promise with it:

```c
        if (!g_hooks->fetch(toRef(g), to_std(k), src, err)) {
            p->reject(vm, createError(g, from_std(err.empty() ? "could not load module" : err)));
            return p;
        }
```

A C module is turned into a generated source module that re-exports what its init function made.

This is the fragile part: it compiles against private headers, so it follows the WebKit revision the engine was
built from.

## Jobs

JavaScriptCore runs its microtask queue when the outermost API call returns. `JS_EnqueueJob` therefore wraps the
C job in a native function and lets the prelude queue it as a promise reaction. `JS_ExecutePendingJob` drains
the queue through the glue:

```c
    if (rt->cur) qg_drain(CX(rt->cur));
```

The runners do not pump the engine's task queue, so `WebAssembly.compile` and `instantiate` are replaced by
versions over the synchronous constructors. A module loaded from inside a graph with top-level await can hang
the main module.

## Limits

- No bytecode, `os.Worker` or interrupt handler; memory statistics are zero.
- `JS_DetachArrayBuffer` throws.
- Exotic classes have no `define_own_property` hook and no symbol property names.
- One runtime per process; atoms are never freed.
- A call passes on at most 32 arguments, as in the other wrappers.
