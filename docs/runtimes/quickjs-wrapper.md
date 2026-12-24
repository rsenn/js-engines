# QuickJS: the reference ABI

There is no wrapper here: QuickJS is the engine the modules are written for. This page is about what a module
binary expects, which is what every wrapper has to reproduce. The module entry below is a generic template, the
class is abridged from QuickJS's `examples/point.c`.

## What a module brings along

A native module is a shared object with one entry point and one NEEDED library:

```c
JSModuleDef *
js_init_module(JSContext *ctx, const char *module_name) {
  JSModuleDef *m;
  if (!(m = JS_NewCModule(ctx, module_name, js_mymod_init)))
    return NULL;
  JS_AddModuleExportList(ctx, m, js_mymod_funcs, countof(js_mymod_funcs));
  return m;
}
```

| Part | What it fixes |
|---|---|
| `js_init_module` | the symbol the loader looks up after `dlopen` (built with `-DJS_SHARED_LIBRARY`) |
| `JS_NewCModule`, `JS_AddModuleExport*` | the export names, declared before the module is instantiated |
| the init callback | the export values, set with `JS_SetModuleExport*` |
| NEEDED `libquickjs.so.1.4` | where the loader looks for the `JS_*` functions |

## The inline half of the API

Not everything a module does is a call into the library. `quickjs.h` defines `JS_DupValue` and `JS_FreeValue`
inline, so they are compiled into the module: they reach into the value, change the reference count, and call
`__JS_FreeValue` only when it drops to zero. A wrapper therefore cannot change how a `JSValue` looks. It has to
keep the 16-byte struct and put a count where the inline code reads it. See
[Values and lifetimes](../how/values.md).

## A class in the reference form

This is the pattern the wrappers have to get right. The wrapper pages show how each engine does it.

```c
static JSValue
js_point_ctor(JSContext *ctx, JSValueConst new_target, int argc, JSValueConst argv[]) {
  ...
  /* using new_target to get the prototype is necessary when the class is extended */
  proto = JS_GetPropertyStr(ctx, new_target, "prototype");
  obj = JS_NewObjectProtoClass(ctx, proto, js_point_class_id);
  JS_FreeValue(ctx, proto);
  ...
  JS_SetOpaque(obj, s);
  return obj;
}

static void
js_point_finalizer(JSRuntime *rt, JSValue val) {
  JSPointData *s = JS_GetOpaque(val, js_point_class_id);
  js_free_rt(rt, s);
}
```

Four contracts hide in these lines:

- The second argument of a constructor is `new_target`, not `this`.
- The object is built from `new_target.prototype`, so `class ColorPoint extends Point` works.
- The C data hangs off the object as an opaque pointer, checked against the class id.
- The finalizer gets a runtime, not a context, and must cope with a `NULL` pointer.

## What modules may also call

Some modules use functions of `quickjs-libc`, such as `js_std_loop`. The runners export them.

See [Why the C API is the boundary](../how/overview.md).
