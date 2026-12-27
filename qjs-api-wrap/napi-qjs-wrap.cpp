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
#include <dlfcn.h>
#include <malloc.h>
#include <string>
#include <unordered_map>
#include <vector>
#include "quickjs.h"

#ifndef QJS_MODULE_NAME
#define QJS_MODULE_NAME "module"
#endif

/* ------------------------------------------------------------------ types */

enum { SCOPED, PERSIST, STRING, FINAL, BIGINT };

struct Body {
    int kind;
    napi_value cur;          /* SCOPED: valid until the native call returns */
    napi_ref ref;            /* PERSIST */
    std::string str;         /* STRING (utf-8) */
    size_t idx;              /* SCOPED: slot in g_scoped */
    JSClassID fin_id;        /* FINAL: what the class finalizer may look at */
    void *fin_opaque;
    int64_t big;             /* BIGINT: 64-bit range only */
};
struct Box { int32_t pad; int32_t rc; Body b; };     /* b at offset 8 */

struct Wrap { JSClassID id; void *opaque; };         /* napi_wrap payload */
struct ClassInfo { std::string name; JSClassFinalizer *fin; JSValue proto; JSClassCall *call = nullptr; const JSClassExoticMethods *exotic = nullptr; };   /* proto: owned reference, like QuickJS class_proto[] */
struct FnRec { void *fp; int cproto; int length; int magic; std::vector<JSValue> data; bool wrapped = false; };   /* cproto 100: JS_NewCFunctionData; wrapped: called through the JS constructor wrapper, new_target is argv[0] */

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
static std::vector<ClassInfo> g_classes(1, ClassInfo{"", nullptr, JS_UNDEFINED});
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
    case napi_bigint: {
        int64_t i; bool lossless;
        napi_get_value_bigint_int64(env, v, &i, &lossless);
        JSValue b = box_new(JS_TAG_BIG_INT, BIGINT, nullptr);
        box_of(JS_VALUE_GET_PTR(b))->b.big = i;
        return b;
    }
    case napi_object:
    case napi_function:
    case napi_external:  return box_new(JS_TAG_OBJECT, SCOPED, v);
    case napi_symbol:    return box_new(JS_TAG_SYMBOL, SCOPED, v);      /* a symbol is held like an object: Symbol.iterator as a key */
    default:             return JS_UNDEFINED;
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
    case JS_TAG_BIG_INT:
        napi_create_bigint_int64(env, box_of(JS_VALUE_GET_PTR(v))->b.big, &r);
        break;
    case JS_TAG_SYMBOL:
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

/* Object.defineProperty(obj, key, {value|get|set, writable, enumerable, configurable}) */
static void define_prop_key(napi_env env, napi_value obj, napi_value key, napi_value value,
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
    args[0] = obj;
    args[1] = key;
    args[2] = d;
    f = js_global_fn(env, "Object", "defineProperty", &recv);
    napi_call_function(env, recv, f, 3, args, &t);
}

static void define_prop(napi_env env, napi_value obj, const char *name, napi_value value,
                        napi_value get, napi_value set, int qjs_flags) {
    napi_value key;
    napi_create_string_utf8(env, name, NAPI_AUTO_LENGTH, &key);
    define_prop_key(env, obj, key, value, get, set, qjs_flags);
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
    if (getenv("QJS_ADAPTER_DEBUG")) fprintf(stderr, "[adapter] throw: %s\n", buf);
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
    g_classes[id] = ClassInfo{def->class_name, def->finalizer, JS_UNDEFINED, def->call, def->exotic};
    return 0;
}

extern "C" void JS_SetClassProto(JSContext *, JSClassID id, JSValue obj) {
    if (g_classes.size() <= id) g_classes.resize(id + 1, ClassInfo{"", nullptr, JS_UNDEFINED});
    JS_FreeValue(&g_ctx, g_classes[id].proto);
    g_classes[id].proto = obj;            /* takes the reference; callers keep using their own handle */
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


/* a class with a `call` hook has callable instances (qjs-modules Predicate): the object is a JS function that hands
   (itself, this, new.target, args) to this native, which calls the class hook */
static napi_value class_call(napi_env env, napi_callback_info info) {
    g_env = env;
    size_t argc = 4;
    napi_value a[4], thisv;
    void *data;
    napi_get_cb_info(env, info, &argc, a, &thisv, &data);
    JSClassCall *call = g_classes[(size_t)data].call;
    uint32_t n = 0;
    napi_get_array_length(env, a[3], &n);
    if (n > 32) n = 32;
    size_t mark = g_scoped.size();
    JSValue argv[32];
    for (uint32_t i = 0; i < n; i++) {
        napi_value e;
        napi_get_element(env, a[3], i, &e);
        argv[i] = from_napi(env, e);
    }
    napi_valuetype t;
    napi_typeof(env, a[2], &t);
    bool constructing = t != napi_undefined;
    JSValue self = from_napi(env, a[0]), jthis = from_napi(env, constructing ? a[2] : a[1]);
    JSValue r = call(&g_ctx, self, jthis, (int)n, argv, constructing ? JS_CALL_FLAG_CONSTRUCTOR : 0);
    napi_value out;
    bool pending;
    napi_is_exception_pending(env, &pending);
    if (JS_IsException(r) || pending) out = nullptr;
    else out = to_napi(env, r);
    JS_FreeValue(&g_ctx, r);
    for (uint32_t i = 0; i < n; i++) JS_FreeValue(&g_ctx, argv[i]);
    JS_FreeValue(&g_ctx, self);
    JS_FreeValue(&g_ctx, jthis);
    scope_end(env, mark);
    return out;
}

/* -------------------------------------------------------- exotic classes */

static JSAtom atom_str(const char *p, size_t n);
static napi_value atom_key(napi_env env, JSAtom a);

/* Node-API has no property interceptors: an instance is a Proxy over the
   object, whose traps hand the lookup to the class hooks in the order of
   quickjs.c. `target` gets the object back for JS_PROP_NO_EXOTIC */
static const char g_exotic_js[] = R"js((function() {
const targets = new WeakMap();
const GOP = 1, NAMES = 2, DEL = 4, DEF = 8, HAS = 16, GET = 32, SET = 64;

function make(t, mask, hook, call) {
  let p;
  const own = k => Reflect.getOwnPropertyDescriptor(t, k);
  const virt = k => (mask & GOP ? hook(0, p, k) : undefined);
  const h = {
    getOwnPropertyDescriptor(t, k) {
      let d = own(k);
      if (d || !(d = virt(k))) return d;
      d.configurable = true;          /* a Proxy may not invent a fixed one */
      return d;
    },
    ownKeys(t) {
      const keys = Reflect.ownKeys(t);
      if (!(mask & NAMES)) return keys;
      const set = new Set(keys);
      for (const k of hook(1, p)) set.add(typeof k === 'symbol' ? k : String(k));
      return [...set];                /* own keys first, as in QuickJS */
    },
    has(t, k) {
      const d = own(k);
      if (mask & HAS) return hook(4, p, k) || (!!d && !d.configurable);
      return Reflect.has(t, k) || virt(k) !== undefined;
    },
    get(t, k, r) {
      if (!own(k)) {
        if (mask & GET) return hook(5, p, k, r);
        const d = virt(k);
        if (d) return 'value' in d ? d.value : d.get && Reflect.apply(d.get, r, []);
      }
      return Reflect.get(t, k, r);
    },
    set(t, k, v, r) {
      if (!own(k)) {
        if (mask & SET) return hook(6, p, k, v, r), true;   /* FALSE does not throw in QuickJS */
        const d = virt(k);
        if (d && !('value' in d)) return d.set ? (Reflect.apply(d.set, r, [v]), true) : false;
        if (d) {
          if (!d.writable) return false;
          return Reflect.defineProperty(r, k, r === p ? { value: v } : { value: v, writable: true, enumerable: true, configurable: true });
        }
      }
      return Reflect.set(t, k, v, r);
    },
    deleteProperty(t, k) {
      if (!own(k) && mask & DEL) return hook(2, p, k);
      return Reflect.deleteProperty(t, k);
    },
    defineProperty(t, k, d) {
      if (!own(k) && mask & DEF) return hook(3, p, k, d);
      return Reflect.defineProperty(t, k, d);
    }
  };
  if (call) {
    h.apply = (t, self, args) => call(p, self, undefined, args);
    h.construct = (t, args, nt) => call(p, undefined, nt, args);
  }
  p = new Proxy(t, h);
  targets.set(p, t);
  return p;
}
return [make, o => targets.get(o) || o];
})())js";

static napi_ref g_exotic_make, g_exotic_target;

/* the key a trap got, as an atom */
static JSAtom atom_of_key(napi_env env, napi_value k) {
    napi_valuetype t;
    napi_typeof(env, k, &t);
    if (t != napi_string) {
        JSValue v = from_napi(env, k);
        JSAtom a = JS_ValueToAtom(&g_ctx, v);
        JS_FreeValue(&g_ctx, v);
        return a;
    }
    size_t n;
    napi_get_value_string_utf8(env, k, nullptr, 0, &n);
    std::string s(n + 1, 0);
    napi_get_value_string_utf8(env, k, &s[0], n + 1, &n);
    return atom_str(s.data(), n);
}

/* what a get_own_property hook filled, as a descriptor object */
static napi_value desc_object(napi_env env, JSPropertyDescriptor &d) {
    napi_value o, b;
    napi_create_object(env, &o);
    auto flag = [&](const char *k, int bit) {
        napi_get_boolean(env, d.flags & bit, &b);
        napi_set_named_property(env, o, k, b);
    };
    flag("enumerable", JS_PROP_ENUMERABLE);
    flag("configurable", JS_PROP_CONFIGURABLE);
    if (d.flags & JS_PROP_GETSET) {
        napi_set_named_property(env, o, "get", to_napi(env, d.getter));
        napi_set_named_property(env, o, "set", to_napi(env, d.setter));
    } else {
        flag("writable", JS_PROP_WRITABLE);
        napi_set_named_property(env, o, "value", to_napi(env, d.value));
    }
    JS_FreeValue(&g_ctx, d.value);
    JS_FreeValue(&g_ctx, d.getter);
    JS_FreeValue(&g_ctx, d.setter);
    return o;
}

/* a field of the descriptor a defineProperty trap got, with its HAS_ flag */
static JSValue desc_field(napi_env env, napi_value d, const char *name, int has, int *flags) {
    bool present = false;
    napi_value v;
    napi_has_named_property(env, d, name, &present);
    if (!present) return JS_UNDEFINED;
    *flags |= has;
    napi_get_named_property(env, d, name, &v);
    return from_napi(env, v);
}

