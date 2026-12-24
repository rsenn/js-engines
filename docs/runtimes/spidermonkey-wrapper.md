# SpiderMonkey: the wrapper

`qjs-api-wrap/sm-qjs-wrap.cpp` implements the QuickJS C API on SpiderMonkey. Modules see the unmodified
`quickjs.h`. All snippets on this page are from that file, with cuts marked `...`.

## Two APIs with the same names

SpiderMonkey has its own `JSContext`, `JSRuntime` and `JSAtom`. The wrapper keeps the engine's context under
another name and renames the three QuickJS types before it includes the header:

```c
using SMContext = ::JSContext;
#define JSContext QJSContext
#define JSRuntime QJSRuntime
#define JSAtom QJSAtom
#include "quickjs.h"
```

The exported functions keep their C names (`extern "C"`), so the renaming is invisible to a module.

One engine context exists per process. A QuickJS `JSContext` is a global object with its realm, so every entry
point switches into that realm first:

```c
struct Scope {
    JSAutoRealm ar;
    explicit Scope(JSContext *c) : ar(c->rt->cx, c->global->get()) { g_cur = c; }
};
#define ENTER(ctx) Scope scope_(ctx)
```

## The box

Scalars stay inside the `JSValue`. Everything the collector manages lives in a reference-counted box:

```c
struct Body {
    int kind;
    JS::PersistentRooted<JS::Value> *val;   /* LIVE */
    JSClassID fin_id;                       /* FINAL: what a finalizer may look at */
    void *fin_opaque;
};
struct Box { int32_t pad; int32_t rc; Body b; };    /* b at offset 8 */
```

The `JSValue` points at `b`, so the count is at `ptr - 4`, where the inline `JS_DupValue` of `quickjs.h` expects
it. The `PersistentRooted` keeps the object alive and follows it when the collector moves it.

## Conversion, both ways

```c
static JSValue from_sm(JSContext *ctx, JS::HandleValue v) {
    ...
    if (v.isInt32()) return JS_NewInt32(ctx, v.toInt32());
    if (v.isDouble()) {
        double d = v.toDouble();
        if (d >= INT32_MIN && d <= INT32_MAX && d == (double)(int32_t)d && !(d == 0 && std::signbit(d)))
            return JS_NewInt32(ctx, (int32_t)d);
        return JS_NewFloat64(ctx, d);
    }
    if (v.isString()) return box_new(ctx, JS_TAG_STRING, v);
    ...
```

A double with an integer value becomes a QuickJS int, except `-0`. `to_sm` goes the other way and reads the
value out of the box. When the last `JS_FreeValue` runs, the root goes with it:

```c
extern "C" void __JS_FreeValue(JSContext *, JSValue v) {
    if (JS_VALUE_GET_TAG(v) == JS_TAG_MODULE) return;       /* owned by the runtime */
    Box *b = box_of(JS_VALUE_GET_PTR(v));
    if (b->b.kind == FINAL) return;
    delete b->b.val;
    delete b;
}
```

## Native functions

`JS_NewCFunction2` creates a SpiderMonkey function with a reserved slot. The slot holds a record with the C
pointer, the calling convention (`cproto`), the declared length and the magic number. All functions share one
native, `sm_dispatch`:

```c
    FnRec *r = (FnRec *)js::GetFunctionNativeReserved(callee, 0).toPrivate();
    ...
    JS::RootedValue thisv(cx, constructing ? JS::Value(args.newTarget()) : JS::Value(args.thisv()));
    ...
    int n = (int)args.length() > r->length ? (int)args.length() : r->length;
    if (n > MAXARGS) n = MAXARGS;
    ...
    switch (r->cproto) {
    case JS_CFUNC_generic:       res = f.generic(ctx, jthis, ac, jargv); break;
    case JS_CFUNC_generic_magic: res = f.generic_magic(ctx, jthis, ac, jargv, r->magic); break;
    ...
```

Three QuickJS habits are reproduced here:

- A constructor receives `new_target` in the place of `this`.
- Missing arguments up to the declared length are `undefined`, because C code reads them without looking at
  `argc`.
- All argument references are released after the call, so the C function must duplicate what it keeps.

A call passes on at most 32 arguments.

## Classes and finalizers

