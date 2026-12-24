# Why the C API is the boundary

## Where it started

The project began as a question to Google Gemini, asked out of curiosity: could a drop-in adapter make native
QuickJS modules compile against another engine? The answer was that it would easily be feasible, and it came
with preliminary wrappers for SpiderMonkey, V8 and JavaScriptCore.

Those drafts declare their own version of the QuickJS types. The JavaScriptCore one, for instance:

```c
typedef struct JSValue {
    JSValueRef ref;
} JSValue;
...
static JSValue JS_NULL = { NULL };
static JSValue JS_UNDEFINED = { NULL };
```

A module has to be compiled against these declarations, and `null` and `undefined` are the same value. As they
stood, none of the drafts compiled against the engines built here. They showed the shape of the mapping; the
question that remained was where to put the boundary.

## Two ways

A native module could be moved to another engine in two ways.

| | header-only adapter | C API as a binary interface |
|---|---|---|
| what changes | the module is recompiled against each engine | the module is left alone |
| what is per engine | every module binary | one wrapper library |
| engine headers seen by the module | yes | no, only `quickjs.h` |

js-engines takes the second way. A module is compiled against the unmodified `quickjs.h` and lists
`libquickjs.so.1.4` as NEEDED. The wrapper library is installed under that very name next to the runner, so the
dynamic loader hands the module the wrapper instead of QuickJS. A function the wrapper does not implement then
fails at load time with `undefined symbol`, not at some later call.

```
module.so  ->  libquickjs.so.1.4 (the wrapper)  ->  SpiderMonkey, V8, JavaScriptCore, or a host through N-API
```

## What the header fixes

The boundary is binary, so it includes more than function names. `quickjs.h` has inline functions, among them
`JS_DupValue` and `JS_FreeValue`, which are compiled into every module. They fix the size of `JSValue` and the
place of the reference count. Every wrapper has to match both: see [Values and lifetimes](values.md).

## Where it does not apply

- [quickjs-ng](../runtimes/quickjs-ng-wrapper.md) changes signatures and the reference count, so modules are
  rebuilt from source for it.
- In the browser there is no dynamic loader: modules are linked together with the shim, see
  [Emscripten](../emscripten.md).
