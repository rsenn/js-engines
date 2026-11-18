# Building a QuickJS to JavaScriptCore (JSC) Compatibility Wrapper

This guide demonstrates how to architect a C compatibility layer (`quickjs-on-jsc`) that maps the **QuickJS** public C API onto Apple's **JavaScriptCore** C API. 

This technique allows you to compile existing C/C++ native modules written for QuickJS against JavaScriptCore without modifying your binding source code.

---

## 1. Conceptual Architecture & Trade-offs

| Concept | QuickJS (`quickjs.h`) | JavaScriptCore (`JavaScriptCore/JavaScript.h`) | Wrapper Strategy |
| :--- | :--- | :--- | :--- |
| **Engine State** | `JSRuntime*` | `JSContextGroupRef` | Wrap `JSContextGroupRef` inside a custom `JSRuntime` struct. |
| **Context** | `JSContext*` | `JSContextRef` / `JSGlobalContextRef` | Wrap `JSGlobalContextRef` inside a custom `JSContext` struct. |
| **Values** | `JSValue` (NaN-boxed / Tagged struct) | `JSValueRef` (Opaque pointer) | Wrap `JSValueRef` in a `JSValue` layout or typedef. |
| **Memory Management** | Manual Reference Counting (`JS_DupValue`/`JS_FreeValue`) | Garbage Collected (Mark-and-Sweep) | Map `JS_DupValue` to `JSValueProtect()` and `JS_FreeValue` to `JSValueUnprotect()`. |
| **Classes & Opaque Data**| `JS_NewClass`, `JS_SetOpaque` | `JSClassRef`, `JSObjectSetPrivate` | Map QuickJS class IDs to custom `JSClassRef` instances with private data pointers. |

---

## 2. Header Setup (`quickjs_jsc.h`)

Create a drop-in replacement header for `quickjs.h`.

```c
#ifndef QUICKJS_JSC_H
#define QUICKJS_JSC_H

#include <JavaScriptCore/JavaScript.h>
#include <stdio.h>
#include <stdlib.h>
#include <stdbool.h>
#include <string.h>

#ifdef __cplusplus
extern "C" {
#endif

typedef int JS_BOOL;
#define JS_FALSE 0
#define JS_TRUE 1

// Forward declarations
typedef struct JSRuntime JSRuntime;
typedef struct JSContext JSContext;
typedef uint32_t JSClassID;

// Wrapped JSValue structure to hold JSC references
typedef struct JSValue {
    JSValueRef ref;
    JSContext *ctx; // Retain context reference for GC protection operations
} JSValue;

typedef JSValue JSValueConst;

// Function Pointer Types matching QuickJS signatures
typedef JSValue JSCFunction(JSContext *ctx, JSValueConst this_val, int argc, JSValueConst *argv);

// Struct definitions
struct JSRuntime {
    JSContextGroupRef group;
};

struct JSContext {
    JSGlobalContextRef ctx;
    JSRuntime *rt;
    JSClassRef default_class; // Default class for generic JS objects
};

// --- Core API Prototypes ---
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

// Memory / Refcounting
JSValue JS_DupValue(JSContext *ctx, JSValueConst v);
void JS_FreeValue(JSContext *ctx, JSValue v);

// Properties & Opaque storage
int JS_SetPropertyStr(JSContext *ctx, JSValueConst this_obj, const char *prop, JSValue val);
JSValue JS_GetPropertyStr(JSContext *ctx, JSValueConst this_obj, const char *prop);
void JS_SetOpaque(JSValue obj, void *opaque);
void *JS_GetOpaque(JSValueConst obj, JSClassID class_id);

// Evaluation
JSValue JS_Eval(JSContext *ctx, const char *input, size_t input_len, const char *filename, int eval_flags);

#ifdef __cplusplus
}
#endif

#endif // QUICKJS_JSC_H
```

---

## 3. Implementation (`quickjs_jsc.c`)

Implement the runtime creation, memory management mapping, and C-function forwarding logic.

