/* QuickJS C API on JavaScriptCore: the unmodified quickjs.h, so a QuickJS C
 * module (examples/point.c, quickjs-libc.c) links against this library and
 * runs on the JSCOnly engine built by ../build-jsc.sh.
 *
 * JSValue stays QuickJS's 16-byte struct, the design of sm-qjs-wrap.cpp:
 *   - scalars are unboxed
 *   - objects, strings, bigints and symbols point to a refcounted Box,
 *     refcount at ptr-4 where the header's inline JS_DupValue and
 *     JS_FreeValue expect it
 *   - a Box protects one JSValueRef (JSValueProtect)
 *
 * This file uses the public C API only. What the C API lacks sits in two
 * places:
 *   - jsc-qjs-glue.cpp (WebKit internals): a global object with the ES
 *     module hooks, the module loader entry points, promise state
 *   - a JS prelude (PRELUDE below): property definition with flags,
 *     Reflect calls, constructors that see new.target, JSON with replacer
 *
 * A C function is a callback object (a JSClass with private data) whose
 * prototype is Function.prototype. A constructor is a JS function made by
 * the prelude that passes new.target to that callback, so class extends and
 * new_target.prototype work like in QuickJS.
 *
 * Not supported: QuickJS bytecode, os.Worker, the interrupt handler,
 * JS_DetachArrayBuffer, define_own_property of exotic classes, memory
 * statistics.
 */
#include <JavaScriptCore/JavaScript.h>

#include <malloc.h>
#include <cmath>
#include <cstdarg>
#include <cstdio>
#include <cstdlib>
#include <cstring>
#include <string>
#include <unordered_map>
#include <vector>

#include "quickjs.h"
#include "jsc-qjs-glue.h"

/* ------------------------------------------------------------------ types */

enum { LIVE, FINAL };

struct Body {
    int kind;
    JSValueRef val;                 /* LIVE, protected */
    JSClassID fin_id;               /* FINAL: what a finalizer may look at */
    void *fin_opaque;
};
struct Box { int32_t pad; int32_t rc; Body b; };    /* b at offset 8 */

/* the private data of every class object */
struct ObjData { JSClassID id; void *opaque; };

struct ClassInfo {
    std::string name;
    JSClassFinalizer *fin = nullptr;
    JSClassCall *call = nullptr;
    JSValue proto = JS_UNDEFINED;     /* owned reference, like class_proto[] */
    const JSClassExoticMethods *exotic = nullptr;
    bool registered = false;
    JSClassRef cls = nullptr;
};

struct JSContext;
struct JSRuntime {
    void *opaque;
    JSContextGroupRef group;
    JSGlobalContextRef root;          /* protects every Box */
    JSContext *cur;
    JSValueRef exc;                   /* the pending exception, protected, or null */
};
struct JSContext {
    JSRuntime *rt;
    void *opaque;
    JSGlobalContextRef g;
    JSObjectRef h;                    /* the prelude object, protected */
    JSObjectRef fproto;               /* Function.prototype, protected */
    int ref = 1;                      /* JS_DupContext/JS_FreeContext count, the last free destroys */
};

struct FnRec {
    void *fp;
    int cproto;     /* 100: JS_NewCFunctionData, 101: a job */
    int length;
    int magic;
    JSContext *ctx;
    std::vector<JSValue> data;
};

/* a module is either a C module (JS_NewCModule, exports set by its init)
   or a source module. A C module becomes a source module that re-exports
   what its init made */
struct JSModuleDef {
    std::string name;
    std::string src;
    JSModuleInitFunc *init = nullptr;
    std::vector<std::pair<std::string, JSValue>> exports;
    bool is_c = false, inited = false;
    int status = JS_MODULE_STATUS_UNLINKED;
    size_t id = 0;
    JSValue exports_obj = JS_UNDEFINED;
    JSValue meta = JS_UNDEFINED;
    JSValue priv = JS_UNDEFINED;
};
/* a JSValue of tag JS_TAG_MODULE points at the JSModuleDef, with the
   refcount the header's inline JS_DupValue and JS_FreeValue look for */
struct ModHdr { int32_t pad; int32_t rc; JSModuleDef m; };
static std::vector<JSModuleDef *> g_modules;
static std::unordered_map<std::string, JSModuleDef *> g_mod_by_name;
static JSModuleDef *module_new(const std::string &name) {
    ModHdr *h = new ModHdr;
    h->pad = 0;
    h->rc = 1;
    h->m.name = name;
    h->m.id = g_modules.size();
    g_modules.push_back(&h->m);
    return &h->m;
}

static JSRuntime *g_rt;                       /* the one live runtime */
static JSContext *g_cur;                      /* last context entered */
static bool g_alive;
static std::vector<ClassInfo> g_classes(1);
static JSClassID g_next_class_id = 1;
static JSClassRef g_fn_class;

static Box *box_of(void *p) { return (Box *)((char *)p - 8); }

#define ENTER(ctx) (g_cur = (ctx))
#define CX(ctx) ((ctx)->g)

/* a UTF-8 string as a JSStringRef, released at the end of the scope */
struct S {
    JSStringRef s;
    S(const char *p, size_t n) {
        if (!memchr(p, 0, n)) { std::string t(p, n); s = JSStringCreateWithUTF8CString(t.c_str()); return; }
        /* an embedded NUL would end a C string: decode the UTF-8 here (a bad sequence becomes U+FFFD) */
        std::vector<JSChar> u;
        for (size_t i = 0; i < n;) {
            unsigned char c = p[i];
            uint32_t cp = 0xFFFD;
            size_t len = c < 0x80 ? 1 : (c >> 5) == 6 ? 2 : (c >> 4) == 14 ? 3 : (c >> 3) == 30 ? 4 : 1;
            if (len == 1) { if (c < 0x80) cp = c; }
            else if (i + len <= n) {
                cp = c & (0xFF >> (len + 1));
                for (size_t k = 1; k < len && cp != 0xFFFD; k++) {
                    if ((p[i + k] & 0xC0) != 0x80) cp = 0xFFFD; else cp = (cp << 6) | (p[i + k] & 0x3F);
                }
            }
            i += len;
            if (cp >= 0x10000 && cp <= 0x10FFFF) { cp -= 0x10000; u.push_back((JSChar)(0xD800 + (cp >> 10))); u.push_back((JSChar)(0xDC00 + (cp & 0x3FF))); }
            else u.push_back((JSChar)(cp > 0x10FFFF ? 0xFFFD : cp));
        }
        s = JSStringCreateWithCharacters(u.data(), u.size());
    }
    explicit S(const char *p) { s = JSStringCreateWithUTF8CString(p); }
    explicit S(const std::string &t) { s = JSStringCreateWithUTF8CString(t.c_str()); }
    ~S() { JSStringRelease(s); }
    operator JSStringRef() const { return s; }
};

static std::string utf8_of(JSStringRef s) {
    size_t cap = JSStringGetMaximumUTF8CStringSize(s);
    std::string out(cap, '\0');
    size_t n = JSStringGetUTF8CString(s, &out[0], cap);
    out.resize(n ? n - 1 : 0);
    return out;
}

/* ------------------------------------------------------------ conversions */

static JSValue box_new(JSContext *ctx, int tag, JSValueRef v) {
    Box *b = new Box;
    b->pad = 0;
    b->rc = 1;
    b->b.kind = LIVE;
    b->b.val = v;
    JSValueProtect(ctx->rt->root, v);
    b->b.fin_id = 0;
    b->b.fin_opaque = nullptr;
    return JS_MKPTR(tag, &b->b);
}

static JSValue from_jsc(JSContext *ctx, JSValueRef v) {
    if (!v) return JS_UNDEFINED;
    JSContextRef cx = CX(ctx);
    switch (JSValueGetType(cx, v)) {
    case kJSTypeUndefined: return JS_UNDEFINED;
    case kJSTypeNull:      return JS_NULL;
    case kJSTypeBoolean:   return JS_NewBool(ctx, JSValueToBoolean(cx, v));
    case kJSTypeNumber: {
        double d = JSValueToNumber(cx, v, nullptr);
        if (d >= INT32_MIN && d <= INT32_MAX && d == (double)(int32_t)d && !(d == 0 && std::signbit(d)))
            return JS_NewInt32(ctx, (int32_t)d);
        return JS_NewFloat64(ctx, d);
    }
    case kJSTypeString:    return box_new(ctx, JS_TAG_STRING, v);
    case kJSTypeSymbol:    return box_new(ctx, JS_TAG_SYMBOL, v);
    case kJSTypeBigInt:    return box_new(ctx, JS_TAG_BIG_INT, v);
    case kJSTypeObject:    return box_new(ctx, JS_TAG_OBJECT, v);
    }
    return JS_UNDEFINED;
}

/* the value as JavaScriptCore sees it */
static JSValueRef to_jsc(JSContext *ctx, JSValueConst v) {
    JSContextRef cx = CX(ctx);
    switch (JS_VALUE_GET_TAG(v)) {
    case JS_TAG_INT:     return JSValueMakeNumber(cx, JS_VALUE_GET_INT(v));
    case JS_TAG_FLOAT64: return JSValueMakeNumber(cx, JS_VALUE_GET_FLOAT64(v));
    case JS_TAG_BOOL:    return JSValueMakeBoolean(cx, JS_VALUE_GET_BOOL(v));
    case JS_TAG_NULL:    return JSValueMakeNull(cx);
    case JS_TAG_STRING:
    case JS_TAG_BIG_INT:
    case JS_TAG_SYMBOL:
    case JS_TAG_OBJECT: {
        Box *b = box_of(JS_VALUE_GET_PTR(v));
        return b->b.val ? b->b.val : JSValueMakeUndefined(cx);
    }
    default:             return JSValueMakeUndefined(cx);
    }
}

/* last JS_FreeValue: the header's inline code calls this when rc reaches 0 */
extern "C" void __JS_FreeValue(JSContext *, JSValue v) {
    if (JS_VALUE_GET_TAG(v) == JS_TAG_MODULE) return;       /* owned by the runtime */
    Box *b = box_of(JS_VALUE_GET_PTR(v));
    if (b->b.kind == FINAL) return;
    if (g_alive) JSValueUnprotect(g_rt->root, b->b.val);
    delete b;
}
extern "C" void __JS_FreeValueRT(JSRuntime *, JSValue v) { __JS_FreeValue(nullptr, v); }

static bool is_obj(JSValueConst v) { return JS_VALUE_GET_TAG(v) == JS_TAG_OBJECT; }

/* ------------------------------------------------------------ exceptions */

static void set_pending(JSContext *ctx, JSValueRef e) {
    JSRuntime *rt = ctx->rt;
    if (rt->exc) JSValueUnprotect(rt->root, rt->exc);
    rt->exc = e;
    if (e) JSValueProtect(rt->root, e);
}

/* a failed engine call: its exception is in exc, or make one */
static JSValue fail(JSContext *ctx, JSValueRef exc, const char *msg) {
    if (exc) set_pending(ctx, exc);
    else if (!ctx->rt->exc) {
        S m(msg);
        JSValueRef a[1] = { JSValueMakeString(CX(ctx), m) };
        JSValueRef e = nullptr;
        JSObjectRef err = JSObjectMakeError(CX(ctx), 1, a, &e);
        set_pending(ctx, err);
    }
    return JS_EXCEPTION;
}

static JSValue throw_named(JSContext *ctx, const char *name, const char *fmt, va_list ap) {
    ENTER(ctx);
    char buf[512];
    vsnprintf(buf, sizeof buf, fmt, ap);
    if (getenv("QJS_ADAPTER_DEBUG")) fprintf(stderr, "[adapter] throw %s: %s\n", name, buf);
    JSContextRef cx = CX(ctx);
    S m(buf);
    JSValueRef a[1] = { JSValueMakeString(cx, m) }, e = nullptr;
    JSObjectRef err = nullptr;
    JSObjectRef global = JSContextGetGlobalObject(cx);
    S nm(!strcmp(name, "InternalError") ? "Error" : name);
    JSValueRef ctor = JSObjectGetProperty(cx, global, nm, &e);
    if (ctor && JSValueIsObject(cx, ctor)) err = JSObjectCallAsConstructor(cx, (JSObjectRef)ctor, 1, a, &e);
    if (!err) err = JSObjectMakeError(cx, 1, a, &e);
    if (!strcmp(name, "InternalError")) {
        S k("name"), v(name);
        JSObjectSetProperty(cx, err, k, JSValueMakeString(cx, v), kJSPropertyAttributeDontEnum, &e);
    }
    set_pending(ctx, err);
    return JS_EXCEPTION;
}

extern "C" JSValue JS_ThrowTypeError(JSContext *c, const char *fmt, ...) {
    va_list ap; va_start(ap, fmt); JSValue r = throw_named(c, "TypeError", fmt, ap); va_end(ap); return r;
}
extern "C" JSValue JS_ThrowRangeError(JSContext *c, const char *fmt, ...) {
    va_list ap; va_start(ap, fmt); JSValue r = throw_named(c, "RangeError", fmt, ap); va_end(ap); return r;
}
extern "C" JSValue JS_ThrowSyntaxError(JSContext *c, const char *fmt, ...) {
    va_list ap; va_start(ap, fmt); JSValue r = throw_named(c, "SyntaxError", fmt, ap); va_end(ap); return r;
}
extern "C" JSValue JS_ThrowReferenceError(JSContext *c, const char *fmt, ...) {
    va_list ap; va_start(ap, fmt); JSValue r = throw_named(c, "ReferenceError", fmt, ap); va_end(ap); return r;
}
extern "C" JSValue JS_ThrowInternalError(JSContext *c, const char *fmt, ...) {
    va_list ap; va_start(ap, fmt); JSValue r = throw_named(c, "InternalError", fmt, ap); va_end(ap); return r;
}
extern "C" JSValue JS_ThrowOutOfMemory(JSContext *c) { return JS_ThrowInternalError(c, "out of memory"); }

extern "C" JSValue JS_Throw(JSContext *ctx, JSValue obj) {
    ENTER(ctx);
    set_pending(ctx, to_jsc(ctx, obj));
    JS_FreeValue(ctx, obj);
    return JS_EXCEPTION;
}

extern "C" JSValue JS_GetException(JSContext *ctx) {
    ENTER(ctx);
    JSValueRef e = ctx->rt->exc;
    if (!e) return JS_NULL;
    JSValue r = from_jsc(ctx, e);
    set_pending(ctx, nullptr);
    return r;
}

extern "C" JS_BOOL JS_HasException(JSContext *ctx) { return ctx->rt->exc != nullptr; }

