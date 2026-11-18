/* QuickJS C API on Node-API (N-API): the unmodified quickjs.h, so a QuickJS C
 * module (examples/point.c) becomes a .node addon that Bun (JavaScriptCore)
 * and Deno (V8) load.  See quickjs_to_napi_wrapper_tutorial.md.
 *
 * JSValue stays QuickJS's 16-byte struct.  Scalars are unboxed.  Objects,
 * functions and strings point to a refcounted Box (refcount at ptr-4, where
 * the header's inline JS_DupValue/JS_FreeValue expect it).
 *
 * A napi_value is valid only inside one native call, so an object Box starts
 * "scoped" (it holds the napi_value) and is promoted to a napi_ref at the end
 * of the call if anyone still holds it ("lazy promotion", no ref per argument).
 */
#include <node_api.h>
#include <cmath>
#include <cstdarg>
#include <cstdio>
#include <cstdlib>
#include <cstring>
#include <string>
#include <vector>
#include "quickjs.h"

#ifndef QJS_MODULE_NAME
#define QJS_MODULE_NAME "module"
#endif

/* ------------------------------------------------------------------ types */

enum { SCOPED, PERSIST, STRING, FINAL };

struct Body {
    int kind;
    napi_value cur;          /* SCOPED: valid until the native call returns */
    napi_ref ref;            /* PERSIST */
    std::string str;         /* STRING (utf-8) */
    size_t idx;              /* SCOPED: slot in g_scoped */
    JSClassID fin_id;        /* FINAL: what the class finalizer may look at */
    void *fin_opaque;
};
struct Box { int32_t pad; int32_t rc; Body b; };     /* b at offset 8 */

struct Wrap { JSClassID id; void *opaque; };         /* napi_wrap payload */
struct ClassInfo { std::string name; JSClassFinalizer *fin; napi_ref proto; };
struct FnRec { void *fp; int cproto; int length; int magic; };

struct JSRuntime { void *opaque; };
struct JSContext { JSRuntime *rt; };
struct JSModuleDef {
    std::string name;
    JSModuleInitFunc *init;
    std::vector<std::pair<std::string, JSValue>> exports;
};

static napi_env g_env;
static JSRuntime g_rt;
static JSContext g_ctx = { &g_rt };
static std::vector<ClassInfo> g_classes(1);
static std::vector<Box *> g_scoped;
static JSClassID g_next_class_id = 1;
static napi_value g_ctor_this;     /* `this` of the constructor call in progress, until a class object claims it */

static Box *box_of(void *p) { return (Box *)((char *)p - 8); }

/* ------------------------------------------------------------ conversions */

static JSValue box_new(int tag, int kind, napi_value cur) {
    Box *b = new Box;
    b->pad = 0;
    b->rc = 1;
    b->b.kind = kind;
    b->b.cur = cur;
    b->b.ref = nullptr;
    b->b.idx = 0;
    b->b.fin_id = 0;
    b->b.fin_opaque = nullptr;
    if (kind == SCOPED) {
        b->b.idx = g_scoped.size();
        g_scoped.push_back(b);
    }
    return JS_MKPTR(tag, &b->b);
}

static JSValue from_napi(napi_env env, napi_value v) {
    napi_valuetype t;
    napi_typeof(env, v, &t);
    switch (t) {
    case napi_undefined: return JS_UNDEFINED;
    case napi_null:      return JS_NULL;
    case napi_boolean: { bool b; napi_get_value_bool(env, v, &b); return JS_NewBool(&g_ctx, b); }
    case napi_number: {
        double d; napi_get_value_double(env, v, &d);
        if (d >= INT32_MIN && d <= INT32_MAX && d == (double)(int32_t)d && !(d == 0 && std::signbit(d)))
            return JS_NewInt32(&g_ctx, (int32_t)d);
        return JS_NewFloat64(&g_ctx, d);
    }
    case napi_string: {
        size_t n; napi_get_value_string_utf8(env, v, nullptr, 0, &n);
        JSValue s = box_new(JS_TAG_STRING, STRING, nullptr);
        box_of(JS_VALUE_GET_PTR(s))->b.str.resize(n + 1);
        napi_get_value_string_utf8(env, v, &box_of(JS_VALUE_GET_PTR(s))->b.str[0], n + 1, &n);
        box_of(JS_VALUE_GET_PTR(s))->b.str.resize(n);
        return s;
    }
    case napi_object:
    case napi_function:
    case napi_external:  return box_new(JS_TAG_OBJECT, SCOPED, v);
    default:             return JS_UNDEFINED;     /* symbol, bigint: not here */
    }
}