`JS_NewClass` builds a `JSClass` with two reserved slots: the class id and the opaque pointer.

```c
    ci.clasp = new JSClass{strdup(def->class_name), JSCLASS_HAS_RESERVED_SLOTS(2) | JSCLASS_FOREGROUND_FINALIZE, ops};
```

A finalizer runs during collection, when the engine must not be called. The wrapper hands it a box on the stack
that knows nothing but the class id and the opaque pointer:

```c
    Box b;
    b.pad = 0; b.rc = 1;
    b.b.kind = FINAL; b.b.val = nullptr;
    b.b.fin_id = id;
    b.b.fin_opaque = JS::GetReservedSlot(obj, 1).toPrivate();
    ci.fin(g_rt, JS_MKPTR(JS_TAG_OBJECT, &b.b));
```

`JS_GetOpaque` recognises such a box, so an unchanged finalizer works. While `JS_FreeRuntime` destroys the
engine, `JS_GetOpaque` answers `NULL` for other objects, because their roots are already gone.

## Exotic classes

A class with `JSClassExoticMethods` gets a proxy around its object. The handler looks at the object first and
asks the hooks only for what it does not have, which is the order QuickJS uses:

```c
        if (!js::ForwardingProxyHandler::getOwnPropertyDescriptor(cx, proxy, id, desc)) return false;
        if (desc.isSome() || !em->get_own_property) return true;
        Call c(cx, proxy, id);
        JSPropertyDescriptor d = { 0, JS_UNDEFINED, JS_UNDEFINED, JS_UNDEFINED };
        int r = em->get_own_property(c.ctx, &d, c.self, c.atom);
```

## Exceptions

A QuickJS function reports failure by returning `JS_EXCEPTION` with the error stored in the context.
SpiderMonkey reports it by returning `false` with a pending exception. So the throw functions construct the error
in the current realm and make it pending:

```c
    if (s && JS_GetProperty(cx, global, name, &ctor) && ctor.isObject() &&
        JS::Construct(cx, ctor, JS::HandleValueArray(msg), &err)) {
        JS::RootedValue ev(cx, JS::ObjectValue(*err));
        JS_SetPendingException(cx, ev);
    } ...
```

`sm_dispatch` then returns `false`, and the exception continues into the script. Set the environment variable
`QJS_ADAPTER_DEBUG` to print every error a module throws.

## Modules

A C module is not a module for SpiderMonkey. When it is imported, the wrapper runs the init function, collects
the exports in an object and generates a source module that re-exports them. The generated code gets the object
through a global native:

```c
static bool sm_cmod(SMContext *cx, unsigned argc, JS::Value *vp) {
    JS::CallArgs args = JS::CallArgsFromVp(argc, vp);
    size_t id = (size_t)args.get(0).toInt32();
    ...
    args.rval().setObject(*g_modules[id]->exports_obj->get());
    return true;
}
```

Import specifiers go through the same normalize and loader callbacks a module host registers with
`JS_SetModuleLoaderFunc`. Two hooks connect them to the engine:

```c
    JS::SetModuleLoadHook(srt, sm_module_load);
    JS::SetModuleMetadataHook(srt, sm_module_meta);
```

## Promises and jobs

`JS_NewPromiseCapability` creates a promise and two native functions that carry it in a reserved slot and call
`JS::ResolvePromise` or `JS::RejectPromise`. The job queue is SpiderMonkey's own
(`js::UseInternalJobQueues`), and `js_std_loop` calls `js::RunJobs`. Jobs cannot be run from inside a job, see
[Classes, modules and jobs](../how/modules.md).

## Limits

- No bytecode (`JS_ReadObject` and `JS_WriteObject` fail) and no cycle collector hooks.
- An interrupt handler is registered with the engine, but nothing requests interrupts, so it is called only when
  SpiderMonkey interrupts itself. It cannot be relied on to stop a running script.
- Memory, GC and stack limits are accepted and ignored; memory statistics are zero.
- One runtime per process: a second `JS_NewRuntime` returns `NULL`.
- Atoms are interned for the life of the process; `JS_FreeAtom` does nothing.
- SpiderMonkey aborts in its static destructors on `std.exit()`, so `qjs-sm` leaves through `_exit` on glibc.