extern "C" JSValue JS_NewError(JSContext *ctx) {
    ENTER(ctx);
    JSValueRef e = nullptr;
    JSObjectRef err = JSObjectMakeError(CX(ctx), 0, nullptr, &e);
    return err ? from_jsc(ctx, err) : JS_EXCEPTION;
}

/* a failed native function: the pending exception goes back to the engine */
static JSValueRef rethrow(JSContext *ctx, JSValueRef *exception, const char *dflt) {
    if (ctx->rt->exc) {
        *exception = ctx->rt->exc;
        JSValueProtect(ctx->rt->root, *exception);    /* survives until the engine took it */
        set_pending(ctx, nullptr);
    } else {
        S m(dflt);
        JSValueRef a[1] = { JSValueMakeString(CX(ctx), m) }, e = nullptr;
        *exception = JSObjectMakeError(CX(ctx), 1, a, &e);
    }
    return nullptr;
}

/* -------------------------------------------------------------- allocation */

extern "C" void *js_malloc(JSContext *, size_t n) { return malloc(n ? n : 1); }
extern "C" void *js_mallocz(JSContext *, size_t n) { return calloc(1, n ? n : 1); }
extern "C" void *js_realloc(JSContext *, void *p, size_t n) { return realloc(p, n ? n : 1); }
extern "C" void js_free(JSContext *, void *p) { free(p); }
extern "C" char *js_strdup(JSContext *, const char *s) { return strdup(s); }
extern "C" char *js_strndup(JSContext *, const char *s, size_t n) { return strndup(s, n); }
extern "C" void *js_malloc_rt(JSRuntime *, size_t n) { return malloc(n ? n : 1); }
extern "C" void *js_mallocz_rt(JSRuntime *, size_t n) { return calloc(1, n ? n : 1); }
extern "C" void *js_realloc_rt(JSRuntime *, void *p, size_t n) { return realloc(p, n ? n : 1); }
extern "C" void js_free_rt(JSRuntime *, void *p) { free(p); }
extern "C" size_t js_malloc_usable_size(JSContext *, const void *p) { return malloc_usable_size((void *)p); }
extern "C" size_t js_malloc_usable_size_rt(JSRuntime *, const void *p) { return malloc_usable_size((void *)p); }
extern "C" void *lre_realloc(void *, void *p, size_t n) { return realloc(p, n); }
/* libregexp asks its embedder for these: no stack probe, no timeout */
extern "C" int lre_check_stack_overflow(void *, size_t) { return 0; }
extern "C" int lre_check_timeout(void *) { return 0; }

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

/* ------------------------------------------------------ the JS prelude */

/* what the C API cannot do, as one object of functions. Flags of def: 1 writable, 2 enumerable, 4 configurable.
   keys flags: 1 strings, 2 symbols, 4 enumerable only */
static const char PRELUDE[] =
"(function () {\n"
"  const O = Object, R = Reflect;\n"
"  return {\n"
"    mkctor(nat, len, name, mode) {\n"
"      const F = function (...a) {\n"
"        const nt = new.target;\n"
"        if (nt === undefined && mode === 0) throw new TypeError('must be called with new');\n"
"        return nat(nt, this, a);\n"
"      };\n"
"      O.defineProperty(F, 'length', { value: len, configurable: true });\n"
"      O.defineProperty(F, 'name', { value: name, configurable: true });\n"
"      return F;\n"
"    },\n"
"    def(o, k, v, f) { return R.defineProperty(o, k, { value: v, writable: !!(f & 1), enumerable: !!(f & 2), configurable: !!(f & 4) }); },\n"
"    defgs(o, k, g, s, f) { return R.defineProperty(o, k, { get: g, set: s, enumerable: !!(f & 2), configurable: !!(f & 4) }); },\n"
"    keys(o, f) {\n"
"      const out = [], en = [];\n"
"      for (const k of R.ownKeys(o)) {\n"
"        if (typeof k === 'symbol' ? !(f & 2) : !(f & 1)) continue;\n"
"        const d = R.getOwnPropertyDescriptor(o, k), e = !!(d && d.enumerable);\n"
"        if ((f & 4) && !e) continue;\n"
"        out.push(k); en.push(e);\n"
"      }\n"
"      return [out, en];\n"
"    },\n"
"    proto: o => R.getPrototypeOf(o),\n"
"    setproto: (o, p) => R.setPrototypeOf(o, p),\n"
"    isext: o => R.isExtensible(o),\n"
"    prevext: o => R.preventExtensions(o),\n"
"    rget: (o, k, r) => R.get(o, k, r),\n"
"    rset: (o, k, v, r) => R.set(o, k, v, r),\n"
"    construct: (f, a, nt) => R.construct(f, a, nt),\n"
"    is: (a, b) => O.is(a, b),\n"
"    iserr: v => O.prototype.toString.call(v) === '[object Error]',\n"
"    date: ms => new Date(ms),\n"
"    json: (v, r, s) => JSON.stringify(v, r, s),\n"
"    job: f => { Promise.resolve().then(f); },\n"
"    assign: (t, s) => O.assign(t, s),\n"
"    view: v => ArrayBuffer.isView(v) ? [v.buffer, v.byteOffset, v.byteLength] : null,\n"
"    kind: o => O.prototype.toString.call(o),\n"
"    ta: (name, a) => R.construct(globalThis[name], a),\n"
"  };\n"
"})()";

/* call a prelude function */
static JSValueRef hcall(JSContext *ctx, const char *name, int argc, JSValueRef *argv, JSValueRef *exc) {
    JSContextRef cx = CX(ctx);
    S n(name);
    JSValueRef f = JSObjectGetProperty(cx, ctx->h, n, exc);
    if (!f || !JSValueIsObject(cx, f)) return nullptr;
    return JSObjectCallAsFunction(cx, (JSObjectRef)f, ctx->h, argc, argv, exc);
}

/* ------------------------------------------------------ runtime / context */

static void install_hooks();
static void free_modules();

static void fn_finalize(JSObjectRef o) {
    FnRec *r = (FnRec *)JSObjectGetPrivate(o);
    (void)r;      /* the record lives as long as the process: a function can be called from a finalizer-free world */
}

static JSValueRef fn_call(JSContextRef, JSObjectRef function, JSObjectRef thisObject, size_t argc, const JSValueRef argv[], JSValueRef *exception);

extern "C" JSRuntime *JS_NewRuntime(void) {
    if (g_rt) return nullptr;                 /* one runtime per process */
    JSContextGroupRef group = JSContextGroupCreate();
    JSGlobalContextRef root = JSGlobalContextCreateInGroup(group, nullptr);
    if (!group || !root) return nullptr;
    JSClassDefinition def = kJSClassDefinitionEmpty;
    def.className = "QJSFunction";
    def.attributes = kJSClassAttributeNoAutomaticPrototype;
    def.callAsFunction = fn_call;
    def.finalize = fn_finalize;
    g_fn_class = JSClassCreate(&def);
    g_alive = true;
    install_hooks();
    g_rt = new JSRuntime{nullptr, group, root, nullptr, nullptr};
    return g_rt;
}

extern "C" void JS_FreeRuntime(JSRuntime *rt) {
    if (!rt) return;
    free_modules();
    for (auto &c : g_classes) {
        JS_FreeValue(nullptr, c.proto);
        c.proto = JS_UNDEFINED;
    }
    if (rt->exc) JSValueUnprotect(rt->root, rt->exc);
    g_alive = false;                          /* the VM is not torn down: JavaScriptCore aborts in Heap::shutDown */
    if (g_rt == rt) g_rt = nullptr;
    delete rt;
}

extern "C" void JS_SetRuntimeOpaque(JSRuntime *rt, void *o) { rt->opaque = o; }
extern "C" void *JS_GetRuntimeOpaque(JSRuntime *rt) { return rt->opaque; }
extern "C" void JS_SetContextOpaque(JSContext *c, void *o) { c->opaque = o; }
extern "C" void *JS_GetContextOpaque(JSContext *c) { return c->opaque; }
extern "C" JSRuntime *JS_GetRuntime(JSContext *c) { return c->rt; }
extern "C" JSContext *JS_DupContext(JSContext *c) { c->ref++; return c; }
extern "C" void JS_RunGC(JSRuntime *rt) { qg_gc(rt->root); }
extern "C" void JS_SetMemoryLimit(JSRuntime *, size_t) {}
extern "C" void JS_SetGCThreshold(JSRuntime *, size_t) {}
extern "C" void JS_SetMaxStackSize(JSRuntime *, size_t) {}
extern "C" void JS_UpdateStackTop(JSRuntime *) {}
extern "C" void JS_SetCanBlock(JSRuntime *, JS_BOOL) {}

static JSObjectRef make_fn(JSContext *ctx, void *fp, const char *name, int length, int cproto, int magic, FnRec **out = nullptr);
static JSValue cmod_exports(JSContext *ctx, JSValueConst, int, JSValueConst *, int, JSValue *);

extern "C" JSContext *JS_NewContext(JSRuntime *rt) {
    JSGlobalContextRef g = qg_new_context(rt->group);
    if (!g) return nullptr;
    JSContext *ctx = new JSContext{rt, nullptr, g, nullptr, nullptr};
    rt->cur = g_cur = ctx;
    JSValueRef exc = nullptr;
    S src(PRELUDE);
    S url("qjs:prelude");
    JSValueRef h = JSEvaluateScript(g, src, nullptr, url, 1, &exc);
    if (!h || !JSValueIsObject(g, h)) { delete ctx; return nullptr; }
    ctx->h = (JSObjectRef)h;
    JSValueProtect(rt->root, h);
    JSObjectRef global = JSContextGetGlobalObject(g);
    S fk("Function"), pk("prototype");
    JSValueRef fc = JSObjectGetProperty(g, global, fk, &exc);
    JSValueRef fp = JSObjectGetProperty(g, (JSObjectRef)fc, pk, &exc);
    ctx->fproto = (JSObjectRef)fp;
    JSValueProtect(rt->root, fp);
    /* a generated source module gets the exports of a C module through this */
    JSObjectRef cm = make_fn(ctx, (void *)cmod_exports, "__qjs_jsc_cmod", 1, 100, 0);
    S ck("__qjs_jsc_cmod");
    JSObjectSetProperty(g, global, ck, cm, kJSPropertyAttributeDontEnum, &exc);
    return ctx;
}

extern "C" void JS_FreeContext(JSContext *ctx) {
    if (!ctx) return;
    if (--ctx->ref > 0) return;
    if (g_alive) {
        JSValueUnprotect(ctx->rt->root, ctx->h);
        JSValueUnprotect(ctx->rt->root, ctx->fproto);
        JSGlobalContextRelease(ctx->g);
    }
    if (g_cur == ctx) g_cur = nullptr;
    if (ctx->rt->cur == ctx) ctx->rt->cur = nullptr;
    delete ctx;
}

extern "C" JSValue JS_GetGlobalObject(JSContext *ctx) {
    ENTER(ctx);
    return from_jsc(ctx, JSContextGetGlobalObject(CX(ctx)));
}

/* ------------------------------------------------------------------ atoms */

/* a JSAtom is an index into a table of interned keys: a UTF-8 string, an
   array index or a symbol. The table lives as long as the process */
struct AtomEnt {
    int kind;                                     /* 0 string, 1 index, 2 symbol */
    std::string s;
    uint32_t n;
    JSValueRef sym;
};
static std::vector<AtomEnt> g_atoms(1);           /* 0 = JS_ATOM_NULL */
static std::unordered_map<std::string, JSAtom> g_atom_str;
static std::unordered_map<uint32_t, JSAtom> g_atom_num;

static JSAtom atom_str(const char *p, size_t n) {
    std::string k(p, n);
    auto it = g_atom_str.find(k);
    if (it != g_atom_str.end()) return it->second;
    g_atoms.push_back(AtomEnt{0, k, 0, nullptr});
    return g_atom_str[k] = (JSAtom)(g_atoms.size() - 1);
}
static JSAtom atom_num(uint32_t n) {
    auto it = g_atom_num.find(n);
    if (it != g_atom_num.end()) return it->second;
    g_atoms.push_back(AtomEnt{1, std::string(), n, nullptr});
    return g_atom_num[n] = (JSAtom)(g_atoms.size() - 1);
}
static JSAtom atom_sym(JSContext *ctx, JSValueRef sym) {
    for (size_t i = 1; i < g_atoms.size(); i++)
        if (g_atoms[i].kind == 2 && JSValueIsStrictEqual(CX(ctx), g_atoms[i].sym, sym)) return (JSAtom)i;
    JSValueProtect(ctx->rt->root, sym);
    g_atoms.push_back(AtomEnt{2, std::string(), 0, sym});
    return (JSAtom)(g_atoms.size() - 1);
}
static const AtomEnt &atom_at(JSAtom a) { return g_atoms[a < g_atoms.size() ? a : 0]; }

/* the key of an atom as a JS value: string, number or symbol */
static JSValueRef atom_key(JSContext *ctx, JSAtom a) {
    const AtomEnt &e = atom_at(a);
    if (e.kind == 1) return JSValueMakeNumber(CX(ctx), e.n);
    if (e.kind == 2) return e.sym;
    S s(e.s);
    return JSValueMakeString(CX(ctx), s);
}

/* a canonical array index: digits, no leading zero, below 2^32-1 */
static bool is_index(const std::string &s, uint32_t *out) {
    if (s.empty() || s.size() > 10 || (s.size() > 1 && s[0] == '0')) return false;
    uint64_t n = 0;
    for (char c : s) {
        if (c < '0' || c > '9') return false;
        n = n * 10 + (c - '0');
    }
    if (n > 4294967294ull) return false;
    *out = (uint32_t)n;
    return true;
}

static JSAtom atom_of_string(const std::string &s) {
    uint32_t n;
    return is_index(s, &n) ? atom_num(n) : atom_str(s.data(), s.size());
}

extern "C" JSAtom JS_NewAtomLen(JSContext *, const char *s, size_t n) { return atom_of_string(std::string(s, n)); }
extern "C" JSAtom JS_NewAtom(JSContext *, const char *s) { return atom_of_string(s); }
extern "C" JSAtom JS_NewAtomUInt32(JSContext *, uint32_t n) { return atom_num(n); }
extern "C" JSAtom JS_DupAtom(JSContext *, JSAtom a) { return a; }
extern "C" void JS_FreeAtom(JSContext *, JSAtom) {}
extern "C" void JS_FreeAtomRT(JSRuntime *, JSAtom) {}