static napi_value to_napi(napi_env env, JSValueConst v) {
    napi_value r = nullptr;
    switch (JS_VALUE_GET_TAG(v)) {
    case JS_TAG_INT:     napi_create_int32(env, JS_VALUE_GET_INT(v), &r); break;
    case JS_TAG_FLOAT64: napi_create_double(env, JS_VALUE_GET_FLOAT64(v), &r); break;
    case JS_TAG_BOOL:    napi_get_boolean(env, JS_VALUE_GET_BOOL(v), &r); break;
    case JS_TAG_NULL:    napi_get_null(env, &r); break;
    case JS_TAG_STRING: {
        Box *b = box_of(JS_VALUE_GET_PTR(v));
        napi_create_string_utf8(env, b->b.str.data(), b->b.str.size(), &r);
        break;
    }
    case JS_TAG_OBJECT: {
        Box *b = box_of(JS_VALUE_GET_PTR(v));
        if (b->b.kind == PERSIST) napi_get_reference_value(env, b->b.ref, &r);
        else r = b->b.cur;
        break;
    }
    default:             napi_get_undefined(env, &r);
    }
    return r;
}

/* last JS_FreeValue: the header's inline code calls this when rc reaches 0 */
extern "C" void __JS_FreeValue(JSContext *, JSValue v) {
    Box *b = box_of(JS_VALUE_GET_PTR(v));
    if (b->b.kind == SCOPED) g_scoped[b->b.idx] = nullptr;
    else if (b->b.kind == PERSIST) napi_delete_reference(g_env, b->b.ref);
    delete b;
}
extern "C" void __JS_FreeValueRT(JSRuntime *, JSValue v) { __JS_FreeValue(&g_ctx, v); }

/* end of a native call: boxes still alive were retained by the C code (stored
   as class prototype, module export, ...), so turn their napi_value into a ref */
static void scope_end(napi_env env, size_t mark) {
    for (size_t i = mark; i < g_scoped.size(); i++) {
        Box *b = g_scoped[i];
        if (!b) continue;
        napi_create_reference(env, b->b.cur, 1, &b->b.ref);
        b->b.kind = PERSIST;
        b->b.cur = nullptr;
    }
    g_scoped.resize(mark);
}

/* ---------------------------------------------------------------- helpers */

static napi_value js_global_fn(napi_env env, const char *obj, const char *fn, napi_value *recv) {
    napi_value g, o, f;
    napi_get_global(env, &g);
    napi_get_named_property(env, g, obj, &o);
    napi_get_named_property(env, o, fn, &f);
    *recv = o;
    return f;
}

/* Object.defineProperty(obj, name, {value|get|set, writable, enumerable, configurable}) */
static void define_prop(napi_env env, napi_value obj, const char *name, napi_value value,
                        napi_value get, napi_value set, int qjs_flags) {
    napi_value d, t, f, recv, args[3];
    napi_create_object(env, &d);
    auto flag = [&](const char *k, bool on) { napi_get_boolean(env, on, &t); napi_set_named_property(env, d, k, t); };
    flag("enumerable", qjs_flags & JS_PROP_ENUMERABLE);
    flag("configurable", qjs_flags & JS_PROP_CONFIGURABLE);
    if (get || set) {
        if (get) napi_set_named_property(env, d, "get", get);
        if (set) napi_set_named_property(env, d, "set", set);
    } else {
        napi_set_named_property(env, d, "value", value);
        flag("writable", qjs_flags & JS_PROP_WRITABLE);
    }
    napi_create_string_utf8(env, name, NAPI_AUTO_LENGTH, &args[1]);
    args[0] = obj;
    args[2] = d;
    f = js_global_fn(env, "Object", "defineProperty", &recv);
    napi_call_function(env, recv, f, 3, args, &t);
}

