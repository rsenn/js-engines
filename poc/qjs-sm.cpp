/* PoC: the QuickJS C API on top of SpiderMonkey (ESR 153).
 *
 * The real, unmodified quickjs.h is used.  JSValue stays QuickJS's 16-byte
 * struct: ints, doubles, bools, null and undefined are unboxed; objects and
 * strings point to a refcounted Box whose refcount sits right before the
 * pointer, exactly where the header's inline JS_DupValue/JS_FreeValue expect
 * it.  The Box owns a JS::PersistentRooted, so the GC keeps the value alive
 * until the last JS_FreeValue.
 *
 * Scope: only what examples/point.c needs, one context per runtime.
 */
#include <jsapi.h>
#include <js/Initialization.h>
#include <js/Context.h>
#include <js/GlobalObject.h>
#include <js/Realm.h>
#include <js/RealmOptions.h>
#include <js/CompilationAndEvaluation.h>
#include <js/CompileOptions.h>
#include <js/SourceText.h>
#include <js/Conversions.h>
#include <js/CharacterEncoding.h>
#include <js/Exception.h>
#include <js/PropertyAndElement.h>
#include <js/Object.h>
#include <js/Class.h>
#include <js/RootingAPI.h>
#include <jsfriendapi.h>
#include <string>
#include <vector>
#include <cstdarg>
#include <cstdio>
#include <cstring>

/* SpiderMonkey owns these global names; rename the QuickJS-side ones */
using SMContext = ::JSContext;
#define JSContext QJSContext
#define JSRuntime QJSRuntime
#define JSAtom QJSAtom
#include "qjs-poc.h"

/* ---------------------------------------------------------------- types */

struct ClassInfo {
    JSClass jsc;        /* must stay first: finalize casts JSClass* back */
    JSClassOps ops;
    JSClassID id;
    JSClassFinalizer *fin;
    std::string name;
};

struct JSRuntime {
    SMContext *cx;
    void *opaque;
    std::vector<ClassInfo *> classes;   /* indexed by class id */
};

struct JSModuleDef {
    std::string name;
    JSModuleInitFunc *init;
    std::vector<std::pair<std::string, JS::PersistentRooted<JS::Value> *>> exports;
};

struct JSContext {
    SMContext *cx;
    JSRuntime *rt;
    JS::PersistentRootedObject *global;
    std::vector<JS::PersistentRootedObject *> protos;   /* by class id */
    std::vector<JSModuleDef *> modules;
};

/* refcount at ptr-4: layout required by quickjs.h's __js_rc() */
struct Body {
    JS::Value raw;                          /* used when pr == nullptr */
    JS::PersistentRooted<JS::Value> *pr;
};
struct Box {
    int32_t pad;
    int32_t rc;
    Body b;
};

static JSContext *g_ctx;            /* single context in the PoC */
static JSRuntime *g_rt;
static JSClassID g_next_class_id = 1;

/* ---------------------------------------------------------- conversions */

static inline Box *box_of(void *ptr) {
    return reinterpret_cast<Box *>(static_cast<char *>(ptr) - offsetof(Box, b));
}

static inline JS::Value box_value(Box *b) {
    return b->b.pr ? b->b.pr->get() : b->b.raw;
}

static JSValue box_new(JSContext *ctx, JS::HandleValue v, int tag) {
    Box *b = new Box;
    b->pad = 0;
    b->rc = 1;
    b->b.raw = JS::UndefinedValue();
    b->b.pr = new JS::PersistentRooted<JS::Value>(ctx->cx, v);
    return JS_MKPTR(tag, &b->b);
}

static JSValue from_sm(JSContext *ctx, JS::HandleValue v) {
    if (v.isInt32())     return JS_NewInt32(ctx, v.toInt32());
    if (v.isDouble())    return JS_NewFloat64(ctx, v.toDouble());
    if (v.isBoolean())   return JS_NewBool(ctx, v.toBoolean());
    if (v.isNull())      return JS_NULL;
    if (v.isUndefined()) return JS_UNDEFINED;
    if (v.isObject())    return box_new(ctx, v, JS_TAG_OBJECT);
    if (v.isString())    return box_new(ctx, v, JS_TAG_STRING);
    return JS_UNDEFINED;    /* symbol, bigint: not in the PoC */
}

