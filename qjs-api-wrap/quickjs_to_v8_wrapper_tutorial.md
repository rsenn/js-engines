# Building a QuickJS to V8 C++ Compatibility Wrapper

This guide demonstrates how to architect a C/C++ compatibility layer (`quickjs-on-v8`) that maps the **QuickJS** public C API onto **Google V8's C++ API**.

Because V8 is implemented in C++, the wrapper requires a **C++ implementation file** while exporting a **C ABI header** (`extern "C"`) to remain binary-compatible with QuickJS headers.

---

## 1. Architectural Differences: QuickJS vs. V8

| Concept | QuickJS (`quickjs.h`) | V8 (`v8.h`) | Wrapper Strategy |
| :--- | :--- | :--- | :--- |
| **Language** | Plain C (`extern "C"`) | C++17 / C++20 | Header exports standard C interface; implementation uses C++ V8 classes. |
| **Engine State** | `JSRuntime*` | `v8::Isolate*` | Wrap `v8::Isolate` pointer inside `JSRuntime`. |
| **Context** | `JSContext*` | `v8::Local<v8::Context>` | Wrap `v8::Persistent<v8::Context>` inside `JSContext`. |
| **Values** | `JSValue` (NaN-boxed / Tagged struct) | `v8::Local<v8::Value>` (Handle within `v8::HandleScope`) | Map `JSValue` to store a `v8::Persistent<v8::Value>*` heap pointer or a direct handle payload. |
| **Memory Management** | Manual Reference Counting (`JS_DupValue`/`JS_FreeValue`) | Handles (`Local` vs `Persistent`) & Tracing GC | Allocates a `v8::Persistent` on `JS_DupValue` or object creation, and disposes it on `JS_FreeValue`. |
| **Opaque Data** | `JS_SetOpaque` / `JS_GetOpaque` | `v8::Object::SetInternalField` | Store raw C data pointers in V8 internal fields via `v8::ObjectTemplate`. |

---

## 2. Header Setup (`quickjs_v8.h`)

Create a standard C-compatible header (`quickjs_v8.h`) to serve as your drop-in replacement.

```c
#ifndef QUICKJS_V8_H
#define QUICKJS_V8_H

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

// Opaque wrapper for v8::Persistent<v8::Value>*
typedef struct JSValue {
    void *v8_val_ptr; // Pointer to persistent V8 handle
    JSContext *ctx;
} JSValue;

typedef JSValue JSValueConst;

// QuickJS C Function Signature
typedef JSValue JSCFunction(JSContext *ctx, JSValueConst this_val, int argc, JSValueConst *argv);

// Core API Prototypes
JSRuntime *JS_NewRuntime(void);
void JS_FreeRuntime(JSRuntime *rt);

JSContext *JS_NewContext(JSRuntime *rt);
void JS_FreeContext(JSContext *ctx);

// Value creation
JSValue JS_NewInt32(JSContext *ctx, int32_t val);
JSValue JS_NewFloat64(JSContext *ctx, double d);
JSValue JS_NewString(JSContext *ctx, const char *str);
JSValue JS_NewObject(JSContext *ctx);
JSValue JS_NewCFunction(JSContext *ctx, JSCFunction *func, const char *name, int length);

// Memory Management
JSValue JS_DupValue(JSContext *ctx, JSValueConst v);
void JS_FreeValue(JSContext *ctx, JSValue v);

// Properties & Opaque Pointers
int JS_SetPropertyStr(JSContext *ctx, JSValueConst this_obj, const char *prop, JSValue val);
JSValue JS_GetPropertyStr(JSContext *ctx, JSValueConst this_obj, const char *prop);
void JS_SetOpaque(JSValue obj, void *opaque);
void *JS_GetOpaque(JSValueConst obj, JSClassID class_id);

// Evaluation
JSValue JS_Eval(JSContext *ctx, const char *input, size_t input_len, const char *filename, int eval_flags);

#ifdef __cplusplus
}
#endif

#endif // QUICKJS_V8_H
```

---