/* ------------------------------------------------------ runtime / context */

extern "C" JSRuntime *JS_GetRuntime(JSContext *) { return &g_rt; }
extern "C" void *JS_GetRuntimeOpaque(JSRuntime *rt) { return rt->opaque; }
extern "C" void JS_SetRuntimeOpaque(JSRuntime *rt, void *o) { rt->opaque = o; }
extern "C" void *js_mallocz(JSContext *, size_t n) { return calloc(1, n ? n : 1); }
extern "C" void js_free(JSContext *, void *p) { free(p); }
extern "C" void js_free_rt(JSRuntime *, void *p) { free(p); }

/* ------------------------------------------------------------- exceptions */

static JSValue throw_with(JSContext *, int kind, const char *fmt, va_list ap) {
    char buf[256];
    vsnprintf(buf, sizeof buf, fmt, ap);
    if (kind == 0) napi_throw_type_error(g_env, nullptr, buf);
    else if (kind == 1) napi_throw_range_error(g_env, nullptr, buf);
    else napi_throw_error(g_env, nullptr, buf);
    return JS_EXCEPTION;
}
extern "C" JSValue JS_ThrowTypeError(JSContext *c, const char *fmt, ...) {
    va_list ap; va_start(ap, fmt); JSValue r = throw_with(c, 0, fmt, ap); va_end(ap); return r;
}
extern "C" JSValue JS_ThrowRangeError(JSContext *c, const char *fmt, ...) {
    va_list ap; va_start(ap, fmt); JSValue r = throw_with(c, 1, fmt, ap); va_end(ap); return r;
}
extern "C" JSValue JS_ThrowInternalError(JSContext *c, const char *fmt, ...) {
    va_list ap; va_start(ap, fmt); JSValue r = throw_with(c, 2, fmt, ap); va_end(ap); return r;
}
extern "C" JSValue JS_GetException(JSContext *) {
    napi_value e;
    if (napi_get_and_clear_last_exception(g_env, &e) != napi_ok) return JS_NULL;
    return from_napi(g_env, e);
}

/* ---------------------------------------------------------------- classes */

extern "C" JSClassID JS_NewClassID(JSClassID *pid) {
    if (!*pid) *pid = g_next_class_id++;
    return *pid;
}

extern "C" int JS_NewClass(JSRuntime *, JSClassID id, const JSClassDef *def) {
    if (g_classes.size() <= id) g_classes.resize(id + 1);
    g_classes[id] = ClassInfo{def->class_name, def->finalizer, nullptr};
    return 0;
}

extern "C" void JS_SetClassProto(JSContext *, JSClassID id, JSValue obj) {
    napi_create_reference(g_env, to_napi(g_env, obj), 1, &g_classes[id].proto);
    JS_FreeValue(&g_ctx, obj);
}

/* runs when the GC collects the object; no napi calls are allowed in here, so
   the class finalizer gets a FINAL box that only knows its opaque pointer */
static void wrap_finalize(napi_env, void *data, void *) {
    Wrap *w = (Wrap *)data;
    ClassInfo &ci = g_classes[w->id];
    if (ci.fin) {
        Box b;
        b.pad = 0; b.rc = 1;
        b.b.kind = FINAL; b.b.cur = nullptr; b.b.ref = nullptr; b.b.idx = 0;
        b.b.fin_id = w->id; b.b.fin_opaque = w->opaque;
        ci.fin(&g_rt, JS_MKPTR(JS_TAG_OBJECT, &b.b));
    }
    delete w;
}