extern "C" const char *JS_ToCStringLen2(JSContext *ctx, size_t *plen, JSValueConst v, JS_BOOL);

extern "C" JSAtom JS_ValueToAtom(JSContext *ctx, JSValueConst v) {
    if (JS_VALUE_GET_TAG(v) == JS_TAG_INT && JS_VALUE_GET_INT(v) >= 0) return atom_num(JS_VALUE_GET_INT(v));
    if (JS_VALUE_GET_TAG(v) == JS_TAG_SYMBOL) return atom_sym(ctx, to_jsc(ctx, v));
    size_t n;
    const char *c = JS_ToCStringLen2(ctx, &n, v, 0);
    if (!c) return 0;
    JSAtom a = atom_of_string(std::string(c, n));
    free((void *)c);
    return a;
}

extern "C" const char *JS_AtomToCStringLen(JSContext *, size_t *plen, JSAtom a) {
    const AtomEnt &e = atom_at(a);
    std::string t = e.kind == 1 ? std::to_string(e.n) : e.s;
    if (plen) *plen = t.size();
    return strdup(t.c_str());
}
extern "C" JSValue JS_AtomToValue(JSContext *ctx, JSAtom a) {
    ENTER(ctx);
    return from_jsc(ctx, atom_key(ctx, a));
}
extern "C" JSValue JS_AtomToString(JSContext *ctx, JSAtom a) {
    ENTER(ctx);
    const AtomEnt &e = atom_at(a);
    if (e.kind != 1) return from_jsc(ctx, atom_key(ctx, a));
    S s(std::to_string(e.n));
    return from_jsc(ctx, JSValueMakeString(CX(ctx), s));
}

/* the atom of a property key a hook or the engine hands over */
static JSAtom atom_of_key(JSContext *ctx, JSValueRef k) {
    JSContextRef cx = CX(ctx);
    if (JSValueIsSymbol(cx, k)) return atom_sym(ctx, k);
    if (JSValueIsNumber(cx, k)) {
        double d = JSValueToNumber(cx, k, nullptr);
        if (d >= 0 && d <= 4294967294.0 && d == (double)(uint32_t)d) return atom_num((uint32_t)d);
    }
    JSStringRef s = JSValueToStringCopy(cx, k, nullptr);
    if (!s) return 0;
    std::string t = utf8_of(s);
    JSStringRelease(s);
    return atom_of_string(t);
}

/* -------------------------------------------------------------- primitives */

extern "C" JSValue JS_NewStringLen(JSContext *ctx, const char *s, size_t n) {
    ENTER(ctx);
    S str(s, n);
    return from_jsc(ctx, JSValueMakeString(CX(ctx), str));
}

extern "C" JSValue JS_NewBigInt64(JSContext *ctx, int64_t i) {
    ENTER(ctx);
    JSValueRef e = nullptr;
    JSValueRef v = JSBigIntCreateWithInt64(CX(ctx), i, &e);
    return v ? from_jsc(ctx, v) : fail(ctx, e, "bigint");
}
extern "C" JSValue JS_NewBigUint64(JSContext *ctx, uint64_t i) {
    ENTER(ctx);
    JSValueRef e = nullptr;
    JSValueRef v = JSBigIntCreateWithUInt64(CX(ctx), i, &e);
    return v ? from_jsc(ctx, v) : fail(ctx, e, "bigint");
}
extern "C" int JS_ToBigInt64(JSContext *ctx, int64_t *pres, JSValueConst v) {
    if (JS_VALUE_GET_TAG(v) != JS_TAG_BIG_INT) { JS_ThrowTypeError(ctx, "not a BigInt"); return -1; }
    ENTER(ctx);
    JSValueRef e = nullptr;
    *pres = JSValueToInt64(CX(ctx), to_jsc(ctx, v), &e);
    if (e) { fail(ctx, e, "bigint"); return -1; }
    return 0;
}

extern "C" JSValue JS_NewDate(JSContext *ctx, double ms) {
    ENTER(ctx);
    JSValueRef a[1] = { JSValueMakeNumber(CX(ctx), ms) }, e = nullptr;
    JSObjectRef d = JSObjectMakeDate(CX(ctx), 1, a, &e);
    return d ? from_jsc(ctx, d) : fail(ctx, e, "date");
}

extern "C" const char *JS_ToCStringLen2(JSContext *ctx, size_t *plen, JSValueConst v, JS_BOOL) {
    ENTER(ctx);
    JSValueRef e = nullptr;
    JSStringRef s = JSValueToStringCopy(CX(ctx), to_jsc(ctx, v), &e);
    if (!s) { fail(ctx, e, "cannot convert to string"); return nullptr; }
    std::string t = utf8_of(s);
    JSStringRelease(s);
    char *out = (char *)malloc(t.size() + 1);
    memcpy(out, t.data(), t.size());
    out[t.size()] = 0;
    if (plen) *plen = t.size();
    return out;
}
extern "C" void JS_FreeCString(JSContext *, const char *p) { free((void *)p); }

static bool to_double(JSContext *ctx, JSValueConst v, double *out) {
    switch (JS_VALUE_GET_TAG(v)) {
    case JS_TAG_INT:     *out = JS_VALUE_GET_INT(v); return true;
    case JS_TAG_BOOL:    *out = JS_VALUE_GET_BOOL(v); return true;
    case JS_TAG_FLOAT64: *out = JS_VALUE_GET_FLOAT64(v); return true;
    case JS_TAG_NULL:    *out = 0; return true;
    default: {
        ENTER(ctx);
        JSValueRef e = nullptr;
        double d = JSValueToNumber(CX(ctx), to_jsc(ctx, v), &e);
        if (e) { fail(ctx, e, "cannot convert to number"); return false; }
        *out = d;
        return true;
    }
    }
}

extern "C" int JS_ToFloat64(JSContext *ctx, double *pres, JSValueConst v) { return to_double(ctx, v, pres) ? 0 : -1; }

/* ToInt32: modulo 2^32 */
static int32_t d2i32(double d) {
    if (!std::isfinite(d)) return 0;
    double t = std::trunc(d), m = std::fmod(t, 4294967296.0);
    if (m < 0) m += 4294967296.0;
    return (int32_t)(uint32_t)m;
}

extern "C" int JS_ToInt32(JSContext *ctx, int32_t *pres, JSValueConst v) {
    if (JS_VALUE_GET_TAG(v) == JS_TAG_INT) { *pres = JS_VALUE_GET_INT(v); return 0; }
    double d;
    if (!to_double(ctx, v, &d)) return -1;
    *pres = d2i32(d);
    return 0;
}

extern "C" int JS_ToBool(JSContext *ctx, JSValueConst v) {
    switch (JS_VALUE_GET_TAG(v)) {
    case JS_TAG_BOOL: return JS_VALUE_GET_BOOL(v);
    case JS_TAG_INT:  return JS_VALUE_GET_INT(v) != 0;
    case JS_TAG_NULL:
    case JS_TAG_UNDEFINED: return 0;
    default: ENTER(ctx); return JSValueToBoolean(CX(ctx), to_jsc(ctx, v));
    }
}

extern "C" int JS_ToInt64(JSContext *ctx, int64_t *pres, JSValueConst v) {
    double d;
    if (!to_double(ctx, v, &d)) return -1;
    *pres = std::isnan(d) ? 0 : d >= 9223372036854775807.0 ? INT64_MAX : d <= -9223372036854775808.0 ? INT64_MIN : (int64_t)d;
    return 0;
}
extern "C" int JS_ToInt64Ext(JSContext *c, int64_t *pres, JSValueConst v) { return JS_ToInt64(c, pres, v); }

extern "C" int JS_ToInt64Clamp(JSContext *c, int64_t *pres, JSValueConst v, int64_t min, int64_t max, int64_t neg_offset) {
    if (JS_ToInt64(c, pres, v) < 0) return -1;
    if (*pres < 0) *pres += neg_offset;
    if (*pres < min) *pres = min; else if (*pres > max) *pres = max;
    return 0;
}

extern "C" int JS_ToIndex(JSContext *ctx, uint64_t *pres, JSValueConst v) {
    double d;
    if (!to_double(ctx, v, &d)) return -1;
    if (std::isnan(d)) d = 0;
    d = std::trunc(d);
    if (d < 0 || d > 9007199254740991.0) { JS_ThrowRangeError(ctx, "invalid array index"); return -1; }
    *pres = (uint64_t)d;
    return 0;
}

extern "C" int JS_SameValue(JSContext *ctx, JSValueConst a, JSValueConst b) {
    ENTER(ctx);
    JSValueRef args[2] = { to_jsc(ctx, a), to_jsc(ctx, b) }, e = nullptr;
    JSValueRef r = hcall(ctx, "is", 2, args, &e);
    return r ? JSValueToBoolean(CX(ctx), r) : -1;
}
extern "C" int JS_StrictEq(JSContext *ctx, JSValueConst a, JSValueConst b) {
    ENTER(ctx);
    return JSValueIsStrictEqual(CX(ctx), to_jsc(ctx, a), to_jsc(ctx, b));
}

extern "C" JSValue JS_ToString(JSContext *ctx, JSValueConst v) {
    ENTER(ctx);
    JSValueRef e = nullptr;
    JSStringRef s = JSValueToStringCopy(CX(ctx), to_jsc(ctx, v), &e);
    if (!s) return fail(ctx, e, "cannot convert to string");
    JSValueRef sv = JSValueMakeString(CX(ctx), s);
    JSStringRelease(s);
    return from_jsc(ctx, sv);
}

extern "C" JS_BOOL JS_IsError(JSContext *ctx, JSValueConst v) {
    if (!is_obj(v)) return 0;
    ENTER(ctx);
    JSValueRef a[1] = { to_jsc(ctx, v) }, e = nullptr;
    JSValueRef r = hcall(ctx, "iserr", 1, a, &e);
    return r && JSValueToBoolean(CX(ctx), r);
}

/* ---------------------------------------------------------------- classes */

extern "C" JSClassID JS_NewClassID(JSClassID *pid) {
    if (!*pid) *pid = g_next_class_id++;
    return *pid;
}

static ClassInfo &class_at(JSClassID id) {
    if (g_classes.size() <= id) g_classes.resize(id + 1);
    return g_classes[id];
}

/* the collector found the object: the class finalizer gets a FINAL box that
   only knows its opaque pointer */
static void class_finalize(JSObjectRef o) {
    ObjData *d = (ObjData *)JSObjectGetPrivate(o);
    if (!d) return;
    ClassInfo &ci = g_classes[d->id];
    if (ci.fin && g_alive) {
        Box b;
        b.pad = 0; b.rc = 1;
        b.b.kind = FINAL; b.b.val = nullptr;
        b.b.fin_id = d->id;
        b.b.fin_opaque = d->opaque;
        ci.fin(g_rt, JS_MKPTR(JS_TAG_OBJECT, &b.b));
    }
    delete d;
}

static JSValueRef class_call(JSContextRef, JSObjectRef function, JSObjectRef thisObject, size_t argc, const JSValueRef argv[], JSValueRef *exception);
static void install_exotic(JSClassDefinition *def, const JSClassExoticMethods *em);

extern "C" int JS_NewClass(JSRuntime *, JSClassID id, const JSClassDef *def) {
    ClassInfo &ci = class_at(id);
    ci.name = def->class_name;
    ci.fin = def->finalizer;
    ci.call = def->call;
    ci.exotic = def->exotic;
    ci.registered = true;
    JSClassDefinition d = kJSClassDefinitionEmpty;
    d.className = ci.name.c_str();
    d.attributes = kJSClassAttributeNoAutomaticPrototype;
    d.finalize = class_finalize;
    if (ci.call) d.callAsFunction = class_call;
    if (ci.exotic) install_exotic(&d, ci.exotic);
    ci.cls = JSClassCreate(&d);
    return 0;
}

extern "C" int JS_IsRegisteredClass(JSRuntime *, JSClassID id) { return id < g_classes.size() && g_classes[id].registered; }

extern "C" void JS_SetClassProto(JSContext *ctx, JSClassID id, JSValue obj) {
    ClassInfo &ci = class_at(id);
    JS_FreeValue(ctx, ci.proto);
    ci.proto = obj;                       /* takes the reference */
}
extern "C" JSValue JS_GetClassProto(JSContext *c, JSClassID id) {
    if (id >= g_classes.size()) return JS_UNDEFINED;
    return JS_DupValue(c, g_classes[id].proto);
}

extern "C" JSValue JS_NewObjectProtoClass(JSContext *ctx, JSValueConst proto, JSClassID id) {
    ENTER(ctx);
    if (id >= g_classes.size() || !g_classes[id].registered) return JS_ThrowInternalError(ctx, "class %u is not registered", id);
    JSContextRef cx = CX(ctx);
    JSObjectRef o = JSObjectMake(cx, g_classes[id].cls, new ObjData{id, nullptr});
    if (!o) return JS_EXCEPTION;
    JSValueRef pv = to_jsc(ctx, proto);
    if (JSValueIsObject(cx, pv) || JSValueIsNull(cx, pv)) JSObjectSetPrototype(cx, o, pv);
    return from_jsc(ctx, o);
}

extern "C" JSValue JS_NewObjectClass(JSContext *c, int id) {
    JSValue p = JS_GetClassProto(c, id);
    JSValue o = JS_NewObjectProtoClass(c, p, id);
    JS_FreeValue(c, p);
    return o;
}

extern "C" JSValue JS_NewObject(JSContext *ctx) {
    ENTER(ctx);
    return from_jsc(ctx, JSObjectMake(CX(ctx), nullptr, nullptr));
}

extern "C" JSValue JS_NewObjectProto(JSContext *ctx, JSValueConst proto) {
    ENTER(ctx);
    JSContextRef cx = CX(ctx);
    JSObjectRef o = JSObjectMake(cx, nullptr, nullptr);
    JSValueRef pv = to_jsc(ctx, proto);
    JSObjectSetPrototype(cx, o, JSValueIsObject(cx, pv) ? pv : JSValueMakeNull(cx));
    return from_jsc(ctx, o);
}

static ObjData *data_of(JSContext *ctx, JSValueConst v, JSClassID id) {
    if (!is_obj(v)) return nullptr;
    JSValueRef r = to_jsc(ctx, v);
    ClassInfo &ci = class_at(id);
    if (!ci.cls || !JSValueIsObjectOfClass(CX(ctx), r, ci.cls)) return nullptr;
    return (ObjData *)JSObjectGetPrivate((JSObjectRef)r);
}