static int define_from_trap(napi_env env, const JSClassExoticMethods *em, JSValueConst self, JSAtom atom, napi_value d) {
    int flags = 0;
    auto bit = [&](const char *name, int has, int on) {
        JSValue v = desc_field(env, d, name, has, &flags);
        if (JS_ToBool(&g_ctx, v)) flags |= on;
        JS_FreeValue(&g_ctx, v);
    };
    bit("configurable", JS_PROP_HAS_CONFIGURABLE, JS_PROP_CONFIGURABLE);
    bit("enumerable", JS_PROP_HAS_ENUMERABLE, JS_PROP_ENUMERABLE);
    bit("writable", JS_PROP_HAS_WRITABLE, JS_PROP_WRITABLE);
    JSValue val = desc_field(env, d, "value", JS_PROP_HAS_VALUE, &flags),
            get = desc_field(env, d, "get", JS_PROP_HAS_GET, &flags),
            set = desc_field(env, d, "set", JS_PROP_HAS_SET, &flags);
    int r = em->define_own_property(&g_ctx, self, atom, val, get, set, flags);
    JS_FreeValue(&g_ctx, val);
    JS_FreeValue(&g_ctx, get);
    JS_FreeValue(&g_ctx, set);
    return r;
}

/* hook(op, proxy, key, a, b): one class hook for a trap. op is 0 gop, 1
   names, 2 delete, 3 define, 4 has, 5 get, 6 set */
static napi_value exotic_hook(napi_env env, napi_callback_info info) {
    g_env = env;
    size_t argc = 5;
    napi_value a[5], thisv, out = nullptr;
    void *data;
    napi_get_cb_info(env, info, &argc, a, &thisv, &data);
    const JSClassExoticMethods *em = g_classes[(size_t)data].exotic;
    int32_t op;
    napi_get_value_int32(env, a[0], &op);

    size_t mark = g_scoped.size();
    napi_value saved_ctor_this = g_ctor_this;
    g_ctor_this = nullptr;
    JSValue self = from_napi(env, a[1]);
    JSAtom atom = op == 1 ? 0 : atom_of_key(env, a[2]);
    int r = 0;
    bool boolean = false;

    switch (op) {
    case 0: {
        JSPropertyDescriptor d = { 0, JS_UNDEFINED, JS_UNDEFINED, JS_UNDEFINED };
        r = em->get_own_property(&g_ctx, &d, self, atom);
        if (r > 0) out = desc_object(env, d);
        break;
    }
    case 1: {
        JSPropertyEnum *tab = nullptr;
        uint32_t len = 0;
        r = em->get_own_property_names(&g_ctx, &tab, &len, self);
        if (r < 0) break;
        napi_create_array_with_length(env, len, &out);
        for (uint32_t i = 0; i < len; i++) napi_set_element(env, out, i, atom_key(env, tab[i].atom));
        JS_FreePropertyEnum(&g_ctx, tab, len);
        break;
    }
    case 2: r = em->delete_property(&g_ctx, self, atom); boolean = true; break;
    case 3: r = define_from_trap(env, em, self, atom, a[3]); boolean = true; break;
    case 4: r = em->has_property(&g_ctx, self, atom); boolean = true; break;
    case 5: {
        JSValue receiver = from_napi(env, a[3]), v = em->get_property(&g_ctx, self, atom, receiver);
        if (JS_IsException(v)) r = -1;
        else out = to_napi(env, v);
        JS_FreeValue(&g_ctx, v);
        JS_FreeValue(&g_ctx, receiver);
        break;
    }
    case 6: {
        JSValue v = from_napi(env, a[3]), receiver = from_napi(env, a[4]);
        r = em->set_property(&g_ctx, self, atom, v, receiver, 0);
        boolean = true;
        JS_FreeValue(&g_ctx, v);
        JS_FreeValue(&g_ctx, receiver);
        break;
    }
    }

    bool pending;
    napi_is_exception_pending(env, &pending);
    if (pending) out = nullptr;
    else if (r < 0) { napi_throw_error(env, nullptr, "exotic method failed"); out = nullptr; }
    else if (boolean) napi_get_boolean(env, r, &out);
    JS_FreeValue(&g_ctx, self);
    g_ctor_this = saved_ctor_this;
    scope_end(env, mark);
    return out;
}

/* wraps `obj` of class `id` in its Proxy; `call` is the class_call native of
   a callable class, else null. null on a pending exception */
static napi_value make_exotic(napi_env env, JSClassID id, napi_value obj, napi_value call) {
    napi_value f, undef, r;
    if (!g_exotic_make) {
        napi_value src, pair, target;
        napi_create_string_utf8(env, g_exotic_js, NAPI_AUTO_LENGTH, &src);
        if (napi_run_script(env, src, &pair) != napi_ok) return nullptr;
        napi_get_element(env, pair, 0, &f);
        napi_get_element(env, pair, 1, &target);
        napi_create_reference(env, f, 1, &g_exotic_make);
        napi_create_reference(env, target, 1, &g_exotic_target);
    }
    const JSClassExoticMethods *em = g_classes[id].exotic;
    int mask = !!em->get_own_property * 1 | !!em->get_own_property_names * 2 | !!em->delete_property * 4 |
               !!em->define_own_property * 8 | !!em->has_property * 16 | !!em->get_property * 32 | !!em->set_property * 64;
    napi_value args[4] = { obj, nullptr, nullptr, call };
    napi_create_int32(env, mask, &args[1]);
    napi_create_function(env, "hook", NAPI_AUTO_LENGTH, exotic_hook, (void *)(size_t)id, &args[2]);
    napi_get_reference_value(env, g_exotic_make, &f);
    napi_get_undefined(env, &undef);
    if (!args[3]) args[3] = undef;
    return napi_call_function(env, undef, f, 4, args, &r) == napi_ok ? r : nullptr;
}

/* the object behind an exotic Proxy, any other object unchanged */
static napi_value exotic_target(napi_env env, napi_value o) {
    napi_value f, undef, r;
    if (!g_exotic_target) return o;
    napi_get_reference_value(env, g_exotic_target, &f);
    napi_get_undefined(env, &undef);
    return napi_call_function(env, undef, f, 1, &o, &r) == napi_ok ? r : o;
}

/* `h_out` receives the class_call native, which the exotic traps need too */
static napi_value make_callable(napi_env env, JSClassID id, napi_value *h_out) {
    static napi_ref factory;
    napi_value g, Fn, args[2], f, h, r;
    if (!factory) {
        napi_get_global(env, &g);
        napi_get_named_property(env, g, "Function", &Fn);
        napi_create_string_utf8(env, "h", NAPI_AUTO_LENGTH, &args[0]);
        napi_create_string_utf8(env, "const f = function(...a) { return h(f, this, new.target, a); }; return f;", NAPI_AUTO_LENGTH, &args[1]);
        napi_new_instance(env, Fn, 2, args, &f);
        napi_create_reference(env, f, 1, &factory);
    }
    napi_get_reference_value(env, factory, &f);
    napi_create_function(env, "call", NAPI_AUTO_LENGTH, class_call, (void *)(size_t)id, &h);
    napi_get_undefined(env, &g);
    napi_call_function(env, g, f, 1, &h, &r);
    *h_out = h;
    return r;
}