```c
#include "quickjs_jsc.h"

// --- Runtime & Context Management ---

JSRuntime *JS_NewRuntime(void) {
    JSRuntime *rt = (JSRuntime *)calloc(1, sizeof(JSRuntime));
    rt->group = JSContextGroupCreate();
    return rt;
}

void JS_FreeRuntime(JSRuntime *rt) {
    if (!rt) return;
    JSContextGroupRelease(rt->group);
    free(rt);
}

JSContext *JS_NewContext(JSRuntime *rt) {
    JSContext *ctx = (JSContext *)calloc(1, sizeof(JSContext));
    ctx->rt = rt;
    ctx->ctx = JSGlobalContextCreateInGroup(rt->group, NULL);
    
    // Create a base class definition to support private opaque data pointers
    JSClassDefinition classDef = kJSClassDefinitionEmpty;
    ctx->default_class = JSClassCreate(&classDef);
    return ctx;
}

void JS_FreeContext(JSContext *ctx) {
    if (!ctx) return;
    JSClassRelease(ctx->default_class);
    JSGlobalContextRelease(ctx->ctx);
    free(ctx);
}

// --- Memory Management Bridging ---

JSValue JS_DupValue(JSContext *ctx, JSValueConst v) {
    if (v.ref && JSValueIsObject(ctx->ctx, v.ref)) {
        // Protect object from JSC Garbage Collector
        JSValueProtect(ctx->ctx, v.ref);
    }
    return v;
}

void JS_FreeValue(JSContext *ctx, JSValue v) {
    if (v.ref && JSValueIsObject(ctx->ctx, v.ref)) {
        // Unprotect object, allowing JSC GC to collect it when appropriate
        JSValueUnprotect(ctx->ctx, v.ref);
    }
}

// --- Primitive Value Factory ---

JSValue JS_NewInt32(JSContext *ctx, int32_t val) {
    return (JSValue){ .ref = JSValueMakeNumber(ctx->ctx, (double)val), .ctx = ctx };
}

JSValue JS_NewFloat64(JSContext *ctx, double d) {
    return (JSValue){ .ref = JSValueMakeNumber(ctx->ctx, d), .ctx = ctx };
}

JSValue JS_NewString(JSContext *ctx, const char *str) {
    JSStringRef jsStr = JSStringCreateWithUTF8CString(str);
    JSValueRef valRef = JSValueMakeString(ctx->ctx, jsStr);
    JSStringRelease(jsStr);
    return (JSValue){ .ref = valRef, .ctx = ctx };
}

JSValue JS_NewObject(JSContext *ctx) {
    // Create an object using our custom class definition so JSObjectSetPrivate works
    JSObjectRef obj = JSObjectMake(ctx->ctx, ctx->default_class, NULL);
    return (JSValue){ .ref = (JSValueRef)obj, .ctx = ctx };
}

// --- C Functions Dispatcher ---

typedef struct {
    JSCFunction *func;
    JSContext *ctx;
} CFunctionBridgeData;

static JSValueRef NativeFunctionCallback(
    JSContextRef jsc_ctx,
    JSObjectRef function,
    JSObjectRef thisObject,
    size_t argumentCount,
    const JSValueRef arguments[],
    JSValueRef* exception
) {
    CFunctionBridgeData *data = (CFunctionBridgeData *)JSObjectGetPrivate(function);
    if (!data || !data->func) return JSValueMakeUndefined(jsc_ctx);

    // Convert JSC arguments into QuickJS JSValue array
    JSValue *argv = NULL;
    if (argumentCount > 0) {
        argv = (JSValue *)malloc(sizeof(JSValue) * argumentCount);
        for (size_t i = 0; i < argumentCount; i++) {
            argv[i] = (JSValue){ .ref = arguments[i], .ctx = data->ctx };
        }
    }

    JSValue this_val = { .ref = (JSValueRef)thisObject, .ctx = data->ctx };
    
    // Execute the original QuickJS C Function
    JSValue result = data->func(data->ctx, this_val, (int)argumentCount, argv);

    if (argv) free(argv);
    return result.ref;
}

static void NativeFunctionFinalize(JSObjectRef object) {
    CFunctionBridgeData *data = (CFunctionBridgeData *)JSObjectGetPrivate(object);
    if (data) free(data);
}

JSValue JS_NewCFunction(JSContext *ctx, JSCFunction *func, const char *name, int length) {
    CFunctionBridgeData *data = (CFunctionBridgeData *)malloc(sizeof(CFunctionBridgeData));
    data->func = func;
    data->ctx = ctx;

    JSClassDefinition fnClassDef = kJSClassDefinitionEmpty;
    fnClassDef.callAsFunction = NativeFunctionCallback;
    fnClassDef.finalize = NativeFunctionFinalize;
    
    JSClassRef fnClass = JSClassCreate(&fnClassDef);
    JSObjectRef fnObj = JSObjectMake(ctx->ctx, fnClass, data);
    JSClassRelease(fnClass);

    return (JSValue){ .ref = (JSValueRef)fnObj, .ctx = ctx };
}

// --- Property & Opaque Data Operations ---

int JS_SetPropertyStr(JSContext *ctx, JSValueConst this_obj, const char *prop, JSValue val) {
    JSObjectRef obj = JSValueToObject(ctx->ctx, this_obj.ref, NULL);
    if (!obj) return -1;

    JSStringRef propName = JSStringCreateWithUTF8CString(prop);
    JSObjectSetProperty(ctx->ctx, obj, propName, val.ref, kJSPropertyAttributeNone, NULL);
    JSStringRelease(propName);
    return 1;
}

JSValue JS_GetPropertyStr(JSContext *ctx, JSValueConst this_obj, const char *prop) {
    JSObjectRef obj = JSValueToObject(ctx->ctx, this_obj.ref, NULL);
    if (!obj) return (JSValue){ .ref = JSValueMakeUndefined(ctx->ctx), .ctx = ctx };

    JSStringRef propName = JSStringCreateWithUTF8CString(prop);
    JSValueRef res = JSObjectGetProperty(ctx->ctx, obj, propName, NULL);
    JSStringRelease(propName);
    return (JSValue){ .ref = res, .ctx = ctx };
}

void JS_SetOpaque(JSValue obj, void *opaque) {
    JSObjectRef jsObj = JSValueToObject(obj.ctx->ctx, obj.ref, NULL);
    if (jsObj) {
        JSObjectSetPrivate(jsObj, opaque);
    }
}

void *JS_GetOpaque(JSValueConst obj, JSClassID class_id) {
    JSObjectRef jsObj = JSValueToObject(obj.ctx->ctx, obj.ref, NULL);
    return jsObj ? JSObjectGetPrivate(jsObj) : NULL;
}

// --- Evaluation ---

JSValue JS_Eval(JSContext *ctx, const char *input, size_t input_len, const char *filename, int eval_flags) {
    JSStringRef script = JSStringCreateWithUTF8CString(input);
    JSStringRef sourceURL = filename ? JSStringCreateWithUTF8CString(filename) : NULL;

    JSValueRef exception = NULL;
    JSValueRef result = JSEvaluateScript(ctx->ctx, script, NULL, sourceURL, 1, &exception);

    JSStringRelease(script);
    if (sourceURL) JSStringRelease(sourceURL);

    if (exception) {
        return (JSValue){ .ref = exception, .ctx = ctx };
    }
    return (JSValue){ .ref = result, .ctx = ctx };
}
```