extern "C" void JS_SetOpaque(JSValue obj, void *opaque) {
    if (!is_obj(obj) || !g_cur) return;
    for (JSClassID id = 1; id < g_classes.size(); id++)
        if (ObjData *d = data_of(g_cur, obj, id)) { d->opaque = opaque; return; }
}

extern "C" void *JS_GetOpaque(JSValueConst obj, JSClassID id) {
    if (!is_obj(obj)) return nullptr;
    Box *b = box_of(JS_VALUE_GET_PTR(obj));
    if (b->b.kind == FINAL) return b->b.fin_id == id ? b->b.fin_opaque : nullptr;
    if (!g_cur) return nullptr;
    ObjData *d = data_of(g_cur, obj, id);
    return d ? d->opaque : nullptr;
}

extern "C" void *JS_GetOpaque2(JSContext *ctx, JSValueConst obj, JSClassID id) {
    void *p = JS_GetOpaque(obj, id);
    if (!p) JS_ThrowTypeError(ctx, "not a %s object", id < g_classes.size() ? g_classes[id].name.c_str() : "?");
    return p;
}

/* a builtin object has no class id of its own: hand each kind its own
   stable id above every id JS_NewClassID gives out */
extern "C" JSClassID JS_GetClassID(JSValue v) {
    if (!is_obj(v) || !g_cur) return 0;
    for (JSClassID id = 1; id < g_classes.size(); id++)
        if (data_of(g_cur, v, id)) return id;
    static std::unordered_map<std::string, JSClassID> kinds;
    JSValueRef a[1] = { to_jsc(g_cur, v) }, e = nullptr;
    JSValueRef k = hcall(g_cur, "kind", 1, a, &e);
    std::string n;
    if (k) { JSStringRef s = JSValueToStringCopy(CX(g_cur), k, nullptr); if (s) { n = utf8_of(s); JSStringRelease(s); } }
    auto it = kinds.find(n);
    if (it != kinds.end()) return it->second;
    return kinds[n] = 0x10000 + (JSClassID)kinds.size();
}

/* ------------------------------------------------------- native functions */

enum { MAXARGS = 32 };

static bool is_ctor_proto(int cproto) {
    return cproto == JS_CFUNC_constructor || cproto == JS_CFUNC_constructor_magic ||
           cproto == JS_CFUNC_constructor_or_func || cproto == JS_CFUNC_constructor_or_func_magic;
}

/* a C function: the arguments are the call's. A constructor is called by the prelude as (new.target, this, [args]) */
static JSValueRef fn_call(JSContextRef cx, JSObjectRef function, JSObjectRef thisObject, size_t argc, const JSValueRef argv[], JSValueRef *exception) {
    FnRec *r = (FnRec *)JSObjectGetPrivate(function);
    JSContext *ctx = r->ctx;
    g_cur = ctx;
    bool ctor = is_ctor_proto(r->cproto), constructing = false;
    JSValue jthis;
    JSValue jargv[MAXARGS];
    int n, ac;
    if (ctor) {
        JSValueRef nt = argc > 0 ? argv[0] : JSValueMakeUndefined(cx);
        constructing = !JSValueIsUndefined(cx, nt);
        JSValueRef tv = argc > 1 ? argv[1] : JSValueMakeUndefined(cx);
        jthis = from_jsc(ctx, constructing ? nt : tv);
        JSObjectRef arr = argc > 2 ? (JSObjectRef)argv[2] : nullptr;
        double len = 0;
        if (arr) {
            S lk("length");
            len = JSValueToNumber(cx, JSObjectGetProperty(cx, arr, lk, nullptr), nullptr);
        }
        ac = len > MAXARGS ? MAXARGS : (int)len;
        n = ac > r->length ? ac : r->length;
        if (n > MAXARGS) n = MAXARGS;
        for (int i = 0; i < n; i++) jargv[i] = i < ac ? from_jsc(ctx, JSObjectGetPropertyAtIndex(cx, arr, i, nullptr)) : JS_UNDEFINED;
    } else {
        jthis = from_jsc(ctx, thisObject ? (JSValueRef)thisObject : JSValueMakeUndefined(cx));
        ac = argc > MAXARGS ? MAXARGS : (int)argc;
        n = ac > r->length ? ac : r->length;
        if (n > MAXARGS) n = MAXARGS;
        for (int i = 0; i < n; i++) jargv[i] = i < ac ? from_jsc(ctx, argv[i]) : JS_UNDEFINED;
    }

    JSCFunctionType f; f.generic = (JSCFunction *)r->fp;
    JSValue res;
    switch (r->cproto) {
    case JS_CFUNC_generic:       res = f.generic(ctx, jthis, ac, jargv); break;
    case JS_CFUNC_generic_magic: res = f.generic_magic(ctx, jthis, ac, jargv, r->magic); break;
    case JS_CFUNC_constructor:
    case JS_CFUNC_constructor_or_func:
        res = f.generic(ctx, jthis, ac, jargv); break;
    case JS_CFUNC_constructor_magic:
    case JS_CFUNC_constructor_or_func_magic:
        res = f.generic_magic(ctx, jthis, ac, jargv, r->magic); break;
    case JS_CFUNC_f_f: {
        double a; JS_ToFloat64(ctx, &a, jargv[0]);
        res = JS_NewFloat64(ctx, f.f_f(a)); break;
    }
    case JS_CFUNC_f_f_f: {
        double a, b; JS_ToFloat64(ctx, &a, jargv[0]); JS_ToFloat64(ctx, &b, jargv[1]);
        res = JS_NewFloat64(ctx, f.f_f_f(a, b)); break;
    }
    case 100: {
        typedef JSValue DataFn(JSContext *, JSValueConst, int, JSValueConst *, int, JSValue *);
        res = ((DataFn *)r->fp)(ctx, jthis, ac, jargv, r->magic, r->data.data());
        break;
    }
    case JS_CFUNC_getter:        res = f.getter(ctx, jthis); break;
    case JS_CFUNC_setter:        res = f.setter(ctx, jthis, jargv[0]); break;
    case JS_CFUNC_getter_magic:  res = f.getter_magic(ctx, jthis, r->magic); break;
    case JS_CFUNC_setter_magic:  res = f.setter_magic(ctx, jthis, jargv[0], r->magic); break;
    default:                     res = JS_ThrowTypeError(ctx, "unsupported cproto %d", r->cproto);
    }
    (void)constructing;

    JSValueRef ret = nullptr;
    if (!JS_IsException(res)) ret = to_jsc(ctx, res);
    else rethrow(ctx, exception, "native function failed");
    JS_FreeValue(ctx, jthis);
    for (int i = 0; i < n; i++) JS_FreeValue(ctx, jargv[i]);
    JS_FreeValue(ctx, res);
    return ret ? ret : (exception && *exception ? nullptr : JSValueMakeUndefined(cx));
}

/* a class with a call hook has callable instances, the hook gets
   (function object, this, args) like QuickJS does */
static JSValueRef class_call(JSContextRef cx, JSObjectRef function, JSObjectRef thisObject, size_t argc, const JSValueRef argv[], JSValueRef *exception) {
    JSContext *ctx = g_cur;
    ObjData *d = (ObjData *)JSObjectGetPrivate(function);
    JSValue self = from_jsc(ctx, function), jthis = from_jsc(ctx, thisObject ? (JSValueRef)thisObject : JSValueMakeUndefined(cx));
    int n = argc > MAXARGS ? MAXARGS : (int)argc;
    JSValue jargv[MAXARGS];
    for (int i = 0; i < n; i++) jargv[i] = from_jsc(ctx, argv[i]);
    JSValue res = g_classes[d->id].call(ctx, self, jthis, n, jargv, 0);
    JSValueRef ret = nullptr;
    if (!JS_IsException(res)) ret = to_jsc(ctx, res);
    else rethrow(ctx, exception, "native call failed");
    JS_FreeValue(ctx, res);
    for (int i = 0; i < n; i++) JS_FreeValue(ctx, jargv[i]);
    JS_FreeValue(ctx, self);
    JS_FreeValue(ctx, jthis);
    return ret ? ret : (exception && *exception ? nullptr : JSValueMakeUndefined(cx));
}

static JSObjectRef make_fn(JSContext *ctx, void *fp, const char *name, int length, int cproto, int magic, FnRec **out) {
    JSContextRef cx = CX(ctx);
    FnRec *r = new FnRec{fp, cproto, length, magic, ctx, {}};
    JSObjectRef fo = JSObjectMake(cx, g_fn_class, r);
    JSObjectSetPrototype(cx, fo, ctx->fproto);
    S nk("name"), lk("length"), nv(name);
    JSValueRef da[4] = { fo, JSValueMakeString(cx, nk), JSValueMakeString(cx, nv), JSValueMakeNumber(cx, 4) }, de = nullptr;
    hcall(ctx, "def", 4, da, &de);
    da[1] = JSValueMakeString(cx, lk);
    da[2] = JSValueMakeNumber(cx, length);
    hcall(ctx, "def", 4, da, &de);
    if (out) *out = r;
    if (!is_ctor_proto(cproto)) return fo;
    /* a constructor is a JS function that hands new.target to the callback */
    bool orfunc = cproto == JS_CFUNC_constructor_or_func || cproto == JS_CFUNC_constructor_or_func_magic;
    JSValueRef args[4] = { fo, JSValueMakeNumber(cx, length), JSValueMakeString(cx, nv), JSValueMakeNumber(cx, orfunc ? 1 : 0) }, e = nullptr;
    JSValueRef F = hcall(ctx, "mkctor", 4, args, &e);
    return F && JSValueIsObject(cx, F) ? (JSObjectRef)F : nullptr;
}

extern "C" JSValue JS_NewCFunction2(JSContext *ctx, JSCFunction *func, const char *name, int length,
                                    JSCFunctionEnum cproto, int magic) {
    ENTER(ctx);
    JSObjectRef fo = make_fn(ctx, (void *)func, name, length, cproto, magic);
    return fo ? from_jsc(ctx, fo) : JS_EXCEPTION;
}

extern "C" JSValue JS_NewCFunctionData(JSContext *ctx, JSCFunctionData *func, int length, int magic, int data_len,
                                       JSValueConst *data) {
    ENTER(ctx);
    FnRec *r;
    JSObjectRef fo = make_fn(ctx, (void *)func, "", length, 100, magic, &r);
    if (!fo) return JS_EXCEPTION;
    for (int i = 0; i < data_len; i++) r->data.push_back(JS_DupValue(ctx, data[i]));
    return from_jsc(ctx, fo);
}

extern "C" JS_BOOL JS_IsFunction(JSContext *ctx, JSValueConst v) {
    if (!is_obj(v)) return 0;
    return JSObjectIsFunction(CX(ctx), (JSObjectRef)to_jsc(ctx, v));
}
extern "C" JS_BOOL JS_IsConstructor(JSContext *ctx, JSValueConst v) {
    if (!is_obj(v)) return 0;
    return JSObjectIsConstructor(CX(ctx), (JSObjectRef)to_jsc(ctx, v));
}

/* ------------------------------------------------------ property access */

static JSObjectRef obj_of(JSContext *ctx, JSValueConst v, JSValueRef *exc) {
    return JSValueToObject(CX(ctx), to_jsc(ctx, v), exc);
}

extern "C" JSValue JS_GetPropertyInternal(JSContext *ctx, JSValueConst obj, JSAtom prop, JSValueConst receiver, JS_BOOL) {
    ENTER(ctx);
    JSValueRef e = nullptr;
    JSObjectRef o = obj_of(ctx, obj, &e);
    if (!o) return fail(ctx, e, "cannot convert to object");
    JSValueRef r;
    if (is_obj(receiver) && JS_VALUE_GET_PTR(receiver) != JS_VALUE_GET_PTR(obj)) {
        JSValueRef a[3] = { o, atom_key(ctx, prop), to_jsc(ctx, receiver) };
        r = hcall(ctx, "rget", 3, a, &e);
    } else
        r = JSObjectGetPropertyForKey(CX(ctx), o, atom_key(ctx, prop), &e);
    if (e || !r) return fail(ctx, e, "cannot read property");
    return from_jsc(ctx, r);
}

extern "C" int JS_SetPropertyInternal(JSContext *ctx, JSValueConst obj, JSAtom prop, JSValue val, JSValueConst receiver, int flags) {
    ENTER(ctx);
    JSValueRef e = nullptr;
    int ret = 1;
    JSObjectRef o = obj_of(ctx, obj, &e);
    if (!o) ret = -1;
    else if (is_obj(receiver) && JS_VALUE_GET_PTR(receiver) != JS_VALUE_GET_PTR(obj)) {
        JSValueRef a[4] = { o, atom_key(ctx, prop), to_jsc(ctx, val), to_jsc(ctx, receiver) };
        JSValueRef r = hcall(ctx, "rset", 4, a, &e);
        ret = e || !r ? -1 : JSValueToBoolean(CX(ctx), r) ? 1 : 0;
    } else {
        JSObjectSetPropertyForKey(CX(ctx), o, atom_key(ctx, prop), to_jsc(ctx, val), 0, &e);
        if (e) ret = -1;
    }
    if (ret < 0) fail(ctx, e, "cannot set property");
    else if (ret == 0 && (flags & JS_PROP_THROW)) { JS_ThrowTypeError(ctx, "cannot set property"); ret = -1; }
    JS_FreeValue(ctx, val);
    return ret;
}

extern "C" JSValue JS_GetPropertyStr(JSContext *ctx, JSValueConst obj, const char *name) {
    return JS_GetPropertyInternal(ctx, obj, JS_NewAtom(ctx, name), obj, 0);
}
extern "C" int JS_SetPropertyStr(JSContext *ctx, JSValueConst obj, const char *name, JSValue val) {
    return JS_SetPropertyInternal(ctx, obj, JS_NewAtom(ctx, name), val, obj, JS_PROP_THROW);
}

extern "C" JSValue JS_GetPropertyUint32(JSContext *ctx, JSValueConst obj, uint32_t idx) {
    return JS_GetPropertyInternal(ctx, obj, atom_num(idx), obj, 0);
}
extern "C" int JS_SetPropertyUint32(JSContext *ctx, JSValueConst obj, uint32_t idx, JSValue val) {
    return JS_SetPropertyInternal(ctx, obj, atom_num(idx), val, obj, JS_PROP_THROW) < 0 ? -1 : 1;
}
extern "C" int JS_SetPropertyInt64(JSContext *ctx, JSValueConst obj, int64_t idx, JSValue val) {
    if (idx >= 0 && idx <= INT32_MAX) return JS_SetPropertyUint32(ctx, obj, (uint32_t)idx, val);
    std::string k = std::to_string(idx);
    return JS_SetPropertyInternal(ctx, obj, atom_str(k.data(), k.size()), val, obj, JS_PROP_THROW);
}

