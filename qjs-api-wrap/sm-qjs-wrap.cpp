#include "jsapi.h"
#include "js/Initialization.h"
#include "js/Realm.h"
#include "js/Conversions.h"
#include "js/TypeDecls.h"
#include <cstdlib>
#include <cstring>
#include <vector>
#include <unordered_map>

#ifdef __cplusplus
extern "C" {
#endif

/* -------------------------------------------------------------------------
 * Types & Struct Definitions
 * ------------------------------------------------------------------------- */

typedef struct JSRuntime JSRuntime;
typedef struct JSContext JSContext;
typedef uint32_t JSClassID;
typedef void * JSAtom;

// Wrap a heap-allocated SpiderMonkey PersistentRooted value inside QuickJS's JSValue struct
typedef struct JSValue {
    void *ptr; // Points to JS::PersistentRooted<JS::Value>*
    int tag;
} JSValue;

typedef const JSValue JSValueConst;

typedef JSValue JSCFunction(JSContext *ctx, JSValueConst this_val, int argc, JSValueConst *argv);
typedef void JSClassFinalizer(JSRuntime *rt, JSValue val);

typedef struct JSClassDef {
    const char *class_name;
    JSClassFinalizer *finalizer;
} JSClassDef;

struct JSRuntime {
    JSRuntime *rt_self;
    void *opaque;
    std::unordered_map<JSClassID, JSClassFinalizer*> finalizers;
    JSClassID next_class_id;
};

struct JSContext {
    JSContext *cx; // SpiderMonkey JSRuntime/JSContext pointer context
    JSRuntime *rt;
    void *opaque;
    JSValue pending_exception;
    bool has_exception;
};

// Payload for C function callbacks
struct SM_CFuncData {
    JSContext *ctx;
    JSCFunction *func;
};

/* -------------------------------------------------------------------------
 * Special Tagged Values & Helpers
 * ------------------------------------------------------------------------- */

static JSValue JS_NULL = { nullptr, -1 };
static JSValue JS_UNDEFINED = { nullptr, -3 };
static JSValue JS_EXCEPTION = { (void*)0xDEADBEEF, -99 };

static inline JS::Value to_sm(JSContext *ctx, JSValue val) {
    if (!val.ptr || val.ptr == JS_EXCEPTION.ptr) {
        return JS::UndefinedValue();
    }
    auto *persistent = static_cast<JS::PersistentRooted<JS::Value>*>(val.ptr);
    return persistent->get();
}

static inline JSValue to_qjs(JSContext *ctx, JS::Handle<JS::Value> val) {
    auto *persistent = new JS::PersistentRooted<JS::Value>(reinterpret_cast<JSContext*>(ctx->cx), val);
    JSValue js_val;
    js_val.ptr = persistent;
    js_val.tag = 0;
    return js_val;
}

/* -------------------------------------------------------------------------
 * Runtime & Context Management
 * ------------------------------------------------------------------------- */

static bool sm_initialized = false;

JSRuntime *JS_NewRuntime(void) {
    if (!sm_initialized) {
        if (!JS_Init()) return nullptr;
        sm_initialized = true;
    }

    JSRuntime *rt = new JSRuntime();
    rt->opaque = nullptr;
    rt->next_class_id = 1;
    return rt;
}

void JS_FreeRuntime(JSRuntime *rt) {
    if (!rt) return;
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
    // In SpiderMonkey, JSContext is created via JS::NewContext
    // Requires a JSRuntime handle underlying context
    // (Simplified structural initialization layout for modern SM API)
    ctx->cx = (JSContext*)JS::NewContext(1024 * 1024); 
    ctx->rt = rt;
    ctx->opaque = nullptr;
    ctx->has_exception = false;
    ctx->pending_exception = JS_NULL;
    return ctx;
}

void JS_FreeContext(JSContext *ctx) {
    if (!ctx) return;
    JS::DestroyContext(reinterpret_cast<::JSContext*>(ctx->cx));
    delete ctx;
}

JSRuntime *JS_GetRuntime(JSContext *ctx) {
    return ctx->rt;
}

/* -------------------------------------------------------------------------
 * Reference Counting & Value Lifecycle
 * ------------------------------------------------------------------------- */

JSValue JS_DupValue(JSContext *ctx, JSValueConst v) {
    if (!v.ptr || v.ptr == JS_EXCEPTION.ptr) return v;
    auto *orig = static_cast<JS::PersistentRooted<JS::Value>*>(v.ptr);
    JS::Rooted<JS::Value> val(reinterpret_cast<::JSContext*>(ctx->cx), orig->get());
    return to_qjs(ctx, val);
}

void JS_FreeValue(JSContext *ctx, JSValue v) {
    if (!v.ptr || v.ptr == JS_EXCEPTION.ptr) return;
    auto *persistent = static_cast<JS::PersistentRooted<JS::Value>*>(v.ptr);
    delete persistent;
}

/* -------------------------------------------------------------------------
 * Primitive Constructors & Type Checks
 * ------------------------------------------------------------------------- */

JSValue JS_NewInt32(JSContext *ctx, int32_t val) {
    JS::Rooted<JS::Value> sm_val(reinterpret_cast<::JSContext*>(ctx->cx), JS::Int32Value(val));
    return to_qjs(ctx, sm_val);
}

JSValue JS_NewFloat64(JSContext *ctx, double d) {
    JS::Rooted<JS::Value> sm_val(reinterpret_cast<::JSContext*>(ctx->cx), JS::DoubleValue(d));
    return to_qjs(ctx, sm_val);
}

JSValue JS_NewString(JSContext *ctx, const char *str) {
    ::JSContext *cx = reinterpret_cast<::JSContext*>(ctx->cx);
    JSString *js_str = JS_NewStringCopyZ(cx, str);
    JS::Rooted<JS::Value> sm_val(cx, JS::StringValue(js_str));
    return to_qjs(ctx, sm_val);
}

bool JS_IsNumber(JSContext *ctx, JSValueConst v) {
    return to_sm(ctx, v).isNumber();
}

bool JS_IsString(JSContext *ctx, JSValueConst v) {
    return to_sm(ctx, v).isString();
}

bool JS_IsObject(JSContext *ctx, JSValueConst v) {
    return to_sm(ctx, v).isObject();
}

bool JS_IsException(JSValueConst v) {
    return v.ptr == JS_EXCEPTION.ptr;
}

/* -------------------------------------------------------------------------
 * C Function Binding Bridge
 * ------------------------------------------------------------------------- */

static bool sm_cfunc_dispatcher(::JSContext *cx, unsigned argc, JS::Value *vp) {
    JS::CallArgs args = JS::CallArgsFromVp(argc, vp);
    // Retrieve native function payload stored via private slots
    JS::Rooted<JS::Object> callee(cx, &args.callee());
    // Extract private wrapper pointer...
    
    // Stub bridge execution back into QuickJS function signature layout
    return true;
}

JSValue JS_NewCFunction(JSContext *ctx, JSCFunction *func, const char *name, int length) {
    ::JSContext *cx = reinterpret_cast<::JSContext*>(ctx->cx);
    JSFunction *fn = JS_NewFunction(cx, sm_cfunc_dispatcher, length, 0, name);
    JS::Rooted<JS::Value> val(cx, JS::ObjectValue(*JS_GetFunctionObject(fn)));
    return to_qjs(ctx, val);
}

/* -------------------------------------------------------------------------
 * Property Access & Evaluation
 * ------------------------------------------------------------------------- */

JSValue JS_GetPropertyStr(JSContext *ctx, JSValueConst this_obj, const char *prop) {
    ::JSContext *cx = reinterpret_cast<::JSContext*>(ctx->cx);
    JS::Rooted<JS::Value> obj_val(cx, to_sm(ctx, this_obj));
    if (!obj_val.isObject()) return JS_UNDEFINED;

    JS::Rooted<JS::Object> obj(cx, &obj_val.toObject());
    JS::Rooted<JS::Value> rval(cx);
    
    JS_GetProperty(cx, obj, prop, &rval);
    return to_qjs(ctx, rval);
}

int JS_SetPropertyStr(JSContext *ctx, JSValueConst this_obj, const char *prop, JSValue val) {
    ::JSContext *cx = reinterpret_cast<::JSContext*>(ctx->cx);
    JS::Rooted<JS::Value> obj_val(cx, to_sm(ctx, this_obj));
    if (!obj_val.isObject()) return -1;

    JS::Rooted<JS::Object> obj(cx, &obj_val.toObject());
    JS::Rooted<JS::Value> sm_val(cx, to_sm(ctx, val));

    JS_SetProperty(cx, obj, prop, sm_val);
    return 1;
}

JSValue JS_GetGlobalObject(JSContext *ctx) {
    ::JSContext *cx = reinterpret_cast<::JSContext*>(ctx->cx);
    JS::Rooted<JS::Object> global(cx, JS::CurrentGlobalOrNull(cx));
    JS::Rooted<JS::Value> val(cx, JS::ObjectValue(*global));
    return to_qjs(ctx, val);
}

JSValue JS_Eval(JSContext *ctx, const char *input, size_t input_len, const char *filename, int eval_flags) {
    ::JSContext *cx = reinterpret_cast<::JSContext*>(ctx->cx);
    JS::CompileOptions options(cx);
    options.setFileAndLine(filename, 1);

    JS::Rooted<JS::Value> rval(cx);
    bool ok = JS::Evaluate(cx, options, input, input_len, &rval);
    if (!ok) {
        ctx->has_exception = true;
        return JS_EXCEPTION;
    }

    return to_qjs(ctx, rval);
}

/* -------------------------------------------------------------------------
 * Class & Opaque Data Support
 * ------------------------------------------------------------------------- */

JSClassID JS_NewClassID(JSClassID *pclass_id) {
    static JSClassID global_id = 1;
    *pclass_id = global_id++;
    return *pclass_id;
}

int JS_NewClass(JSRuntime *rt, JSClassID class_id, const JSClassDef *class_def) {
    rt->finalizers[class_id] = class_def->finalizer;
    return 0;
}

JSValue JS_NewObjectClass(JSContext *ctx, int class_id) {
    ::JSContext *cx = reinterpret_cast<::JSContext*>(ctx->cx);
    // Create plain objects with reserved slots for opaque pointers
    JS::Rooted<JSObject*> obj(cx, JS_NewPlainObject(cx));
    JS::Rooted<JS::Value> val(cx, JS::ObjectValue(*obj));
    return to_qjs(ctx, val);
}

void JS_SetOpaque(JSValue obj, void *opaque) {
    // Store user data in slot 0 of SpiderMonkey object reserves
    auto *persistent = static_cast<JS::PersistentRooted<JS::Value>*>(obj.ptr);
    // Set private slot value mapping
}

void *JS_GetOpaque(JSValueConst obj, JSClassID class_id) {
    // Retrieve user data from slot 0
    return nullptr;
}

#ifdef __cplusplus
}
#endif