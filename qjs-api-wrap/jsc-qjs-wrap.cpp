#include <JavaScriptCore/JavaScript.h>
#include <cstdlib>
#include <cstring>
#include <vector>
#include <unordered_map>
#include <iostream>

#ifdef __cplusplus
extern "C" {
#endif

/* -------------------------------------------------------------------------
 * Types & Struct Definitions
 * ------------------------------------------------------------------------- */

typedef struct JSRuntime JSRuntime;
typedef struct JSContext JSContext;
typedef uint32_t JSClassID;
typedef JSStringRef JSAtom;

// Wrap JSValueRef so it matches the QuickJS pass-by-value API
typedef struct JSValue {
    JSValueRef ref;
} JSValue;

typedef const JSValue JSValueConst;

typedef JSValue JSCFunction(JSContext *ctx, JSValueConst this_val, int argc, JSValueConst *argv);
typedef void JSClassFinalizer(JSRuntime *rt, JSValue val);

typedef struct JSClassDef {
    const char *class_name;
    JSClassFinalizer *finalizer;
} JSClassDef;

struct JSRuntime {
    JSContextGroupRef group;
    void *opaque;
    std::unordered_map<JSClassID, JSClassRef> jsc_classes;
    std::unordered_map<JSClassID, JSClassFinalizer*> finalizers;
    JSClassID next_class_id;
};

struct JSContext {
    JSGlobalContextRef ctx;
    JSRuntime *rt;
    void *opaque;
    JSValue pending_exception;
    bool has_exception;
};

// Internal metadata payload stored in JSC function user data
struct CFuncWrapperData {
    JSContext *ctx;
    JSCFunction *func;
};

// Internal wrapper to pass finalizer callbacks into JSC JSClassDefinition
struct FinalizerData {
    JSRuntime *rt;
    JSClassFinalizer *finalizer;
};

/* -------------------------------------------------------------------------
 * Special Tagged Values
 * ------------------------------------------------------------------------- */

static inline JSValue make_val(JSValueRef ref) {
    JSValue v;
    v.ref = ref;
    return v;
}

static JSValue JS_NULL = { NULL };
static JSValue JS_UNDEFINED = { NULL };
static JSValue JS_EXCEPTION = { (JSValueRef)(uintptr_t)0xDEADBEEF };

/* -------------------------------------------------------------------------
 * Runtime & Context Management
 * ------------------------------------------------------------------------- */

JSRuntime *JS_NewRuntime(void) {
    JSRuntime *rt = new JSRuntime();
    rt->group = JSContextGroupCreate();
    rt->opaque = NULL;
    rt->next_class_id = 1;
    return rt;
}

void JS_FreeRuntime(JSRuntime *rt) {
    if (!rt) return;
    for (auto &pair : rt->jsc_classes) {
        JSClassRelease(pair.second);
    }
    JSContextGroupRelease(rt->group);
    delete rt;
}

void JS_SetRuntimeOpaque(JSRuntime *rt, void *opaque) {
    rt->opaque = opaque;
}

void *JS_GetRuntimeOpaque(JSRuntime *rt) {
    return rt->opaque;
}

JSContext *JS_NewContext(JSRuntime *rt) {
    JSContext *ctx = new JSContext();
    ctx->ctx = JSGlobalContextCreateInGroup(rt->group, NULL);
    ctx->rt = rt;
    ctx->opaque = NULL;
    ctx->has_exception = false;
    ctx->pending_exception = JS_NULL;
    return ctx;
}

void JS_FreeContext(JSContext *ctx) {
    if (!ctx) return;
    if (ctx->has_exception && ctx->pending_exception.ref != JS_EXCEPTION.ref) {
        JSValueUnprotect(ctx->ctx, ctx->pending_exception.ref);
    }
    JSGlobalContextRelease(ctx->ctx);
    delete ctx;
}

JSRuntime *JS_GetRuntime(JSContext *ctx) {
    return ctx->rt;
}

void JS_SetContextOpaque(JSContext *ctx, void *opaque) {
    ctx->opaque = opaque;
}

void *JS_GetContextOpaque(JSContext *ctx) {
    return ctx->opaque;
}

/* -------------------------------------------------------------------------
 * Reference Counting & Value Lifecycle
 * ------------------------------------------------------------------------- */

JSValue JS_DupValue(JSContext *ctx, JSValueConst v) {
    if (v.ref && v.ref != JS_EXCEPTION.ref && !JSValueIsUndefined(ctx->ctx, v.ref) && !JSValueIsNull(ctx->ctx, v.ref)) {
        JSValueProtect(ctx->ctx, v.ref);
    }
    return v;
}

void JS_FreeValue(JSContext *ctx, JSValue v) {
    if (v.ref && v.ref != JS_EXCEPTION.ref && !JSValueIsUndefined(ctx->ctx, v.ref) && !JSValueIsNull(ctx->ctx, v.ref)) {
        JSValueUnprotect(ctx->ctx, v.ref);
    }
}

/* -------------------------------------------------------------------------
 * Primitive Constructors & Type Checking
 * ------------------------------------------------------------------------- */

JSValue JS_NewInt32(JSContext *ctx, int32_t val) {
    return make_val(JSValueMakeNumber(ctx->ctx, (double)val));
}

JSValue JS_NewFloat64(JSContext *ctx, double d) {
    return make_val(JSValueMakeNumber(ctx->ctx, d));
}

JSValue JS_NewBool(JSContext *ctx, bool val) {
    return make_val(JSValueMakeBoolean(ctx->ctx, val));
}

JSValue JS_NewString(JSContext *ctx, const char *str) {
    JSStringRef jsStr = JSStringCreateWithUTF8CString(str);
    JSValueRef valRef = JSValueMakeString(ctx->ctx, jsStr);
    JSStringRelease(jsStr);
    return make_val(valRef);
}

bool JS_IsNumber(JSContext *ctx, JSValueConst v) {
    return JSValueIsNumber(ctx->ctx, v.ref);
}

bool JS_IsString(JSContext *ctx, JSValueConst v) {
    return JSValueIsString(ctx->ctx, v.ref);
}

bool JS_IsObject(JSContext *ctx, JSValueConst v) {
    return JSValueIsObject(ctx->ctx, v.ref);
}

bool JS_IsException(JSValueConst v) {
    return v.ref == JS_EXCEPTION.ref;
}

/* -------------------------------------------------------------------------
 * C Function Binding Bridge
 * ------------------------------------------------------------------------- */

static JSValueRef native_cfunc_dispatcher(
    JSContextRef jsc_ctx,
    JSObjectRef function,
    JSObjectRef thisObject,
    size_t argumentCount,
    const JSValueRef arguments[],
    JSValueRef* exception
) {
    CFuncWrapperData *data = static_cast<CFuncWrapperData*>(JSObjectGetPrivate(function));
    if (!data || !data->func) return JSValueMakeUndefined(jsc_ctx);

    std::vector<JSValue> argv(argumentCount);
    for (size_t i = 0; i < argumentCount; i++) {
        argv[i] = make_val(arguments[i]);
    }

    JSValue this_val = make_val(thisObject);
    JSValue res = data->func(data->ctx, this_val, (int)argumentCount, argv.data());

    if (res.ref == JS_EXCEPTION.ref) {
        if (data->ctx->has_exception) {
            *exception = data->ctx->pending_exception.ref;
            data->ctx->has_exception = false;
        } else {
            JSStringRef errStr = JSStringCreateWithUTF8CString("Unspecified QuickJS Exception");
            *exception = JSValueMakeString(jsc_ctx, errStr);
            JSStringRelease(errStr);
        }
        return JSValueMakeUndefined(jsc_ctx);
    }

    return res.ref;
}

static void native_cfunc_finalizer(JSObjectRef object) {
    CFuncWrapperData *data = static_cast<CFuncWrapperData*>(JSObjectGetPrivate(object));
    if (data) {
        delete data;
    }
}

JSValue JS_NewCFunction(JSContext *ctx, JSCFunction *func, const char *name, int length) {
    JSClassDefinition classDef = kJSClassDefinitionEmpty;
    classDef.finalize = native_cfunc_finalizer;
    JSClassRef cfuncClass = JSClassCreate(&classDef);

    CFuncWrapperData *data = new CFuncWrapperData{ ctx, func };
    JSStringRef funcName = JSStringCreateWithUTF8CString(name);
    
    JSObjectRef funcObj = JSObjectMakeFunctionWithCallback(ctx->ctx, funcName, native_cfunc_dispatcher);
    JSObjectSetPrivate(funcObj, data);

    JSStringRelease(funcName);
    JSClassRelease(cfuncClass);
    return make_val(funcObj);
}

/* -------------------------------------------------------------------------
 * Property Access & Evaluation
 * ------------------------------------------------------------------------- */

JSValue JS_GetPropertyStr(JSContext *ctx, JSValueConst this_obj, const char *prop) {
    if (!JSValueIsObject(ctx->ctx, this_obj.ref)) return JS_UNDEFINED;
    
    JSStringRef propName = JSStringCreateWithUTF8CString(prop);
    JSValueRef val = JSObjectGetProperty(ctx->ctx, (JSObjectRef)this_obj.ref, propName, NULL);
    JSStringRelease(propName);

    return make_val(val);
}

int JS_SetPropertyStr(JSContext *ctx, JSValueConst this_obj, const char *prop, JSValue val) {
    if (!JSValueIsObject(ctx->ctx, this_obj.ref)) return -1;

    JSStringRef propName = JSStringCreateWithUTF8CString(prop);
    JSObjectSetProperty(ctx->ctx, (JSObjectRef)this_obj.ref, propName, val.ref, kJSPropertyAttributeNone, NULL);
    JSStringRelease(propName);

    return 1;
}

JSValue JS_GetGlobalObject(JSContext *ctx) {
    return make_val(JSContextGetGlobalObject(ctx->ctx));
}

JSValue JS_Eval(JSContext *ctx, const char *input, size_t input_len, const char *filename, int eval_flags) {
    JSStringRef jsScript = JSStringCreateWithUTF8CString(input);
    JSStringRef jsSourceURL = JSStringCreateWithUTF8CString(filename);
    JSValueRef exception = NULL;

    JSValueRef result = JSEvaluatedScript(ctx->ctx, jsScript, NULL, jsSourceURL, 1, &exception);

    JSStringRelease(jsScript);
    JSStringRelease(jsSourceURL);

    if (exception) {
        ctx->pending_exception = make_val(exception);
        JSValueProtect(ctx->ctx, exception);
        ctx->has_exception = true;
        return JS_EXCEPTION;
    }

    return make_val(result);
}

/* -------------------------------------------------------------------------
 * Class & Opaque Data Support
 * ------------------------------------------------------------------------- */

static void jsc_class_finalizer_bridge(JSObjectRef object) {
    FinalizerData *fdata = static_cast<FinalizerData*>(JSObjectGetPrivate(object));
    if (fdata) {
        if (fdata->finalizer) {
            fdata->finalizer(fdata->rt, make_val(object));
        }
        delete fdata;
    }
}

JSClassID JS_NewClassID(JSClassID *pclass_id) {
    static JSClassID global_id = 1;
    *pclass_id = global_id++;
    return *pclass_id;
}

int JS_NewClass(JSRuntime *rt, JSClassID class_id, const JSClassDef *class_def) {
    JSClassDefinition jscDef = kJSClassDefinitionEmpty;
    jscDef.className = class_def->class_name;
    jscDef.finalize = jsc_class_finalizer_bridge;

    JSClassRef jscClass = JSClassCreate(&jscDef);
    rt->jsc_classes[class_id] = jscClass;
    rt->finalizers[class_id] = class_def->finalizer;

    return 0;
}

JSValue JS_NewObjectClass(JSContext *ctx, int class_id) {
    auto it = ctx->rt->jsc_classes.find(class_id);
    if (it == ctx->rt->jsc_classes.end()) return JS_UNDEFINED;

    FinalizerData *fdata = new FinalizerData{ ctx->rt, ctx->rt->finalizers[class_id] };
    JSObjectRef obj = JSObjectMake(ctx->ctx, it->second, fdata);

    return make_val(obj);
}

void JS_SetOpaque(JSValue obj, void *opaque) {
    // For bespoke classes created via JS_NewObjectClass, private data stores our payload.
    // We update the pointer inside our wrapper payload:
    FinalizerData *fdata = static_cast<FinalizerData*>(JSObjectGetPrivate((JSObjectRef)obj.ref));
    if (fdata) {
        // Store opaque payload after the finalizer pointer structure
        *(void**)(fdata + 1) = opaque;
    }
}

void *JS_GetOpaque(JSValueConst obj, JSClassID class_id) {
    FinalizerData *fdata = static_cast<FinalizerData*>(JSObjectGetPrivate((JSObjectRef)obj.ref));
    if (!fdata) return NULL;
    return *(void**)(fdata + 1);
}

#ifdef __cplusplus
}
#endif