extern "C" int JS_HasProperty(JSContext *ctx, JSValueConst obj, JSAtom prop) {
    ENTER(ctx);
    JSValueRef e = nullptr;
    JSObjectRef o = obj_of(ctx, obj, &e);
    if (!o) { fail(ctx, e, "cannot convert to object"); return -1; }
    bool has = JSObjectHasPropertyForKey(CX(ctx), o, atom_key(ctx, prop), &e);
    if (e) { fail(ctx, e, "cannot test property"); return -1; }
    return has;
}

extern "C" int JS_DeleteProperty(JSContext *ctx, JSValueConst obj, JSAtom prop, int flags) {
    ENTER(ctx);
    JSValueRef e = nullptr;
    JSObjectRef o = obj_of(ctx, obj, &e);
    if (!o) { fail(ctx, e, "cannot convert to object"); return -1; }
    bool ok = JSObjectDeletePropertyForKey(CX(ctx), o, atom_key(ctx, prop), &e);
    if (e) { fail(ctx, e, "cannot delete property"); return -1; }
    if (!ok && (flags & JS_PROP_THROW)) { JS_ThrowTypeError(ctx, "cannot delete property"); return -1; }
    return ok;
}

static int def_flags(int flags) {
    return ((flags & JS_PROP_WRITABLE) ? 1 : 0) | ((flags & JS_PROP_ENUMERABLE) ? 2 : 0) | ((flags & JS_PROP_CONFIGURABLE) ? 4 : 0);
}

extern "C" int JS_DefinePropertyValue(JSContext *ctx, JSValueConst obj, JSAtom prop, JSValue val, int flags) {
    ENTER(ctx);
    JSValueRef e = nullptr;
    JSObjectRef o = obj_of(ctx, obj, &e);
    JSValueRef ok = nullptr;
    if (o) {
        JSValueRef a[4] = { o, atom_key(ctx, prop), to_jsc(ctx, val), JSValueMakeNumber(CX(ctx), def_flags(flags)) };
        ok = hcall(ctx, "def", 4, a, &e);
    }
    JS_FreeValue(ctx, val);
    if (e || !ok) { fail(ctx, e, "cannot define property"); return -1; }
    return 1;
}
extern "C" int JS_DefinePropertyValueStr(JSContext *ctx, JSValueConst obj, const char *prop, JSValue val, int flags) {
    return JS_DefinePropertyValue(ctx, obj, JS_NewAtom(ctx, prop), val, flags);
}
extern "C" int JS_DefinePropertyValueUint32(JSContext *ctx, JSValueConst obj, uint32_t idx, JSValue val, int flags) {
    return JS_DefinePropertyValue(ctx, obj, atom_num(idx), val, flags);
}

extern "C" int JS_DefinePropertyGetSet(JSContext *ctx, JSValueConst obj, JSAtom prop, JSValue getter, JSValue setter, int flags) {
    ENTER(ctx);
    JSValueRef e = nullptr;
    JSObjectRef o = obj_of(ctx, obj, &e);
    JSValueRef ok = nullptr;
    if (o) {
        JSValueRef a[5] = { o, atom_key(ctx, prop), to_jsc(ctx, getter), to_jsc(ctx, setter), JSValueMakeNumber(CX(ctx), def_flags(flags)) };
        ok = hcall(ctx, "defgs", 5, a, &e);
    }
    JS_FreeValue(ctx, getter);
    JS_FreeValue(ctx, setter);
    if (e || !ok) { fail(ctx, e, "cannot define property"); return -1; }
    return 1;
}

extern "C" JSValue JS_NewArray(JSContext *ctx) {
    ENTER(ctx);
    JSValueRef e = nullptr;
    JSObjectRef a = JSObjectMakeArray(CX(ctx), 0, nullptr, &e);
    return a ? from_jsc(ctx, a) : fail(ctx, e, "array");
}
extern "C" int JS_IsArray(JSContext *ctx, JSValueConst v) {
    if (!is_obj(v)) return 0;
    return JSValueIsArray(CX(ctx), to_jsc(ctx, v));
}

extern "C" JSValue JS_GetPrototype(JSContext *ctx, JSValueConst v) {
    ENTER(ctx);
    JSValueRef e = nullptr;
    JSObjectRef o = obj_of(ctx, v, &e);
    if (!o) return fail(ctx, e, "cannot convert to object");
    return from_jsc(ctx, JSObjectGetPrototype(CX(ctx), o));
}
extern "C" int JS_SetPrototype(JSContext *ctx, JSValueConst v, JSValueConst proto) {
    ENTER(ctx);
    JSValueRef e = nullptr;
    JSObjectRef o = obj_of(ctx, v, &e);
    if (!o) { fail(ctx, e, "cannot convert to object"); return -1; }
    JSValueRef p = to_jsc(ctx, proto);
    JSObjectSetPrototype(CX(ctx), o, JSValueIsObject(CX(ctx), p) ? p : JSValueMakeNull(CX(ctx)));
    return 1;
}
extern "C" int JS_PreventExtensions(JSContext *ctx, JSValueConst obj) {
    ENTER(ctx);
    JSValueRef a[1] = { to_jsc(ctx, obj) }, e = nullptr;
    JSValueRef r = hcall(ctx, "prevext", 1, a, &e);
    return r && JSValueToBoolean(CX(ctx), r) ? 1 : -1;
}
extern "C" int JS_IsExtensible(JSContext *ctx, JSValueConst obj) {
    ENTER(ctx);
    JSValueRef a[1] = { to_jsc(ctx, obj) }, e = nullptr;
    JSValueRef r = hcall(ctx, "isext", 1, a, &e);
    return r ? JSValueToBoolean(CX(ctx), r) : -1;
}
extern "C" int JS_IsInstanceOf(JSContext *ctx, JSValueConst v, JSValueConst ctor) {
    ENTER(ctx);
    if (!is_obj(ctor)) { JS_ThrowTypeError(ctx, "invalid 'instanceof' right operand"); return -1; }
    JSValueRef e = nullptr;
    bool r = JSValueIsInstanceOfConstructor(CX(ctx), to_jsc(ctx, v), (JSObjectRef)to_jsc(ctx, ctor), &e);
    if (e) { fail(ctx, e, "instanceof failed"); return -1; }
    return r;
}

extern "C" int JS_GetOwnPropertyNames(JSContext *ctx, JSPropertyEnum **ptab, uint32_t *plen, JSValueConst obj, int flags) {
    ENTER(ctx);
    JSContextRef cx = CX(ctx);
    JSValueRef e = nullptr;
    JSObjectRef o = obj_of(ctx, obj, &e);
    if (!o) { fail(ctx, e, "cannot convert to object"); return -1; }
    int f = ((flags & JS_GPN_STRING_MASK) ? 1 : 0) | ((flags & JS_GPN_SYMBOL_MASK) ? 2 : 0) | ((flags & JS_GPN_ENUM_ONLY) ? 4 : 0);
    JSValueRef a[2] = { o, JSValueMakeNumber(cx, f) };
    JSValueRef r = hcall(ctx, "keys", 2, a, &e);
    if (e || !r) { fail(ctx, e, "cannot list properties"); return -1; }
    JSObjectRef pair = (JSObjectRef)r;
    JSObjectRef keys = (JSObjectRef)JSObjectGetPropertyAtIndex(cx, pair, 0, &e), en = (JSObjectRef)JSObjectGetPropertyAtIndex(cx, pair, 1, &e);
    S lk("length");
    uint32_t n = (uint32_t)JSValueToNumber(cx, JSObjectGetProperty(cx, keys, lk, &e), &e);
    JSPropertyEnum *tab = (JSPropertyEnum *)calloc(n ? n : 1, sizeof *tab);
    uint32_t k = 0;
    for (uint32_t i = 0; i < n; i++) {
        JSAtom at = atom_of_key(ctx, JSObjectGetPropertyAtIndex(cx, keys, i, &e));
        if (!at) continue;
        tab[k].is_enumerable = JSValueToBoolean(cx, JSObjectGetPropertyAtIndex(cx, en, i, &e));
        tab[k].atom = at;
        k++;
    }
    *ptab = tab;
    *plen = k;
    return 0;
}

/* ------------------------------------------------------------ call, eval */

extern "C" JSValue JS_Call(JSContext *ctx, JSValueConst fn, JSValueConst thisv, int argc, JSValueConst *argv) {
    ENTER(ctx);
    JSContextRef cx = CX(ctx);
    JSValueRef fv = to_jsc(ctx, fn), e = nullptr;
    if (!JSValueIsObject(cx, fv) || !JSObjectIsFunction(cx, (JSObjectRef)fv)) return JS_ThrowTypeError(ctx, "not a function");
    std::vector<JSValueRef> args;
    for (int i = 0; i < argc; i++) args.push_back(to_jsc(ctx, argv[i]));
    JSValueRef tv = to_jsc(ctx, thisv);
    JSObjectRef to = JSValueIsObject(cx, tv) ? (JSObjectRef)tv : nullptr;
    JSValueRef r = JSObjectCallAsFunction(cx, (JSObjectRef)fv, to, argc, args.data(), &e);
    if (!r) return fail(ctx, e, "call failed");
    return from_jsc(ctx, r);
}
extern "C" JSValue JS_CallConstructor(JSContext *ctx, JSValueConst fn, int argc, JSValueConst *argv) {
    ENTER(ctx);
    JSContextRef cx = CX(ctx);
    JSValueRef fv = to_jsc(ctx, fn), e = nullptr;
    if (!JSValueIsObject(cx, fv) || !JSObjectIsConstructor(cx, (JSObjectRef)fv)) return JS_ThrowTypeError(ctx, "not a constructor");
    std::vector<JSValueRef> args;
    for (int i = 0; i < argc; i++) args.push_back(to_jsc(ctx, argv[i]));
    JSObjectRef r = JSObjectCallAsConstructor(cx, (JSObjectRef)fv, argc, args.data(), &e);
    if (!r) return fail(ctx, e, "construct failed");
    return from_jsc(ctx, r);
}
extern "C" JSValue JS_CallConstructor2(JSContext *ctx, JSValueConst fn, JSValueConst new_target, int argc, JSValueConst *argv) {
    ENTER(ctx);
    JSContextRef cx = CX(ctx);
    std::vector<JSValueRef> args;
    for (int i = 0; i < argc; i++) args.push_back(to_jsc(ctx, argv[i]));
    JSValueRef e = nullptr;
    JSObjectRef arr = JSObjectMakeArray(cx, argc, args.data(), &e);
    JSValueRef a[3] = { to_jsc(ctx, fn), arr, to_jsc(ctx, new_target) };
    JSValueRef r = arr ? hcall(ctx, "construct", 3, a, &e) : nullptr;
    if (!r) return fail(ctx, e, "construct failed");
    return from_jsc(ctx, r);
}
extern "C" JSValue JS_Invoke(JSContext *c, JSValueConst thisv, JSAtom atom, int argc, JSValueConst *argv) {
    JSValue fn = JS_GetPropertyInternal(c, thisv, atom, thisv, 0);
    if (JS_IsException(fn)) return fn;
    JSValue r = JS_Call(c, fn, thisv, argc, argv);
    JS_FreeValue(c, fn);
    return r;
}

static JSValue eval_module(JSContext *ctx, const char *input, size_t len, const char *filename, int flags);

/* scripts and modules, the input is NUL terminated like in QuickJS */
extern "C" JSValue JS_Eval(JSContext *ctx, const char *input, size_t len, const char *filename, int flags) {
    ENTER(ctx);
    if ((flags & JS_EVAL_TYPE_MASK) == JS_EVAL_TYPE_MODULE) return eval_module(ctx, input, len, filename, flags);
    if (flags & JS_EVAL_FLAG_COMPILE_ONLY)
        return JS_ThrowInternalError(ctx, "JS_Eval: compile only is supported for modules, not for scripts");
    S src(input, len), url(filename ? filename : "<input>");
    JSValueRef e = nullptr;
    JSValueRef r = JSEvaluateScript(CX(ctx), src, nullptr, url, 1, &e);
    if (!r) return fail(ctx, e, "script failed");
    return from_jsc(ctx, r);
}
extern "C" JSValue JS_EvalThis(JSContext *c, JSValueConst, const char *input, size_t len, const char *file, int flags) {
    return JS_Eval(c, input, len, file, flags);
}

/* ----------------------------------------------------------------- JSON */

extern "C" JSValue JS_JSONStringify(JSContext *ctx, JSValueConst obj, JSValueConst replacer, JSValueConst space) {
    ENTER(ctx);
    JSValueRef a[3] = { to_jsc(ctx, obj), to_jsc(ctx, replacer), to_jsc(ctx, space) }, e = nullptr;
    JSValueRef r = hcall(ctx, "json", 3, a, &e);
    if (!r) return fail(ctx, e, "stringify failed");
    return from_jsc(ctx, r);
}

extern "C" JSValue JS_ParseJSON(JSContext *ctx, const char *buf, size_t len, const char *) {
    ENTER(ctx);
    S s(buf, len);
    JSValueRef r = JSValueMakeFromJSONString(CX(ctx), s);
    if (!r) return JS_ThrowSyntaxError(ctx, "invalid JSON");
    return from_jsc(ctx, r);
}

/* --------------------------------------------------- ArrayBuffer, typed */

struct ExtBuf { JSFreeArrayBufferDataFunc *fn; void *opaque; };
static void ext_buf_free(void *bytes, void *user) {
    ExtBuf *e = (ExtBuf *)user;
    if (e->fn && g_rt) e->fn(g_rt, e->opaque, bytes);
    delete e;
}
static void copy_buf_free(void *bytes, void *) { free(bytes); }

extern "C" JSValue JS_NewArrayBufferCopy(JSContext *ctx, const uint8_t *buf, size_t len) {
    ENTER(ctx);
    void *copy = malloc(len ? len : 1);
    if (len) memcpy(copy, buf, len);
    JSValueRef e = nullptr;
    JSObjectRef ab = JSObjectMakeArrayBufferWithBytesNoCopy(CX(ctx), copy, len, copy_buf_free, nullptr, &e);
    return ab ? from_jsc(ctx, ab) : fail(ctx, e, "array buffer");
}

