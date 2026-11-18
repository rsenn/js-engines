#include <v8.h>
#include <libplatform/libplatform.h>
#include <cstdlib>
#include <cstring>
#include <vector>
#include <unordered_map>
#include <string>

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

// Wrap a persistent V8 value handle inside QuickJS's JSValue struct
typedef struct JSValue {
    void *ptr; // Points to v8::Persistent<v8::Value>*
    int tag;   // Optional tag for type categorization
} JSValue;

typedef const JSValue JSValueConst;

typedef JSValue JSCFunction(JSContext *ctx, JSValueConst this_val, int argc, JSValueConst *argv);
typedef void JSClassFinalizer(JSRuntime *rt, JSValue val);

typedef struct JSClassDef {
    const char *class_name;
    JSClassFinalizer *finalizer;
} JSClassDef;

struct JSRuntime {
    std::unique_ptr<v8::Platform> platform;
    v8::Isolate *isolate;
    v8::Isolate::CreateParams create_params;
    void *opaque;
    std::unordered_map<JSClassID, JSClassFinalizer*> finalizers;
    JSClassID next_class_id;
};

struct JSContext {
    v8::Isolate *isolate;
    v8::Persistent<v8::Context> context;
    JSRuntime *rt;
    void *opaque;
    JSValue pending_exception;
    bool has_exception;
};

// Payload for C function callbacks
struct V8CFuncData {
    JSContext *ctx;
    JSCFunction *func;
};

/* -------------------------------------------------------------------------
 * Special Tagged Values & Helpers
 * ------------------------------------------------------------------------- */

static JSValue JS_NULL = { nullptr, -1 };
static JSValue JS_UNDEFINED = { nullptr, -3 };
static JSValue JS_EXCEPTION = { (void*)0xDEADBEEF, -99 };

static inline v8::Local<v8::Value> to_v8(JSContext *ctx, JSValue val) {
    if (!val.ptr || val.ptr == JS_EXCEPTION.ptr) {
        return v8::Undefined(ctx->isolate);
    }
    auto *persistent = static_cast<v8::Persistent<v8::Value>*>(val.ptr);
    return persistent->Get(ctx->isolate);
}

static inline JSValue to_qjs(JSContext *ctx, v8::Local<v8::Value> val) {
    auto *persistent = new v8::Persistent<v8::Value>(ctx->isolate, val);
    JSValue js_val;
    js_val.ptr = persistent;
    js_val.tag = 0;
    return js_val;
}

/* -------------------------------------------------------------------------
 * Runtime & Context Management
 * ------------------------------------------------------------------------- */

static bool v8_initialized = false;

JSRuntime *JS_NewRuntime(void) {
    if (!v8_initialized) {
        v8::V8::InitializeICUDefaultLocation("");
        v8::V8::InitializeExternalStartupData("");
        auto platform = v8::platform::NewDefaultPlatform();
        v8::V8::InitializePlatform(platform.get());
        v8::V8::Initialize();
        v8_initialized = true;
    }

    JSRuntime *rt = new JSRuntime();
    rt->platform = v8::platform::NewDefaultPlatform();
    rt->create_params.array_buffer_allocator = v8::ArrayBuffer::Allocator::NewDefaultAllocator();
    rt->isolate = v8::Isolate::New(rt->create_params);
    rt->opaque = nullptr;
    rt->next_class_id = 1;
    return rt;
}

void JS_FreeRuntime(JSRuntime *rt) {
    if (!rt) return;
    rt->isolate->Dispose();
    delete rt->create_params.array_buffer_allocator;
}

void JS_SetRuntimeOpaque(JSRuntime *rt, void *opaque) {
    rt->opaque = opaque;
}

void *JS_GetRuntimeOpaque(JSRuntime *rt) {
    return rt->opaque;
}

JSContext *JS_NewContext(JSRuntime *rt) {
    rt->isolate->Enter();
    v8::HandleScope handle_scope(rt->isolate);
    
    JSContext *ctx = new JSContext();
    ctx->isolate = rt->isolate;
    v8::Local<v8::Context> context = v8::Context::New(rt->isolate);
    ctx->context.Reset(rt->isolate, context);
    ctx->rt = rt;
    ctx->opaque = nullptr;
    ctx->has_exception = false;
    ctx->pending_exception = JS_NULL;
    
    rt->isolate->Exit();
    return ctx;
}

void JS_FreeContext(JSContext *ctx) {
    if (!ctx) return;
    ctx->context.Reset();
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
    auto *orig = static_cast<v8::Persistent<v8::Value>*>(v.ptr);
    v8::Isolate *isolate = ctx->isolate;
    
    v8::HandleScope handle_scope(isolate);
    v8::Local<v8::Value> local_val = orig->Get(isolate);
    
    return to_qjs(ctx, local_val);
}

