# quickjs-ng: the compat header

quickjs-ng cannot load a module binary built for QuickJS: several signatures changed and the reference count is
no longer part of the public header. The adapter is therefore a header, and modules are recompiled.

## Using it

```c
#include <quickjs-compat.h>   /* instead of <quickjs.h> */
```

The header includes `quickjs.h` and detects the engine by a macro that only quickjs-ng defines:

```c
#ifdef QJS_VERSION_MAJOR
#define QUICKJS_NG 1
#endif
```

It is kept with the qjs-* cmake files and copied into each ported project.

## Call sites

Write the form that carries the most information; a macro drops what the other engine does not want.

| Written | On QuickJS | On quickjs-ng |
|---|---|---|
| `JS_NewClassID(rt, &id)` | `rt` is dropped | the counter lives in the runtime |
| `JS_IsArray(ctx, v)`, `JS_IsError(ctx, v)` | as is | `ctx` is dropped |
| `JS_NewArrayBuffer(..., free_func, ...)` | as is | the free function is boxed |
| `JS_WriteObject2(c, &n, v, f, &tab, &len)` | as is | a `JSSABTab` is built and split |
| `JS_LoadModule(ctx, base, file)` | as is | `attributes` is passed as `undefined` |
| `JS_SetInterruptHandler(rt, cb, opaque)` | as is | the runtime is taken from the context |

```c
#define JS_IsArray(ctx, val) JS_IsArray(val)
```

A function-like macro with the name of the function it wraps does not expand recursively, so this calls the real
`JS_IsArray`.

## The boxed free function

quickjs-ng manages external `ArrayBuffer` memory with one realloc function, where size 0 means free. The header
keeps the QuickJS free function and its opaque pointer in a small box:

```c
  if(size == 0) {
    if(box->free_func)
      box->free_func(rt, box->opaque, ptr);
    js_free_rt(rt, box);
    return NULL;
  }

  if(size > box->len)
    return NULL;
```

The second test is the limit of the shim: such a buffer cannot grow.

## What a macro cannot fix

- Callback types with boolean parameters: declare them with `JS_CB_BOOL`, which is `bool` on quickjs-ng and
  `int` on QuickJS.
- `JS_SetOpaque` returns `int` on quickjs-ng; ignore the result.
- Not available at all: the debugger, `JS_SetStripInfo`, `JS_PrintValue*`, `js_realloc2`, `JS_GetModuleStatus`
  and `JS_IsModuleAsync`. Guard such code:

```c
#ifndef QUICKJS_NG
  /* fork only */
#endif
```
