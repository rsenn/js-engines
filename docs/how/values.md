# Values and lifetimes

## One JSValue layout

The engine wrappers and the N-API adapter keep QuickJS's 16-byte `JSValue` struct.

- Numbers, booleans, `null` and `undefined` are stored in the value itself.
- Objects, strings, bigints and symbols point to a reference-counted box.
- The count sits at `ptr - 4`, where the inline `JS_DupValue` and `JS_FreeValue` of `quickjs.h` expect it.

```c
struct Box { int32_t pad; int32_t rc; Body b; };    /* b at offset 8 */
```

The `JSValue` points at `b`. Only `Body` differs between the wrappers.

## What keeps the engine's object alive

QuickJS counts references. The other engines trace a heap and may move or collect objects. The box bridges the
two: while C holds a reference, the box holds a handle that the engine's collector respects.

| Runtime | The box owns |
|---|---|
| SpiderMonkey | a `JS::PersistentRooted<JS::Value>` |
| V8 | a `v8::Global` |
| JavaScriptCore | a `JSValueRef` protected with `JSValueProtect` |
| N-API | the `napi_value` during a call, a `napi_ref` if it is still held afterwards |

The N-API adapter differs for two types: a string box holds a UTF-8 copy and a bigint box an `int64_t`.

A `napi_value` is valid only inside one native call. The adapter therefore promotes a box to a `napi_ref` at the
end of the call and only if somebody still holds it, so plain arguments cost no reference.

## Finalizers

A class finalizer runs when the engine collects the object. Collection happens when the engine decides, not when
the last reference in C is dropped, so a module must not rely on the moment or the order of its finalizers. On
V8 and JavaScriptCore none run at `JS_FreeRuntime`.