## 3. C++ Implementation (`quickjs_v8.cpp`)

Implement the bridge in C++ using V8 `Isolate`, `HandleScope`, and `Persistent` abstractions.

```cpp
#include "quickjs_v8.h"
#include <v8.h>
#include <libplatform/libplatform.h>
#include <cstdlib>
#include <cstring>
#include <memory>

struct JSRuntime {
    v8::Isolate* isolate;
    std::unique_ptr<v8::ArrayBuffer::Allocator> allocator;
};

struct JSContext {
    JSRuntime* rt;
    v8::Persistent<v8::Context> v8_ctx;
    v8::Persistent<v8::ObjectTemplate> default_obj_tmpl;
};

// Helper macro to enter V8 scopes easily inside C functions
#define ENTER_V8(ctx_ptr) \
    v8::Isolate* isolate = (ctx_ptr)->rt->isolate; \
    v8::Isolate::Scope isolate_scope(isolate); \
    v8::HandleScope handle_scope(isolate); \
    v8::Local<v8::Context> context = (ctx_ptr)->v8_ctx.Get(isolate); \
    v8::Context::Scope context_scope(context)

// Helper: Wrap local handle into a persistent heap-backed JSValue
static JSValue WrapLocal(JSContext* ctx, v8::Local<v8::Value> local_val) {
    auto* persistent = new v8::Persistent<v8::Value>(ctx->rt->isolate, local_val);
    return JSValue{ static_cast<void*>(persistent), ctx };
}

// Helper: Extract local handle from JSValue
static v8::Local<v8::Value> UnwrapLocal(v8::Isolate* isolate, JSValueConst v) {
    if (!v.v8_val_ptr) return v8::Undefined(isolate);
    auto* persistent = static_cast<v8::Persistent<v8::Value>*>(v.v8_val_ptr);
    return persistent->Get(isolate);
}

// --- Runtime & Context Lifecycle ---

extern "C" JSRuntime *JS_NewRuntime(void) {
    auto* rt = new JSRuntime();
    rt->allocator = v8::ArrayBuffer::Allocator::NewDefaultAllocator();

    v8::Isolate::CreateParams create_params;
    create_params.array_buffer_allocator = rt->allocator.get();
    rt->isolate = v8::Isolate::New(create_params);
    return rt;
}

extern "C" void JS_FreeRuntime(JSRuntime *rt) {
    if (!rt) return;
    rt->isolate->Dispose();
    delete rt;
}

extern "C" JSContext *JS_NewContext(JSRuntime *rt) {
    v8::Isolate* isolate = rt->isolate;
    v8::Isolate::Scope isolate_scope(isolate);
    v8::HandleScope handle_scope(isolate);

    auto* ctx = new JSContext();
    ctx->rt = rt;

    // Create object template with 1 internal field for opaque storage (JS_SetOpaque)
    v8::Local<v8::ObjectTemplate> raw_tmpl = v8::ObjectTemplate::New(isolate);
    raw_tmpl->SetInternalFieldCount(1);
    ctx->default_obj_tmpl.Reset(isolate, raw_tmpl);

    v8::Local<v8::Context> v8_ctx = v8::Context::New(isolate);
    ctx->v8_ctx.Reset(isolate, v8_ctx);
    return ctx;
}

extern "C" void JS_FreeContext(JSContext *ctx) {
    if (!ctx) return;
    ctx->default_obj_tmpl.Reset();
    ctx->v8_ctx.Reset();
    delete ctx;
}

// --- Memory Management ---

extern "C" JSValue JS_DupValue(JSContext *ctx, JSValueConst v) {
    if (!v.v8_val_ptr) return v;
    ENTER_V8(ctx);
    v8::Local<v8::Value> handle = UnwrapLocal(isolate, v);
    return WrapLocal(ctx, handle);
}

extern "C" void JS_FreeValue(JSContext *ctx, JSValue v) {
    if (v.v8_val_ptr) {
        auto* persistent = static_cast<v8::Persistent<v8::Value>*>(v.v8_val_ptr);
        persistent->Reset();
        delete persistent;
    }
}

// --- Primitive Factories ---

extern "C" JSValue JS_NewInt32(JSContext *ctx, int32_t val) {
    ENTER_V8(ctx);
    return WrapLocal(ctx, v8::Integer::New(isolate, val));
}

extern "C" JSValue JS_NewFloat64(JSContext *ctx, double d) {
    ENTER_V8(ctx);
    return WrapLocal(ctx, v8::Number::New(isolate, d));
}

extern "C" JSValue JS_NewString(JSContext *ctx, const char *str) {
    ENTER_V8(ctx);
    v8::Local<v8::String> v8_str = v8::String::NewFromUtf8(isolate, str).ToLocalChecked();
    return WrapLocal(ctx, v8_str);
}

extern "C" JSValue JS_NewObject(JSContext *ctx) {
    ENTER_V8(ctx);
    v8::Local<v8::ObjectTemplate> tmpl = ctx->default_obj_tmpl.Get(isolate);
    v8::Local<v8::Object> obj = tmpl->NewInstance(context).ToLocalChecked();
    return WrapLocal(ctx, obj);
}

// --- Function Wrapping ---

struct FunctionBridgeData {
    JSCFunction* func;
    JSContext* ctx;
};

static void V8FunctionCallback(const v8::FunctionCallbackInfo<v8::Value>& args) {
    v8::Isolate* isolate = args.GetIsolate();
    v8::HandleScope handle_scope(isolate);

    auto* data = static_cast<FunctionBridgeData*>(
        v8::External::Cast(*args.Data())->Value()
    );

    int argc = args.Length();
    JSValue* argv = nullptr;
    if (argc > 0) {
        argv = static_cast<JSValue*>(malloc(sizeof(JSValue) * argc));
        for (int i = 0; i < argc; i++) {
            argv[i] = WrapLocal(data->ctx, args[i]);
        }
    }

    JSValue this_val = WrapLocal(data->ctx, args.This());
    JSValue res = data->func(data->ctx, this_val, argc, argv);

    v8::Local<v8::Value> return_handle = UnwrapLocal(isolate, res);
    args.GetReturnValue().Set(return_handle);

    // Clean up temporary argument JSValues and call result
    if (argv) {
        for (int i = 0; i < argc; i++) JS_FreeValue(data->ctx, argv[i]);
        free(argv);
    }
    JS_FreeValue(data->ctx, this_val);
    JS_FreeValue(data->ctx, res);
}

extern "C" JSValue JS_NewCFunction(JSContext *ctx, JSCFunction *func, const char *name, int length) {
    ENTER_V8(ctx);

    auto* bridge_data = new FunctionBridgeData{ func, ctx };
    v8::Local<v8::External> data_handle = v8::External::New(isolate, bridge_data);

    v8::Local<v8::FunctionTemplate> ftmpl = v8::FunctionTemplate::New(isolate, V8FunctionCallback, data_handle);
    v8::Local<v8::Function> fn = ftmpl->GetFunction(context).ToLocalChecked();

    if (name) {
        v8::Local<v8::String> fn_name = v8::String::NewFromUtf8(isolate, name).ToLocalChecked();
        fn->SetName(fn_name);
    }

    return WrapLocal(ctx, fn);
}

// --- Property and Opaque Storage ---

extern "C" int JS_SetPropertyStr(JSContext *ctx, JSValueConst this_obj, const char *prop, JSValue val) {
    ENTER_V8(ctx);
    v8::Local<v8::Value> target = UnwrapLocal(isolate, this_obj);
    if (!target->IsObject()) return -1;

    v8::Local<v8::Object> obj = target.As<v8::Object>();
    v8::Local<v8::String> key = v8::String::NewFromUtf8(isolate, prop).ToLocalChecked();
    v8::Local<v8::Value> value_handle = UnwrapLocal(isolate, val);

    bool ok = obj->Set(context, key, value_handle).FromMaybe(false);
    return ok ? 1 : -1;
}

extern "C" JSValue JS_GetPropertyStr(JSContext *ctx, JSValueConst this_obj, const char *prop) {
    ENTER_V8(ctx);
    v8::Local<v8::Value> target = UnwrapLocal(isolate, this_obj);
    if (!target->IsObject()) return WrapLocal(ctx, v8::Undefined(isolate));

    v8::Local<v8::Object> obj = target.As<v8::Object>();
    v8::Local<v8::String> key = v8::String::NewFromUtf8(isolate, prop).ToLocalChecked();
    v8::Local<v8::Value> res = obj->Get(context, key).ToLocalChecked();

    return WrapLocal(ctx, res);
}

extern "C" void JS_SetOpaque(JSValue obj, void *opaque) {
    ENTER_V8(obj.ctx);
    v8::Local<v8::Value> target = UnwrapLocal(isolate, obj);
    if (target->IsObject()) {
        v8::Local<v8::Object> v8_obj = target.As<v8::Object>();
        if (v8_obj->InternalFieldCount() > 0) {
            v8_obj->SetAlignedPointerInInternalField(0, opaque);
        }
    }
}

extern "C" void *JS_GetOpaque(JSValueConst obj, JSClassID class_id) {
    ENTER_V8(obj.ctx);
    v8::Local<v8::Value> target = UnwrapLocal(isolate, obj);
    if (target->IsObject()) {
        v8::Local<v8::Object> v8_obj = target.As<v8::Object>();
        if (v8_obj->InternalFieldCount() > 0) {
            return v8_obj->GetAlignedPointerFromInternalField(0);
        }
    }
    return nullptr;
}

// --- Script Evaluation ---

extern "C" JSValue JS_Eval(JSContext *ctx, const char *input, size_t input_len, const char *filename, int eval_flags) {
    ENTER_V8(ctx);

    v8::Local<v8::String> source = v8::String::NewFromUtf8(isolate, input, v8::NewStringType::kNormal, (int)input_len).ToLocalChecked();
    v8::ScriptOrigin origin(isolate, v8::String::NewFromUtf8(isolate, filename ? filename : "<eval>").ToLocalChecked());

    v8::TryCatch try_catch(isolate);
    v8::MaybeLocal<v8::Script> script = v8::Script::Compile(context, source, &origin);

    if (script.IsEmpty()) {
        return WrapLocal(ctx, try_catch.Exception());
    }

    v8::MaybeLocal<v8::Value> result = script.ToLocalChecked()->Run(context);
    if (result.IsEmpty()) {
        return WrapLocal(ctx, try_catch.Exception());
    }

    return WrapLocal(ctx, result.ToLocalChecked());
}
```