static JS::Value to_sm(JSValueConst v) {
    switch (JS_VALUE_GET_TAG(v)) {
    case JS_TAG_INT:       return JS::Int32Value(JS_VALUE_GET_INT(v));
    case JS_TAG_BOOL:      return JS::BooleanValue(JS_VALUE_GET_BOOL(v));
    case JS_TAG_NULL:      return JS::NullValue();
    case JS_TAG_FLOAT64:   return JS::DoubleValue(JS_VALUE_GET_FLOAT64(v));
    case JS_TAG_OBJECT:
    case JS_TAG_STRING:    return box_value(box_of(JS_VALUE_GET_PTR(v)));
    default:               return JS::UndefinedValue();
    }
}

extern "C" void __JS_FreeValue(JSContext *ctx, JSValue v) {
    Box *b = box_of(JS_VALUE_GET_PTR(v));
    delete b->b.pr;
    delete b;
}

extern "C" void __JS_FreeValueRT(JSRuntime *rt, JSValue v) {
    __JS_FreeValue(g_ctx, v);
}

/* ----------------------------------------------------- runtime / context */

static const JSClass global_class = {
    "global", JSCLASS_GLOBAL_FLAGS, &JS::DefaultGlobalClassOps};

extern "C" JSRuntime *JS_NewRuntime(void) {
    static bool inited;
    if (!inited) {
        if (!JS_Init()) return nullptr;
        inited = true;
    }
    SMContext *cx = JS_NewContext(32 * 1024 * 1024);
    if (!cx || !JS::InitSelfHostedCode(cx)) return nullptr;
    JSRuntime *rt = new JSRuntime;
    rt->cx = cx;
    rt->opaque = nullptr;
    g_rt = rt;
    return rt;
}

extern "C" JSContext *JS_NewContext(JSRuntime *rt) {
    SMContext *cx = rt->cx;
    JS::RealmOptions opts;
    JS::RootedObject g(cx, JS_NewGlobalObject(cx, &global_class, nullptr,
                                              JS::FireOnNewGlobalHook, opts));
    if (!g) return nullptr;
    JS::EnterRealm(cx, g);
    if (!JS::InitRealmStandardClasses(cx)) return nullptr;
    JSContext *ctx = new JSContext;
    ctx->cx = cx;
    ctx->rt = rt;
    ctx->global = new JS::PersistentRootedObject(cx, g);
    g_ctx = ctx;
    return ctx;
}

extern "C" void JS_FreeContext(JSContext *ctx) {
    for (auto *p : ctx->protos) delete p;
    for (auto *m : ctx->modules) {
        for (auto &e : m->exports) delete e.second;
        delete m;
    }
    delete ctx->global;
    delete ctx;
    g_ctx = nullptr;
}

extern "C" void JS_FreeRuntime(JSRuntime *rt) {
    JS_DestroyContext(rt->cx);      /* final GC runs the class finalizers */
    JS_ShutDown();
    for (auto *c : rt->classes) delete c;
    delete rt;
}

extern "C" JSRuntime *JS_GetRuntime(JSContext *ctx) { return ctx->rt; }
extern "C" void *JS_GetRuntimeOpaque(JSRuntime *rt) { return rt->opaque; }
extern "C" void JS_SetRuntimeOpaque(JSRuntime *rt, void *o) { rt->opaque = o; }

extern "C" void *js_mallocz(JSContext *ctx, size_t n) { return calloc(1, n ? n : 1); }
extern "C" void js_free(JSContext *ctx, void *p) { free(p); }
extern "C" void js_free_rt(JSRuntime *rt, void *p) { free(p); }

/* ----------------------------------------------------------- exceptions */

static JSValue throw_v(JSContext *ctx, const char *fmt, va_list ap) {
    char buf[256];
    vsnprintf(buf, sizeof buf, fmt, ap);
    JS_ReportErrorASCII(ctx->cx, "%s", buf);    /* plain Error in the PoC */
    return JS_EXCEPTION;
}

extern "C" JSValue JS_ThrowTypeError(JSContext *ctx, const char *fmt, ...) {
    va_list ap; va_start(ap, fmt);
    JSValue r = throw_v(ctx, fmt, ap);
    va_end(ap);
    return r;
}