extern "C" JSValue JS_NewArrayBuffer(JSContext *ctx, uint8_t *buf, size_t len, JSFreeArrayBufferDataFunc *fn, void *opaque, JS_BOOL) {
    ENTER(ctx);
    JSValueRef e = nullptr;
    JSObjectRef ab = JSObjectMakeArrayBufferWithBytesNoCopy(CX(ctx), buf, len, ext_buf_free, new ExtBuf{fn, opaque}, &e);
    return ab ? from_jsc(ctx, ab) : fail(ctx, e, "array buffer");
}

extern "C" uint8_t *JS_GetArrayBuffer(JSContext *ctx, size_t *psize, JSValueConst obj) {
    if (is_obj(obj)) {
        ENTER(ctx);
        JSValueRef e = nullptr;
        JSObjectRef o = (JSObjectRef)to_jsc(ctx, obj);
        void *p = JSObjectGetArrayBufferBytesPtr(CX(ctx), o, &e);
        if (!e && (p || JSObjectGetArrayBufferByteLength(CX(ctx), o, &e) == 0)) {
            *psize = JSObjectGetArrayBufferByteLength(CX(ctx), o, &e);
            return (uint8_t *)p;
        }
        /* the buffer of a WebAssembly.Memory has no bytes pointer through the ArrayBuffer calls (JSC treats it as shared):
           a typed array over it does have one, which is what TextDecoder over a view of a module's memory needs */
        e = nullptr;
        JSObjectRef ta = JSObjectMakeTypedArrayWithArrayBuffer(CX(ctx), kJSTypedArrayTypeUint8Array, o, &e);
        if (ta && !e) {
            void *tp = JSObjectGetTypedArrayBytesPtr(CX(ctx), ta, &e);
            size_t tl = JSObjectGetTypedArrayLength(CX(ctx), ta, &e);
            if (!e && tp) { *psize = tl; return (uint8_t *)tp; }
        }
    }
    JS_ThrowTypeError(ctx, "not an ArrayBuffer");
    return nullptr;
}

extern "C" JSValue JS_GetTypedArrayBuffer(JSContext *ctx, JSValueConst obj, size_t *poff, size_t *plen, size_t *pbpe) {
    ENTER(ctx);
    JSContextRef cx = CX(ctx);
    JSValueRef e = nullptr;
    if (!is_obj(obj)) return JS_ThrowTypeError(ctx, "not a TypedArray");
    JSObjectRef o = (JSObjectRef)to_jsc(ctx, obj);
    JSTypedArrayType t = JSValueGetTypedArrayType(cx, o, &e);
    if (t != kJSTypedArrayTypeNone && t != kJSTypedArrayTypeArrayBuffer) {
        static const size_t bpe[] = { 1, 2, 4, 1, 1, 2, 4, 4, 8, 0, 0, 8, 8 };   /* by JSTypedArrayType */
        JSObjectRef buf = JSObjectGetTypedArrayBuffer(cx, o, &e);
        if (!buf) return fail(ctx, e, "cannot get the buffer");
        if (poff) *poff = JSObjectGetTypedArrayByteOffset(cx, o, &e);
        if (plen) *plen = JSObjectGetTypedArrayByteLength(cx, o, &e);
        if (pbpe) *pbpe = (unsigned)t < sizeof bpe / sizeof *bpe && bpe[t] ? bpe[t] : 1;
        return from_jsc(ctx, buf);
    }
    /* a DataView: not known to the C API */
    JSValueRef a[1] = { o };
    JSValueRef r = hcall(ctx, "view", 1, a, &e);
    if (!r || JSValueIsNull(cx, r)) return JS_ThrowTypeError(ctx, "not a TypedArray");
    JSObjectRef triple = (JSObjectRef)r;
    if (poff) *poff = (size_t)JSValueToNumber(cx, JSObjectGetPropertyAtIndex(cx, triple, 1, &e), &e);
    if (plen) *plen = (size_t)JSValueToNumber(cx, JSObjectGetPropertyAtIndex(cx, triple, 2, &e), &e);
    if (pbpe) *pbpe = 1;
    return from_jsc(ctx, JSObjectGetPropertyAtIndex(cx, triple, 0, &e));
}

extern "C" void JS_DetachArrayBuffer(JSContext *ctx, JSValueConst) {
    JS_ThrowInternalError(ctx, "JS_DetachArrayBuffer is not supported by the JavaScriptCore adapter");
}

/* typed arrays through the global constructors, so the arguments mean what
   they mean in JS: (length), (array), (buffer, byteOffset, length) */
extern "C" JSValue JS_NewTypedArray(JSContext *ctx, int argc, JSValueConst *argv, JSTypedArrayEnum type) {
    static const char *const names[] = { "Uint8ClampedArray", "Int8Array", "Uint8Array", "Int16Array", "Uint16Array",
                                         "Int32Array", "Uint32Array", "BigInt64Array", "BigUint64Array", "Float16Array",
                                         "Float32Array", "Float64Array" };
    if ((unsigned)type >= sizeof names / sizeof *names) return JS_ThrowTypeError(ctx, "invalid typed array type");
    ENTER(ctx);
    JSContextRef cx = CX(ctx);
    std::vector<JSValueRef> args;
    for (int i = 0; i < argc; i++) args.push_back(to_jsc(ctx, argv[i]));
    JSValueRef e = nullptr;
    JSObjectRef arr = JSObjectMakeArray(cx, argc, args.data(), &e);
    S n(names[type]);
    JSValueRef a[2] = { JSValueMakeString(cx, n), arr };
    JSValueRef r = arr ? hcall(ctx, "ta", 2, a, &e) : nullptr;
    if (!r) return fail(ctx, e, "typed array");
    return from_jsc(ctx, r);
}

/* --------------------------------------------------------------- promises */

extern "C" JSValue JS_NewPromiseCapability(JSContext *ctx, JSValue *resolving_funcs) {
    ENTER(ctx);
    JSObjectRef res = nullptr, rej = nullptr;
    JSValueRef e = nullptr;
    JSObjectRef p = JSObjectMakeDeferredPromise(CX(ctx), &res, &rej, &e);
    if (!p) return fail(ctx, e, "promise");
    resolving_funcs[0] = from_jsc(ctx, res);
    resolving_funcs[1] = from_jsc(ctx, rej);
    return from_jsc(ctx, p);
}

extern "C" JSPromiseStateEnum JS_PromiseState(JSContext *ctx, JSValueConst v) {
    if (!is_obj(v)) return (JSPromiseStateEnum)-1;
    ENTER(ctx);
    return (JSPromiseStateEnum)qg_promise_state(CX(ctx), (JSObjectRef)to_jsc(ctx, v), nullptr);
}
extern "C" JSValue JS_PromiseResult(JSContext *ctx, JSValueConst v) {
    if (JS_PromiseState(ctx, v) < 0) return JS_UNDEFINED;
    JSValueRef r = nullptr;
    qg_promise_state(CX(ctx), (JSObjectRef)to_jsc(ctx, v), &r);
    return from_jsc(ctx, r);
}

/* ---------------------------------------------------------- function lists */

static int apply_list(JSContext *ctx, JSObjectRef obj, const JSCFunctionListEntry *tab, int len);

/* a data entry of a function list as a value, false for accessors */
static bool value_from_entry(JSContext *ctx, const JSCFunctionListEntry *e, JSValueRef *out) {
    JSContextRef cx = CX(ctx);
    switch (e->def_type) {
    case JS_DEF_CFUNC: {
        JSObjectRef fo = make_fn(ctx, (void *)e->u.func.cfunc.generic, e->name, e->u.func.length, e->u.func.cproto, e->magic);
        if (!fo) return false;
        *out = fo;
        return true;
    }
    case JS_DEF_PROP_INT32:     *out = JSValueMakeNumber(cx, e->u.i32); return true;
    case JS_DEF_PROP_INT64:     *out = JSValueMakeNumber(cx, (double)e->u.i64); return true;
    case JS_DEF_PROP_DOUBLE:    *out = JSValueMakeNumber(cx, e->u.f64); return true;
    case JS_DEF_PROP_UNDEFINED: *out = JSValueMakeUndefined(cx); return true;
    case JS_DEF_PROP_BOOL:      *out = JSValueMakeBoolean(cx, e->u.i32 != 0); return true;
    case JS_DEF_PROP_STRING: { S s(e->u.str); *out = JSValueMakeString(cx, s); return true; }
    case JS_DEF_OBJECT: {
        JSObjectRef o = JSObjectMake(cx, nullptr, nullptr);
        if (apply_list(ctx, o, e->u.prop_list.tab, e->u.prop_list.len) < 0) return false;
        *out = o;
        return true;
    }
    default:
        JS_ThrowInternalError(ctx, "function list entry type %d not implemented", e->def_type);
        return false;
    }
}

static int apply_list(JSContext *ctx, JSObjectRef obj, const JSCFunctionListEntry *tab, int len) {
    JSContextRef cx = CX(ctx);
    for (int i = 0; i < len; i++) {
        const JSCFunctionListEntry *e = &tab[i];
        JSValueRef key = nullptr, exc = nullptr;
        { S k(e->name); key = JSValueMakeString(cx, k); }
        if (e->def_type == JS_DEF_CGETSET || e->def_type == JS_DEF_CGETSET_MAGIC) {
            bool mg = e->def_type == JS_DEF_CGETSET_MAGIC;
            JSValueRef g = JSValueMakeUndefined(cx), s = g;
            if (e->u.getset.get.generic)
                g = make_fn(ctx, (void *)e->u.getset.get.generic, e->name, 0, mg ? JS_CFUNC_getter_magic : JS_CFUNC_getter, e->magic);
            if (e->u.getset.set.generic)
                s = make_fn(ctx, (void *)e->u.getset.set.generic, e->name, 1, mg ? JS_CFUNC_setter_magic : JS_CFUNC_setter, e->magic);
            JSValueRef a[5] = { obj, key, g, s, JSValueMakeNumber(cx, def_flags(e->prop_flags)) };
            if (!hcall(ctx, "defgs", 5, a, &exc)) return -1;
            continue;
        }
        JSValueRef v = nullptr;
        if (e->def_type == JS_DEF_ALIAS) {
            S ak(e->u.alias.name);
            v = JSObjectGetProperty(cx, obj, ak, &exc);
            if (!v) return -1;
        } else if (!value_from_entry(ctx, e, &v)) {
            return -1;
        }
        JSValueRef a[4] = { obj, key, v, JSValueMakeNumber(cx, def_flags(e->prop_flags)) };
        if (!hcall(ctx, "def", 4, a, &exc)) return -1;
    }
    return 0;
}

extern "C" int JS_SetPropertyFunctionList(JSContext *ctx, JSValueConst objv, const JSCFunctionListEntry *tab, int len) {
    ENTER(ctx);
    JSValueRef e = nullptr;
    JSObjectRef o = obj_of(ctx, objv, &e);
    return o ? apply_list(ctx, o, tab, len) : -1;
}

extern "C" int JS_SetConstructor(JSContext *ctx, JSValueConst func, JSValueConst proto) {
    ENTER(ctx);
    JSContextRef cx = CX(ctx);
    JSValueRef fv = to_jsc(ctx, func), pv = to_jsc(ctx, proto), e = nullptr;
    S pk("prototype"), ck("constructor");
    JSValueRef a1[4] = { fv, JSValueMakeString(cx, pk), pv, JSValueMakeNumber(cx, 0) };
    if (!hcall(ctx, "def", 4, a1, &e)) return -1;
    JSValueRef a2[4] = { pv, JSValueMakeString(cx, ck), fv, JSValueMakeNumber(cx, 1 | 4) };
    return hcall(ctx, "def", 4, a2, &e) ? 0 : -1;
}

/* ------------------------------------------------------------ modules */

static JSModuleNormalizeFunc *g_norm;
static JSModuleLoaderFunc *g_loader;
static JSModuleLoaderFunc2 *g_loader2;
static void *g_loader_opaque;

extern "C" JSModuleDef *JS_NewCModule(JSContext *, const char *name, JSModuleInitFunc *init) {
    JSModuleDef *m = module_new(name);
    m->init = init;
    m->is_c = true;
    g_mod_by_name[name] = m;       /* "import 'std'" finds a C module before the loader is asked */
    return m;
}
extern "C" int JS_AddModuleExport(JSContext *, JSModuleDef *m, const char *name) {
    m->exports.emplace_back(name, JS_UNDEFINED);
    return 0;
}
extern "C" int JS_SetModuleExport(JSContext *ctx, JSModuleDef *m, const char *name, JSValue val) {
    /* the API takes ownership of val. A module may export one value under
       two names with a single reference, which QuickJS survives: give such
       a value the missing second reference */
    if (JS_VALUE_HAS_REF_COUNT(val))
        for (auto &o : m->exports)
            if (o.first != name && JS_VALUE_HAS_REF_COUNT(o.second) && JS_VALUE_GET_PTR(o.second) == JS_VALUE_GET_PTR(val))
                JS_DupValue(ctx, val);
    for (auto &e : m->exports)
        if (e.first == name) { JS_FreeValue(ctx, e.second); e.second = val; return 0; }
    JS_FreeValue(ctx, val);
    return -1;
}
extern "C" JSAtom JS_GetModuleName(JSContext *, JSModuleDef *m) { return atom_str(m->name.data(), m->name.size()); }
extern "C" int JS_AddModuleExportList(JSContext *c, JSModuleDef *m, const JSCFunctionListEntry *tab, int len) {
    for (int i = 0; i < len; i++) JS_AddModuleExport(c, m, tab[i].name);
    return 0;
}
extern "C" int JS_SetModuleExportList(JSContext *ctx, JSModuleDef *m, const JSCFunctionListEntry *tab, int len) {
    ENTER(ctx);
    for (int i = 0; i < len; i++) {
        JSValueRef v = nullptr;
        if (!value_from_entry(ctx, &tab[i], &v)) return -1;
        JS_SetModuleExport(ctx, m, tab[i].name, from_jsc(ctx, v));
    }
    return 0;
}

static JSModuleDef *def_of(JSValueConst v) { return JS_VALUE_GET_TAG(v) == JS_TAG_MODULE ? (JSModuleDef *)JS_VALUE_GET_PTR(v) : nullptr; }
static JSValue module_value(JSModuleDef *m) { return JS_MKPTR(JS_TAG_MODULE, m); }

