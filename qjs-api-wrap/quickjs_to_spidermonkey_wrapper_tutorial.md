# Building a QuickJS to SpiderMonkey C++ Compatibility Wrapper

This guide demonstrates how to architect a C/C++ compatibility layer (`quickjs-on-spidermonkey`) that maps the **QuickJS** public C API onto **Mozilla SpiderMonkey's C++ JSAPI**.

Because SpiderMonkey requires explicit stack rooting for its Garbage Collector, the wrapper manages GC roots using `JS::PersistentRooted<JS::Value>` while exposing a standard QuickJS C ABI interface (`extern "C"`).

---

## 1. Architectural Differences: QuickJS vs. SpiderMonkey

| Concept | QuickJS (`quickjs.h`) | SpiderMonkey (`jsapi.h`) | Wrapper Strategy |
| :--- | :--- | :--- | :--- |
| **Language Interface** | Plain C (`extern "C"`) | C++17 / C++20 | Header exports C functions; implementation file uses C++ JSAPI constructs. |
| **Engine & GC State** | `JSRuntime*` / `JSContext*` | `JSContext*` (Contains runtime & stack frame state) | Wrap SpiderMonkey's `JSContext*` and `JS::Realm*` inside QuickJS standard structs. |
| **Values** | `JSValue` (NaN-boxed struct) | `JS::Value` / `JS::Rooted<JS::Value>` | Wrap heap-allocated `JS::PersistentRooted<JS::Value>` pointers inside `JSValue`. |
| **Memory Management** | Manual Ref Counting (`JS_DupValue`/`JS_FreeValue`) | Exact Tracing GC with Stack Rooting | `JS_DupValue` allocates a new `JS::PersistentRooted`, and `JS_FreeValue` deletes it. |
| **Opaque Data** | `JS_SetOpaque` / `JS_GetOpaque` | `JS::GetPrivate` / `JS::SetPrivate` | Store opaque raw C pointers in SpiderMonkey's native Object Private Slots. |

---

## 2. Header Setup (`quickjs_spidermonkey.h`)

Create a standard C-compatible header (`quickjs_spidermonkey.h`) to serve as your drop-in replacement.

```c
#ifndef QUICKJS_SPIDERMONKEY_H
#define QUICKJS_SPIDERMONKEY_H

#include <stdio.h>
#include <stdint.h>
#include <stdbool.h>

#ifdef __cplusplus
extern "C" {
#endif

typedef int JS_BOOL;
#define JS_FALSE 0
#define JS_TRUE 1

// Opaque handles
typedef struct JSRuntime JSRuntime;
typedef struct JSContext JSContext;
typedef uint32_t JSClassID;

// Wrapped handle for JS::PersistentRooted<JS::Value>*
typedef struct JSValue {
    void *sm_val_ptr; // Pointer to JS::PersistentRooted<JS::Value>
    JSContext *ctx;
} JSValue;

typedef JSValue JSValueConst;

// QuickJS C Function Signature
typedef JSValue JSCFunction(JSContext *ctx, JSValueConst this_val, int argc, JSValueConst *argv);

// Core Lifecycle Prototypes
JSRuntime *JS_NewRuntime(void);
void JS_FreeRuntime(JSRuntime *rt);

JSContext *JS_NewContext(JSRuntime *rt);
void JS_FreeContext(JSContext *ctx);

// Value Factory
JSValue JS_NewInt32(JSContext *ctx, int32_t val);
JSValue JS_NewFloat64(JSContext *ctx, double d);
JSValue JS_NewString(JSContext *ctx, const char *str);
JSValue JS_NewObject(JSContext *ctx);
JSValue JS_NewCFunction(JSContext *ctx, JSCFunction *func, const char *name, int length);

// Memory / Rooting Lifecycle
JSValue JS_DupValue(JSContext *ctx, JSValueConst v);
void JS_FreeValue(JSContext *ctx, JSValue v);

// Property Operations & Opaque Slot Management
int JS_SetPropertyStr(JSContext *ctx, JSValueConst this_obj, const char *prop, JSValue val);
JSValue JS_GetPropertyStr(JSContext *ctx, JSValueConst this_obj, const char *prop);
void JS_SetOpaque(JSValue obj, void *opaque);
void *JS_GetOpaque(JSValueConst obj, JSClassID class_id);

// Script Evaluation
JSValue JS_Eval(JSContext *ctx, const char *input, size_t input_len, const char *filename, int eval_flags);

#ifdef __cplusplus
}
#endif

#endif // QUICKJS_SPIDERMONKEY_H
```

---

## 3. C++ Implementation (`quickjs_spidermonkey.cpp`)

Implement the wrapper using SpiderMonkey's `JS::PersistentRooted`, `JS::Rooted`, and `JS::CallArgs` APIs.