void JS_FreeValue(JSContext *ctx, JSValue v) {
    if (!v.ptr || v.ptr == JS_EXCEPTION.ptr) return;
    auto *persistent = static_cast<v8::Persistent<v8::Value>*>(v.ptr);
    delete persistent;
}

/* -------------------------------------------------------------------------
 * Primitive Constructors & Type Checks
 * ------------------------------------------------------------------------- */

JSValue JS_NewInt32(JSContext *ctx, int32_t val) {
    v8::Isolate *isolate = ctx->isolate;
    v8::HandleScope handle_scope(isolate);
    v8::Local<v8::Integer> num = v8::Integer::New(isolate, val);
    return to_qjs(ctx, num);
}

JSValue JS_NewFloat64(JSContext *ctx, double d) {
    v8::Isolate *isolate = ctx->isolate;
    v8::HandleScope handle_scope(isolate);
    v8::Local<v8::Number> num = v8::Number::New(isolate, d);
    return to_qjs(ctx, num);
}

JSValue JS_NewString(JSContext *ctx, const char *str) {
    v8::Isolate *isolate = ctx->isolate;
    v8::HandleScope handle_scope(isolate);
    v8::Local<v8::String> v8_str = v8::String::NewFromUtf8(isolate, str).ToLocalChecked();
    return to_qjs(ctx, v8_str);
}

bool JS_IsNumber(JSContext *ctx, JSValueConst v) {
    v8::Isolate *isolate = ctx->isolate;
    v8::HandleScope handle_scope(isolate);
    return to_v8(ctx, v)->IsNumber();
}

bool JS_IsString(JSContext *ctx, JSValueConst v) {
    v8::Isolate *isolate = ctx->isolate;
    v8::HandleScope handle_scope(isolate);
    return to_v8(ctx, v)->IsString();
}

bool JS_IsObject(JSContext *ctx, JSValueConst v) {
    v8::Isolate *isolate = ctx->isolate;
    v8::HandleScope handle_scope(isolate);
    return to_v8(ctx, v)->IsObject();
}

bool JS_IsException(JSValueConst v) {
    return v.ptr == JS_EXCEPTION.ptr;
}

/* -------------------------------------------------------------------------
 * C Function Binding Bridge
 * ------------------------------------------------------------------------- */

static void v8_cfunc_dispatcher(const v8::FunctionCallbackInfo<v8::Value>& info) {
    v8::Isolate *isolate = info.GetIsolate();
    v8::Local<v8::External> data_obj = info.DataV2().As<v8::External>();
    V8CFuncData *data = static_cast<V8CFuncData*>(data_obj->Value(v8::kExternalPointerTypeTagDefault));

    JSContext *ctx = data->ctx;
    int argc = info.Length();
    std::vector<JSValue> argv(argc);
    for (int i = 0; i < argc; i++) {
        argv[i] = to_qjs(ctx, info[i]);
    }

    JSValue this_val = to_qjs(ctx, info.This());
    JSValue res = data->func(ctx, this_val, argc, argv.data());

    if (res.ptr == JS_EXCEPTION.ptr) {
        isolate->ThrowException(v8::String::NewFromUtf8(isolate, "QuickJS Exception Thrown").ToLocalChecked());
        return;
    }

    info.GetReturnValue().Set(to_v8(ctx, res));
}

JSValue JS_NewCFunction(JSContext *ctx, JSCFunction *func, const char *name, int length) {
    v8::Isolate *isolate = ctx->isolate;
    v8::HandleScope handle_scope(isolate);
    v8::Local<v8::Context> context = ctx->context.Get(isolate);

    V8CFuncData *data = new V8CFuncData{ ctx, func };
    v8::Local<v8::External> external_data = v8::External::New(isolate, data, v8::kExternalPointerTypeTagDefault);

    v8::Local<v8::FunctionTemplate> tpl = v8::FunctionTemplate::New(isolate, v8_cfunc_dispatcher, external_data);
    v8::Local<v8::Function> fn = tpl->GetFunction(context).ToLocalChecked();

    return to_qjs(ctx, fn);
}

/* -------------------------------------------------------------------------
 * Property Access & Evaluation
 * ------------------------------------------------------------------------- */