extern "C" JSValue JS_NewObjectProtoClass(JSContext *, JSValueConst proto, JSClassID id) {
    napi_env env = g_env;
    napi_value recv, res, arg = to_napi(env, proto);
    /* Bun and Deno ignore the object a constructor returns and keep the `this` they made
       (its prototype is new_target.prototype), so a class object built with that same
       prototype inside a constructor call has to BE that `this` */
    if (g_ctor_this) {
        napi_value pf = js_global_fn(env, "Object", "getPrototypeOf", &recv), pr;
        bool same = false;
        if (napi_call_function(env, recv, pf, 1, &g_ctor_this, &pr) == napi_ok)
            napi_strict_equals(env, pr, arg, &same);
        if (same) {
            res = g_ctor_this;
            g_ctor_this = nullptr;
            napi_wrap(env, res, new Wrap{id, nullptr}, wrap_finalize, nullptr, nullptr);
            return from_napi(env, res);
        }
    }
    napi_value f = js_global_fn(env, "Object", "create", &recv);
    if (napi_call_function(env, recv, f, 1, &arg, &res) != napi_ok) return JS_EXCEPTION;
    Wrap *w = new Wrap{id, nullptr};
    napi_wrap(env, res, w, wrap_finalize, nullptr, nullptr);
    return from_napi(env, res);
}

static Wrap *unwrap(JSValueConst obj) {
    Wrap *w = nullptr;
    if (JS_VALUE_GET_TAG(obj) != JS_TAG_OBJECT) return nullptr;
    if (napi_unwrap(g_env, to_napi(g_env, obj), (void **)&w) != napi_ok) return nullptr;
    return w;
}

extern "C" void JS_SetOpaque(JSValue obj, void *opaque) {
    if (Wrap *w = unwrap(obj)) w->opaque = opaque;
}

extern "C" void *JS_GetOpaque(JSValueConst obj, JSClassID id) {
    if (JS_VALUE_GET_TAG(obj) == JS_TAG_OBJECT) {
        Box *b = box_of(JS_VALUE_GET_PTR(obj));
        if (b->b.kind == FINAL) return b->b.fin_id == id ? b->b.fin_opaque : nullptr;
    }
    Wrap *w = unwrap(obj);
    return w && w->id == id ? w->opaque : nullptr;
}

extern "C" void *JS_GetOpaque2(JSContext *ctx, JSValueConst obj, JSClassID id) {
    void *p = JS_GetOpaque(obj, id);
    if (!p) JS_ThrowTypeError(ctx, "not a %s object", id < g_classes.size() ? g_classes[id].name.c_str() : "?");
    return p;
}

/* -------------------------------------------------------- native functions */

static napi_value dispatch(napi_env env, napi_callback_info info) {
    g_env = env;
    enum { MAXARGS = 32 };
    size_t argc = MAXARGS;
    napi_value argv[MAXARGS], thisv, nt;
    void *data;
    napi_get_cb_info(env, info, &argc, argv, &thisv, &data);
    napi_get_new_target(env, info, &nt);
    FnRec *r = (FnRec *)data;
    /* not constructing: Node/Bun give NULL, Deno gives a handle to undefined */
    bool constructing = false;
    if (nt) { napi_valuetype t; napi_typeof(env, nt, &t); constructing = t != napi_undefined; }

    size_t mark = g_scoped.size();
    napi_value saved_ctor_this = g_ctor_this;
    g_ctor_this = constructing ? thisv : nullptr;
    JSValue jthis = from_napi(env, constructing ? nt : thisv);   /* constructor: this = new_target */
    int n = (int)argc > r->length ? (int)argc : r->length;
    if (n > MAXARGS) n = MAXARGS;
    JSValue jargv[MAXARGS];
    for (int i = 0; i < n; i++) jargv[i] = (size_t)i < argc ? from_napi(env, argv[i]) : JS_UNDEFINED;

    JSCFunctionType f; f.generic = (JSCFunction *)r->fp;
    JSValue res;
    switch (r->cproto) {
    case JS_CFUNC_generic:       res = f.generic(&g_ctx, jthis, argc, jargv); break;
    case JS_CFUNC_generic_magic: res = f.generic_magic(&g_ctx, jthis, argc, jargv, r->magic); break;
    case JS_CFUNC_constructor:
    case JS_CFUNC_constructor_or_func:
        if (!constructing && r->cproto == JS_CFUNC_constructor) { res = JS_ThrowTypeError(&g_ctx, "must be called with new"); break; }
        res = f.generic(&g_ctx, jthis, argc, jargv); break;
    case JS_CFUNC_getter:        res = f.getter(&g_ctx, jthis); break;
    case JS_CFUNC_setter:        res = f.setter(&g_ctx, jthis, jargv[0]); break;
    case JS_CFUNC_getter_magic:  res = f.getter_magic(&g_ctx, jthis, r->magic); break;
    case JS_CFUNC_setter_magic:  res = f.setter_magic(&g_ctx, jthis, jargv[0], r->magic); break;
    default:                     res = JS_ThrowTypeError(&g_ctx, "unsupported cproto %d", r->cproto);
    }

    napi_value out = nullptr;
    if (JS_IsException(res)) {
        bool pending; napi_is_exception_pending(env, &pending);
        if (!pending) napi_throw_error(env, nullptr, "native function failed");
    } else {
        out = to_napi(env, res);
    }
    JS_FreeValue(&g_ctx, jthis);
    for (int i = 0; i < n; i++) JS_FreeValue(&g_ctx, jargv[i]);
    JS_FreeValue(&g_ctx, res);
    g_ctor_this = saved_ctor_this;
    scope_end(env, mark);
    return out;
}