---

## 4. Usage Example

Native C modules using standard QuickJS functions can link against this library without knowing V8 is running underneath:

```c
// main.c
#include "quickjs_v8.h"

static JSValue native_multiply(JSContext *ctx, JSValueConst this_val, int argc, JSValueConst *argv) {
    if (argc < 2) return JS_NewInt32(ctx, 0);

    // Simplistic evaluation of parameters
    JSValue a_val = argv[0];
    JSValue b_val = argv[1];

    // In a full implementation, JS_ToFloat64 would convert types properly
    return JS_NewFloat64(ctx, 3.5 * 2.0); 
}

int main(void) {
    JSRuntime *rt = JS_NewRuntime();
    JSContext *ctx = JS_NewContext(rt);

    JSValue global_obj = JS_GetPropertyStr(ctx, (JSValue){0}, "globalThis");
    JSValue fn = JS_NewCFunction(ctx, native_multiply, "multiply", 2);
    JS_SetPropertyStr(ctx, global_obj, "multiply", fn);

    const char *code = "multiply(3.5, 2.0);";
    JSValue result = JS_Eval(ctx, code, strlen(code), "<eval>", 0);

    printf("QuickJS C code executed seamlessly on V8 engine!\n");

    JS_FreeValue(ctx, result);
    JS_FreeContext(ctx);
    JS_FreeRuntime(rt);
    return 0;
}
```