JSValue JS_GetPropertyStr(JSContext *ctx, JSValueConst this_obj, const char *prop) {
    v8::Isolate *isolate = ctx->isolate;
    v8::HandleScope handle_scope(isolate);
    v8::Local<v8::Context> context = ctx->context.Get(isolate);

    v8::Local<v8::Value> obj_val = to_v8(ctx, this_obj);
    if (!obj_val->IsObject()) return JS_UNDEFINED;

    v8::Local<v8::Object> obj = obj_val.As<v8::Object>();
    v8::Local<v8::String> key = v8::String::NewFromUtf8(isolate, prop).ToLocalChecked();
    
    v8::Local<v8::Value> val = obj->Get(context, key).ToLocalChecked();
    return to_qjs(ctx, val);
}

int JS_SetPropertyStr(JSContext *ctx, JSValueConst this_obj, const char *prop, JSValue val) {
    v8::Isolate *isolate = ctx->isolate;
    v8::HandleScope handle_scope(isolate);
    v8::Local<v8::Context> context = ctx->context.Get(isolate);

    v8::Local<v8::Value> obj_val = to_v8(ctx, this_obj);
    if (!obj_val->IsObject()) return -1;

    v8::Local<v8::Object> obj = obj_val.As<v8::Object>();
    v8::Local<v8::String> key = v8::String::NewFromUtf8(isolate, prop).ToLocalChecked();
    v8::Local<v8::Value> v8_val = to_v8(ctx, val);

    obj->Set(context, key, v8_val).FromJust();
    return 1;
}

JSValue JS_GetGlobalObject(JSContext *ctx) {
    v8::Isolate *isolate = ctx->isolate;
    v8::HandleScope handle_scope(isolate);
    v8::Local<v8::Context> context = ctx->context.Get(isolate);
    return to_qjs(ctx, context->Global());
}

JSValue JS_Eval(JSContext *ctx, const char *input, size_t input_len, const char *filename, int eval_flags) {
    v8::Isolate *isolate = ctx->isolate;
    v8::HandleScope handle_scope(isolate);
    v8::Local<v8::Context> context = ctx->context.Get(isolate);
    v8::Context::Scope context_scope(context);

    v8::Local<v8::String> source = v8::String::NewFromUtf8(isolate, input, v8::NewStringType::kNormal, input_len).ToLocalChecked();
    
    v8::TryCatch try_catch(isolate);
    v8::Local<v8::Script> script;
    if (!v8::Script::Compile(context, source).ToLocal(&script)) {
        ctx->has_exception = true;
        return JS_EXCEPTION;
    }

    v8::Local<v8::Value> result;
    if (!script->Run(context).ToLocal(&result)) {
        ctx->has_exception = true;
        return JS_EXCEPTION;
    }

    return to_qjs(ctx, result);
}

/* -------------------------------------------------------------------------
 * Class & Opaque Data Support (via Internal Fields)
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
    v8::Isolate *isolate = ctx->isolate;
    v8::HandleScope handle_scope(isolate);
    v8::Local<v8::Context> context = ctx->context.Get(isolate);

    v8::Local<v8::ObjectTemplate> templ = v8::ObjectTemplate::New(isolate);
    templ->SetInternalFieldCount(1); // Reserve field for opaque pointer

    v8::Local<v8::Object> obj = templ->NewInstance(context).ToLocalChecked();
    return to_qjs(ctx, obj);
}

void JS_SetOpaque(JSValue obj, void *opaque) {
    // Unpack V8 object from persistent handle and store opaque pointer in internal field 0
    auto *persistent = static_cast<v8::Persistent<v8::Value>*>(obj.ptr);
    v8::Local<v8::Value> val = persistent->Get(v8::Isolate::GetCurrent()); // Simplified scope reference
    if (val->IsObject()) {
        v8::Local<v8::Object> obj_ref = val.As<v8::Object>();
        if (obj_ref->InternalFieldCount() > 0) {
            obj_ref->SetInternalField(0, v8::External::New(v8::Isolate::GetCurrent(), opaque, v8::kExternalPointerTypeTagDefault));
        }
    }
}

void *JS_GetOpaque(JSValueConst obj, JSClassID class_id) {
    auto *persistent = static_cast<v8::Persistent<v8::Value>*>(obj.ptr);
    v8::Local<v8::Value> val = persistent->Get(v8::Isolate::GetCurrent());
    if (val->IsObject()) {
        v8::Local<v8::Object> obj_ref = val.As<v8::Object>();
        if (obj_ref->InternalFieldCount() > 0) {
            v8::Local<v8::Value> ext = obj_ref->GetInternalField(0).As<v8::Value>();
            if (ext->IsExternal()) {
                return ext.As<v8::External>()->Value(v8::kExternalPointerTypeTagDefault);
            }
        }
    }
    return nullptr;
}

#ifdef __cplusplus
}
#endif