extern "C" JSValue JS_NewObjectProtoClass(JSContext *, JSValueConst proto, JSClassID id) {
    napi_env env = g_env;
    napi_value recv, res, arg = to_napi(env, proto);
    if (id < g_classes.size() && g_classes[id].call) {
        napi_value call;
        res = make_callable(env, id, &call);
        napi_value sp = js_global_fn(env, "Object", "setPrototypeOf", &recv), sa[2] = { res, arg }, ignored;
        napi_call_function(env, recv, sp, 2, sa, &ignored);
        if (g_classes[id].exotic && !(res = make_exotic(env, id, res, call))) return JS_EXCEPTION;
        napi_wrap(env, res, new Wrap{id, nullptr}, wrap_finalize, nullptr, nullptr);
        return from_napi(env, res);
    }
    /* Bun and Deno ignore the object a constructor returns and keep the `this` they made
       (its prototype is new_target.prototype), so a class object built with that same
       prototype inside a constructor call has to BE that `this` */
    bool exotic = id < g_classes.size() && g_classes[id].exotic;
    if (g_ctor_this && !exotic) {      /* an exotic instance is a new Proxy */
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
    if (exotic && !(res = make_exotic(env, id, res, nullptr))) return JS_EXCEPTION;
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
    size_t argc = MAXARGS + 1;
    napi_value argv_all[MAXARGS + 1], thisv, nt = nullptr;
    void *data;
    napi_get_cb_info(env, info, &argc, argv_all, &thisv, &data);
    FnRec *r = (FnRec *)data;
    napi_value *argv = argv_all;
    if (r->wrapped) {                       /* constructor wrapper: argv[0] is new.target (undefined for a plain call) */
        if (argc) { nt = argv_all[0]; argv++; argc--; }
    } else {
        napi_get_new_target(env, info, &nt);
    }
    if (argc > MAXARGS) argc = MAXARGS;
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
    case JS_CFUNC_constructor_magic:
    case JS_CFUNC_constructor_or_func_magic:
        if (!constructing && r->cproto == JS_CFUNC_constructor_magic) { res = JS_ThrowTypeError(&g_ctx, "must be called with new"); break; }
        res = f.generic_magic(&g_ctx, jthis, argc, jargv, r->magic); break;
    case JS_CFUNC_f_f: {
        double a; JS_ToFloat64(&g_ctx, &a, jargv[0]);
        res = JS_NewFloat64(&g_ctx, f.f_f(a)); break;
    }
    case JS_CFUNC_f_f_f: {
        double a, b; JS_ToFloat64(&g_ctx, &a, jargv[0]); JS_ToFloat64(&g_ctx, &b, jargv[1]);
        res = JS_NewFloat64(&g_ctx, f.f_f_f(a, b)); break;
    }
    case 100: {
        typedef JSValue DataFn(JSContext *, JSValueConst, int, JSValueConst *, int, JSValue *);
        res = ((DataFn *)r->fp)(&g_ctx, jthis, argc, jargv, r->magic, r->data.data());
        break;
    }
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

/* A constructor is a plain JS function that calls the native one with new.target and returns its
   result: Bun (JavaScriptCore) ignores the object a native constructor returns, Deno (V8) does not,
   a JS function's return value is honored by both. */
static napi_value make_fn(napi_env env, void *fp, const char *name, int length, int cproto, int magic) {
    FnRec *r = new FnRec{fp, cproto, length, magic, {}};
    bool ctor = cproto == JS_CFUNC_constructor || cproto == JS_CFUNC_constructor_magic ||
                cproto == JS_CFUNC_constructor_or_func || cproto == JS_CFUNC_constructor_or_func_magic;
    r->wrapped = ctor;
    napi_value fn;                                        /* lives as long as the module */
    napi_create_function(env, name, NAPI_AUTO_LENGTH, dispatch, r, &fn);
    if (!ctor) return fn;

    static napi_ref factory;
    napi_value f, w, g, FunctionCtor, args[2];
    if (!factory) {
        napi_get_global(env, &g);
        napi_get_named_property(env, g, "Function", &FunctionCtor);
        napi_create_string_utf8(env, "n", NAPI_AUTO_LENGTH, &args[0]);
        napi_create_string_utf8(env, "return function(...a){return n.call(this,new.target,...a)}", NAPI_AUTO_LENGTH, &args[1]);
        if (napi_new_instance(env, FunctionCtor, 2, args, &f) != napi_ok) return fn;     /* pending exception: plain function */
        napi_create_reference(env, f, 1, &factory);
    } else {
        napi_get_reference_value(env, factory, &f);
    }
    napi_value inner;
    napi_value undef; napi_get_undefined(env, &undef);
    if (napi_call_function(env, undef, f, 1, &fn, &inner) != napi_ok) return fn;
    w = inner;
    napi_value nm, ln;
    napi_create_string_utf8(env, name, NAPI_AUTO_LENGTH, &nm);
    napi_create_int32(env, length, &ln);
    define_prop(env, w, "name", nm, nullptr, nullptr, JS_PROP_CONFIGURABLE);
    define_prop(env, w, "length", ln, nullptr, nullptr, JS_PROP_CONFIGURABLE);
    return w;
}

extern "C" JSValue JS_NewCFunction2(JSContext *, JSCFunction *func, const char *name, int length,
                                    JSCFunctionEnum cproto, int magic) {
    return from_napi(g_env, make_fn(g_env, (void *)func, name, length, cproto, magic));
}

static napi_value make_fn(napi_env env, void *fp, const char *name, int length, int cproto, int magic);

/* a data entry of a function list as a value; false for accessors (they need the property) */
static bool value_from_entry(napi_env env, const JSCFunctionListEntry *e, napi_value *out);

static int apply_list(napi_env env, napi_value obj, const JSCFunctionListEntry *tab, int len) {
    for (int i = 0; i < len; i++) {
        const JSCFunctionListEntry *e = &tab[i];
        if (e->def_type == JS_DEF_CGETSET || e->def_type == JS_DEF_CGETSET_MAGIC) {
            bool mg = e->def_type == JS_DEF_CGETSET_MAGIC;
            napi_value g = nullptr, s = nullptr;
            if (e->u.getset.get.generic)
                g = make_fn(env, (void *)e->u.getset.get.generic, e->name, 0, mg ? JS_CFUNC_getter_magic : JS_CFUNC_getter, e->magic);
            if (e->u.getset.set.generic)
                s = make_fn(env, (void *)e->u.getset.set.generic, e->name, 1, mg ? JS_CFUNC_setter_magic : JS_CFUNC_setter, e->magic);
            define_prop(env, obj, e->name, nullptr, g, s, e->prop_flags);
            continue;
        }
        napi_value v;
        if (e->def_type == JS_DEF_ALIAS) {
            napi_value key;
            napi_create_string_utf8(env, e->u.alias.name, NAPI_AUTO_LENGTH, &key);
            if (napi_get_property(env, obj, key, &v) != napi_ok) return -1;
        } else if (!value_from_entry(env, e, &v)) {
            JS_ThrowInternalError(&g_ctx, "function list entry type %d not implemented", e->def_type);
            return -1;
        }
        define_prop(env, obj, e->name, v, nullptr, nullptr, e->prop_flags);
    }
    return 0;
}

static bool value_from_entry(napi_env env, const JSCFunctionListEntry *e, napi_value *out) {
    switch (e->def_type) {
    case JS_DEF_CFUNC:
        *out = make_fn(env, (void *)e->u.func.cfunc.generic, e->name, e->u.func.length, e->u.func.cproto, e->magic);
        return true;
    case JS_DEF_PROP_INT32:     napi_create_int32(env, e->u.i32, out); return true;
    case JS_DEF_PROP_INT64:     napi_create_double(env, (double)e->u.i64, out); return true;
    case JS_DEF_PROP_DOUBLE:    napi_create_double(env, e->u.f64, out); return true;
    case JS_DEF_PROP_UNDEFINED: napi_get_undefined(env, out); return true;
    case JS_DEF_PROP_STRING:    napi_create_string_utf8(env, e->u.str, NAPI_AUTO_LENGTH, out); return true;
    case JS_DEF_PROP_BOOL:      napi_get_boolean(env, e->u.i32 != 0, out); return true;
    case JS_DEF_OBJECT:
        napi_create_object(env, out);
        return apply_list(env, *out, e->u.prop_list.tab, e->u.prop_list.len) == 0;
    default:                    return false;
    }
}

extern "C" int JS_SetPropertyFunctionList(JSContext *, JSValueConst objv,
                                          const JSCFunctionListEntry *tab, int len) {
    return apply_list(g_env, to_napi(g_env, objv), tab, len);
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

/* ------------------------------------------------------------------ atoms */

/* a JSAtom is an index into a table of interned keys (string or array index) */
struct AtomEnt { bool is_num; std::string s; uint32_t n; napi_ref sym = nullptr; };   /* sym: a symbol key (kept by reference) */
static std::vector<AtomEnt> g_atoms(1);                     /* 0 = JS_ATOM_NULL */
static std::unordered_map<std::string, JSAtom> g_atom_str;
static std::unordered_map<uint32_t, JSAtom> g_atom_num;

/* an array index below 2^31 is its own atom with bit 31 set, the form
   quickjs.c uses and hooks test with `atom & (1 << 31)` */
#define ATOM_INT 0x80000000u

/* "7" -> 7; false for "07", "-1", "1.5" and indexes from 2^31 on */
static bool atom_index(const char *p, size_t n, uint32_t *out) {
    uint64_t v = 0;
    if (!n || n > 10 || (n > 1 && p[0] == '0')) return false;
    for (size_t i = 0; i < n; i++) {
        if (p[i] < '0' || p[i] > '9') return false;
        v = v * 10 + (p[i] - '0');
    }
    *out = (uint32_t)v;
    return v < ATOM_INT;
}

static JSAtom atom_str(const char *p, size_t n) {
    uint32_t idx;
    if (atom_index(p, n, &idx)) return ATOM_INT | idx;
    std::string k(p, n);
    auto it = g_atom_str.find(k);
    if (it != g_atom_str.end()) return it->second;
    g_atoms.push_back(AtomEnt{false, k, 0});
    return g_atom_str[k] = (JSAtom)(g_atoms.size() - 1);
}
static JSAtom atom_num(uint32_t n) {
    if (n < ATOM_INT) return ATOM_INT | n;
    auto it = g_atom_num.find(n);
    if (it != g_atom_num.end()) return it->second;
    g_atoms.push_back(AtomEnt{true, std::string(), n});
    return g_atom_num[n] = (JSAtom)(g_atoms.size() - 1);
}
static napi_value atom_key(napi_env env, JSAtom a) {
    napi_value k;
    if (a & ATOM_INT) {             /* a string, as JS_AtomToValue gives it */
        std::string s = std::to_string(a & ~ATOM_INT);
        napi_create_string_utf8(env, s.data(), s.size(), &k);
        return k;
    }
    const AtomEnt &e = g_atoms[a < g_atoms.size() ? a : 0];
    if (e.sym) napi_get_reference_value(env, e.sym, &k);
    else if (e.is_num) {
        std::string s = std::to_string(e.n);
        napi_create_string_utf8(env, s.data(), s.size(), &k);
    }
    else napi_create_string_utf8(env, e.s.data(), e.s.size(), &k);
    return k;
}

extern "C" JSAtom JS_NewAtomLen(JSContext *, const char *s, size_t n) { return atom_str(s, n); }
extern "C" JSAtom JS_NewAtom(JSContext *, const char *s) { return atom_str(s, strlen(s)); }
extern "C" JSAtom JS_NewAtomUInt32(JSContext *, uint32_t n) { return atom_num(n); }
extern "C" void JS_FreeAtom(JSContext *, JSAtom) {}              /* the table lives as long as the module */
extern "C" JSAtom JS_ValueToAtom(JSContext *ctx, JSValueConst v) {
    if (JS_VALUE_GET_TAG(v) == JS_TAG_INT && JS_VALUE_GET_INT(v) >= 0) return atom_num(JS_VALUE_GET_INT(v));
    if (JS_VALUE_GET_TAG(v) == JS_TAG_STRING) {
        Box *b = box_of(JS_VALUE_GET_PTR(v));
        return atom_str(b->b.str.data(), b->b.str.size());
    }
    if (JS_VALUE_GET_TAG(v) == JS_TAG_SYMBOL) {                   /* one atom per symbol, found by identity */
        napi_value sv = to_napi(g_env, v), o;
        for (size_t i = 1; i < g_atoms.size(); i++) {
            bool same = false;
            if (g_atoms[i].sym && napi_get_reference_value(g_env, g_atoms[i].sym, &o) == napi_ok &&
                napi_strict_equals(g_env, sv, o, &same) == napi_ok && same) return (JSAtom)i;
        }
        AtomEnt e{false, std::string(), 0};
        napi_create_reference(g_env, sv, 1, &e.sym);
        g_atoms.push_back(e);
        return (JSAtom)(g_atoms.size() - 1);
    }
    size_t n;
    const char *c = JS_ToCStringLen2(ctx, &n, v, 0);
    if (!c) return 0;
    JSAtom a = atom_str(c, n);
    free((void *)c);
    return a;
}
extern "C" const char *JS_AtomToCStringLen(JSContext *, size_t *plen, JSAtom a) {
    const AtomEnt &e = g_atoms[a < g_atoms.size() ? a : 0];
    std::string t = a & ATOM_INT ? std::to_string(a & ~ATOM_INT) : e.is_num ? std::to_string(e.n) : e.s;
    if (plen) *plen = t.size();
    return strdup(t.c_str());
}

/* -------------------------------------------------- property access, calls */

/* the napi object for a value; primitives become wrapper objects like in JS */
static bool obj_of(napi_env env, JSValueConst v, napi_value *out) {
    napi_value n = to_napi(env, v);
    napi_valuetype t; napi_typeof(env, n, &t);
    if (t == napi_object || t == napi_function) { *out = n; return true; }
    return napi_coerce_to_object(env, n, out) == napi_ok;
}

/* a failed napi call: the exception is pending, or make one */
static JSValue fail(napi_env env, const char *msg) {
    bool pending; napi_is_exception_pending(env, &pending);
    if (getenv("QJS_ADAPTER_DEBUG")) fprintf(stderr, "[adapter] failed: %s (exception already pending: %d)\n", msg, pending);
    if (!pending) napi_throw_error(env, nullptr, msg);
    return JS_EXCEPTION;
}

extern "C" JSValue JS_GetPropertyInternal(JSContext *, JSValueConst obj, JSAtom prop, JSValueConst, JS_BOOL) {
    napi_value o, r;
    if (!obj_of(g_env, obj, &o) || napi_get_property(g_env, o, atom_key(g_env, prop), &r) != napi_ok)
        return fail(g_env, "cannot read property");
    return from_napi(g_env, r);
}

extern "C" int JS_SetPropertyInternal(JSContext *, JSValueConst obj, JSAtom prop, JSValue val, JSValueConst, int) {
    napi_value o;
    bool ok = obj_of(g_env, obj, &o) && napi_set_property(g_env, o, atom_key(g_env, prop), to_napi(g_env, val)) == napi_ok;
    JS_FreeValue(&g_ctx, val);
    return ok ? 1 : -1;
}

extern "C" JSValue JS_GetPropertyUint32(JSContext *, JSValueConst obj, uint32_t idx) {
    napi_value o, r;
    if (!obj_of(g_env, obj, &o) || napi_get_element(g_env, o, idx, &r) != napi_ok) return fail(g_env, "cannot read element");
    return from_napi(g_env, r);
}

extern "C" int JS_SetPropertyUint32(JSContext *, JSValueConst obj, uint32_t idx, JSValue val) {
    napi_value o;
    bool ok = obj_of(g_env, obj, &o) && napi_set_element(g_env, o, idx, to_napi(g_env, val)) == napi_ok;
    JS_FreeValue(&g_ctx, val);
    return ok ? 1 : -1;
}

extern "C" int JS_HasProperty(JSContext *, JSValueConst obj, JSAtom prop) {
    napi_value o; bool has = false;
    if (!obj_of(g_env, obj, &o) || napi_has_property(g_env, o, atom_key(g_env, prop), &has) != napi_ok) return -1;
    return has;
}

extern "C" int JS_DeleteProperty(JSContext *, JSValueConst obj, JSAtom prop, int) {
    napi_value o; bool r = false;
    if (!obj_of(g_env, obj, &o) || napi_delete_property(g_env, o, atom_key(g_env, prop), &r) != napi_ok) return -1;
    return r;
}

static int define_value(JSValueConst obj, napi_value key, JSValue val, int flags) {
    napi_value o;
    bool ok = obj_of(g_env, obj, &o);
    if (ok && (flags & JS_PROP_NO_EXOTIC)) o = exotic_target(g_env, o);
    if (ok) define_prop_key(g_env, o, key, to_napi(g_env, val), nullptr, nullptr, flags);
    JS_FreeValue(&g_ctx, val);
    bool pending; napi_is_exception_pending(g_env, &pending);
    return ok && !pending ? 1 : -1;
}
/* only the fields with a HAS_ flag, the values stay the caller's */
extern "C" int JS_DefineProperty(JSContext *, JSValueConst obj, JSAtom prop, JSValueConst val, JSValueConst getter,
                                 JSValueConst setter, int flags) {
    napi_value o, d, b, f, recv, args[3], r;
    if (!obj_of(g_env, obj, &o)) return -1;
    if (flags & JS_PROP_NO_EXOTIC) o = exotic_target(g_env, o);
    napi_create_object(g_env, &d);
    auto field = [&](const char *name, int has, napi_value v) {
        if (flags & has) napi_set_named_property(g_env, d, name, v);
    };
    auto flag = [&](const char *name, int has, int on) {
        napi_get_boolean(g_env, flags & on, &b);
        field(name, has, b);
    };
    flag("configurable", JS_PROP_HAS_CONFIGURABLE, JS_PROP_CONFIGURABLE);
    flag("enumerable", JS_PROP_HAS_ENUMERABLE, JS_PROP_ENUMERABLE);
    flag("writable", JS_PROP_HAS_WRITABLE, JS_PROP_WRITABLE);
    field("value", JS_PROP_HAS_VALUE, to_napi(g_env, val));
    field("get", JS_PROP_HAS_GET, to_napi(g_env, getter));
    field("set", JS_PROP_HAS_SET, to_napi(g_env, setter));
    args[0] = o;
    args[1] = atom_key(g_env, prop);
    args[2] = d;
    f = js_global_fn(g_env, "Reflect", "defineProperty", &recv);
    if (napi_call_function(g_env, recv, f, 3, args, &r) != napi_ok) return -1;
    bool ok = false;
    napi_get_value_bool(g_env, r, &ok);
    if (!ok && (flags & (JS_PROP_THROW | JS_PROP_THROW_STRICT))) {
        napi_throw_type_error(g_env, nullptr, "cannot define property");
        return -1;
    }
    return ok;
}
extern "C" int JS_DefinePropertyValue(JSContext *, JSValueConst obj, JSAtom prop, JSValue val, int flags) {
    return define_value(obj, atom_key(g_env, prop), val, flags);
}
extern "C" int JS_DefinePropertyValueStr(JSContext *, JSValueConst obj, const char *prop, JSValue val, int flags) {
    napi_value k; napi_create_string_utf8(g_env, prop, NAPI_AUTO_LENGTH, &k);
    return define_value(obj, k, val, flags);
}
extern "C" int JS_DefinePropertyValueUint32(JSContext *, JSValueConst obj, uint32_t idx, JSValue val, int flags) {
    napi_value k; napi_create_uint32(g_env, idx, &k);
    return define_value(obj, k, val, flags);
}

extern "C" JSValue JS_NewArray(JSContext *) {
    napi_value a; napi_create_array(g_env, &a);
    return from_napi(g_env, a);
}
extern "C" int JS_IsArray(JSContext *, JSValueConst v) {
    bool r = false;
    if (JS_VALUE_GET_TAG(v) == JS_TAG_OBJECT) napi_is_array(g_env, to_napi(g_env, v), &r);
    return r;
}
extern "C" JSValue JS_NewStringLen(JSContext *, const char *s, size_t n) {
    napi_value v; napi_create_string_utf8(g_env, s, n, &v);
    return from_napi(g_env, v);
}
extern "C" JS_BOOL JS_IsFunction(JSContext *, JSValueConst v) {
    if (JS_VALUE_GET_TAG(v) != JS_TAG_OBJECT) return 0;
    napi_valuetype t; napi_typeof(g_env, to_napi(g_env, v), &t);
    return t == napi_function;
}

extern "C" int JS_ToBool(JSContext *, JSValueConst v) {
    switch (JS_VALUE_GET_TAG(v)) {
    case JS_TAG_INT:     return JS_VALUE_GET_INT(v) != 0;
    case JS_TAG_BOOL:    return JS_VALUE_GET_BOOL(v);
    case JS_TAG_NULL:
    case JS_TAG_UNDEFINED: return 0;
    case JS_TAG_FLOAT64: return JS_VALUE_GET_FLOAT64(v) != 0 && !std::isnan(JS_VALUE_GET_FLOAT64(v));
    default: {
        napi_value b; bool r = false;
        if (napi_coerce_to_bool(g_env, to_napi(g_env, v), &b) != napi_ok) return -1;
        napi_get_value_bool(g_env, b, &r);
        return r;
    }
    }
}

extern "C" int JS_ToInt64(JSContext *, int64_t *pres, JSValueConst v) {
    bool ok; double d = to_double(v, &ok);
    if (!ok) return -1;
    *pres = std::isnan(d) ? 0 : d >= 9223372036854775807.0 ? INT64_MAX : d <= -9223372036854775808.0 ? INT64_MIN : (int64_t)d;
    return 0;
}
extern "C" int JS_ToInt64Ext(JSContext *c, int64_t *pres, JSValueConst v) { return JS_ToInt64(c, pres, v); }

static JSValue call_result(napi_status st, napi_value r) {
    if (st != napi_ok && getenv("QJS_ADAPTER_DEBUG")) { fprintf(stderr, "[adapter] napi status %d in call\n", (int)st); if (getenv("QJS_ADAPTER_ABORT")) abort(); }
    return st == napi_ok ? from_napi(g_env, r) : fail(g_env, "call failed");
}
extern "C" JSValue JS_Call(JSContext *, JSValueConst fn, JSValueConst thisv, int argc, JSValueConst *argv) {
    std::vector<napi_value> a(argc ? argc : 1);
    for (int i = 0; i < argc; i++) a[i] = to_napi(g_env, argv[i]);
    napi_value r;
    return call_result(napi_call_function(g_env, to_napi(g_env, thisv), to_napi(g_env, fn), argc, a.data(), &r), r);
}
extern "C" JSValue JS_CallConstructor(JSContext *, JSValueConst fn, int argc, JSValueConst *argv) {
    std::vector<napi_value> a(argc ? argc : 1);
    for (int i = 0; i < argc; i++) a[i] = to_napi(g_env, argv[i]);
    napi_value r;
    return call_result(napi_new_instance(g_env, to_napi(g_env, fn), argc, a.data(), &r), r);
}
extern "C" JSValue JS_CallConstructor2(JSContext *c, JSValueConst fn, JSValueConst new_target, int argc, JSValueConst *argv) {
    /* N-API has no new.target for a call: Reflect.construct takes it */
    napi_value recv, rc = js_global_fn(g_env, "Reflect", "construct", &recv), r;
    napi_value arr, cargs[3];
    napi_create_array_with_length(g_env, argc, &arr);
    for (int i = 0; i < argc; i++) napi_set_element(g_env, arr, i, to_napi(g_env, argv[i]));
    cargs[0] = to_napi(g_env, fn); cargs[1] = arr; cargs[2] = to_napi(g_env, new_target);
    return call_result(napi_call_function(g_env, recv, rc, 3, cargs, &r), r);
}
extern "C" JS_BOOL JS_StrictEq(JSContext *, JSValueConst a, JSValueConst b) {
    bool same = false;
    napi_strict_equals(g_env, to_napi(g_env, a), to_napi(g_env, b), &same);
    return same;
}
extern "C" JS_BOOL JS_IsError(JSContext *, JSValueConst v) {
    bool r = false;
    if (JS_VALUE_GET_TAG(v) == JS_TAG_OBJECT) napi_is_error(g_env, to_napi(g_env, v), &r);
    return r;
}
extern "C" int JS_IsExtensible(JSContext *, JSValueConst v) {
    if (JS_VALUE_GET_TAG(v) != JS_TAG_OBJECT) return 0;
    napi_value recv, f = js_global_fn(g_env, "Object", "isExtensible", &recv), a = to_napi(g_env, v), r;
    bool b = false;
    if (napi_call_function(g_env, recv, f, 1, &a, &r) != napi_ok) return -1;
    napi_get_value_bool(g_env, r, &b);
    return b;
}
/* the runtime owns the objects: nothing is freed behind a value's back, and a constructor bit cannot be set */
extern "C" JS_BOOL JS_IsLiveObject(JSRuntime *, JSValueConst) { return 1; }
extern "C" JS_BOOL JS_SetConstructorBit(JSContext *, JSValueConst, JS_BOOL) { return 1; }
extern "C" JS_BOOL JS_IsJobPending(JSRuntime *) { return 0; }
/* a job is a microtask of the host's loop */
struct NapiJob { JSContext *ctx; JSJobFunc *fn; int argc; std::vector<JSValue> argv; };
static napi_value run_napi_job(napi_env env, napi_callback_info info) {
    NapiJob *j = nullptr;
    napi_get_cb_info(env, info, nullptr, nullptr, nullptr, (void **)&j);
    JSValue r = j->fn(j->ctx, j->argc, j->argv.data());
    JS_FreeValue(j->ctx, r);
    for (JSValue v : j->argv) JS_FreeValue(j->ctx, v);
    delete j;
    return nullptr;
}
extern "C" int JS_EnqueueJob(JSContext *c, JSJobFunc *fn, int argc, JSValueConst *argv) {
    NapiJob *j = new NapiJob{ c, fn, argc, {} };
    for (int i = 0; i < argc; i++) j->argv.push_back(JS_DupValue(c, argv[i]));
    napi_value f, recv, q = js_global_fn(g_env, "globalThis", "queueMicrotask", &recv), r;
    if (napi_create_function(g_env, "job", NAPI_AUTO_LENGTH, run_napi_job, j, &f) != napi_ok) { delete j; return -1; }
    return napi_call_function(g_env, recv, q, 1, &f, &r) == napi_ok ? 0 : -1;
}
/* quickjs-libc's blocking await: the host owns the loop, a promise cannot be waited for from native code */
extern "C" JSValue js_std_await(JSContext *c, JSValue obj) {
    JS_FreeValue(c, obj);
    return JS_ThrowInternalError(c, "js_std_await: a promise cannot be awaited synchronously on the N-API adapter");
}
extern "C" uint8_t *JS_WriteObject(JSContext *c, size_t *psize, JSValueConst, int) {
    *psize = 0;
    JS_ThrowInternalError(c, "JS_WriteObject: bytecode and object serialization is not supported by the N-API adapter");
    return nullptr;
}
extern "C" JSValue JS_Invoke(JSContext *c, JSValueConst thisv, JSAtom atom, int argc, JSValueConst *argv) {
    JSValue fn = JS_GetPropertyInternal(c, thisv, atom, thisv, 0);
    if (JS_IsException(fn)) return fn;
    JSValue r = JS_Call(c, fn, thisv, argc, argv);
    JS_FreeValue(c, fn);
    return r;
}
extern "C" int JS_IsInstanceOf(JSContext *, JSValueConst v, JSValueConst ctor) {
    bool r = false;
    return napi_instanceof(g_env, to_napi(g_env, v), to_napi(g_env, ctor), &r) == napi_ok ? r : -1;
}

/* Object.create / getPrototypeOf / setPrototypeOf */
static JSValue object_fn1(const char *fn, JSValueConst a, JSValueConst b, int n) {
    napi_value recv, args[2] = { to_napi(g_env, a), n > 1 ? to_napi(g_env, b) : nullptr }, r;
    napi_value f = js_global_fn(g_env, "Object", fn, &recv);
    return call_result(napi_call_function(g_env, recv, f, n, args, &r), r);
}
extern "C" JSValue JS_NewObjectProto(JSContext *, JSValueConst proto) { return object_fn1("create", proto, JS_UNDEFINED, 1); }
extern "C" JSValue JS_GetPrototype(JSContext *, JSValueConst v) { return object_fn1("getPrototypeOf", v, JS_UNDEFINED, 1); }
extern "C" int JS_SetPrototype(JSContext *, JSValueConst v, JSValueConst proto) {
    JSValue r = object_fn1("setPrototypeOf", v, proto, 2);
    if (JS_IsException(r)) return -1;
    JS_FreeValue(&g_ctx, r);
    return 1;
}

extern "C" JSValue JS_GetClassProto(JSContext *c, JSClassID id) {
    /* a class without a prototype answers null, as in QuickJS (class_proto starts as JS_NULL): Object.create(undefined) throws */
    if (id >= g_classes.size() || JS_IsUndefined(g_classes[id].proto)) return JS_NULL;
    return JS_DupValue(c, g_classes[id].proto);
}
extern "C" JSValue JS_NewObjectClass(JSContext *c, int id) {
    JSValue p = JS_GetClassProto(c, id);
    JSValue o = JS_NewObjectProtoClass(c, p, id);
    JS_FreeValue(c, p);
    return o;
}
/* a builtin object has no Wrap: give each builtin kind (by Object.prototype.toString tag) its own stable id, above every
   id JS_NewClassID hands out, so callers that probe `new ArrayBuffer(0)` and compare ids tell kinds apart. Non-objects: 0. */
extern "C" JSClassID JS_GetClassID(JSValue v) {
    if (JS_VALUE_GET_TAG(v) != JS_TAG_OBJECT) return 0;
    if (Wrap *w = unwrap(v)) return w->id;
    static std::unordered_map<std::string, JSClassID> kinds;
    napi_env env = g_env;
    napi_value recv, res, a = to_napi(env, v), f = js_global_fn(env, "Object", "prototype", &recv);
    napi_value ts, g, op;
    napi_get_global(env, &g);
    napi_get_named_property(env, g, "Object", &op);
    napi_get_named_property(env, op, "prototype", &op);
    napi_get_named_property(env, op, "toString", &ts);
    (void)f;
    if (napi_call_function(env, a, ts, 0, nullptr, &res) != napi_ok) return 0;
    char buf[64];
    size_t n = 0;
    napi_get_value_string_utf8(env, res, buf, sizeof buf, &n);
    auto it = kinds.find(buf);
    if (it != kinds.end()) return it->second;
    return kinds[buf] = 0x10000 + (JSClassID)kinds.size();
}

/* ------------------------------------------------- memory, errors, contexts */

extern "C" void *js_malloc(JSContext *, size_t n) { return malloc(n ? n : 1); }
extern "C" void *js_realloc(JSContext *, void *p, size_t n) { return realloc(p, n ? n : 1); }
extern "C" char *js_strdup(JSContext *, const char *s) { return strdup(s); }
extern "C" char *js_strndup(JSContext *, const char *s, size_t n) { return strndup(s, n); }
extern "C" JSValue JS_ThrowOutOfMemory(JSContext *) { napi_throw_error(g_env, nullptr, "out of memory"); return JS_EXCEPTION; }
extern "C" JSContext *JS_DupContext(JSContext *c) { return c; }
extern "C" JS_BOOL JS_HasException(JSContext *) { bool p; napi_is_exception_pending(g_env, &p); return p; }
extern "C" JSValue JS_NewError(JSContext *) {
    napi_value m, e; napi_create_string_utf8(g_env, "", 0, &m);
    napi_create_error(g_env, nullptr, m, &e);
    return from_napi(g_env, e);
}
extern "C" JSValue JS_Throw(JSContext *, JSValue obj) {
    napi_throw(g_env, to_napi(g_env, obj));
    JS_FreeValue(&g_ctx, obj);
    return JS_EXCEPTION;
}

/* ---------------------------------------------------- ArrayBuffer, TypedArray */

struct ExtBuf { JSFreeArrayBufferDataFunc *fn; void *opaque; };
static void ext_buf_free(napi_env, void *data, void *hint) {
    ExtBuf *e = (ExtBuf *)hint;
    if (e->fn) e->fn(&g_rt, e->opaque, data);
    delete e;
}

extern "C" JSValue JS_NewArrayBufferCopy(JSContext *, const uint8_t *buf, size_t len) {
    napi_value ab; void *data;
    if (napi_create_arraybuffer(g_env, len, &data, &ab) != napi_ok) return fail(g_env, "cannot allocate ArrayBuffer");
    if (len) memcpy(data, buf, len);
    return from_napi(g_env, ab);
}

extern "C" JSValue JS_NewArrayBuffer(JSContext *c, uint8_t *buf, size_t len, JSFreeArrayBufferDataFunc *fn,
                                     void *opaque, JS_BOOL) {
    napi_value ab;
    ExtBuf *e = new ExtBuf{fn, opaque};
    /* zero-copy when the runtime allows external buffers; else copy and release the original now */
    if (napi_create_external_arraybuffer(g_env, buf, len, ext_buf_free, e, &ab) == napi_ok) return from_napi(g_env, ab);
    delete e;
    JSValue r = JS_NewArrayBufferCopy(c, buf, len);
    if (fn) fn(&g_rt, opaque, buf);
    return r;
}

extern "C" uint8_t *JS_GetArrayBuffer(JSContext *ctx, size_t *psize, JSValueConst obj) {
    void *data = nullptr; size_t len = 0;
    if (JS_VALUE_GET_TAG(obj) != JS_TAG_OBJECT ||
        napi_get_arraybuffer_info(g_env, to_napi(g_env, obj), &data, &len) != napi_ok) {
        napi_value ex; napi_get_and_clear_last_exception(g_env, &ex);
        JS_ThrowTypeError(ctx, "not an ArrayBuffer");
        return nullptr;
    }
    *psize = len;
    return (uint8_t *)data;
}

extern "C" JSValue JS_GetTypedArrayBuffer(JSContext *ctx, JSValueConst obj, size_t *poff, size_t *plen, size_t *pbpe) {
    napi_typedarray_type t; size_t length, off; void *data; napi_value ab;
    if (JS_VALUE_GET_TAG(obj) != JS_TAG_OBJECT ||
        napi_get_typedarray_info(g_env, to_napi(g_env, obj), &t, &length, &data, &ab, &off) != napi_ok) {
        napi_value ex; napi_get_and_clear_last_exception(g_env, &ex);
        return JS_ThrowTypeError(ctx, "not a TypedArray");
    }
    size_t bpe = 1;
    switch (t) {
    case napi_int16_array: case napi_uint16_array: bpe = 2; break;
    case napi_int32_array: case napi_uint32_array: case napi_float32_array: bpe = 4; break;
    case napi_float64_array: case napi_bigint64_array: case napi_biguint64_array: bpe = 8; break;
    default: break;
    }
    if (poff) *poff = off;
    if (plen) *plen = length * bpe;
    if (pbpe) *pbpe = bpe;
    return from_napi(g_env, ab);
}


/* -------------------------------------------- globals, promises, bigint, misc */

extern "C" JSValue JS_GetGlobalObject(JSContext *) {
    napi_value g; napi_get_global(g_env, &g);
    return from_napi(g_env, g);
}
extern "C" void JS_FreeContext(JSContext *) {}                  /* one context for the life of the module */
extern "C" void JS_MarkValue(JSRuntime *, JSValueConst, JS_MarkFunc *) {}   /* no cycle collector here */
extern "C" int JS_ExecutePendingJob(JSRuntime *, JSContext **) { return 0; } /* the runtime drains its own microtasks */
extern "C" void js_std_loop(JSContext *) {}                     /* ditto: Bun/Deno own the event loop */

extern "C" JSValue JS_NewBigUint64(JSContext *, uint64_t v) {
    napi_value b; napi_create_bigint_uint64(g_env, v, &b);
    return from_napi(g_env, b);          /* kept as int64: values above 2^63 wrap (TODO) */
}
extern "C" JSValue JS_NewBigInt64(JSContext *, int64_t v) {
    napi_value b; napi_create_bigint_int64(g_env, v, &b);
    return from_napi(g_env, b);
}
extern "C" int JS_ToBigInt64(JSContext *ctx, int64_t *pres, JSValueConst v) {
    if (JS_VALUE_GET_TAG(v) == JS_TAG_BIG_INT) { *pres = box_of(JS_VALUE_GET_PTR(v))->b.big; return 0; }
    bool lossless; napi_value b = to_napi(g_env, v);
    napi_valuetype t; napi_typeof(g_env, b, &t);
    if (t != napi_bigint) { JS_ThrowTypeError(ctx, "not a BigInt"); return -1; }
    napi_get_value_bigint_int64(g_env, b, pres, &lossless);
    return 0;
}

extern "C" JSValue JS_ThrowSyntaxError(JSContext *, const char *fmt, ...) {
    char buf[256];
    va_list ap; va_start(ap, fmt); vsnprintf(buf, sizeof buf, fmt, ap); va_end(ap);
    napi_value g, ctor, m, e;
    napi_get_global(g_env, &g);
    napi_get_named_property(g_env, g, "SyntaxError", &ctor);
    napi_create_string_utf8(g_env, buf, NAPI_AUTO_LENGTH, &m);
    if (napi_new_instance(g_env, ctor, 1, &m, &e) == napi_ok) napi_throw(g_env, e);
    return JS_EXCEPTION;
}

extern "C" JSValue JS_NewCFunctionData(JSContext *, JSCFunctionData *func, int length, int magic, int data_len, JSValueConst *data) {
    FnRec *r = new FnRec{(void *)func, 100, length, magic, {}};
    for (int i = 0; i < data_len; i++) r->data.push_back(JS_DupValue(&g_ctx, data[i]));   /* kept alive: scope_end makes them persistent */
    napi_value fn;
    napi_create_function(g_env, nullptr, 0, dispatch, r, &fn);
    return from_napi(g_env, fn);
}

/* N-API cannot read a promise's state, so promises made by JS_NewPromiseCapability are tracked here;
   a promise from elsewhere reports "pending" */
struct PromiseRec { napi_ref promise; int state; napi_ref result; };
static std::vector<PromiseRec> g_promises;
struct Settle { napi_deferred d; bool resolve; size_t rec; };
static napi_value settle_cb(napi_env env, napi_callback_info info) {
    size_t argc = 1; napi_value argv[1], undef; void *data;
    napi_get_cb_info(env, info, &argc, argv, nullptr, &data);
    Settle *s = (Settle *)data;
    napi_get_undefined(env, &undef);
    if (s->d) {
        napi_value v = argc ? argv[0] : undef;
        PromiseRec &p = g_promises[s->rec];
        p.state = s->resolve ? JS_PROMISE_FULFILLED : JS_PROMISE_REJECTED;
        napi_create_reference(env, v, 1, &p.result);
        if (s->resolve) napi_resolve_deferred(env, s->d, v);
        else napi_reject_deferred(env, s->d, v);
        s->d = nullptr;
    }
    return undef;
}
static PromiseRec *promise_rec(JSValueConst v) {
    if (JS_VALUE_GET_TAG(v) != JS_TAG_OBJECT) return nullptr;
    napi_value p = to_napi(g_env, v), q;
    for (auto &r : g_promises) {
        bool same = false;
        if (napi_get_reference_value(g_env, r.promise, &q) == napi_ok && napi_strict_equals(g_env, p, q, &same) == napi_ok && same) return &r;
    }
    return nullptr;
}
extern "C" JSPromiseStateEnum JS_PromiseState(JSContext *, JSValueConst v) {
    PromiseRec *r = promise_rec(v);
    if (r) return (JSPromiseStateEnum)r->state;
    bool is = false;                      /* a promise made by JS itself: state unknown, QuickJS gives -1 for non-promises */
    if (JS_VALUE_GET_TAG(v) == JS_TAG_OBJECT) napi_is_promise(g_env, to_napi(g_env, v), &is);
    return is ? JS_PROMISE_PENDING : (JSPromiseStateEnum)-1;
}
extern "C" JSValue JS_PromiseResult(JSContext *, JSValueConst v) {
    PromiseRec *r = promise_rec(v);
    napi_value x;
    if (!r || !r->result || napi_get_reference_value(g_env, r->result, &x) != napi_ok) return JS_UNDEFINED;
    return from_napi(g_env, x);
}

extern "C" JSValue JS_NewPromiseCapability(JSContext *, JSValue *resolving_funcs) {
    napi_deferred d; napi_value p, fr, fj;
    if (napi_create_promise(g_env, &d, &p) != napi_ok) return JS_EXCEPTION;
    g_promises.push_back(PromiseRec{nullptr, JS_PROMISE_PENDING, nullptr});
    napi_create_reference(g_env, p, 1, &g_promises.back().promise);
    size_t rec = g_promises.size() - 1;
    Settle *res = new Settle{d, true, rec}, *rej = new Settle{d, false, rec};      /* both settle the same deferred, once */
    napi_create_function(g_env, "resolve", NAPI_AUTO_LENGTH, settle_cb, res, &fr);
    napi_create_function(g_env, "reject", NAPI_AUTO_LENGTH, settle_cb, rej, &fj);
    resolving_funcs[0] = from_napi(g_env, fr);
    resolving_funcs[1] = from_napi(g_env, fj);
    return from_napi(g_env, p);
}

extern "C" void JS_FreePropertyEnum(JSContext *c, JSPropertyEnum *tab, uint32_t len) {
    if (!tab) return;
    for (uint32_t i = 0; i < len; i++) JS_FreeAtom(c, tab[i].atom);
    free(tab);
}
extern "C" JSValue JS_ToString(JSContext *c, JSValueConst v) {
    napi_value r;
    if (napi_coerce_to_string(g_env, to_napi(g_env, v), &r) != napi_ok) return fail(g_env, "cannot convert to string");
    return from_napi(g_env, r);
}
/* new <kind>Array(...argv): an ArrayBuffer, offset and length as QuickJS takes them, or a length or an iterable */
extern "C" JSValue JS_NewTypedArray(JSContext *, int argc, JSValueConst *argv, JSTypedArrayEnum kind) {
    static const char *const names[] = { "Uint8ClampedArray", "Int8Array", "Uint8Array", "Int16Array", "Uint16Array", "Int32Array", "Uint32Array",
                                         "BigInt64Array", "BigUint64Array", "Float16Array", "Float32Array", "Float64Array" };
    napi_value g, ctor, r;
    std::vector<napi_value> a(argc ? argc : 1);
    for (int i = 0; i < argc; i++) a[i] = to_napi(g_env, argv[i]);
    napi_get_global(g_env, &g);
    if (napi_get_named_property(g_env, g, names[kind], &ctor) != napi_ok) return fail(g_env, "no such typed array");
    return call_result(napi_new_instance(g_env, ctor, argc, a.data(), &r), r);
}
extern "C" int JS_GetOwnPropertyNames(JSContext *, JSPropertyEnum **ptab, uint32_t *plen, JSValueConst obj, int flags) {
    napi_value o, recv, arr, key;
    if (!obj_of(g_env, obj, &o)) return -1;
    napi_value f = js_global_fn(g_env, "Object", "getOwnPropertyNames", &recv);
    if (napi_call_function(g_env, recv, f, 1, &o, &arr) != napi_ok) return -1;
    uint32_t n; napi_get_array_length(g_env, arr, &n);
    JSPropertyEnum *tab = (JSPropertyEnum *)calloc(n ? n : 1, sizeof *tab);
    uint32_t k = 0;
    napi_value g, ObjP, pie;                      /* Object.prototype.propertyIsEnumerable */
    napi_get_global(g_env, &g);
    napi_get_named_property(g_env, g, "Object", &ObjP);
    napi_get_named_property(g_env, ObjP, "prototype", &ObjP);
    napi_get_named_property(g_env, ObjP, "propertyIsEnumerable", &pie);
    for (uint32_t i = 0; i < n && (flags & JS_GPN_STRING_MASK); i++) {      /* symbol keys: not supported yet */
        napi_get_element(g_env, arr, i, &key);
        size_t len; napi_get_value_string_utf8(g_env, key, nullptr, 0, &len);
        std::string sk(len + 1, 0);
        napi_get_value_string_utf8(g_env, key, &sk[0], len + 1, &len);
        napi_value r; bool is_enum = true;
        if (napi_call_function(g_env, o, pie, 1, &key, &r) == napi_ok) napi_get_value_bool(g_env, r, &is_enum);
        if ((flags & JS_GPN_ENUM_ONLY) && !is_enum) continue;
        tab[k].is_enumerable = is_enum;
        tab[k].atom = atom_str(sk.data(), len);
        k++;
    }
    *ptab = tab;
    *plen = k;
    return 0;
}

extern "C" void *js_malloc_rt(JSRuntime *, size_t n) { return malloc(n ? n : 1); }
extern "C" void *js_mallocz_rt(JSRuntime *, size_t n) { return calloc(1, n ? n : 1); }
extern "C" void *js_realloc_rt(JSRuntime *, void *p, size_t n) { return realloc(p, n ? n : 1); }

extern "C" JSValue JS_AtomToString(JSContext *, JSAtom a) {
    size_t n;
    const char *c = JS_AtomToCStringLen(nullptr, &n, a);
    napi_value v; napi_create_string_utf8(g_env, c, n, &v);
    free((void *)c);
    return from_napi(g_env, v);
}

extern "C" int JS_ToIndex(JSContext *ctx, uint64_t *pres, JSValueConst v) {
    bool ok; double d = to_double(v, &ok);
    if (!ok) return -1;
    if (std::isnan(d)) d = 0;
    d = std::trunc(d);
    if (d < 0 || d > 9007199254740991.0) { JS_ThrowRangeError(ctx, "invalid array index"); return -1; }
    *pres = (uint64_t)d;
    return 0;
}

extern "C" int JS_SetPropertyInt64(JSContext *, JSValueConst obj, int64_t idx, JSValue val) {
    napi_value o, k;
    napi_create_int64(g_env, idx, &k);
    bool ok = obj_of(g_env, obj, &o) && napi_set_property(g_env, o, k, to_napi(g_env, val)) == napi_ok;
    JS_FreeValue(&g_ctx, val);
    return ok ? 1 : -1;
}

/* global scripts only (no JS_EVAL_TYPE_MODULE); `this` is always the global object here */
extern "C" JSValue JS_EvalThis(JSContext *c, JSValueConst, const char *input, size_t len, const char *file, int flags);
extern "C" JSValue JS_EvalThis(JSContext *c, JSValueConst, const char *input, size_t len, const char *file, int flags) {
    return JS_Eval(c, input, len, file, flags);
}
extern "C" JSValue JS_Eval(JSContext *, const char *input, size_t len, const char *, int) {
    napi_value src, r;
    napi_create_string_utf8(g_env, input, len, &src);
    if (napi_run_script(g_env, src, &r) != napi_ok) return fail(g_env, "script failed");
    return from_napi(g_env, r);
}

static JSValue throw_named(const char *ctor_name, const char *fmt, va_list ap) {
    char buf[256];
    vsnprintf(buf, sizeof buf, fmt, ap);
    napi_value g, ctor, m, e;
    napi_get_global(g_env, &g);
    napi_get_named_property(g_env, g, ctor_name, &ctor);
    napi_create_string_utf8(g_env, buf, NAPI_AUTO_LENGTH, &m);
    if (napi_new_instance(g_env, ctor, 1, &m, &e) == napi_ok) napi_throw(g_env, e);
    return JS_EXCEPTION;
}
extern "C" JSValue JS_ThrowReferenceError(JSContext *, const char *fmt, ...) {
    va_list ap; va_start(ap, fmt); JSValue r = throw_named("ReferenceError", fmt, ap); va_end(ap); return r;
}

extern "C" void JS_DetachArrayBuffer(JSContext *, JSValueConst obj) {
    napi_detach_arraybuffer(g_env, to_napi(g_env, obj));
}

extern "C" JSValue JS_AtomToValue(JSContext *, JSAtom a) {
    return from_napi(g_env, atom_key(g_env, a));
}

extern "C" int JS_DefinePropertyGetSet(JSContext *, JSValueConst obj, JSAtom prop, JSValue getter, JSValue setter, int flags) {
    napi_value o;
    bool ok = obj_of(g_env, obj, &o);
    if (ok && (flags & JS_PROP_NO_EXOTIC)) o = exotic_target(g_env, o);
    if (ok) {
        napi_value g = JS_IsUndefined(getter) ? nullptr : to_napi(g_env, getter);
        napi_value st = JS_IsUndefined(setter) ? nullptr : to_napi(g_env, setter);
        define_prop_key(g_env, o, atom_key(g_env, prop), nullptr, g, st, flags);
    }
    JS_FreeValue(&g_ctx, getter);
    JS_FreeValue(&g_ctx, setter);
    return ok ? 1 : -1;
}

extern "C" void *lre_realloc(void *, void *p, size_t n) { return realloc(p, n); }   /* libregexp's allocator hook (quickjs.c defines it) */
extern "C" JSAtom JS_DupAtom(JSContext *, JSAtom a) { return a; }      /* atoms are interned for the life of the module */
extern "C" int JS_PreventExtensions(JSContext *, JSValueConst obj) {
    napi_value recv, o, r;
    if (!obj_of(g_env, obj, &o)) return -1;
    napi_value f = js_global_fn(g_env, "Object", "preventExtensions", &recv);
    return napi_call_function(g_env, recv, f, 1, &o, &r) == napi_ok ? 1 : -1;
}

/* ------------------------------- module-system plumbing: only what is needed for a module to LOAD */

extern "C" int JS_IsRegisteredClass(JSRuntime *, JSClassID id) { return id < g_classes.size() && !g_classes[id].name.empty(); }
extern "C" JS_BOOL JS_IsConstructor(JSContext *c, JSValueConst v) { return JS_IsFunction(c, v); }   /* N-API cannot tell */
extern "C" void JS_FreeAtomRT(JSRuntime *, JSAtom) {}
extern "C" size_t js_malloc_usable_size(JSContext *, const void *p) { return malloc_usable_size((void *)p); }
extern "C" size_t js_malloc_usable_size_rt(JSRuntime *, const void *p) { return malloc_usable_size((void *)p); }

extern "C" JSValue JS_JSONStringify(JSContext *, JSValueConst obj, JSValueConst replacer, JSValueConst space) {
    napi_value recv, args[3] = { to_napi(g_env, obj), to_napi(g_env, replacer), to_napi(g_env, space) }, r;
    napi_value f = js_global_fn(g_env, "JSON", "stringify", &recv);
    return call_result(napi_call_function(g_env, recv, f, 3, args, &r), r);
}

extern "C" uint8_t *js_load_file(JSContext *ctx, size_t *plen, const char *filename) {
    FILE *f = fopen(filename, "rb");
    if (!f) return nullptr;
    fseek(f, 0, SEEK_END);
    long n = ftell(f);
    rewind(f);
    uint8_t *buf = (uint8_t *)js_malloc(ctx, n + 1);
    if (!buf || fread(buf, 1, n, f) != (size_t)n) { fclose(f); free(buf); return nullptr; }
    fclose(f);
    buf[n] = 0;
    *plen = n;
    return buf;
}

/* ES modules are the host runtime's business here: these load but say so when called */
extern "C" int js_module_set_import_meta(JSContext *, JSValueConst, JS_BOOL, JS_BOOL) { return 0; }
extern "C" JSValue JS_EvalFunction(JSContext *c, JSValue fun) {
    JS_FreeValue(c, fun);
    return JS_ThrowInternalError(c, "JS_EvalFunction: module evaluation is not supported by the N-API adapter");
}
/* JS_LoadModule(base, name) answers a promise of the module namespace. Callers that cannot run jobs (lws's os lookup)
   need it settled at once, but a module Bun's plugin loaded counts as async for require(): so the host (matrix/hooks/
   bun-plugin.js) has the namespaces of os and std ready in globalThis.qjsNs, keyed by file, and maps the QuickJS names
   ("os", "std", "lws/context.js") to files with globalThis.qjsResolve. Anything else goes through require(), then import(). */
static napi_ref g_load_module = nullptr;
extern "C" JSValue JS_LoadModule(JSContext *c, const char *basename, const char *filename) {
    static const char helper[] =
        "(name, base, resolve, reject) => {"
        " const f = globalThis.qjsResolve?.(name) ?? name;"
        " const abs = base && base.startsWith('/') ? base : process.cwd() + '/' + (base ?? '.') + '/x.js';"
        " if (globalThis.qjsNs?.[f]) return resolve(globalThis.qjsNs[f]);"
        " try { resolve(process.getBuiltinModule('node:module').createRequire(abs)(f)); }"
        " catch (e) {"
        "  if (e && e.code === 'ERR_REQUIRE_ASYNC_MODULE') import(f).then(resolve, reject); else reject(e);"
        " } }";
    napi_value fn, args[4], undef, r;
    if (!g_load_module) {
        napi_value src;
        napi_create_string_utf8(g_env, helper, sizeof helper - 1, &src);
        if (napi_run_script(g_env, src, &fn) != napi_ok) return fail(g_env, "JS_LoadModule: helper failed");
        napi_create_reference(g_env, fn, 1, &g_load_module);
    }
    JSValue rf[2], promise = JS_NewPromiseCapability(c, rf);
    if (JS_IsException(promise)) return promise;
    napi_get_reference_value(g_env, g_load_module, &fn);
    napi_get_undefined(g_env, &undef);
    napi_create_string_utf8(g_env, filename, NAPI_AUTO_LENGTH, &args[0]);
    napi_create_string_utf8(g_env, basename ? basename : ".", NAPI_AUTO_LENGTH, &args[1]);
    args[2] = to_napi(g_env, rf[0]);
    args[3] = to_napi(g_env, rf[1]);
    napi_call_function(g_env, undef, fn, 4, args, &r);
    JS_FreeValue(c, rf[0]);
    JS_FreeValue(c, rf[1]);
    return promise;
}

extern "C" int JS_ToInt64Clamp(JSContext *c, int64_t *pres, JSValueConst v, int64_t min, int64_t max, int64_t neg_offset) {
    if (JS_ToInt64(c, pres, v) < 0) return -1;
    if (*pres < 0) *pres += neg_offset;
    if (*pres < min) *pres = min; else if (*pres > max) *pres = max;
    return 0;
}

extern "C" JSValue JS_ParseJSON(JSContext *, const char *buf, size_t len, const char *) {
    napi_value recv, s, r;
    napi_create_string_utf8(g_env, buf, len, &s);
    napi_value f = js_global_fn(g_env, "JSON", "parse", &recv);
    return call_result(napi_call_function(g_env, recv, f, 1, &s, &r), r);
}

/* bytecode is engine specific: nothing to read here */
extern "C" JSValue JS_ReadObject(JSContext *c, const uint8_t *, size_t, int) {
    return JS_ThrowInternalError(c, "JS_ReadObject: QuickJS bytecode is not supported by the N-API adapter");
}
extern "C" int JS_ResolveModule(JSContext *c, JSValueConst) {
    JS_ThrowInternalError(c, "JS_ResolveModule: module loading is not supported by the N-API adapter");
    return -1;
}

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
    /* the API takes ownership of val.  Some modules (qjs-opencv js_barcode_detector.cpp:274) export one
       value under two names with a single reference, which real QuickJS survives; give such a value the
       second reference it is missing, or freeing the exports twice frees the box twice */
    if (JS_VALUE_HAS_REF_COUNT(val))
        for (auto &o : m->exports)
            if (o.first != name && JS_VALUE_HAS_REF_COUNT(o.second) && JS_VALUE_GET_PTR(o.second) == JS_VALUE_GET_PTR(val))
                JS_DupValue(&g_ctx, val);
    for (auto &e : m->exports)
        if (e.first == name) { JS_FreeValue(&g_ctx, e.second); e.second = val; return 0; }
    JS_FreeValue(&g_ctx, val);
    return -1;
}
extern "C" JSAtom JS_GetModuleName(JSContext *, JSModuleDef *m) { return atom_str(m->name.data(), m->name.size()); }
extern "C" int JS_AddModuleExportList(JSContext *c, JSModuleDef *m, const JSCFunctionListEntry *tab, int len) {
    for (int i = 0; i < len; i++) JS_AddModuleExport(c, m, tab[i].name);
    return 0;
}
extern "C" int JS_SetModuleExportList(JSContext *c, JSModuleDef *m, const JSCFunctionListEntry *tab, int len) {
    for (int i = 0; i < len; i++) {
        napi_value v;
        if (!value_from_entry(g_env, &tab[i], &v)) return -1;
        JS_SetModuleExport(c, m, tab[i].name, from_napi(g_env, v));
    }
    return 0;
}

#ifdef QJS_LOADER
/* Loader mode: no module is linked in.  load(path) dlopen()s an unmodified, prebuilt QuickJS module
   (it only exports js_init_module and leaves JS_* undefined) and returns its exports.
   Two linking facts make this work:
   - the shim must be visible to the module's symbol lookup: Bun/Deno dlopen the .node RTLD_LOCAL, so
     we promote our own mapping to RTLD_GLOBAL first (RTLD_NOLOAD);
   - the module has DT_NEEDED libquickjs.so.N: this library is built with that SONAME, so glibc
     reuses it and the real QuickJS is never loaded; a JS_* function we do not implement then
     fails at dlopen() with "undefined symbol", instead of binding to the real QuickJS and crashing. */
static napi_value js_load(napi_env env, napi_callback_info info) {
    g_env = env;
    size_t argc = 2; napi_value argv[2];
    napi_get_cb_info(env, info, &argc, argv, nullptr, nullptr);
    char path[4096], name[256] = "";
    size_t n;
    if (argc < 1 || napi_get_value_string_utf8(env, argv[0], path, sizeof path, &n) != napi_ok) {
        napi_throw_type_error(env, nullptr, "load(path [, name]): path must be a string");
        return nullptr;
    }
    static bool promoted;
    if (!promoted) {
        Dl_info di;
        if (dladdr((void *)&js_load, &di)) dlopen(di.dli_fname, RTLD_NOW | RTLD_GLOBAL | RTLD_NOLOAD);
        promoted = true;
    }
    if (argc > 1 && napi_get_value_string_utf8(env, argv[1], name, sizeof name, &n) == napi_ok) {}
    else {
        const char *b = strrchr(path, '/'); b = b ? b + 1 : path;
        strncpy(name, b, sizeof name - 1);
        if (char *dot = strrchr(name, '.')) *dot = 0;
    }
    void *h = dlopen(path, RTLD_NOW | RTLD_LOCAL);
    if (!h) { napi_throw_error(env, nullptr, dlerror()); return nullptr; }
    JSModuleDef *(*init)(JSContext *, const char *) = (JSModuleDef *(*)(JSContext *, const char *))dlsym(h, "js_init_module");
    if (!init) { napi_throw_error(env, nullptr, "no js_init_module in module"); return nullptr; }

    size_t mark = g_scoped.size();
    napi_value exports;
    napi_create_object(env, &exports);
    JSModuleDef *m = init(&g_ctx, name);
    if (!m || m->init(&g_ctx, m) < 0) {
        fail(env, "module init failed");
        scope_end(env, mark);
        return nullptr;
    }
    for (auto &e : m->exports) {
        if (getenv("QJS_ADAPTER_DEBUG")) fprintf(stderr, "[adapter] export %s tag=%d\n", e.first.c_str(), (int)JS_VALUE_GET_TAG(e.second));
        /* not freed: the module's own statics may alias the export, as a QuickJS module def keeps it alive */
        napi_set_named_property(env, exports, e.first.c_str(), to_napi(env, e.second));
    }
    delete m;
    scope_end(env, mark);
    return exports;
}


/* ---- fd readiness for the os shim (matrix/shims/os.mjs): setReadHandler / setWriteHandler ----
   Bun gives a net.Socket made from an fd no handle to poll, so readiness comes from here: one watcher thread runs
   poll(2) over every watched fd (ONE entry per fd, its mask the OR of read=1 and write=2, so a read and a write handler
   on the same fd never register twice) and hands each ready fd to the JS dispatcher on the main thread. Level-triggered
   as QuickJS's loop is: an fd is not polled again until its dispatch ran, and fires again while still ready. The fd
   belongs to the caller and is never closed here. */
#include <poll.h>
#include <unistd.h>
#include <fcntl.h>
#include <mutex>
#include <thread>

struct FdWatch { int fd; int mask; bool pending; };
struct FdEvent { int fd; int ready; };
static std::mutex g_fdm;
static std::vector<FdWatch> g_fdw;
static int g_wake[2] = {-1, -1};
static bool g_thread_started = false, g_tsfn_ref = false;
static napi_threadsafe_function g_tsfn = nullptr;

static void fd_wake() { if (g_wake[1] >= 0) { char c = 1; (void)!write(g_wake[1], &c, 1); } }

static void fd_thread() {
    for (;;) {
        std::vector<pollfd> pf;
        pf.push_back({g_wake[0], POLLIN, 0});
        {
            std::lock_guard<std::mutex> l(g_fdm);
            for (auto &w : g_fdw)
                if (!w.pending && w.mask) pf.push_back({w.fd, (short)(((w.mask & 1) ? POLLIN : 0) | ((w.mask & 2) ? POLLOUT : 0)), 0});
        }
        if (poll(pf.data(), pf.size(), -1) < 0) continue;
        if (pf[0].revents) { char b[64]; while (read(g_wake[0], b, sizeof b) > 0) {} }
        for (size_t i = 1; i < pf.size(); i++) {
            if (!pf[i].revents) continue;
            int ready = 0, ev = pf[i].revents;
            if (ev & (POLLIN | POLLHUP | POLLERR)) ready |= 1;
            if (ev & (POLLOUT | POLLERR)) ready |= 2;
            if (ev & POLLNVAL) ready |= 4;
            {
                std::lock_guard<std::mutex> l(g_fdm);
                bool found = false;
                for (auto &w : g_fdw)
                    if (w.fd == pf[i].fd && !w.pending) { w.pending = found = true; }
                if (!found) continue;
            }
            napi_call_threadsafe_function(g_tsfn, new FdEvent{pf[i].fd, ready}, napi_tsfn_nonblocking);
        }
    }
}

static void fd_dispatch(napi_env env, napi_value js_cb, void *, void *data) {
    FdEvent *e = (FdEvent *)data;
    if (env && js_cb) {
        napi_value args[2], undef, r;
        napi_create_int32(env, e->fd, &args[0]);
        napi_create_int32(env, e->ready, &args[1]);
        napi_get_undefined(env, &undef);
        if (napi_call_function(env, undef, js_cb, 2, args, &r) != napi_ok) {
            bool pending = false;
            napi_is_exception_pending(env, &pending);
            if (pending) { napi_value ex; napi_get_and_clear_last_exception(env, &ex); napi_fatal_exception(env, ex); }
        }
    }
    {
        std::lock_guard<std::mutex> l(g_fdm);
        for (auto &w : g_fdw) if (w.fd == e->fd) w.pending = false;
    }
    delete e;
    fd_wake();
}

/* fdInit(dispatch(fd, ready)): ready bits 1 readable (or hangup/error), 2 writable (or error), 4 invalid fd */
static napi_value js_fd_init(napi_env env, napi_callback_info info) {
    size_t argc = 1; napi_value argv[1], name;
    napi_get_cb_info(env, info, &argc, argv, nullptr, nullptr);
    if (g_tsfn) return nullptr;
    napi_create_string_utf8(env, "qjs-fd-watch", NAPI_AUTO_LENGTH, &name);
    if (napi_create_threadsafe_function(env, argv[0], nullptr, name, 0, 1, nullptr, nullptr, nullptr, fd_dispatch, &g_tsfn) != napi_ok) {
        napi_throw_error(env, nullptr, "fdInit: cannot create the dispatcher");
        return nullptr;
    }
    napi_unref_threadsafe_function(env, g_tsfn);
    return nullptr;
}

/* fdPipe() -> [read, write]: an anonymous blocking pipe (Node has none; the child of exec() gets one end as its stdin) */
static napi_value js_fd_pipe(napi_env env, napi_callback_info) {
    int p[2];
    napi_value arr, v;
    if (pipe2(p, O_CLOEXEC) != 0) return nullptr;
    napi_create_array_with_length(env, 2, &arr);
    for (uint32_t i = 0; i < 2; i++) { napi_create_int32(env, p[i], &v); napi_set_element(env, arr, i, v); }
    return arr;
}

/* fdWatch(fd, mask): mask 1 read, 2 write, 0 stops watching; the loop stays alive while any fd is watched */
static napi_value js_fd_watch(napi_env env, napi_callback_info info) {
    size_t argc = 2; napi_value argv[2];
    int32_t fd = -1, mask = 0;
    napi_get_cb_info(env, info, &argc, argv, nullptr, nullptr);
    napi_get_value_int32(env, argv[0], &fd);
    napi_get_value_int32(env, argv[1], &mask);
    if (!g_tsfn) { napi_throw_error(env, nullptr, "fdWatch: fdInit first"); return nullptr; }
    if (!g_thread_started) {
        if (pipe2(g_wake, O_NONBLOCK | O_CLOEXEC) != 0) { napi_throw_error(env, nullptr, "fdWatch: pipe failed"); return nullptr; }
        g_thread_started = true;
        std::thread(fd_thread).detach();
    }
    bool any;
    {
        std::lock_guard<std::mutex> l(g_fdm);
        size_t i = 0;
        while (i < g_fdw.size() && g_fdw[i].fd != fd) i++;
        if (!mask) { if (i < g_fdw.size()) g_fdw.erase(g_fdw.begin() + i); }
        else if (i < g_fdw.size()) g_fdw[i].mask = mask;
        else g_fdw.push_back({fd, mask, false});
        any = !g_fdw.empty();
    }
    if (any && !g_tsfn_ref) { napi_ref_threadsafe_function(env, g_tsfn); g_tsfn_ref = true; }
    else if (!any && g_tsfn_ref) { napi_unref_threadsafe_function(env, g_tsfn); g_tsfn_ref = false; }
    fd_wake();
    return nullptr;
}

extern "C" napi_value napi_register_module_v1(napi_env env, napi_value exports) {
    g_env = env;
    napi_value fn;
    napi_create_function(env, "load", NAPI_AUTO_LENGTH, js_load, nullptr, &fn);
    napi_set_named_property(env, exports, "load", fn);
    napi_create_function(env, "fdInit", NAPI_AUTO_LENGTH, js_fd_init, nullptr, &fn);
    napi_set_named_property(env, exports, "fdInit", fn);
    napi_create_function(env, "fdWatch", NAPI_AUTO_LENGTH, js_fd_watch, nullptr, &fn);
    napi_set_named_property(env, exports, "fdWatch", fn);
    napi_create_function(env, "fdPipe", NAPI_AUTO_LENGTH, js_fd_pipe, nullptr, &fn);
    napi_set_named_property(env, exports, "fdPipe", fn);
    return exports;
}
#else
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
#endif
