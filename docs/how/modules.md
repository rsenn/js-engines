# Classes, modules and jobs

## C modules

`JS_NewCModule` and the export lists work on every runtime. In the three engine wrappers an ES module `import`
loads the `.so`, and a C module can be imported like a source module.

| Runtime | How ES modules are provided |
|---|---|
| SpiderMonkey | SpiderMonkey's module records and loader hooks |
| V8 | V8's own modules |
| JavaScriptCore | the public C API has none: `jsc-qjs-glue.cpp` uses WebKit internals |
| N-API | generated ESM shims, one per module |

## Constructors and subclasses

`class ColorPoint extends Point` works when the native constructor builds its object from the prototype of
`new.target`. The engines differ in how a native function learns it; JavaScriptCore, for instance, uses a small
JavaScript constructor that passes `new.target` on. The N-API adapter does the same, because Bun ignores what
a native constructor returns.

Call `JS_NewClassID` before `JS_NewClass`. QuickJS tolerates an id of 0 by accident, the wrappers treat it as
"no class".

## Promise jobs

QuickJS lets C code run pending jobs at any time with `JS_ExecutePendingJob`. SpiderMonkey and V8 cannot run
jobs from inside a job, so code that loops on it while waiting for a promise can see one that never settles.
Module code should not wait that way if it has to run on these engines.
