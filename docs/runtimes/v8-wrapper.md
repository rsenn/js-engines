# V8: the wrapper

`qjs-api-wrap/v8-qjs-wrap.cpp` implements the QuickJS C API on V8, with the design of the
[SpiderMonkey wrapper](spidermonkey-wrapper.md). Snippets are from that file, with cuts marked `...`.

## Scopes

One isolate exists per process and a QuickJS `JSContext` is a `v8::Context`. V8 needs three scopes before any
value can be touched, so every entry point starts with one object that opens them all:

```c
struct Scope {
    v8::Isolate::Scope is;
    v8::HandleScope hs;
    v8::Context::Scope cs;
    explicit Scope(JSContext *c) : is(c->rt->iso), hs(c->rt->iso), cs(c->ctx->Get(c->rt->iso)) { g_cur = c; }
};
#define ENTER(ctx) Scope scope_(ctx)
```

## The box

A `v8::Local` dies with its handle scope, but a `JSValue` may be kept by C code for as long as it likes. The box
therefore owns a `v8::Global`:

```c
static JSValue box_new(JSContext *ctx, int tag, LV v) {
    Box *b = new Box;
    b->pad = 0;
    b->rc = 1;
    b->b.kind = LIVE;
    b->b.val = new v8::Global<v8::Value>(iso_of(ctx), v);
    ...
    return JS_MKPTR(tag, &b->b);
}
```

`LV` is `v8::Local<v8::Value>`. `from_v8` and `to_v8` convert in both directions; numbers, booleans, `null` and
`undefined` never allocate a box.

## Native functions

One callback, `dispatch`, serves every C function. Its record travels in a `v8::External`:

```c
    FnRec *r = new FnRec{fp, cproto, length, magic, ctx, {}};
    v8::Local<v8::Function> fn;
    v8::Local<v8::External> data = v8::External::New(iso_of(ctx), r, v8::kExternalPointerTypeTagDefault);
    if (!v8::Function::New(lc_of(ctx), dispatch, data, length,
                           ctor ? v8::ConstructorBehavior::kAllow : v8::ConstructorBehavior::kThrow).ToLocal(&fn)) {
        ...
```

Only the constructor conventions may be used with `new`. In a construct call the C function receives
`NewTarget` where it would receive `this`:

```c
    bool constructing = info.IsConstructCall();
    LV thisv = constructing ? LV(info.NewTarget()) : LV(info.This());
```

As in the other wrappers, missing arguments are padded with `undefined` up to the declared length, at most 32
are passed on, and they are released after the call.

## Classes and finalizers

`JS_NewClass` only records the definition. The `ObjectTemplate` is made on first use, with one internal field for
the class id and the opaque pointer:

```c
        v8::Local<v8::ObjectTemplate> t = v8::ObjectTemplate::New(iso);
        t->SetInternalFieldCount(1);
        if (ci.call) t->SetCallAsFunctionHandler(class_call_cb);
        if (ci.exotic) install_exotic(t, id);
```

A finalizer is a weak callback on a `v8::Global` in two passes. The first pass may only reset the handle, the
second runs the module's finalizer:

```c
static void weak_first(const v8::WeakCallbackInfo<ObjData> &info) {
    info.GetParameter()->weak.Reset();
    info.SetSecondPassCallback(weak_second);
}
```

No finalizer runs at `JS_FreeRuntime`, so a module must not depend on it to flush or close anything.

## Exotic classes

`JSClassExoticMethods` become named and indexed property interceptors. `kNonMasking` makes V8 ask the hooks only
for what the object and its prototypes do not have:

```c
    t->SetHandler(v8::NamedPropertyHandlerConfiguration(n_get, n_set, n_query, n_delete, n_enum, n_define, n_descr, data,
                                                        v8::PropertyHandlerFlags::kNonMasking));
```

## Exceptions

The wrapper keeps the pending exception itself. An engine call runs under a `v8::TryCatch`, and `fail` moves
what was caught into the runtime:

```c
static JSValue fail(JSContext *ctx, v8::TryCatch &tc, const char *msg) {
    if (tc.HasCaught() && !tc.Exception().IsEmpty()) set_pending(ctx, tc.Exception());
    ...
    return JS_EXCEPTION;
}
```

When a native function returns `JS_EXCEPTION`, `rethrow` hands the stored value back with
`iso->ThrowException`. Between the two, `JS_GetException` can take it, as in QuickJS.

## Modules

Source modules are compiled as V8 modules. A C module becomes a synthetic module: its export names are declared
when it is created, the values are set when V8 evaluates it.

```c
    v8::Local<v8::Module> mod = v8::Module::CreateSyntheticModule(iso, new_str(ctx, m->name.data(), m->name.size()),
                                                                  std::span<const v8::Local<v8::String>>(names), cmod_steps);
```

`JS_Eval` with `JS_EVAL_TYPE_MODULE` compiles with `v8::ScriptCompiler::CompileModule`; `JS_EvalFunction`
links, evaluates and returns V8's evaluation promise.

## Jobs

V8 would run microtasks by itself. The wrapper switches that off so the QuickJS job loop stays in charge:

```c
    iso->SetMicrotasksPolicy(v8::MicrotasksPolicy::kExplicit);
```

`JS_ExecutePendingJob` then performs a microtask checkpoint, which runs all pending jobs and not just one. Jobs
cannot be run from inside a job. The runners do not pump V8's task queue, so `WebAssembly.compile` and
`instantiate` are replaced by versions over the synchronous constructors.

## Limits

- No bytecode, `os.Worker` or interrupt handler; memory statistics are zero.
- No finalizers at `JS_FreeRuntime`.
- One runtime per process.
- Atoms are never freed.