static napi_value make_fn(napi_env env, void *fp, const char *name, int length, int cproto, int magic) {
    FnRec *r = new FnRec{fp, cproto, length, magic};     /* lives as long as the module */
    napi_value fn;
    napi_create_function(env, name, NAPI_AUTO_LENGTH, dispatch, r, &fn);
    return fn;
}

extern "C" JSValue JS_NewCFunction2(JSContext *, JSCFunction *func, const char *name, int length,
                                    JSCFunctionEnum cproto, int magic) {
    return from_napi(g_env, make_fn(g_env, (void *)func, name, length, cproto, magic));
}

extern "C" int JS_SetPropertyFunctionList(JSContext *, JSValueConst objv,
                                          const JSCFunctionListEntry *tab, int len) {
    napi_env env = g_env;
    napi_value obj = to_napi(env, objv), v;
    for (int i = 0; i < len; i++) {
        const JSCFunctionListEntry *e = &tab[i];
        switch (e->def_type) {
        case JS_DEF_CFUNC:
            v = make_fn(env, (void *)e->u.func.cfunc.generic, e->name, e->u.func.length, e->u.func.cproto, e->magic);
            define_prop(env, obj, e->name, v, nullptr, nullptr, e->prop_flags);
            break;
        case JS_DEF_CGETSET:
        case JS_DEF_CGETSET_MAGIC: {
            bool mg = e->def_type == JS_DEF_CGETSET_MAGIC;
            napi_value g = nullptr, s = nullptr;
            if (e->u.getset.get.generic)
                g = make_fn(env, (void *)e->u.getset.get.generic, e->name, 0, mg ? JS_CFUNC_getter_magic : JS_CFUNC_getter, e->magic);
            if (e->u.getset.set.generic)
                s = make_fn(env, (void *)e->u.getset.set.generic, e->name, 1, mg ? JS_CFUNC_setter_magic : JS_CFUNC_setter, e->magic);
            define_prop(env, obj, e->name, nullptr, g, s, e->prop_flags);
            break;
        }
        case JS_DEF_PROP_INT32:
            napi_create_int32(env, e->u.i32, &v);
            define_prop(env, obj, e->name, v, nullptr, nullptr, e->prop_flags);
            break;
        default:
            JS_ThrowInternalError(&g_ctx, "function list entry type %d not implemented", e->def_type);
            return -1;
        }
    }
    return 0;
}

extern "C" int JS_SetConstructor(JSContext *, JSValueConst func, JSValueConst proto) {
    napi_env env = g_env;
    napi_value f = to_napi(env, func), p = to_napi(env, proto);
    napi_set_named_property(env, f, "prototype", p);
    define_prop(env, p, "constructor", f, nullptr, nullptr, JS_PROP_WRITABLE | JS_PROP_CONFIGURABLE);
    return 0;
}

/* ------------------------------------------------------ values, properties */

extern "C" JSValue JS_NewObject(JSContext *) {
    napi_value o; napi_create_object(g_env, &o);
    return from_napi(g_env, o);
}

extern "C" JSValue JS_GetPropertyStr(JSContext *, JSValueConst obj, const char *name) {
    napi_value r;
    if (napi_get_named_property(g_env, to_napi(g_env, obj), name, &r) != napi_ok) return JS_EXCEPTION;
    return from_napi(g_env, r);
}