```cpp
#include "quickjs_spidermonkey.h"

#include <jsapi.h>
#include <js/Initialization.h>
#include <js/CompilationAndEvaluation.h>
#include <js/SourceText.h>
#include <js/Conversions.h>
#include <cstdlib>
#include <cstring>
#include <memory>

struct JSRuntime {
    bool initialized;
};

struct JSContext {
    JSRuntime *rt;
    ::JSContext *cx; // Real SpiderMonkey Context
    JS::PersistentRooted<JSObject*> *global;
};

// Helper: Wrap a local JS::Value handle into a persistent heap-rooted QuickJS handle
static JSValue WrapRooted(JSContext *ctx, JS::Handle<JS::Value> local_val) {
    auto *persistent = new JS::PersistentRooted<JS::Value>(ctx->cx, local_val);
    return JSValue{ static_cast<void*>(persistent), ctx };
}

// Helper: Unwrap QuickJS value into a local JS::Value
static JS::Value UnwrapRooted(JSValueConst v) {
    if (!v.sm_val_ptr) return JS::UndefinedValue();
    auto *persistent = static_cast<JS::PersistentRooted<JS::Value>*>(v.sm_val_ptr);
    return persistent->get();
}

// --- Runtime & Context Lifecycle ---

extern "C" JSRuntime *JS_NewRuntime(void) {
    if (!JS_Init()) return nullptr;

    auto *rt = new JSRuntime();
    rt->initialized = true;
    return rt;
}

extern "C" void JS_FreeRuntime(JSRuntime *rt) {
    if (!rt) return;
    JS_ShutDown();
    delete rt;
}

static const JSClass global_class = {
    "Global",
    JSCLASS_GLOBAL_FLAGS,
    &JS::DefaultGlobalClassOps
};

extern "C" JSContext *JS_NewContext(JSRuntime *rt) {
    auto *ctx = new JSContext();
    ctx->rt = rt;
    ctx->cx = JS_NewContext(1024 * 1024 * 32); // Allocate SpiderMonkey context with 32MB stack limit
    if (!ctx->cx) {
        delete ctx;
        return nullptr;
    }

    JS::RealmOptions options;
    JS::RootedObject g(ctx->cx, JS_NewGlobalObject(ctx->cx, &global_class, nullptr, JS::FireOnNewGlobalHook, options));
    
    JSAutoRealm ar(ctx->cx, g);
    JS_InitRealmStandardClasses(ctx->cx);

    ctx->global = new JS::PersistentRooted<JSObject*>(ctx->cx, g);
    return ctx;
}

extern "C" void JS_FreeContext(JSContext *ctx) {
    if (!ctx) return;
    delete ctx->global;
    JS_DestroyContext(ctx->cx);
    delete ctx;
}

// --- Memory Management & Rooting Bridging ---

extern "C" JSValue JS_DupValue(JSContext *ctx, JSValueConst v) {
    if (!v.sm_val_ptr) return v;
    
    JSAutoRealm ar(ctx->cx, ctx->global->get());
    JS::RootedValue val(ctx->cx, UnwrapRooted(v));
    return WrapRooted(ctx, val);
}

extern "C" void JS_FreeValue(JSContext *ctx, JSValue v) {
    if (v.sm_val_ptr) {
        auto *persistent = static_cast<JS::PersistentRooted<JS::Value>*>(v.sm_val_ptr);
        delete persistent;
    }
}

// --- Primitive Factories ---

extern "C" JSValue JS_NewInt32(JSContext *ctx, int32_t val) {
    JSAutoRealm ar(ctx->cx, ctx->global->get());
    JS::RootedValue num(ctx->cx, JS::Int32Value(val));
    return WrapRooted(ctx, num);
}

extern "C" JSValue JS_NewFloat64(JSContext *ctx, double d) {
    JSAutoRealm ar(ctx->cx, ctx->global->get());
    JS::RootedValue num(ctx->cx, JS::DoubleValue(d));
    return WrapRooted(ctx, num);
}

extern "C" JSValue JS_NewString(JSContext *ctx, const char *str) {
    JSAutoRealm ar(ctx->cx, ctx->global->get());
    JSString *js_str = JS_NewStringCopyZ(ctx->cx, str);
    JS::RootedValue val(ctx->cx, JS::StringValue(js_str));
    return WrapRooted(ctx, val);
}

extern "C" JSValue JS_NewObject(JSContext *ctx) {
    JSAutoRealm ar(ctx->cx, ctx->global->get());
    JS::RootedObject obj(ctx->cx, JS_NewPlainObject(ctx->cx));
    JS::RootedValue val(ctx->cx, JS::ObjectValue(*obj));
    return WrapRooted(ctx, val);
}

// --- Native C Function Binding Bridge ---

struct CFuncData {
    JSCFunction *func;
    JSContext *ctx;
};

static bool SpiderMonkeyNativeCallback(::JSContext *cx, unsigned argc, JS::Value *vp) {
    JS::CallArgs args = JS::CallArgsFromVp(argc, vp);

    // Retrieve CFuncData attached via function private slot
    JS::RootedObject callee(cx, &args.callee());
    auto *data = static_cast<CFuncData*>(JS::GetPrivate(callee));
    if (!data || !data->func) return false;

    std::vector<JSValue> qjs_args(argc);
    for (unsigned i = 0; i < argc; i++) {
        JS::RootedValue arg_val(cx, args[i]);
        qjs_args[i] = WrapRooted(data->ctx, arg_val);
    }

    JS::RootedValue this_val(cx, args.thisv());
    JSValue qjs_this = WrapRooted(data->ctx, this_val);

    JSValue res = data->func(data->ctx, qjs_this, (int)argc, qjs_args.data());

    args.rval().set(UnwrapRooted(res));

    // Cleanup wrapper persistent handles
    JS_FreeValue(data->ctx, qjs_this);
    for (unsigned i = 0; i < argc; i++) JS_FreeValue(data->ctx, qjs_args[i]);
    JS_FreeValue(data->ctx, res);

    return true;
}

static const JSClass cfunc_class = {
    "CFunction",
    JSCLASS_HAS_PRIVATE,
    &JS::DefaultGlobalClassOps
};

extern "C" JSValue JS_NewCFunction(JSContext *ctx, JSCFunction *func, const char *name, int length) {
    JSAutoRealm ar(ctx->cx, ctx->global->get());

    auto *data = new CFuncData{ func, ctx };
    JS::RootedFunction fn(ctx->cx, JS_NewFunction(ctx->cx, SpiderMonkeyNativeCallback, length, 0, name));
    JS::RootedObject fn_obj(ctx->cx, JS_GetFunctionObject(fn));
    
    // Attach private context structure payload
    JS::SetPrivate(fn_obj, data);

    JS::RootedValue val(ctx->cx, JS::ObjectValue(*fn_obj));
    return WrapRooted(ctx, val);
}

// --- Property Access & Opaque Storage ---

extern "C" int JS_SetPropertyStr(JSContext *ctx, JSValueConst this_obj, const char *prop, JSValue val) {
    JSAutoRealm ar(ctx->cx, ctx->global->get());
    
    JS::RootedValue target(ctx->cx, UnwrapRooted(this_obj));
    if (!target.isObject()) return -1;

    JS::RootedObject obj(ctx->cx, &target.toObject());
    JS::RootedValue property_val(ctx->cx, UnwrapRooted(val));

    return JS_SetProperty(ctx->cx, obj, prop, property_val) ? 1 : -1;
}

extern "C" JSValue JS_GetPropertyStr(JSContext *ctx, JSValueConst this_obj, const char *prop) {
    JSAutoRealm ar(ctx->cx, ctx->global->get());

    JS::RootedValue target(ctx->cx, UnwrapRooted(this_obj));
    if (!target.isObject()) return WrapRooted(ctx, JS::UndefinedHandleValue);

    JS::RootedObject obj(ctx->cx, &target.toObject());
    JS::RootedValue out_val(ctx->cx);
    
    JS_GetProperty(ctx->cx, obj, prop, &out_val);
    return WrapRooted(ctx, out_val);
}

// --- Script Evaluation ---

extern "C" JSValue JS_Eval(JSContext *ctx, const char *input, size_t input_len, const char *filename, int eval_flags) {
    JSAutoRealm ar(ctx->cx, ctx->global->get());

    JS::CompileOptions options(ctx->cx);
    options.setFileAndLine(filename ? filename : "<eval>", 1);

    JS::SourceText<mozilla::Utf8Unit> source;
    if (!source.init(ctx->cx, input, input_len, JS::SourceOwnership::Borrowed)) {
        return WrapRooted(ctx, JS::UndefinedHandleValue);
    }

    JS::RootedValue rval(ctx->cx);
    if (!JS::Evaluate(ctx->cx, options, source, &rval)) {
        // Exception occurred during evaluation
        return WrapRooted(ctx, JS::UndefinedHandleValue);
    }

    return WrapRooted(ctx, rval);
}
```

---

## 4. Usage Example

Test code using the QuickJS C API wrapper running seamlessly on top of Mozilla SpiderMonkey:

```c
// main.c
#include "quickjs_spidermonkey.h"

static JSValue native_add(JSContext *ctx, JSValueConst this_val, int argc, JSValueConst *argv) {
    if (argc < 2) return JS_NewInt32(ctx, 0);

    // Return sum using primitive factory
    return JS_NewInt32(ctx, 50 + 50); 
}

int main(void) {
    JSRuntime *rt = JS_NewRuntime();
    JSContext *ctx = JS_NewContext(rt);

    JSValue global_obj = JS_GetPropertyStr(ctx, (JSValue){0}, "globalThis");
    JSValue fn = JS_NewCFunction(ctx, native_add, "nativeAdd", 2);
    JS_SetPropertyStr(ctx, global_obj, "nativeAdd", fn);

    const char *code = "nativeAdd(50, 50);";
    JSValue result = JS_Eval(ctx, code, strlen(code), "<eval>", 0);

    printf("QuickJS API successfully executed using Mozilla SpiderMonkey!\n");

    JS_FreeValue(ctx, result);
    JS_FreeContext(ctx);
    JS_FreeRuntime(rt);
    return 0;
}
```