extern "C" JSValue JS_ThrowInternalError(JSContext *ctx, const char *fmt, ...) {
    va_list ap; va_start(ap, fmt);
    JSValue r = throw_v(ctx, fmt, ap);
    va_end(ap);
    return r;
}

extern "C" JSValue JS_GetException(JSContext *ctx) {
    JS::RootedValue ex(ctx->cx);
    if (!JS_GetPendingException(ctx->cx, &ex)) return JS_NULL;
    JS_ClearPendingException(ctx->cx);
    return from_sm(ctx, ex);
}

/* -------------------------------------------------------------- classes */

extern "C" JSClassID JS_NewClassID(JSClassID *pclass_id) {
    if (!*pclass_id) *pclass_id = g_next_class_id++;
    return *pclass_id;
}

static void class_finalize(JS::GCContext *, JSObject *obj) {
    ClassInfo *ci = reinterpret_cast<ClassInfo *>(const_cast<JSClass *>(JS::GetClass(obj)));
    if (!ci->fin) return;
    Box tmp;                        /* raw (unrooted) handle for the finalizer */
    tmp.pad = 0;
    tmp.rc = 1;
    tmp.b.raw = JS::ObjectValue(*obj);
    tmp.b.pr = nullptr;
    ci->fin(g_rt, JS_MKPTR(JS_TAG_OBJECT, &tmp.b));
}

extern "C" int JS_NewClass(JSRuntime *rt, JSClassID id, const JSClassDef *def) {
    if (rt->classes.size() <= id) rt->classes.resize(id + 1, nullptr);
    ClassInfo *ci = new ClassInfo{};
    ci->id = id;
    ci->fin = def->finalizer;
    ci->name = def->class_name;
    ci->ops = JSClassOps{};
    ci->ops.finalize = class_finalize;
    ci->jsc = JSClass{};
    ci->jsc.name = ci->name.c_str();
    ci->jsc.flags = JSCLASS_HAS_RESERVED_SLOTS(1) | JSCLASS_FOREGROUND_FINALIZE;
    ci->jsc.cOps = &ci->ops;
    rt->classes[id] = ci;
    return 0;
}

extern "C" void JS_SetClassProto(JSContext *ctx, JSClassID id, JSValue obj) {
    if (ctx->protos.size() <= id) ctx->protos.resize(id + 1, nullptr);
    JS::RootedValue v(ctx->cx, to_sm(obj));
    delete ctx->protos[id];
    ctx->protos[id] = new JS::PersistentRootedObject(ctx->cx, v.isObject() ? &v.toObject() : nullptr);
    JS_FreeValue(ctx, obj);
}

extern "C" JSValue JS_NewObjectProtoClass(JSContext *ctx, JSValueConst proto, JSClassID id) {
    ClassInfo *ci = ctx->rt->classes[id];
    SMContext *cx = ctx->cx;
    JS::RootedValue pv(cx, to_sm(proto));
    JS::RootedObject po(cx, pv.isObject() ? &pv.toObject() : nullptr);
    JS::RootedObject o(cx, JS_NewObjectWithGivenProto(cx, &ci->jsc, po));
    if (!o) return JS_EXCEPTION;
    JS::SetReservedSlot(o, 0, JS::PrivateValue(nullptr));
    JS::RootedValue ov(cx, JS::ObjectValue(*o));
    return from_sm(ctx, ov);
}

extern "C" void JS_SetOpaque(JSValue obj, void *opaque) {
    JS::Value v = to_sm(obj);
    if (v.isObject()) JS::SetReservedSlot(&v.toObject(), 0, JS::PrivateValue(opaque));
}

static ClassInfo *class_of(JSRuntime *rt, JSClassID id) {
    return id < rt->classes.size() ? rt->classes[id] : nullptr;
}

extern "C" void *JS_GetOpaque(JSValueConst obj, JSClassID id) {
    JS::Value v = to_sm(obj);
    ClassInfo *ci = class_of(g_rt, id);
    if (!v.isObject() || !ci || JS::GetClass(&v.toObject()) != &ci->jsc) return nullptr;
    return JS::GetReservedSlot(&v.toObject(), 0).toPrivate();
}