extern "C" void JS_SetModuleLoaderFunc(JSRuntime *, JSModuleNormalizeFunc *norm, JSModuleLoaderFunc *loader, void *opaque) {
    g_norm = norm; g_loader = loader; g_loader2 = nullptr; g_loader_opaque = opaque;
}
extern "C" void JS_SetModuleLoaderFunc2(JSRuntime *, JSModuleNormalizeFunc *norm, JSModuleLoaderFunc2 *loader,
                                        JSModuleCheckSupportedImportAttributes *, void *opaque) {
    g_norm = norm; g_loader = nullptr; g_loader2 = loader; g_loader_opaque = opaque;
}

/* QuickJS's default normalization: a name that starts with a dot is relative to the directory of the importer */
static std::string default_normalize(const std::string &base, const std::string &name) {
    if (name.empty() || name[0] != '.') return name;
    std::string dir = base.substr(0, base.rfind('/') == std::string::npos ? 0 : base.rfind('/') + 1);
    size_t i = 0;
    for (;;) {
        if (name.compare(i, 2, "./") == 0) i += 2;
        else if (name.compare(i, 3, "../") == 0) {
            if (dir.empty() || (dir.size() >= 3 && dir.compare(dir.size() - 3, 3, "../") == 0) || dir == "..") { dir += "../"; i += 3; continue; }
            size_t p = dir.rfind('/', dir.size() - 2);
            dir.erase(p == std::string::npos ? 0 : p + 1);
            i += 3;
        } else break;
    }
    return dir + name.substr(i);
}

static bool normalize_name(JSContext *ctx, const std::string &base, const std::string &name, std::string &out) {
    if (!g_norm) { out = default_normalize(base, name); return true; }
    char *r = g_norm(ctx, base.c_str(), name.c_str(), g_loader_opaque);
    if (!r) return false;
    out = r;
    js_free(ctx, r);
    return true;
}

/* the module a name stands for: already loaded, or the loader's answer */
static JSModuleDef *load_module_def(JSContext *ctx, const std::string &name) {
    auto it = g_mod_by_name.find(name);
    if (it != g_mod_by_name.end()) return it->second;
    JSModuleDef *m;
    if (g_loader2) m = g_loader2(ctx, name.c_str(), g_loader_opaque, JS_UNDEFINED);
    else if (g_loader) m = g_loader(ctx, name.c_str(), g_loader_opaque);
    else { JS_ThrowReferenceError(ctx, "could not load module '%s': no module loader is set", name.c_str()); return nullptr; }
    if (!m) return nullptr;
    if (m->name.empty()) m->name = name;
    g_mod_by_name[name] = m;
    return m;
}

/* the text of the pending exception, which is cleared */
static std::string pending_text(JSContext *ctx) {
    JSValue e = JS_GetException(ctx);
    std::string t = "error";
    const char *c = JS_IsNull(e) ? nullptr : JS_ToCString(ctx, e);
    if (c) { t = c; JS_FreeCString(ctx, c); }
    JS_FreeValue(ctx, e);
    return t;
}

/* a C module's exports as the object a generated source module reads */
static JSValue cmod_exports(JSContext *ctx, JSValueConst, int argc, JSValueConst *argv, int, JSValue *) {
    int32_t id = -1;
    if (argc > 0) JS_ToInt32(ctx, &id, argv[0]);
    if (id < 0 || (size_t)id >= g_modules.size() || JS_IsUndefined(g_modules[id]->exports_obj)) return JS_ThrowReferenceError(ctx, "no such C module");
    return JS_DupValue(ctx, g_modules[id]->exports_obj);
}

/* the source of a C module: run its init, then re-export what the init set */
static bool cmod_source(JSContext *ctx, JSModuleDef *m, std::string &src) {
    if (!m->inited) {
        m->inited = true;
        if (m->init && m->init(ctx, m) < 0) { if (!ctx->rt->exc) JS_ThrowInternalError(ctx, "module init failed"); return false; }
        JSValue eo = JS_NewObject(ctx);
        for (auto &e : m->exports) JS_DefinePropertyValueStr(ctx, eo, e.first.c_str(), JS_DupValue(ctx, e.second), JS_PROP_ENUMERABLE | JS_PROP_WRITABLE | JS_PROP_CONFIGURABLE);
        m->exports_obj = eo;
    }
    src = "const __m = globalThis.__qjs_jsc_cmod(" + std::to_string(m->id) + ");\n";
    int i = 0;
    for (auto &e : m->exports) {
        std::string quoted = "\"" + e.first + "\"", v = "__v" + std::to_string(i++);
        if (e.first == "default") src += "export default __m[\"default\"];\n";
        else src += "const " + v + " = __m[" + quoted + "]; export { " + v + " as " + quoted + " };\n";
    }
    return true;
}

/* the hooks of the glue: the QuickJS normalize and loader functions answer */
static bool hook_resolve(JSContextRef, const std::string &spec, const std::string &referrer, std::string &out, std::string &err) {
    JSContext *ctx = g_cur;
    if (referrer.empty() && g_mod_by_name.count(spec)) { out = spec; return true; }
    /* the base of a relative name is the file the loader found, not the key the module was asked for ("serve") */
    auto rit = g_mod_by_name.find(referrer);
    const std::string &base = rit != g_mod_by_name.end() && !rit->second->name.empty() ? rit->second->name : referrer;
    if (!normalize_name(ctx, base, spec, out)) { err = pending_text(ctx); return false; }
    return true;
}

static bool hook_fetch(JSContextRef, const std::string &name, std::string &src, std::string &err) {
    JSContext *ctx = g_cur;
    JSModuleDef *m = load_module_def(ctx, name);
    if (!m) { err = pending_text(ctx); return false; }
    if (m->is_c) {
        if (!cmod_source(ctx, m, src)) { err = pending_text(ctx); return false; }
    } else
        src = m->src;
    m->status = JS_MODULE_STATUS_LINKED;
    return true;
}

static void hook_meta(JSContextRef cx, const std::string &name, JSObjectRef meta) {
    JSContext *ctx = g_cur;
    S uk("url"), nv(name);
    JSObjectSetProperty(cx, meta, uk, JSValueMakeString(cx, nv), 0, nullptr);
    auto it = g_mod_by_name.find(name);
    if (it == g_mod_by_name.end() || JS_IsUndefined(it->second->meta)) return;
    JSValueRef a[2] = { meta, to_jsc(ctx, it->second->meta) }, e = nullptr;
    hcall(ctx, "assign", 2, a, &e);
}

static JSHostPromiseRejectionTracker *g_reject_cb;
static void *g_reject_opaque;
static void hook_rejection(JSContextRef, JSObjectRef promise, JSValueRef reason, bool handled) {
    JSContext *ctx = g_cur;
    if (!g_reject_cb || !ctx) return;
    JSValue p = from_jsc(ctx, promise), r = from_jsc(ctx, reason);
    g_reject_cb(ctx, p, r, handled, g_reject_opaque);
    JS_FreeValue(ctx, p);
    JS_FreeValue(ctx, r);
}

static QGHooks g_hooks = { hook_resolve, hook_fetch, hook_meta, hook_rejection };
static void install_hooks() { qg_init(&g_hooks); }

static void free_modules() {
    for (JSModuleDef *m : g_modules) {
        JS_FreeValue(nullptr, m->exports_obj);
        JS_FreeValue(nullptr, m->meta);
        JS_FreeValue(nullptr, m->priv);
        m->exports_obj = m->meta = m->priv = JS_UNDEFINED;
    }
    g_modules.clear();
    g_mod_by_name.clear();
}

static JSValue eval_module(JSContext *ctx, const char *input, size_t len, const char *filename, int flags) {
    ENTER(ctx);
    JSModuleDef *m = module_new(filename && *filename ? filename : "<input>");
    m->src.assign(input, len);
    g_mod_by_name[m->name] = m;
    std::string err;
    if (!qg_check_module(CX(ctx), m->name, m->src, err)) return JS_ThrowSyntaxError(ctx, "%s", err.c_str());
    JSValue mv = module_value(m);
    return (flags & JS_EVAL_FLAG_COMPILE_ONLY) ? mv : JS_EvalFunction(ctx, mv);
}

/* a module evaluates into a promise, like in QuickJS: a load or link error and an evaluation error both reject it */
extern "C" JSValue JS_EvalFunction(JSContext *ctx, JSValue fun) {
    JSModuleDef *m = def_of(fun);
    if (!m) { JS_FreeValue(ctx, fun); return JS_ThrowInternalError(ctx, "JS_EvalFunction: only modules can be evaluated by the JavaScriptCore adapter"); }
    ENTER(ctx);
    JSValueRef e = nullptr;
    JSObjectRef p = qg_load_module(CX(ctx), m->name, &e);
    m->status = JS_MODULE_STATUS_EVALUATED;
    if (!p) return fail(ctx, e, "module load failed");
    /* QuickJS throws a link error (a missing export) from the call, the
       engine rejects the promise: a SyntaxError is such a failure */
    JSValueRef res = nullptr;
    if (qg_promise_state(CX(ctx), p, &res) == 2 && JSValueIsObject(CX(ctx), res)) {
        JSValueRef a[1] = { res }, he = nullptr;
        JSValueRef k = hcall(ctx, "kind", 1, a, &he);
        S nk("name");
        JSValueRef nm = JSObjectGetProperty(CX(ctx), (JSObjectRef)res, nk, &he);
        JSStringRef ns = nm ? JSValueToStringCopy(CX(ctx), nm, &he) : nullptr;
        bool syn = ns && utf8_of(ns) == "SyntaxError";
        if (ns) JSStringRelease(ns);
        (void)k;
        if (syn) { set_pending(ctx, res); return JS_EXCEPTION; }
    }
    return from_jsc(ctx, p);
}

/* JS_LoadModule answers a promise that settles with the module namespace: the engine's own import() promise does that */
extern "C" JSValue JS_LoadModule(JSContext *ctx, const char *basename, const char *filename) {
    JSValue rf[2], promise = JS_NewPromiseCapability(ctx, rf);
    if (JS_IsException(promise)) return promise;
    std::string full;
    JSModuleDef *m = normalize_name(ctx, basename ? basename : "", filename, full) ? load_module_def(ctx, full) : nullptr;
    JSValueRef e = nullptr;
    JSObjectRef p = nullptr;
    if (m) {
        ENTER(ctx);
        p = qg_import(CX(ctx), m->name, "", &e);
    }
    if (p) {
        /* import() settles through microtasks even for a module without top-level await: run them now, so a caller
           that is itself inside a job still gets its answer at once (requireModule, lws's os lookup) */
        JSValueRef res = nullptr;
        int st = qg_promise_state(CX(ctx), p, &res);
        if (st == 0) {
            qg_drain(CX(ctx));
            st = qg_promise_state(CX(ctx), p, &res);
        }
        if (st == 1 || st == 2) {
            JSValue v = from_jsc(ctx, res), ret = JS_Call(ctx, rf[st == 1 ? 0 : 1], JS_UNDEFINED, 1, &v);
            JS_FreeValue(ctx, ret);
            JS_FreeValue(ctx, v);
            JS_FreeValue(ctx, rf[0]);
            JS_FreeValue(ctx, rf[1]);
            return promise;
        }
        /* the engine's promise settles with the namespace: hand it on */
        JSValue pv = from_jsc(ctx, p), cb[2] = { rf[0], rf[1] };
        JSAtom then = JS_NewAtom(ctx, "then");
        JSValue ret = JS_Invoke(ctx, pv, then, 2, cb);
        JS_FreeAtom(ctx, then);
        JS_FreeValue(ctx, ret);
        JS_FreeValue(ctx, pv);
    } else {
        if (m && e) set_pending(ctx, e);
        JSValue err = JS_GetException(ctx), ret = JS_Call(ctx, rf[1], JS_UNDEFINED, 1, &err);
        JS_FreeValue(ctx, ret);
        JS_FreeValue(ctx, err);
    }
    JS_FreeValue(ctx, rf[0]);
    JS_FreeValue(ctx, rf[1]);
    return promise;
}

extern "C" int JS_ResolveModule(JSContext *ctx, JSValueConst obj) {
    JSModuleDef *m = def_of(obj);
    if (!m) { JS_ThrowTypeError(ctx, "not a module"); return -1; }
    return 0;           /* linking happens when the module is evaluated */
}

extern "C" JSValue JS_GetModuleNamespace(JSContext *ctx, JSModuleDef *m) {
    ENTER(ctx);
    JSValueRef e = nullptr;
    JSObjectRef p = qg_import(CX(ctx), m->name, "", &e);
    if (!p) return fail(ctx, e, "cannot import");
    JSValueRef res = nullptr;
    int st = qg_promise_state(CX(ctx), p, &res);
    if (st == 1) return from_jsc(ctx, res);
    if (st == 2) { set_pending(ctx, res); return JS_EXCEPTION; }
    return JS_ThrowInternalError(ctx, "module '%s' is not evaluated yet", m->name.c_str());
}

extern "C" int JS_GetModuleStatus(JSContext *, JSModuleDef *m) { return m->status; }
extern "C" JS_BOOL JS_IsModuleAsync(JSContext *, JSModuleDef *) { return 0; }   /* the engine does not say */

extern "C" JSValue JS_GetImportMeta(JSContext *ctx, JSModuleDef *m) {
    ENTER(ctx);
    if (JS_IsUndefined(m->meta)) m->meta = JS_NewObject(ctx);
    return JS_DupValue(ctx, m->meta);
}

/* what the QuickJS standalone interpreter puts on import.meta: url and main */
extern "C" int js_module_set_import_meta(JSContext *ctx, JSValueConst func_val, JS_BOOL use_realpath, JS_BOOL is_main) {
    JSModuleDef *m = def_of(func_val);
    if (!m) return -1;
    JSValue meta = JS_GetImportMeta(ctx, m);
    if (JS_IsException(meta)) return -1;
    std::string url = m->name;
    if (url.find(':') == std::string::npos) {
        char *rp = use_realpath ? realpath(url.c_str(), nullptr) : nullptr;
        url = "file://" + std::string(rp ? rp : url.c_str());
        free(rp);
    }
    JS_SetPropertyStr(ctx, meta, "url", JS_NewStringLen(ctx, url.data(), url.size()));
    JS_SetPropertyStr(ctx, meta, "main", JS_NewBool(ctx, is_main));
    JS_FreeValue(ctx, meta);
    return 0;
}

extern "C" JSValue JS_GetModulePrivateValue(JSContext *ctx, JSModuleDef *m) { return JS_DupValue(ctx, m->priv); }
extern "C" int JS_SetModulePrivateValue(JSContext *ctx, JSModuleDef *m, JSValue val) {
    JS_FreeValue(ctx, m->priv);
    m->priv = val;
    return 0;
}