extern "C" int JS_SetPropertyStr(JSContext *, JSValueConst obj, const char *name, JSValue val) {
    napi_status s = napi_set_named_property(g_env, to_napi(g_env, obj), name, to_napi(g_env, val));
    JS_FreeValue(&g_ctx, val);
    return s == napi_ok ? 1 : -1;
}

static double to_double(JSValueConst v, bool *ok) {
    *ok = true;
    switch (JS_VALUE_GET_TAG(v)) {
    case JS_TAG_INT:     return JS_VALUE_GET_INT(v);
    case JS_TAG_BOOL:    return JS_VALUE_GET_BOOL(v);
    case JS_TAG_FLOAT64: return JS_VALUE_GET_FLOAT64(v);
    case JS_TAG_NULL:    return 0;
    default: {
        napi_value n; double d;
        if (napi_coerce_to_number(g_env, to_napi(g_env, v), &n) != napi_ok ||
            napi_get_value_double(g_env, n, &d) != napi_ok) { *ok = false; return 0; }
        return d;
    }
    }
}

extern "C" int JS_ToFloat64(JSContext *, double *pres, JSValueConst v) {
    bool ok; *pres = to_double(v, &ok);
    return ok ? 0 : -1;
}

extern "C" int JS_ToInt32(JSContext *, int32_t *pres, JSValueConst v) {
    if (JS_VALUE_GET_TAG(v) == JS_TAG_INT) { *pres = JS_VALUE_GET_INT(v); return 0; }
    bool ok; double d = to_double(v, &ok);
    if (!ok) return -1;
    if (!std::isfinite(d)) { *pres = 0; return 0; }
    d = std::fmod(std::trunc(d), 4294967296.0);          /* ECMAScript ToInt32 */
    if (d < 0) d += 4294967296.0;
    *pres = (int32_t)(uint32_t)d;
    return 0;
}

extern "C" const char *JS_ToCStringLen2(JSContext *, size_t *plen, JSValueConst v, JS_BOOL) {
    napi_value s;
    if (napi_coerce_to_string(g_env, to_napi(g_env, v), &s) != napi_ok) return nullptr;
    size_t n;
    napi_get_value_string_utf8(g_env, s, nullptr, 0, &n);
    char *out = (char *)malloc(n + 1);
    napi_get_value_string_utf8(g_env, s, out, n + 1, &n);
    if (plen) *plen = n;
    return out;
}
extern "C" void JS_FreeCString(JSContext *, const char *p) { free((void *)p); }

/* ---------------------------------------------------------------- modules */

extern "C" JSModuleDef *JS_NewCModule(JSContext *, const char *name, JSModuleInitFunc *init) {
    JSModuleDef *m = new JSModuleDef;
    m->name = name;
    m->init = init;
    return m;
}
extern "C" int JS_AddModuleExport(JSContext *, JSModuleDef *m, const char *name) {
    m->exports.emplace_back(name, JS_UNDEFINED);
    return 0;
}
extern "C" int JS_SetModuleExport(JSContext *, JSModuleDef *m, const char *name, JSValue val) {
    for (auto &e : m->exports)
        if (e.first == name) { JS_FreeValue(&g_ctx, e.second); e.second = val; return 0; }
    JS_FreeValue(&g_ctx, val);
    return -1;
}

/* the module entry every QuickJS C module has */
extern "C" JSModuleDef *js_init_module(JSContext *ctx, const char *module_name);

/* the Node-API entry: Bun and Deno look this symbol up after dlopen() */
extern "C" napi_value napi_register_module_v1(napi_env env, napi_value exports) {
    g_env = env;
    size_t mark = g_scoped.size();
    JSModuleDef *m = js_init_module(&g_ctx, QJS_MODULE_NAME);
    if (!m || m->init(&g_ctx, m) < 0) {
        napi_throw_error(env, nullptr, "js_init_module failed");
        scope_end(env, mark);
        return nullptr;
    }
    for (auto &e : m->exports) {
        napi_set_named_property(env, exports, e.first.c_str(), to_napi(env, e.second));
        JS_FreeValue(&g_ctx, e.second);
    }
    delete m;
    scope_end(env, mark);
    return exports;
}