extern "C" void *JS_GetOpaque2(JSContext *ctx, JSValueConst obj, JSClassID id) {
    void *p = JS_GetOpaque(obj, id);
    if (!p) {
        ClassInfo *ci = class_of(ctx->rt, id);
        JS_ThrowTypeError(ctx, "not a %s object", ci ? ci->name.c_str() : "?");
    }
    return p;
}

/* ------------------------------------------------------ native functions */

/* reserved slot 0: C function pointer; slot 1: magic<<13 | length<<5 | cproto */

static bool dispatch(SMContext *cx, unsigned argc, JS::Value *vp) {
    JSContext *ctx = g_ctx;
    JS::CallArgs args = JS::CallArgsFromVp(argc, vp);
    JSObject *callee = &args.callee();
    void *fp = js::GetFunctionNativeReserved(callee, 0).toPrivate();
    int info = js::GetFunctionNativeReserved(callee, 1).toInt32();
    int cproto = info & 31, length = (info >> 5) & 255, magic = (int16_t)(info >> 13);

    JS::RootedValue thisv(cx, args.isConstructing() ? JS::ObjectValue(args.newTarget().toObject())
                                                    : args.thisv());
    JSValue jthis = from_sm(ctx, thisv);
    int n = (int)argc > length ? (int)argc : length;
    std::vector<JSValue> argv(n ? n : 1, JS_UNDEFINED);
    for (unsigned i = 0; i < argc; i++) {
        JS::RootedValue a(cx, args[i]);
        argv[i] = from_sm(ctx, a);
    }

    JSCFunctionType f; f.generic = (JSCFunction *)fp;
    JSValue r = JS_UNDEFINED;
    switch (cproto) {
    case JS_CFUNC_generic:           r = f.generic(ctx, jthis, argc, argv.data()); break;
    case JS_CFUNC_generic_magic:     r = f.generic_magic(ctx, jthis, argc, argv.data(), magic); break;
    case JS_CFUNC_constructor:
    case JS_CFUNC_constructor_or_func:
        if (!args.isConstructing() && cproto == JS_CFUNC_constructor) {
            r = JS_ThrowTypeError(ctx, "must be called with new");
            break;
        }
        r = f.generic(ctx, jthis, argc, argv.data()); break;
    case JS_CFUNC_getter:            r = f.getter(ctx, jthis); break;
    case JS_CFUNC_setter:            r = f.setter(ctx, jthis, argv[0]); break;
    case JS_CFUNC_getter_magic:      r = f.getter_magic(ctx, jthis, magic); break;
    case JS_CFUNC_setter_magic:      r = f.setter_magic(ctx, jthis, argv[0], magic); break;
    default:                         r = JS_ThrowTypeError(ctx, "unsupported cproto %d", cproto);
    }

    JS_FreeValue(ctx, jthis);
    for (int i = 0; i < n; i++) JS_FreeValue(ctx, argv[i]);
    if (JS_IsException(r)) return false;
    args.rval().set(to_sm(r));
    JS_FreeValue(ctx, r);
    return true;
}

static JSFunction *make_func(JSContext *ctx, void *fp, const char *name, int length,
                             int cproto, int magic) {
    unsigned flags = (cproto == JS_CFUNC_constructor || cproto == JS_CFUNC_constructor_or_func ||
                      cproto == JS_CFUNC_constructor_magic || cproto == JS_CFUNC_constructor_or_func_magic)
                         ? JSFUN_CONSTRUCTOR : 0;
    JSFunction *fn = js::NewFunctionWithReserved(ctx->cx, dispatch, length, flags, name);
    if (!fn) return nullptr;
    JSObject *fo = JS_GetFunctionObject(fn);
    js::SetFunctionNativeReserved(fo, 0, JS::PrivateValue(fp));
    js::SetFunctionNativeReserved(fo, 1, JS::Int32Value(((magic & 0xffff) << 13) | (length << 5) | cproto));
    return fn;
}

extern "C" JSValue JS_NewCFunction2(JSContext *ctx, JSCFunction *func, const char *name,
                                    int length, JSCFunctionEnum cproto, int magic) {
    JSFunction *fn = make_func(ctx, (void *)func, name, length, cproto, magic);
    if (!fn) return JS_EXCEPTION;
    JS::RootedValue v(ctx->cx, JS::ObjectValue(*JS_GetFunctionObject(fn)));
    return from_sm(ctx, v);
}