---

## 4. Writing & Compiling Native Modules

Here is how native binding code using the standard QuickJS API runs seamlessly on top of JavaScriptCore using this shim:

```c
// main.c
#include "quickjs_jsc.h"

// Example native C method written using standard QuickJS signatures
static JSValue js_add(JSContext *ctx, JSValueConst this_val, int argc, JSValueConst *argv) {
    if (argc < 2) return JS_NewInt32(ctx, 0);

    // Extract numbers from args using JSC under the hood
    double a = JSValueToNumber(ctx->ctx, argv[0].ref, NULL);
    double b = JSValueToNumber(ctx->ctx, argv[1].ref, NULL);

    return JS_NewFloat64(ctx, a + b);
}

int main(void) {
    JSRuntime *rt = JS_NewRuntime();
    JSContext *ctx = JS_NewContext(rt);

    // Bind native function to global scope
    JSValue globalObj = (JSValue){ .ref = JSContextGetGlobalObject(ctx->ctx), .ctx = ctx };
    JSValue addFn = JS_NewCFunction(ctx, js_add, "add", 2);
    JS_SetPropertyStr(ctx, globalObj, "nativeAdd", addFn);

    // Evaluate JavaScript that calls our C extension
    const char *code = "const result = nativeAdd(10, 32); result;";
    JSValue res = JS_Eval(ctx, code, strlen(code), "<input>", 0);

    double output = JSValueToNumber(ctx->ctx, res.ref, NULL);
    printf("Result from JSC via QuickJS API: %f\n", output); // Output: 42.000000

    JS_FreeContext(ctx);
    JS_FreeRuntime(rt);
    return 0;
}
```

### Compilation (macOS Example)

Compile against macOS's system `JavaScriptCore.framework`:

```bash
clang -Wall -Wextra main.c quickjs_jsc.c \
  -framework JavaScriptCore \
  -o quickjs_on_jsc_demo
./quickjs_on_jsc_demo
```