/* adapter extension, not in quickjs.h: run a C module's init and return its exports as one object */
extern "C" JSValue JS_JSC_ModuleExports(JSContext *ctx, JSModuleDef *m) {
    ENTER(ctx);
    std::string src;
    if (!m || !cmod_source(ctx, m, src)) return JS_EXCEPTION;
    return JS_DupValue(ctx, m->exports_obj);
}

extern "C" JSValue JS_ReadObject(JSContext *c, const uint8_t *, size_t, int) {
    return JS_ThrowInternalError(c, "JS_ReadObject: QuickJS bytecode is not supported by the JavaScriptCore adapter");
}

/* ------------------------------------------- what quickjs-libc.c needs */

static int g_strip;
static JSSharedArrayBufferFunctions g_sab;
extern "C" void JS_SetStripInfo(JSRuntime *, int flags) { g_strip = flags; }
extern "C" int JS_GetStripInfo(JSRuntime *) { return g_strip; }
extern "C" void JS_SetSharedArrayBufferFunctions(JSRuntime *, const JSSharedArrayBufferFunctions *sf) { if (sf) g_sab = *sf; }
extern "C" void JS_SetUncatchableException(JSContext *, JS_BOOL) {}   /* the engine has no such flag */

/* the extended JSON of QuickJS (comments, trailing commas) is not understood, plain JSON only */
extern "C" JSValue JS_ParseJSON2(JSContext *ctx, const char *buf, size_t len, const char *filename, int) {
    return JS_ParseJSON(ctx, buf, len, filename);
}

/* the file of the running script: the C API does not tell */
extern "C" JSAtom JS_GetScriptOrModuleName(JSContext *, int) { return 0; }

/* strings raw, everything else as indented JSON, or as a string when that fails */
extern "C" void JS_PrintValue(JSContext *ctx, JSPrintValueWrite *write, void *opaque, JSValueConst val, const JSPrintValueOptions *) {
    JSValue str = JS_UNDEFINED;
    if (JS_IsError(ctx, val)) {
        /* "Name: message" and the stack, which JSON would leave out */
        JSValue st = JS_GetPropertyStr(ctx, val, "stack"), nm = JS_ToString(ctx, val);
        const char *a = JS_ToCString(ctx, nm), *b = JS_IsString(st) ? JS_ToCString(ctx, st) : nullptr;
        std::string out = a ? a : "Error";
        if (b && *b) out += std::string("\n") + b;
        write(opaque, out.data(), out.size());
        if (a) JS_FreeCString(ctx, a);
        if (b) JS_FreeCString(ctx, b);
        JS_FreeValue(ctx, st);
        JS_FreeValue(ctx, nm);
        return;
    }
    if (JS_IsObject(val) && !JS_IsFunction(ctx, val)) {
        JSValue sp = JS_NewInt32(ctx, 0);
        str = JS_JSONStringify(ctx, val, JS_UNDEFINED, sp);
        if (JS_IsException(str) || JS_IsUndefined(str)) {
            JS_FreeValue(ctx, JS_GetException(ctx));
            str = JS_ToString(ctx, val);
        }
    } else
        str = JS_ToString(ctx, val);
    size_t n;
    const char *c = JS_IsException(str) ? nullptr : JS_ToCStringLen(ctx, &n, str);
    if (c) {
        write(opaque, c, n);
        JS_FreeCString(ctx, c);
    } else {
        JS_FreeValue(ctx, JS_GetException(ctx));
        write(opaque, "[object]", 8);
    }
    JS_FreeValue(ctx, str);
}
extern "C" void JS_PrintValueSetDefaultOptions(JSPrintValueOptions *o) { memset(o, 0, sizeof *o); }
extern "C" void JS_PrintValueRT(JSRuntime *rt, JSPrintValueWrite *write, void *opaque, JSValueConst val, const JSPrintValueOptions *o) {
    if (rt->cur) JS_PrintValue(rt->cur, write, opaque, val, o);
}

extern "C" void JS_MarkValue(JSRuntime *, JSValueConst, JS_MarkFunc *) {}   /* no cycle collector */

/* a native function's constructor bit is fixed when it is made: report it */
extern "C" JS_BOOL JS_SetConstructorBit(JSContext *ctx, JSValueConst fn, JS_BOOL) { return JS_IsConstructor(ctx, fn); }
extern "C" JS_BOOL JS_IsLiveObject(JSRuntime *, JSValueConst obj) { return is_obj(obj); }
extern "C" void JS_FreePropertyEnum(JSContext *, JSPropertyEnum *tab, uint32_t) { free(tab); }

/* JS_DefineProperty: a value or an accessor pair, selected by the JS_PROP_HAS_* bits */
extern "C" int JS_DefineProperty(JSContext *ctx, JSValueConst obj, JSAtom prop, JSValueConst val, JSValueConst getter,
                                 JSValueConst setter, int flags) {
    if (flags & (JS_PROP_HAS_GET | JS_PROP_HAS_SET))
        return JS_DefinePropertyGetSet(ctx, obj, prop, JS_DupValue(ctx, getter), JS_DupValue(ctx, setter), flags);
    return JS_DefinePropertyValue(ctx, obj, prop, JS_DupValue(ctx, val), flags);
}

/* ---------------------------------------------------------------- jobs, hooks */

/* a job is a native function the prelude queues as a promise reaction: JavaScriptCore runs the
   queue when the outermost API call returns */
struct Job { JSJobFunc *fn; std::vector<JSValue> argv; JSContext *ctx; };

static JSValue job_run(JSContext *ctx, JSValueConst, int, JSValueConst *, int, JSValue *data) {
    Job *j = (Job *)JS_VALUE_GET_PTR(data[0]);
    (void)ctx;
    JSValue r = j->fn(j->ctx, (int)j->argv.size(), j->argv.data());
    for (JSValue &a : j->argv) JS_FreeValue(j->ctx, a);
    if (JS_IsException(r)) JS_FreeValue(j->ctx, JS_GetException(j->ctx));
    JS_FreeValue(j->ctx, r);
    delete j;
    return JS_UNDEFINED;
}

extern "C" int JS_EnqueueJob(JSContext *ctx, JSJobFunc *fn, int argc, JSValueConst *argv) {
    ENTER(ctx);
    Job *j = new Job{fn, {}, ctx};
    for (int i = 0; i < argc; i++) j->argv.push_back(JS_DupValue(ctx, argv[i]));
    /* the Job pointer rides in a function-data slot as a raw pointer value */
    FnRec *r;
    JSObjectRef fo = make_fn(ctx, (void *)job_run, "", 0, 100, 0, &r);
    if (!fo) return -1;
    JSValue holder = JS_MKPTR(JS_TAG_INT + 100, j);       /* never freed or inspected by anyone else */
    r->data.push_back(holder);
    JSValueRef a[1] = { fo }, e = nullptr;
    return hcall(ctx, "job", 1, a, &e) ? 0 : -1;
}

/* the queue runs by itself, nothing is left pending for the host */
extern "C" int JS_ExecutePendingJob(JSRuntime *rt, JSContext **pctx) {
    if (rt->cur) qg_drain(CX(rt->cur));
    if (pctx) *pctx = rt->cur;
    return 0;
}
extern "C" JS_BOOL JS_IsJobPending(JSRuntime *) { return 0; }

/* no interrupt: a signal ends the process */
extern "C" void JS_SetInterruptHandler(JSRuntime *, JSInterruptHandler *, void *) {}

extern "C" void JS_SetHostPromiseRejectionTracker(JSRuntime *, JSHostPromiseRejectionTracker *cb, void *opaque) {
    g_reject_cb = cb;
    g_reject_opaque = opaque;
}

extern "C" JSRuntime *JS_NewRuntime2(const JSMallocFunctions *, void *) { return JS_NewRuntime(); }   /* the engine owns its allocator */

extern "C" void JS_ComputeMemoryUsage(JSRuntime *, JSMemoryUsage *s) { memset(s, 0, sizeof *s); }
extern "C" void JS_DumpMemoryUsage(FILE *fp, const JSMemoryUsage *, JSRuntime *) {
    fprintf(fp, "memory usage: not available with the JavaScriptCore adapter\n");
}

/* bytecode: QuickJS specific */
extern "C" uint8_t *JS_WriteObject2(JSContext *ctx, size_t *psize, JSValueConst, int, uint8_t ***, size_t *) {
    *psize = 0;
    JS_ThrowInternalError(ctx, "JS_WriteObject: QuickJS bytecode is not supported by the JavaScriptCore adapter");
    return nullptr;
}
extern "C" uint8_t *JS_WriteObject(JSContext *ctx, size_t *psize, JSValueConst obj, int flags) {
    return JS_WriteObject2(ctx, psize, obj, flags, nullptr, nullptr);
}

/* -------------------------------------------------------- exotic classes */

/* JSClassExoticMethods as the callbacks of a JSClass. JavaScriptCore asks the
   hooks before the object's own properties, QuickJS after: the hooks first
   test the ordinary property under a guard that makes the callbacks answer
   "not mine". Property names arrive as strings, symbols never reach the
   hooks, and define_own_property has no callback to ride on */
static int g_guard;

struct XCall {
    JSContext *ctx;
    JSValue self;
    const JSClassExoticMethods *em;
    JSAtom atom;
    XCall(JSObjectRef o, JSStringRef name) : ctx(g_cur) {
        ObjData *d = (ObjData *)JSObjectGetPrivate(o);
        em = g_classes[d->id].exotic;
        self = from_jsc(ctx, o);
        atom = name ? atom_of_string(utf8_of(name)) : 0;
    }
    ~XCall() { JS_FreeValue(ctx, self); }
};

static void free_desc(JSContext *ctx, JSPropertyDescriptor &d) {
    JS_FreeValue(ctx, d.value);
    JS_FreeValue(ctx, d.getter);
    JS_FreeValue(ctx, d.setter);
}

/* the object has the property itself: the hooks stay out of it */
static bool has_ordinary(JSContextRef cx, JSObjectRef o, JSStringRef name) {
    g_guard++;
    bool own = JSObjectHasProperty(cx, o, name);
    g_guard--;
    return own;
}

static bool x_has(JSContextRef cx, JSObjectRef o, JSStringRef name) {
    if (g_guard) return false;
    XCall c(o, name);
    if (c.em->has_property) return c.em->has_property(c.ctx, c.self, c.atom) > 0;
    if (!c.em->get_own_property) return false;
    JSPropertyDescriptor d = { 0, JS_UNDEFINED, JS_UNDEFINED, JS_UNDEFINED };
    int r = c.em->get_own_property(c.ctx, &d, c.self, c.atom);
    if (r > 0) free_desc(c.ctx, d);
    (void)cx;
    return r > 0;
}

static JSValueRef x_get(JSContextRef cx, JSObjectRef o, JSStringRef name, JSValueRef *exception) {
    if (g_guard || has_ordinary(cx, o, name)) return nullptr;
    XCall c(o, name);
    if (c.em->get_property) {
        JSValue rcv = JS_DupValue(c.ctx, c.self);
        JSValue r = c.em->get_property(c.ctx, c.self, c.atom, rcv);
        JS_FreeValue(c.ctx, rcv);
        JSValueRef out = nullptr;
        if (JS_IsException(r)) rethrow(c.ctx, exception, "exotic get failed");
        else out = to_jsc(c.ctx, r);
        JS_FreeValue(c.ctx, r);
        return out;
    }
    if (!c.em->get_own_property) return nullptr;
    JSPropertyDescriptor d = { 0, JS_UNDEFINED, JS_UNDEFINED, JS_UNDEFINED };
    int r = c.em->get_own_property(c.ctx, &d, c.self, c.atom);
    if (r < 0) { rethrow(c.ctx, exception, "exotic get failed"); return nullptr; }
    if (r == 0) return nullptr;
    JSValueRef out = nullptr;
    if (d.flags & JS_PROP_GETSET) {
        if (!JS_IsUndefined(d.getter)) {
            JSValue g = JS_Call(c.ctx, d.getter, c.self, 0, nullptr);
            if (JS_IsException(g)) rethrow(c.ctx, exception, "exotic getter failed");
            else out = to_jsc(c.ctx, g);
            JS_FreeValue(c.ctx, g);
        }
    } else
        out = to_jsc(c.ctx, d.value);
    if (!out && !*exception) out = JSValueMakeUndefined(cx);
    free_desc(c.ctx, d);
    return out;
}

static bool x_set(JSContextRef cx, JSObjectRef o, JSStringRef name, JSValueRef value, JSValueRef *exception) {
    if (g_guard || has_ordinary(cx, o, name)) return false;
    XCall c(o, name);
    if (!c.em->set_property) return false;
    JSValue val = from_jsc(c.ctx, value), rcv = JS_DupValue(c.ctx, c.self);
    int r = c.em->set_property(c.ctx, c.self, c.atom, val, rcv, 0);
    JS_FreeValue(c.ctx, val);
    JS_FreeValue(c.ctx, rcv);
    if (r < 0) rethrow(c.ctx, exception, "exotic set failed");
    return true;
}

static bool x_delete(JSContextRef cx, JSObjectRef o, JSStringRef name, JSValueRef *exception) {
    if (g_guard || has_ordinary(cx, o, name)) return false;
    XCall c(o, name);
    if (!c.em->delete_property) return false;
    int r = c.em->delete_property(c.ctx, c.self, c.atom);
    if (r < 0) { rethrow(c.ctx, exception, "exotic delete failed"); return true; }
    return r > 0;
}

static void x_names(JSContextRef, JSObjectRef o, JSPropertyNameAccumulatorRef acc) {
    XCall c(o, nullptr);
    if (!c.em->get_own_property_names) return;
    JSPropertyEnum *tab = nullptr;
    uint32_t len = 0;
    if (c.em->get_own_property_names(c.ctx, &tab, &len, c.self) < 0) { JS_FreeValue(c.ctx, JS_GetException(c.ctx)); return; }
    for (uint32_t i = 0; i < len; i++) {
        const AtomEnt &e = atom_at(tab[i].atom);
        if (e.kind == 2) continue;
        S n(e.kind == 1 ? std::to_string(e.n) : e.s);
        JSPropertyNameAccumulatorAddName(acc, n);
    }
    JS_FreePropertyEnum(c.ctx, tab, len);
}

static void install_exotic(JSClassDefinition *def, const JSClassExoticMethods *em) {
    if (em->has_property || em->get_own_property) def->hasProperty = x_has;
    def->getProperty = x_get;
    def->setProperty = x_set;
    def->deleteProperty = x_delete;
    def->getPropertyNames = x_names;
}