static unsigned sm_attrs(int f) {
    unsigned a = 0;
    if (f & JS_PROP_ENUMERABLE)   a |= JSPROP_ENUMERATE;
    if (!(f & JS_PROP_WRITABLE))  a |= JSPROP_READONLY;
    if (!(f & JS_PROP_CONFIGURABLE)) a |= JSPROP_PERMANENT;
    return a;
}

extern "C" int JS_SetPropertyFunctionList(JSContext *ctx, JSValueConst objv,
                                          const JSCFunctionListEntry *tab, int len) {
    SMContext *cx = ctx->cx;
    JS::RootedValue ov(cx, to_sm(objv));
    if (!ov.isObject()) return -1;
    JS::RootedObject obj(cx, &ov.toObject());
    for (int i = 0; i < len; i++) {
        const JSCFunctionListEntry *e = &tab[i];
        unsigned attrs = sm_attrs(e->prop_flags);
        switch (e->def_type) {
        case JS_DEF_CFUNC: {
            JSFunction *fn = make_func(ctx, (void *)e->u.func.cfunc.generic, e->name,
                                       e->u.func.length, e->u.func.cproto, e->magic);
            if (!fn) return -1;
            JS::RootedObject fo(cx, JS_GetFunctionObject(fn));
            if (!JS_DefineProperty(cx, obj, e->name, fo, attrs)) return -1;
            break;
        }
        case JS_DEF_CGETSET:
        case JS_DEF_CGETSET_MAGIC: {
            bool mg = e->def_type == JS_DEF_CGETSET_MAGIC;
            JS::RootedObject g(cx), s(cx);
            if (e->u.getset.get.generic) {
                JSFunction *fn = make_func(ctx, (void *)e->u.getset.get.generic, e->name, 0,
                                           mg ? JS_CFUNC_getter_magic : JS_CFUNC_getter, e->magic);
                if (!fn) return -1;
                g = JS_GetFunctionObject(fn);
            }
            if (e->u.getset.set.generic) {
                JSFunction *fn = make_func(ctx, (void *)e->u.getset.set.generic, e->name, 1,
                                           mg ? JS_CFUNC_setter_magic : JS_CFUNC_setter, e->magic);
                if (!fn) return -1;
                s = JS_GetFunctionObject(fn);
            }
            attrs &= ~JSPROP_READONLY;
            if (!JS_DefineProperty(cx, obj, e->name, g, s, attrs)) return -1;
            break;
        }
        case JS_DEF_PROP_INT32:
            if (!JS_DefineProperty(cx, obj, e->name, (int32_t)e->u.i32, attrs)) return -1;
            break;
        default:
            JS_ThrowInternalError(ctx, "function list entry type %d not in the PoC", e->def_type);
            return -1;
        }
    }
    return 0;
}

extern "C" int JS_SetConstructor(JSContext *ctx, JSValueConst func, JSValueConst proto) {
    SMContext *cx = ctx->cx;
    JS::RootedValue fv(cx, to_sm(func)), pv(cx, to_sm(proto));
    if (!fv.isObject() || !pv.isObject()) return -1;
    JS::RootedObject f(cx, &fv.toObject()), p(cx, &pv.toObject());
    if (!JS_DefineProperty(cx, f, "prototype", p, JSPROP_PERMANENT | JSPROP_READONLY)) return -1;
    if (!JS_DefineProperty(cx, p, "constructor", f, 0)) return -1;
    return 0;
}

/* ------------------------------------------------- objects, properties */

extern "C" JSValue JS_NewObject(JSContext *ctx) {
    JS::RootedObject o(ctx->cx, JS_NewPlainObject(ctx->cx));
    if (!o) return JS_EXCEPTION;
    JS::RootedValue v(ctx->cx, JS::ObjectValue(*o));
    return from_sm(ctx, v);
}

extern "C" JSValue JS_GetGlobalObject(JSContext *ctx) {
    JS::RootedValue v(ctx->cx, JS::ObjectValue(**ctx->global));
    return from_sm(ctx, v);
}

extern "C" JSValue JS_GetPropertyStr(JSContext *ctx, JSValueConst obj, const char *prop) {
    SMContext *cx = ctx->cx;
    JS::RootedValue ov(cx, to_sm(obj));
    if (!ov.isObject()) return JS_ThrowTypeError(ctx, "not an object");
    JS::RootedObject o(cx, &ov.toObject());
    JS::RootedValue r(cx);
    if (!JS_GetProperty(cx, o, prop, &r)) return JS_EXCEPTION;
    return from_sm(ctx, r);
}

extern "C" int JS_SetPropertyStr(JSContext *ctx, JSValueConst obj, const char *prop, JSValue val) {
    SMContext *cx = ctx->cx;
    JS::RootedValue ov(cx, to_sm(obj)), v(cx, to_sm(val));
    JS_FreeValue(ctx, val);
    if (!ov.isObject()) return -1;
    JS::RootedObject o(cx, &ov.toObject());
    return JS_SetProperty(cx, o, prop, v) ? 1 : -1;
}

extern "C" int JS_ToInt32(JSContext *ctx, int32_t *pres, JSValueConst val) {
    if (JS_VALUE_GET_TAG(val) == JS_TAG_INT) { *pres = JS_VALUE_GET_INT(val); return 0; }
    JS::RootedValue v(ctx->cx, to_sm(val));
    return JS::ToInt32(ctx->cx, v, pres) ? 0 : -1;
}

extern "C" const char *JS_ToCStringLen2(JSContext *ctx, size_t *plen, JSValueConst val, JS_BOOL) {
    SMContext *cx = ctx->cx;
    JS::RootedValue v(cx, to_sm(val));
    JS::RootedString s(cx, JS::ToString(cx, v));
    if (!s) return nullptr;
    JS::UniqueChars u = JS_EncodeStringToUTF8(cx, s);
    if (!u) return nullptr;
    if (plen) *plen = strlen(u.get());
    return strdup(u.get());
}

extern "C" void JS_FreeCString(JSContext *, const char *p) { free((void *)p); }

extern "C" JSValue JS_Eval(JSContext *ctx, const char *input, size_t len,
                           const char *filename, int flags) {
    SMContext *cx = ctx->cx;
    JS::CompileOptions opts(cx);
    opts.setFileAndLine(filename, 1);
    JS::SourceText<mozilla::Utf8Unit> src;
    JS::RootedValue r(cx);
    if (!src.init(cx, input, len, JS::SourceOwnership::Borrowed) ||
        !JS::Evaluate(cx, opts, src, &r))
        return JS_EXCEPTION;
    return from_sm(ctx, r);
}

/* --------------------------------------------------------------- modules */

extern "C" JSModuleDef *JS_NewCModule(JSContext *ctx, const char *name, JSModuleInitFunc *init) {
    JSModuleDef *m = new JSModuleDef;
    m->name = name;
    m->init = init;
    ctx->modules.push_back(m);
    return m;
}

extern "C" int JS_AddModuleExport(JSContext *ctx, JSModuleDef *m, const char *name) {
    m->exports.emplace_back(name, nullptr);
    return 0;
}

extern "C" int JS_SetModuleExport(JSContext *ctx, JSModuleDef *m, const char *name, JSValue val) {
    for (auto &e : m->exports) {
        if (e.first != name) continue;
        delete e.second;
        e.second = new JS::PersistentRooted<JS::Value>(ctx->cx, to_sm(val));
        JS_FreeValue(ctx, val);
        return 0;
    }
    JS_FreeValue(ctx, val);
    return -1;
}

extern "C" int QJS_PoC_ExposeModule(JSContext *ctx, JSModuleDef *m, const char *global_name) {
    if (m->init(ctx, m) < 0) return -1;
    SMContext *cx = ctx->cx;
    JS::RootedObject ns(cx, JS_NewPlainObject(cx));
    JS::RootedObject g(cx, *ctx->global);
    for (auto &e : m->exports) {
        if (!e.second) continue;
        JS::RootedValue v(cx, e.second->get());
        if (!JS_DefineProperty(cx, ns, e.first.c_str(), v, JSPROP_ENUMERATE)) return -1;
    }
    JS::RootedValue nv(cx, JS::ObjectValue(*ns));
    return JS_DefineProperty(cx, g, global_name, nv, 0) ? 0 : -1;
}
