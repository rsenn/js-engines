/* QuickJS C API on SpiderMonkey: the unmodified quickjs.h, so a QuickJS C
 * module (examples/point.c) links against this library and runs on the
 * Firefox ESR engine built by ../build-spidermonkey.sh.
 * See quickjs_to_spidermonkey_wrapper_tutorial.md.
 *
 * JSValue stays QuickJS's 16-byte struct.  Scalars are unboxed.  Objects,
 * strings, bigints and symbols point to a refcounted Box (refcount at
 * ptr-4, where the header's inline JS_DupValue/JS_FreeValue expect it).
 * A Box owns one JS::PersistentRooted<JS::Value>, so unlike a napi_value
 * it stays valid across calls and needs no scope bookkeeping.
 *
 * One SpiderMonkey JSContext exists per process (the engine allows one per
 * thread).  A QuickJS JSContext is a global object plus its realm, a
 * QuickJS JSRuntime owns the engine context.
 *
 * ES modules work through SpiderMonkey's module records (JS_Eval with
 * JS_EVAL_TYPE_MODULE, the loader hooks, import.meta, dynamic import), and
 * a C module (JS_NewCModule) can be imported like a source module.
 * Not supported: QuickJS bytecode, the cycle collector hooks.
 */
#include "jsapi.h"
#include "jsfriendapi.h"
#include "js/Initialization.h"
#include "js/Realm.h"
#include "js/Conversions.h"
#include "js/CompilationAndEvaluation.h"
#include "js/CompileOptions.h"
#include "js/SourceText.h"
#include "js/RootingAPI.h"
#include "js/PropertyAndElement.h"
#include "js/PropertyDescriptor.h"
#include "js/Value.h"
#include "js/Promise.h"
#include "js/ArrayBuffer.h"
#include "js/experimental/TypedData.h"
#include "js/JSON.h"
#include "js/BigInt.h"
#include "js/Equality.h"
#include "js/Date.h"
#include "js/Class.h"
#include "js/CallAndConstruct.h"
#include "js/Object.h"
#include "js/CharacterEncoding.h"
#include "js/GlobalObject.h"
#include "js/Symbol.h"
#include "js/Exception.h"
#include "js/Array.h"
#include "js/Context.h"
#include "js/GCAPI.h"
#include "js/String.h"
#include "js/Id.h"
#include "js/Interrupt.h"
#include "js/Modules.h"
#include "js/ScriptPrivate.h"
#include "js/Proxy.h"
#include "js/Wrapper.h"

#include "mozjemalloc_types.h"
#include <cmath>
#include <cstdarg>
#include <cstdio>
#include <cstdlib>
#include <cstring>
#include <malloc.h>
#include <string>
#include <unordered_map>
#include <vector>

/* SpiderMonkey owns the names JSContext, JSRuntime and JSAtom, so the
   engine's own JSContext is SMContext here and quickjs.h gets renamed ones.
   The macros stay defined: below, JSContext is always the QuickJS one. */
using SMContext = ::JSContext;
#define JSContext QJSContext
#define JSRuntime QJSRuntime
#define JSAtom QJSAtom
#include "quickjs.h"

/* ------------------------------------------------------------------ types */

enum { LIVE, FINAL };

struct Body {
    int kind;
    JS::PersistentRooted<JS::Value> *val;   /* LIVE */
    JSClassID fin_id;                       /* FINAL: what a finalizer may look at */
    void *fin_opaque;
};
struct Box { int32_t pad; int32_t rc; Body b; };    /* b at offset 8 */

struct ClassInfo {
    std::string name;
    JSClassFinalizer *fin = nullptr;
    JSClassCall *call = nullptr;
    JSValue proto = JS_UNDEFINED;     /* owned reference, like class_proto[] */
    JSClass *clasp = nullptr;
    const JSClassExoticMethods *exotic = nullptr;
    const void *handler = nullptr;    /* ExoticHandler, when the class has exotic methods */
};

struct JSContext;
struct JSRuntime {
    void *opaque;
    SMContext *cx;
    JSContext *cur;
};
struct JSContext {
    JSRuntime *rt;
    void *opaque;
    JS::PersistentRooted<JSObject *> *global;
    int ref = 1;                      /* JS_DupContext/JS_FreeContext count, the last free destroys */
};

struct FnRec {
    void *fp;
    int cproto;     /* 100: JS_NewCFunctionData */
    int length;
    int magic;
    JSContext *ctx;
    std::vector<JSValue> data;
};

/* a module is either a C module (JS_NewCModule, exports set by its init) or a
   source module (a SpiderMonkey module record).  A C module is imported
   through a generated source module that re-exports the init's values */
struct JSModuleDef {
    std::string name;
    JSModuleInitFunc *init = nullptr;
    std::vector<std::pair<std::string, JSValue>> exports;
    bool is_c = false, inited = false;
    int status = JS_MODULE_STATUS_UNLINKED;
    size_t id = 0;
    JS::PersistentRooted<JSObject *> *record = nullptr;       /* the engine's module record */
    JS::PersistentRooted<JSObject *> *meta = nullptr;         /* import.meta as JS_GetImportMeta hands it out */
    JS::PersistentRooted<JSObject *> *exports_obj = nullptr;  /* C module: the init's exports as an object */
    JSValue priv = JS_UNDEFINED;
};
/* a JSValue of tag JS_TAG_MODULE points at the JSModuleDef, with the refcount the
   header's inline JS_DupValue and JS_FreeValue look for just before it */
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
static std::vector<ClassInfo> g_classes(1);
static std::unordered_map<const JSClass *, JSClassID> g_by_clasp;
static JSClassID g_next_class_id = 1;

static Box *box_of(void *p) { return (Box *)((char *)p - 8); }

/* run the following API call inside the realm of ctx */
struct Scope {
    JSAutoRealm ar;
    explicit Scope(JSContext *c) : ar(c->rt->cx, c->global->get()) { g_cur = c; }
};
#define ENTER(ctx) Scope scope_(ctx)

/* ------------------------------------------------------------ conversions */

static JSValue box_new(JSContext *ctx, int tag, JS::HandleValue v) {
    Box *b = new Box;
    b->pad = 0;
    b->rc = 1;
    b->b.kind = LIVE;
    b->b.val = new JS::PersistentRooted<JS::Value>(ctx->rt->cx, v);
    b->b.fin_id = 0;
    b->b.fin_opaque = nullptr;
    return JS_MKPTR(tag, &b->b);
}

static JSValue from_sm(JSContext *ctx, JS::HandleValue v) {
    if (v.isUndefined()) return JS_UNDEFINED;
    if (v.isNull()) return JS_NULL;
    if (v.isBoolean()) return JS_NewBool(ctx, v.toBoolean());
    if (v.isInt32()) return JS_NewInt32(ctx, v.toInt32());
    if (v.isDouble()) {
        double d = v.toDouble();
        if (d >= INT32_MIN && d <= INT32_MAX && d == (double)(int32_t)d && !(d == 0 && std::signbit(d)))
            return JS_NewInt32(ctx, (int32_t)d);
        return JS_NewFloat64(ctx, d);
    }
    if (v.isString()) return box_new(ctx, JS_TAG_STRING, v);
    if (v.isBigInt()) return box_new(ctx, JS_TAG_BIG_INT, v);
    if (v.isSymbol()) return box_new(ctx, JS_TAG_SYMBOL, v);
    if (v.isObject()) return box_new(ctx, JS_TAG_OBJECT, v);
    return JS_UNDEFINED;
}

/* the value as SpiderMonkey sees it, not rooted: root it before any
   call that can collect (the Box keeps it alive meanwhile) */
static JS::Value to_sm(JSValueConst v) {
    switch (JS_VALUE_GET_TAG(v)) {
    case JS_TAG_INT:     return JS::Int32Value(JS_VALUE_GET_INT(v));
    case JS_TAG_FLOAT64: return JS::DoubleValue(JS_VALUE_GET_FLOAT64(v));
    case JS_TAG_BOOL:    return JS::BooleanValue(JS_VALUE_GET_BOOL(v));
    case JS_TAG_NULL:    return JS::NullValue();
    case JS_TAG_STRING:
    case JS_TAG_BIG_INT:
    case JS_TAG_SYMBOL:
    case JS_TAG_OBJECT: {
        Box *b = box_of(JS_VALUE_GET_PTR(v));
        return b->b.val ? b->b.val->get() : JS::UndefinedValue();
    }
    default:             return JS::UndefinedValue();
    }
}

/* last JS_FreeValue: the header's inline code calls this when rc reaches 0 */
extern "C" void __JS_FreeValue(JSContext *, JSValue v) {
    if (JS_VALUE_GET_TAG(v) == JS_TAG_MODULE) return;       /* owned by the runtime */
    Box *b = box_of(JS_VALUE_GET_PTR(v));
    if (b->b.kind == FINAL) return;
    delete b->b.val;
    delete b;
}
extern "C" void __JS_FreeValueRT(JSRuntime *, JSValue v) { __JS_FreeValue(nullptr, v); }

static bool g_destroying;     /* JS_FreeRuntime is destroying the engine context */

static bool is_obj(JSValueConst v) { return JS_VALUE_GET_TAG(v) == JS_TAG_OBJECT; }

/* the JSObject of a value, primitives become wrapper objects like in JS */
static bool obj_of(JSContext *ctx, JSValueConst v, JS::MutableHandleObject out) {
    SMContext *cx = ctx->rt->cx;
    JS::RootedValue rv(cx, to_sm(v));
    if (rv.isObject()) { out.set(&rv.toObject()); return true; }
    JSObject *o = JS::ToObject(cx, rv);
    if (!o) return false;
    out.set(o);
    return true;
}

/* a JSValue for a value that is only needed during one call: the caller frees it */
static JSValue to_qjs_tmp(JSContext *ctx, JS::HandleValue v) { return from_sm(ctx, v); }

/* ---------------------------------------------------------------- strings */

static bool utf8_of(JSContext *ctx, JSString *s, std::string &out) {
    SMContext *cx = ctx->rt->cx;
    JS::RootedString rs(cx, s);
    JSLinearString *ls = JS_EnsureLinearString(cx, rs);
    if (!ls) return false;
    size_t n = JS::GetDeflatedUTF8StringLength(ls);
    out.resize(n);
    if (n) JS::DeflateStringToUTF8Buffer(ls, mozilla::Span<char>(&out[0], n));
    return true;
}

static JSString *new_utf8(JSContext *ctx, const char *s, size_t n) {
    return JS_NewStringCopyUTF8N(ctx->rt->cx, JS::UTF8Chars(s, n));
}

/* the engine objects ask for the jemalloc arena API of mozglue, this
   library has no jemalloc: arenas map to plain malloc and a pointer
   query answers unknown */
extern "C" void *moz_arena_malloc(size_t, size_t n) { return malloc(n ? n : 1); }
extern "C" void *moz_arena_calloc(size_t, size_t n, size_t m) { return calloc(n ? n : 1, m ? m : 1); }
extern "C" void *moz_arena_realloc(size_t, void *p, size_t n) { return realloc(p, n ? n : 1); }
extern "C" size_t moz_create_arena_with_params(arena_params_t *) { return 0; }
extern "C" void moz_set_max_dirty_page_modifier(int) {}
extern "C" size_t malloc_good_size(size_t n) { return n; }
extern "C" void jemalloc_ptr_info(const void *, void *info) { memset(info, 0, 4 * sizeof(void *)); }

/* ------------------------------------------------------ runtime / context */

static JSClass g_global_class = { "global", JSCLASS_GLOBAL_FLAGS, &JS::DefaultGlobalClassOps };

static void install_module_hooks(SMContext *cx);
static void free_modules();

/* a generated module source gets the exports of a C module through this */
static bool sm_cmod(SMContext *cx, unsigned argc, JS::Value *vp) {
    JS::CallArgs args = JS::CallArgsFromVp(argc, vp);
    size_t id = (size_t)args.get(0).toInt32();
    if (id >= g_modules.size() || !g_modules[id]->exports_obj) { JS_ReportErrorASCII(cx, "no such C module"); return false; }
    args.rval().setObject(*g_modules[id]->exports_obj->get());
    return true;
}

static bool g_inited;

extern "C" JSRuntime *JS_NewRuntime(void) {
    if (g_rt) return nullptr;                 /* one engine context per process */
    if (!g_inited) {
        if (!JS_Init()) return nullptr;
        g_inited = true;
    }
    SMContext *cx = ::JS_NewContext(JS::DefaultHeapMaxBytes);
    if (!cx) return nullptr;
    if (!js::UseInternalJobQueues(cx) || !JS::InitSelfHostedCode(cx)) {
        JS_DestroyContext(cx);
        return nullptr;
    }
    install_module_hooks(cx);
    g_rt = new JSRuntime{nullptr, cx, nullptr};
    return g_rt;
}

extern "C" void JS_FreeRuntime(JSRuntime *rt) {
    if (!rt) return;
    free_modules();
    for (auto &c : g_classes) {
        JS_FreeValue(nullptr, c.proto);
        c.proto = JS_UNDEFINED;
    }
    g_destroying = true;
    JS_DestroyContext(rt->cx);
    g_destroying = false;
    if (g_rt == rt) g_rt = nullptr;
    delete rt;
    JS_ShutDown();                  /* joins the helper threads, or exit() trips over their mutexes */
    g_inited = false;
}

extern "C" void JS_SetRuntimeOpaque(JSRuntime *rt, void *o) { rt->opaque = o; }
extern "C" void *JS_GetRuntimeOpaque(JSRuntime *rt) { return rt->opaque; }
extern "C" void JS_SetContextOpaque(JSContext *c, void *o) { c->opaque = o; }
extern "C" void *JS_GetContextOpaque(JSContext *c) { return c->opaque; }
extern "C" JSRuntime *JS_GetRuntime(JSContext *c) { return c->rt; }
extern "C" JSContext *JS_DupContext(JSContext *c) { c->ref++; return c; }
extern "C" void JS_RunGC(JSRuntime *rt) { JS_GC(rt->cx); }
extern "C" void JS_SetMemoryLimit(JSRuntime *, size_t) {}
extern "C" void JS_SetGCThreshold(JSRuntime *, size_t) {}
extern "C" void JS_SetMaxStackSize(JSRuntime *, size_t) {}
extern "C" void JS_UpdateStackTop(JSRuntime *) {}
extern "C" void JS_SetCanBlock(JSRuntime *, JS_BOOL) {}

extern "C" JSContext *JS_NewContext(JSRuntime *rt) {
    SMContext *cx = rt->cx;
    JS::RealmOptions options;
    JS::RootedObject global(cx, JS_NewGlobalObject(cx, &g_global_class, nullptr, JS::FireOnNewGlobalHook, options));
    if (!global) return nullptr;
    JSContext *ctx = new JSContext{rt, nullptr, new JS::PersistentRooted<JSObject *>(cx, global)};
    JSAutoRealm ar(cx, global);
    if (!JS::InitRealmStandardClasses(cx)) {
        delete ctx->global;
        delete ctx;
        return nullptr;
    }
    if (!JS_DefineFunction(cx, global, "__qjs_sm_cmod", sm_cmod, 1, 0)) {
        delete ctx->global;
        delete ctx;
        return nullptr;
    }
    rt->cur = g_cur = ctx;
    return ctx;
}

extern "C" void JS_FreeContext(JSContext *ctx) {
    if (!ctx) return;
    if (--ctx->ref > 0) return;
    delete ctx->global;
    if (g_cur == ctx) g_cur = nullptr;
    if (ctx->rt->cur == ctx) ctx->rt->cur = nullptr;
    delete ctx;
}

extern "C" JSValue JS_GetGlobalObject(JSContext *ctx) {
    ENTER(ctx);
    JS::RootedValue v(ctx->rt->cx, JS::ObjectValue(*ctx->global->get()));
    return from_sm(ctx, v);
}

/* ------------------------------------------------------------- exceptions */

static JSValue throw_named(JSContext *ctx, const char *name, const char *fmt, va_list ap) {
    ENTER(ctx);
    SMContext *cx = ctx->rt->cx;
    char buf[512];
    vsnprintf(buf, sizeof buf, fmt, ap);
    if (getenv("QJS_ADAPTER_DEBUG")) fprintf(stderr, "[adapter] throw %s: %s\n", name, buf);
    JS::RootedObject global(cx, ctx->global->get());
    JS::RootedValue ctor(cx), msg(cx);
    JS::RootedObject err(cx);
    JSString *s = new_utf8(ctx, buf, strlen(buf));
    if (s) msg.setString(s);
    if (s && JS_GetProperty(cx, global, name, &ctor) && ctor.isObject() &&
        JS::Construct(cx, ctor, JS::HandleValueArray(msg), &err)) {
        JS::RootedValue ev(cx, JS::ObjectValue(*err));
        JS_SetPendingException(cx, ev);
    } else if (!JS_IsExceptionPending(cx)) {
        JS_ReportErrorASCII(cx, "%s", buf);
    }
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
extern "C" JSValue JS_ThrowOutOfMemory(JSContext *ctx) {
    ENTER(ctx);
    JS_ReportOutOfMemory(ctx->rt->cx);
    return JS_EXCEPTION;
}

extern "C" JSValue JS_Throw(JSContext *ctx, JSValue obj) {
    ENTER(ctx);
    JS::RootedValue v(ctx->rt->cx, to_sm(obj));
    JS_SetPendingException(ctx->rt->cx, v);
    JS_FreeValue(ctx, obj);
    return JS_EXCEPTION;
}

extern "C" JSValue JS_GetException(JSContext *ctx) {
    ENTER(ctx);
    SMContext *cx = ctx->rt->cx;
    JS::RootedValue v(cx);
    if (!JS_IsExceptionPending(cx)) return JS_NULL;
    bool got = JS_GetPendingException(cx, &v);
    JS_ClearPendingException(cx);
    return got ? from_sm(ctx, v) : JS_NULL;
}

extern "C" JS_BOOL JS_HasException(JSContext *ctx) { return JS_IsExceptionPending(ctx->rt->cx); }

extern "C" JSValue JS_NewError(JSContext *ctx) {
    ENTER(ctx);
    SMContext *cx = ctx->rt->cx;
    JS::RootedObject global(cx, ctx->global->get());
    JS::RootedValue ctor(cx), msg(cx, JS::StringValue(JS_GetEmptyString(cx)));
    JS::RootedObject err(cx);
    if (!JS_GetProperty(cx, global, "Error", &ctor) || !JS::Construct(cx, ctor, JS::HandleValueArray(msg), &err))
        return JS_EXCEPTION;
    JS::RootedValue ev(cx, JS::ObjectValue(*err));
    return from_sm(ctx, ev);
}

/* a failed engine call leaves its exception pending, make one if none */
static JSValue fail(JSContext *ctx, const char *msg) {
    if (!JS_IsExceptionPending(ctx->rt->cx)) JS_ReportErrorASCII(ctx->rt->cx, "%s", msg);
    return JS_EXCEPTION;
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

/* ------------------------------------------------------------------ atoms */

/* a JSAtom is an index into a table of interned keys: a UTF-8 string, an
   array index or a symbol.  The table lives as long as the process */
struct AtomEnt {
    int kind;                                     /* 0 string, 1 index, 2 symbol */
    std::string s;
    uint32_t n;
    JS::PersistentRooted<JS::Value> *sym;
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
static JSAtom atom_sym(JSContext *ctx, JS::HandleValue sym) {
    for (size_t i = 1; i < g_atoms.size(); i++)
        if (g_atoms[i].kind == 2 && g_atoms[i].sym->get().toSymbol() == sym.toSymbol()) return (JSAtom)i;
    g_atoms.push_back(AtomEnt{2, std::string(), 0, new JS::PersistentRooted<JS::Value>(ctx->rt->cx, sym)});
    return (JSAtom)(g_atoms.size() - 1);
}

static bool atom_id(JSContext *ctx, JSAtom a, JS::MutableHandleId id) {
    SMContext *cx = ctx->rt->cx;
    const AtomEnt &e = g_atoms[a < g_atoms.size() ? a : 0];
    if (e.kind == 1) return JS_IndexToId(cx, e.n, id);
    if (e.kind == 2) { id.set(JS::PropertyKey::Symbol(e.sym->get().toSymbol())); return true; }
    JS::RootedString s(cx, new_utf8(ctx, e.s.data(), e.s.size()));
    return s && JS_StringToId(cx, s, id);
}

static JSAtom atom_of_id(JSContext *ctx, JS::HandleId id) {
    if (id.isInt()) return atom_num((uint32_t)id.toInt());
    if (id.isSymbol()) {
        JS::RootedValue sv(ctx->rt->cx, JS::SymbolValue(id.toSymbol()));
        return atom_sym(ctx, sv);
    }
    std::string s;
    if (!id.isString() || !utf8_of(ctx, id.toString(), s)) return 0;
    return atom_str(s.data(), s.size());
}

static JSValue atom_value(JSContext *ctx, JSAtom a) {
    SMContext *cx = ctx->rt->cx;
    const AtomEnt &e = g_atoms[a < g_atoms.size() ? a : 0];
    JS::RootedValue v(cx);
    if (e.kind == 1) {
        if (e.n <= INT32_MAX) v.setInt32((int32_t)e.n); else v.setDouble(e.n);
    } else if (e.kind == 2) {
        v.set(e.sym->get());
    } else {
        JSString *s = new_utf8(ctx, e.s.data(), e.s.size());
        if (!s) return JS_EXCEPTION;
        v.setString(s);
    }
    return from_sm(ctx, v);
}

extern "C" JSAtom JS_NewAtomLen(JSContext *, const char *s, size_t n) { return atom_str(s, n); }
extern "C" JSAtom JS_NewAtom(JSContext *, const char *s) { return atom_str(s, strlen(s)); }
extern "C" JSAtom JS_NewAtomUInt32(JSContext *, uint32_t n) { return atom_num(n); }
extern "C" JSAtom JS_DupAtom(JSContext *, JSAtom a) { return a; }
extern "C" void JS_FreeAtom(JSContext *, JSAtom) {}
extern "C" void JS_FreeAtomRT(JSRuntime *, JSAtom) {}

extern "C" const char *JS_ToCStringLen2(JSContext *ctx, size_t *plen, JSValueConst v, JS_BOOL);

extern "C" JSAtom JS_ValueToAtom(JSContext *ctx, JSValueConst v) {
    if (JS_VALUE_GET_TAG(v) == JS_TAG_INT && JS_VALUE_GET_INT(v) >= 0) return atom_num(JS_VALUE_GET_INT(v));
    if (JS_VALUE_GET_TAG(v) == JS_TAG_SYMBOL) {
        JS::RootedValue sv(ctx->rt->cx, to_sm(v));
        return atom_sym(ctx, sv);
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
    std::string t = e.kind == 1 ? std::to_string(e.n) : e.s;
    if (plen) *plen = t.size();
    return strdup(t.c_str());
}
extern "C" JSValue JS_AtomToValue(JSContext *ctx, JSAtom a) { ENTER(ctx); return atom_value(ctx, a); }
extern "C" JSValue JS_AtomToString(JSContext *ctx, JSAtom a) {
    ENTER(ctx);
    const AtomEnt &e = g_atoms[a < g_atoms.size() ? a : 0];
    if (e.kind != 1) return atom_value(ctx, a);
    std::string t = std::to_string(e.n);
    JS::RootedValue v(ctx->rt->cx);
    JSString *s = new_utf8(ctx, t.data(), t.size());
    if (!s) return JS_EXCEPTION;
    v.setString(s);
    return from_sm(ctx, v);
}

/* -------------------------------------------------------------- primitives */

extern "C" JSValue JS_NewStringLen(JSContext *ctx, const char *s, size_t n) {
    ENTER(ctx);
    JSString *str = new_utf8(ctx, s, n);
    if (!str) return JS_EXCEPTION;
    JS::RootedValue v(ctx->rt->cx, JS::StringValue(str));
    return from_sm(ctx, v);
}

extern "C" JSValue JS_NewBigInt64(JSContext *ctx, int64_t i) {
    ENTER(ctx);
    JS::BigInt *b = JS::NumberToBigInt(ctx->rt->cx, i);
    if (!b) return JS_EXCEPTION;
    JS::RootedValue v(ctx->rt->cx, JS::BigIntValue(b));
    return from_sm(ctx, v);
}
extern "C" JSValue JS_NewBigUint64(JSContext *ctx, uint64_t i) {
    ENTER(ctx);
    JS::BigInt *b = JS::NumberToBigInt(ctx->rt->cx, i);
    if (!b) return JS_EXCEPTION;
    JS::RootedValue v(ctx->rt->cx, JS::BigIntValue(b));
    return from_sm(ctx, v);
}
extern "C" int JS_ToBigInt64(JSContext *ctx, int64_t *pres, JSValueConst v) {
    if (JS_VALUE_GET_TAG(v) != JS_TAG_BIG_INT) { JS_ThrowTypeError(ctx, "not a BigInt"); return -1; }
    *pres = JS::ToBigInt64(to_sm(v).toBigInt());
    return 0;
}

extern "C" JSValue JS_NewDate(JSContext *ctx, double ms) {
    ENTER(ctx);
    JSObject *d = JS::NewDateObject(ctx->rt->cx, JS::TimeClip(ms));
    if (!d) return JS_EXCEPTION;
    JS::RootedValue v(ctx->rt->cx, JS::ObjectValue(*d));
    return from_sm(ctx, v);
}

extern "C" const char *JS_ToCStringLen2(JSContext *ctx, size_t *plen, JSValueConst v, JS_BOOL) {
    ENTER(ctx);
    SMContext *cx = ctx->rt->cx;
    JS::RootedValue rv(cx, to_sm(v));
    JSString *s = rv.isString() ? rv.toString() : JS::ToString(cx, rv);
    std::string t;
    if (!s || !utf8_of(ctx, s, t)) return nullptr;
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
        JS::RootedValue rv(ctx->rt->cx, to_sm(v));
        return JS::ToNumber(ctx->rt->cx, rv, out);
    }
    }
}

extern "C" int JS_ToFloat64(JSContext *ctx, double *pres, JSValueConst v) { return to_double(ctx, v, pres) ? 0 : -1; }

extern "C" int JS_ToInt32(JSContext *ctx, int32_t *pres, JSValueConst v) {
    if (JS_VALUE_GET_TAG(v) == JS_TAG_INT) { *pres = JS_VALUE_GET_INT(v); return 0; }
    ENTER(ctx);
    JS::RootedValue rv(ctx->rt->cx, to_sm(v));
    return JS::ToInt32(ctx->rt->cx, rv, pres) ? 0 : -1;
}

extern "C" int JS_ToBool(JSContext *, JSValueConst v) {
    JS::Value sv = to_sm(v);
    return JS::ToBoolean(JS::Handle<JS::Value>::fromMarkedLocation(&sv));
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
    JS::RootedValue x(ctx->rt->cx, to_sm(a)), y(ctx->rt->cx, to_sm(b));
    bool same = false;
    return JS::SameValue(ctx->rt->cx, x, y, &same) ? same : -1;
}
extern "C" int JS_StrictEq(JSContext *ctx, JSValueConst a, JSValueConst b) {
    ENTER(ctx);
    JS::RootedValue x(ctx->rt->cx, to_sm(a)), y(ctx->rt->cx, to_sm(b));
    bool eq = false;
    return JS::StrictlyEqual(ctx->rt->cx, x, y, &eq) ? eq : -1;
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

/* an instance of a class with exotic methods is a proxy around the classed
   object, which carries the class id and the opaque pointer */
static const char g_exotic_family = 0;
static JSObject *real_of(JSObject *o) {
    if (js::IsProxy(o) && js::GetProxyHandler(o)->family() == &g_exotic_family) return js::GetProxyTargetObject(o);
    return o;
}

static JSClassID class_id_of(JSObject *o) {
    o = real_of(o);
    auto it = g_by_clasp.find(JS::GetClass(o));
    return it == g_by_clasp.end() ? 0 : it->second;
}

/* runs when the GC collects the object: no engine calls in here, so the
   class finalizer gets a FINAL box that only knows its opaque pointer */
static void sm_finalize(JS::GCContext *, JSObject *obj) {
    JSClassID id = class_id_of(obj);
    ClassInfo &ci = g_classes[id];
    if (!ci.fin) return;
    Box b;
    b.pad = 0; b.rc = 1;
    b.b.kind = FINAL; b.b.val = nullptr;
    b.b.fin_id = id;
    b.b.fin_opaque = JS::GetReservedSlot(obj, 1).toPrivate();
    ci.fin(g_rt, JS_MKPTR(JS_TAG_OBJECT, &b.b));
}

static bool sm_class_call(SMContext *cx, unsigned argc, JS::Value *vp);
static JSObject *new_exotic_proxy(JSContext *ctx, JSClassID id, JS::HandleValue target, JS::HandleObject proto);
static unsigned attrs_of(int flags, bool accessor);
static bool pack_args(JSContext *ctx, int argc, JSValueConst *argv, JS::RootedValueVector &out);

extern "C" int JS_NewClass(JSRuntime *, JSClassID id, const JSClassDef *def) {
    ClassInfo &ci = class_at(id);
    ci.name = def->class_name;
    ci.fin = def->finalizer;
    ci.call = def->call;
    ci.exotic = def->exotic;
    ci.handler = nullptr;
    JSClassOps *ops = new JSClassOps{};
    ops->finalize = sm_finalize;
    if (def->call) ops->call = sm_class_call;
    ci.clasp = new JSClass{strdup(def->class_name), JSCLASS_HAS_RESERVED_SLOTS(2) | JSCLASS_FOREGROUND_FINALIZE, ops};
    g_by_clasp[ci.clasp] = id;
    return 0;
}

extern "C" int JS_IsRegisteredClass(JSRuntime *, JSClassID id) { return id < g_classes.size() && g_classes[id].clasp; }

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
    SMContext *cx = ctx->rt->cx;
    if (id >= g_classes.size() || !g_classes[id].clasp) return JS_ThrowInternalError(ctx, "class %u is not registered", id);
    JS::RootedValue pv(cx, to_sm(proto));
    JS::RootedObject po(cx, pv.isObject() ? &pv.toObject() : nullptr);
    JS::RootedObject o(cx, JS_NewObjectWithGivenProto(cx, g_classes[id].clasp, po));
    if (!o) return JS_EXCEPTION;
    JS::SetReservedSlot(o, 0, JS::Int32Value((int32_t)id));
    JS::SetReservedSlot(o, 1, JS::PrivateValue(nullptr));
    JS::RootedValue v(cx, JS::ObjectValue(*o));
    if (g_classes[id].exotic) {
        JS::RootedObject px(cx, new_exotic_proxy(ctx, id, v, po));
        if (!px) return JS_EXCEPTION;
        v.setObject(*px);
    }
    return from_sm(ctx, v);
}

extern "C" JSValue JS_NewObjectClass(JSContext *c, int id) {
    JSValue p = JS_GetClassProto(c, id);
    JSValue o = JS_NewObjectProtoClass(c, p, id);
    JS_FreeValue(c, p);
    return o;
}

extern "C" JSValue JS_NewObject(JSContext *ctx) {
    ENTER(ctx);
    JS::RootedObject o(ctx->rt->cx, JS_NewPlainObject(ctx->rt->cx));
    if (!o) return JS_EXCEPTION;
    JS::RootedValue v(ctx->rt->cx, JS::ObjectValue(*o));
    return from_sm(ctx, v);
}

extern "C" JSValue JS_NewObjectProto(JSContext *ctx, JSValueConst proto) {
    ENTER(ctx);
    SMContext *cx = ctx->rt->cx;
    JS::RootedValue pv(cx, to_sm(proto));
    JS::RootedObject po(cx, pv.isObject() ? &pv.toObject() : nullptr);
    JS::RootedObject o(cx, JS_NewObjectWithGivenProto(cx, nullptr, po));
    if (!o) return JS_EXCEPTION;
    JS::RootedValue v(cx, JS::ObjectValue(*o));
    return from_sm(ctx, v);
}

extern "C" void JS_SetOpaque(JSValue obj, void *opaque) {
    if (!is_obj(obj)) return;
    JSObject *o = real_of(&to_sm(obj).toObject());
    if (class_id_of(o)) JS::SetReservedSlot(o, 1, JS::PrivateValue(opaque));
}

extern "C" void *JS_GetOpaque(JSValueConst obj, JSClassID id) {
    if (!is_obj(obj)) return nullptr;
    Box *b = box_of(JS_VALUE_GET_PTR(obj));
    if (b->b.kind == FINAL) return b->b.fin_id == id ? b->b.fin_opaque : nullptr;
    /* the runtime is being destroyed: the GC finalizes every object in an order of its own and the rooted values of
       other boxes are gone, so a finalizer that reads an object it keeps a reference to (a module of wasm.so, its
       env) must see "none" */
    if (g_destroying) return nullptr;
    JSObject *o = real_of(&to_sm(obj).toObject());
    if (!JS::GetClass(o) || class_id_of(o) != id) return nullptr;
    return JS::GetReservedSlot(o, 1).toPrivate();
}

extern "C" void *JS_GetOpaque2(JSContext *ctx, JSValueConst obj, JSClassID id) {
    void *p = JS_GetOpaque(obj, id);
    if (!p) JS_ThrowTypeError(ctx, "not a %s object", id < g_classes.size() ? g_classes[id].name.c_str() : "?");
    return p;
}

/* a builtin object has no class id of its own: hand each kind its own
   stable id above every id JS_NewClassID gives out */
extern "C" JSClassID JS_GetClassID(JSValue v) {
    if (!is_obj(v)) return 0;
    JSObject *o = &to_sm(v).toObject();
    if (JSClassID id = class_id_of(o)) return id;
    static std::unordered_map<std::string, JSClassID> kinds;
    const char *n = JS::GetClass(o)->name;
    auto it = kinds.find(n);
    if (it != kinds.end()) return it->second;
    return kinds[n] = 0x10000 + (JSClassID)kinds.size();
}

/* ------------------------------------------------------- native functions */

static bool sm_dispatch(SMContext *cx, unsigned argc, JS::Value *vp) {
    JS::CallArgs args = JS::CallArgsFromVp(argc, vp);
    JSObject *callee = &args.callee();
    FnRec *r = (FnRec *)js::GetFunctionNativeReserved(callee, 0).toPrivate();
    JSContext *ctx = r->ctx;
    g_cur = ctx;
    enum { MAXARGS = 32 };
    bool constructing = args.isConstructing();
    JS::RootedValue thisv(cx, constructing ? JS::Value(args.newTarget()) : JS::Value(args.thisv()));
    JSValue jthis = from_sm(ctx, thisv);
    int n = (int)args.length() > r->length ? (int)args.length() : r->length;
    if (n > MAXARGS) n = MAXARGS;
    JSValue jargv[MAXARGS];
    for (int i = 0; i < n; i++) {
        JS::RootedValue a(cx, (unsigned)i < args.length() ? JS::Value(args[i]) : JS::UndefinedValue());
        jargv[i] = from_sm(ctx, a);
    }
    int ac = (int)args.length() > MAXARGS ? MAXARGS : (int)args.length();

    JSCFunctionType f; f.generic = (JSCFunction *)r->fp;
    JSValue res;
    switch (r->cproto) {
    case JS_CFUNC_generic:       res = f.generic(ctx, jthis, ac, jargv); break;
    case JS_CFUNC_generic_magic: res = f.generic_magic(ctx, jthis, ac, jargv, r->magic); break;
    case JS_CFUNC_constructor:
    case JS_CFUNC_constructor_or_func:
        if (!constructing && r->cproto == JS_CFUNC_constructor) { res = JS_ThrowTypeError(ctx, "must be called with new"); break; }
        res = f.generic(ctx, jthis, ac, jargv); break;
    case JS_CFUNC_constructor_magic:
    case JS_CFUNC_constructor_or_func_magic:
        if (!constructing && r->cproto == JS_CFUNC_constructor_magic) { res = JS_ThrowTypeError(ctx, "must be called with new"); break; }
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

    bool ok = !JS_IsException(res);
    if (ok) args.rval().set(to_sm(res));
    else if (!JS_IsExceptionPending(cx)) JS_ReportErrorASCII(cx, "native function failed");
    JS_FreeValue(ctx, jthis);
    for (int i = 0; i < n; i++) JS_FreeValue(ctx, jargv[i]);
    JS_FreeValue(ctx, res);
    return ok;
}

/* a class with a call hook has callable instances, the hook gets
   (function object, this, args) like QuickJS does */
static bool sm_class_call(SMContext *cx, unsigned argc, JS::Value *vp) {
    JS::CallArgs args = JS::CallArgsFromVp(argc, vp);
    JSObject *callee = &args.callee();
    JSContext *ctx = g_cur;
    JSClassCall *call = g_classes[class_id_of(callee)].call;
    JS::RootedValue fv(cx, JS::ObjectValue(*callee)), thisv(cx, args.thisv());
    JSValue self = from_sm(ctx, fv), jthis = from_sm(ctx, thisv);
    int n = (int)args.length() > 32 ? 32 : (int)args.length();
    JSValue jargv[32];
    for (int i = 0; i < n; i++) {
        JS::RootedValue a(cx, args[i]);
        jargv[i] = from_sm(ctx, a);
    }
    JSValue res = call(ctx, self, jthis, n, jargv, 0);
    bool ok = !JS_IsException(res);
    if (ok) args.rval().set(to_sm(res));
    else if (!JS_IsExceptionPending(cx)) JS_ReportErrorASCII(cx, "native call failed");
    JS_FreeValue(ctx, res);
    for (int i = 0; i < n; i++) JS_FreeValue(ctx, jargv[i]);
    JS_FreeValue(ctx, self);
    JS_FreeValue(ctx, jthis);
    return ok;
}

static JSObject *make_fn(JSContext *ctx, void *fp, const char *name, int length, int cproto, int magic, FnRec **out = nullptr) {
    SMContext *cx = ctx->rt->cx;
    bool ctor = cproto == JS_CFUNC_constructor || cproto == JS_CFUNC_constructor_magic ||
                cproto == JS_CFUNC_constructor_or_func || cproto == JS_CFUNC_constructor_or_func_magic;
    JSFunction *fn = js::NewFunctionWithReserved(cx, sm_dispatch, length, ctor ? JSFUN_CONSTRUCTOR : 0, name);
    if (!fn) return nullptr;
    JSObject *fo = JS_GetFunctionObject(fn);
    FnRec *r = new FnRec{fp, cproto, length, magic, ctx, {}};
    js::SetFunctionNativeReserved(fo, 0, JS::PrivateValue(r));
    if (out) *out = r;
    return fo;
}

extern "C" JSValue JS_NewCFunction2(JSContext *ctx, JSCFunction *func, const char *name, int length,
                                    JSCFunctionEnum cproto, int magic) {
    ENTER(ctx);
    JSObject *fo = make_fn(ctx, (void *)func, name, length, cproto, magic);
    if (!fo) return JS_EXCEPTION;
    JS::RootedValue v(ctx->rt->cx, JS::ObjectValue(*fo));
    return from_sm(ctx, v);
}

extern "C" JSValue JS_NewCFunctionData(JSContext *ctx, JSCFunctionData *func, int length, int magic, int data_len,
                                       JSValueConst *data) {
    ENTER(ctx);
    FnRec *r;
    JSObject *fo = make_fn(ctx, (void *)func, "", length, 100, magic, &r);
    if (!fo) return JS_EXCEPTION;
    for (int i = 0; i < data_len; i++) r->data.push_back(JS_DupValue(ctx, data[i]));
    JS::RootedValue v(ctx->rt->cx, JS::ObjectValue(*fo));
    return from_sm(ctx, v);
}

extern "C" JS_BOOL JS_IsFunction(JSContext *, JSValueConst v) {
    return is_obj(v) && JS::IsCallable(&to_sm(v).toObject());
}
extern "C" JS_BOOL JS_IsConstructor(JSContext *, JSValueConst v) {
    return is_obj(v) && JS::IsConstructor(&to_sm(v).toObject());
}

/* ------------------------------------------------------ property access */

/* QuickJS property flags as SpiderMonkey attributes */
static unsigned attrs_of(int flags, bool accessor) {
    unsigned a = 0;
    if (flags & JS_PROP_ENUMERABLE) a |= JSPROP_ENUMERATE;
    if (!(flags & JS_PROP_CONFIGURABLE)) a |= JSPROP_PERMANENT;
    if (!accessor && !(flags & JS_PROP_WRITABLE)) a |= JSPROP_READONLY;
    return a;
}

extern "C" JSValue JS_GetPropertyInternal(JSContext *ctx, JSValueConst obj, JSAtom prop, JSValueConst receiver, JS_BOOL) {
    ENTER(ctx);
    SMContext *cx = ctx->rt->cx;
    JS::RootedObject o(cx);
    JS::RootedId id(cx);
    JS::RootedValue rcv(cx, to_sm(receiver)), rv(cx);
    if (!obj_of(ctx, obj, &o) || !atom_id(ctx, prop, &id) || !JS_ForwardGetPropertyTo(cx, o, id, rcv, &rv))
        return fail(ctx, "cannot read property");
    return from_sm(ctx, rv);
}

extern "C" int JS_SetPropertyInternal(JSContext *ctx, JSValueConst obj, JSAtom prop, JSValue val, JSValueConst receiver, int flags) {
    ENTER(ctx);
    SMContext *cx = ctx->rt->cx;
    JS::RootedObject o(cx);
    JS::RootedId id(cx);
    JS::RootedValue v(cx, to_sm(val)), rcv(cx, to_sm(receiver));
    JS::ObjectOpResult res;
    int ret = -1;
    if (obj_of(ctx, obj, &o) && atom_id(ctx, prop, &id) && JS_ForwardSetPropertyTo(cx, o, id, v, rcv, res)) {
        if (res.ok()) ret = 1;
        else if (flags & JS_PROP_THROW) { JS_ReportErrorASCII(cx, "cannot set property"); ret = -1; }
        else ret = 0;
    }
    JS_FreeValue(ctx, val);
    return ret;
}

extern "C" JSValue JS_GetPropertyStr(JSContext *ctx, JSValueConst obj, const char *name) {
    JSAtom a = JS_NewAtom(ctx, name);
    return JS_GetPropertyInternal(ctx, obj, a, obj, 0);
}
extern "C" int JS_SetPropertyStr(JSContext *ctx, JSValueConst obj, const char *name, JSValue val) {
    JSAtom a = JS_NewAtom(ctx, name);
    return JS_SetPropertyInternal(ctx, obj, a, val, obj, JS_PROP_THROW);
}

extern "C" JSValue JS_GetPropertyUint32(JSContext *ctx, JSValueConst obj, uint32_t idx) {
    ENTER(ctx);
    JS::RootedObject o(ctx->rt->cx);
    JS::RootedValue rv(ctx->rt->cx);
    if (!obj_of(ctx, obj, &o) || !JS_GetElement(ctx->rt->cx, o, idx, &rv)) return fail(ctx, "cannot read element");
    return from_sm(ctx, rv);
}
extern "C" int JS_SetPropertyUint32(JSContext *ctx, JSValueConst obj, uint32_t idx, JSValue val) {
    ENTER(ctx);
    JS::RootedObject o(ctx->rt->cx);
    JS::RootedValue v(ctx->rt->cx, to_sm(val));
    bool ok = obj_of(ctx, obj, &o) && JS_SetElement(ctx->rt->cx, o, idx, v);
    JS_FreeValue(ctx, val);
    return ok ? 1 : -1;
}
extern "C" int JS_SetPropertyInt64(JSContext *ctx, JSValueConst obj, int64_t idx, JSValue val) {
    if (idx >= 0 && idx <= INT32_MAX) return JS_SetPropertyUint32(ctx, obj, (uint32_t)idx, val);
    std::string k = std::to_string(idx);
    JSAtom a = atom_str(k.data(), k.size());
    return JS_SetPropertyInternal(ctx, obj, a, val, obj, JS_PROP_THROW);
}

extern "C" int JS_HasProperty(JSContext *ctx, JSValueConst obj, JSAtom prop) {
    ENTER(ctx);
    JS::RootedObject o(ctx->rt->cx);
    JS::RootedId id(ctx->rt->cx);
    bool has = false;
    if (!obj_of(ctx, obj, &o) || !atom_id(ctx, prop, &id) || !JS_HasPropertyById(ctx->rt->cx, o, id, &has)) return -1;
    return has;
}

extern "C" int JS_DeleteProperty(JSContext *ctx, JSValueConst obj, JSAtom prop, int flags) {
    ENTER(ctx);
    SMContext *cx = ctx->rt->cx;
    JS::RootedObject o(cx);
    JS::RootedId id(cx);
    JS::ObjectOpResult res;
    if (!obj_of(ctx, obj, &o) || !atom_id(ctx, prop, &id) || !JS_DeletePropertyById(cx, o, id, res)) return -1;
    if (!res.ok() && (flags & JS_PROP_THROW)) { JS_ReportErrorASCII(cx, "cannot delete property"); return -1; }
    return res.ok();
}

extern "C" int JS_DefinePropertyValue(JSContext *ctx, JSValueConst obj, JSAtom prop, JSValue val, int flags) {
    ENTER(ctx);
    SMContext *cx = ctx->rt->cx;
    JS::RootedObject o(cx);
    JS::RootedId id(cx);
    JS::RootedValue v(cx, to_sm(val));
    bool ok = obj_of(ctx, obj, &o) && atom_id(ctx, prop, &id) && JS_DefinePropertyById(cx, o, id, v, attrs_of(flags, false));
    JS_FreeValue(ctx, val);
    return ok ? 1 : -1;
}
extern "C" int JS_DefinePropertyValueStr(JSContext *ctx, JSValueConst obj, const char *prop, JSValue val, int flags) {
    return JS_DefinePropertyValue(ctx, obj, JS_NewAtom(ctx, prop), val, flags);
}
extern "C" int JS_DefinePropertyValueUint32(JSContext *ctx, JSValueConst obj, uint32_t idx, JSValue val, int flags) {
    return JS_DefinePropertyValue(ctx, obj, atom_num(idx), val, flags);
}

extern "C" int JS_DefinePropertyGetSet(JSContext *ctx, JSValueConst obj, JSAtom prop, JSValue getter, JSValue setter, int flags) {
    ENTER(ctx);
    SMContext *cx = ctx->rt->cx;
    JS::RootedObject o(cx);
    JS::RootedId id(cx);
    JS::RootedValue gv(cx, to_sm(getter)), sv(cx, to_sm(setter));
    JS::RootedObject g(cx, gv.isObject() ? &gv.toObject() : nullptr), s(cx, sv.isObject() ? &sv.toObject() : nullptr);
    bool ok = obj_of(ctx, obj, &o) && atom_id(ctx, prop, &id) && JS_DefinePropertyById(cx, o, id, g, s, attrs_of(flags, true));
    JS_FreeValue(ctx, getter);
    JS_FreeValue(ctx, setter);
    return ok ? 1 : -1;
}

extern "C" JSValue JS_NewArray(JSContext *ctx) {
    ENTER(ctx);
    JSObject *a = JS::NewArrayObject(ctx->rt->cx, 0);
    if (!a) return JS_EXCEPTION;
    JS::RootedValue v(ctx->rt->cx, JS::ObjectValue(*a));
    return from_sm(ctx, v);
}
extern "C" int JS_IsArray(JSContext *ctx, JSValueConst v) {
    if (!is_obj(v)) return 0;
    ENTER(ctx);
    JS::RootedObject o(ctx->rt->cx, &to_sm(v).toObject());
    bool r = false;
    return JS::IsArray(ctx->rt->cx, o, &r) ? r : -1;
}

extern "C" JSValue JS_GetPrototype(JSContext *ctx, JSValueConst v) {
    ENTER(ctx);
    JS::RootedObject o(ctx->rt->cx), p(ctx->rt->cx);
    if (!obj_of(ctx, v, &o) || !JS_GetPrototype(ctx->rt->cx, o, &p)) return JS_EXCEPTION;
    JS::RootedValue pv(ctx->rt->cx, p ? JS::ObjectValue(*p) : JS::NullValue());
    return from_sm(ctx, pv);
}
extern "C" int JS_SetPrototype(JSContext *ctx, JSValueConst v, JSValueConst proto) {
    ENTER(ctx);
    JS::RootedObject o(ctx->rt->cx);
    JS::RootedValue pv(ctx->rt->cx, to_sm(proto));
    JS::RootedObject p(ctx->rt->cx, pv.isObject() ? &pv.toObject() : nullptr);
    return obj_of(ctx, v, &o) && JS_SetPrototype(ctx->rt->cx, o, p) ? 1 : -1;
}
extern "C" int JS_PreventExtensions(JSContext *ctx, JSValueConst obj) {
    ENTER(ctx);
    JS::RootedObject o(ctx->rt->cx);
    JS::ObjectOpResult res;
    return obj_of(ctx, obj, &o) && JS_PreventExtensions(ctx->rt->cx, o, res) && res.ok() ? 1 : -1;
}
extern "C" int JS_IsInstanceOf(JSContext *ctx, JSValueConst v, JSValueConst ctor) {
    ENTER(ctx);
    JS::RootedValue cv(ctx->rt->cx, to_sm(ctor)), vv(ctx->rt->cx, to_sm(v));
    if (!cv.isObject()) { JS_ThrowTypeError(ctx, "invalid 'instanceof' right operand"); return -1; }
    JS::RootedObject c(ctx->rt->cx, &cv.toObject());
    bool r = false;
    return JS_HasInstance(ctx->rt->cx, c, vv, &r) ? r : -1;
}

extern "C" int JS_GetOwnPropertyNames(JSContext *ctx, JSPropertyEnum **ptab, uint32_t *plen, JSValueConst obj, int flags) {
    ENTER(ctx);
    SMContext *cx = ctx->rt->cx;
    JS::RootedObject o(cx);
    if (!obj_of(ctx, obj, &o)) return -1;
    unsigned it = JSITER_OWNONLY;
    if (!(flags & JS_GPN_ENUM_ONLY)) it |= JSITER_HIDDEN;
    if (flags & JS_GPN_SYMBOL_MASK) it |= JSITER_SYMBOLS;
    if (!(flags & JS_GPN_STRING_MASK)) it |= JSITER_SYMBOLSONLY;
    JS::RootedIdVector ids(cx);
    if (!js::GetPropertyKeys(cx, o, it, &ids)) return -1;
    JSPropertyEnum *tab = (JSPropertyEnum *)calloc(ids.length() ? ids.length() : 1, sizeof *tab);
    uint32_t k = 0;
    JS::RootedId id(cx);
    for (size_t i = 0; i < ids.length(); i++) {
        id = ids[i];
        if (id.isString() == false && id.isInt() == false && id.isSymbol() == false) continue;
        JSAtom a = atom_of_id(ctx, id);
        if (!a) continue;
        bool is_enum = true;
        JS::Rooted<mozilla::Maybe<JS::PropertyDescriptor>> desc(cx);
        if (JS_GetOwnPropertyDescriptorById(cx, o, id, &desc) && desc.isSome()) is_enum = desc->enumerable();
        tab[k].is_enumerable = is_enum;
        tab[k].atom = a;
        k++;
    }
    *ptab = tab;
    *plen = k;
    return 0;
}

/* ------------------------------------------------------------ call, eval */

static bool pack_args(JSContext *ctx, int argc, JSValueConst *argv, JS::RootedValueVector &out) {
    for (int i = 0; i < argc; i++)
        if (!out.append(to_sm(argv[i]))) return false;
    (void)ctx;
    return true;
}

extern "C" JSValue JS_Call(JSContext *ctx, JSValueConst fn, JSValueConst thisv, int argc, JSValueConst *argv) {
    ENTER(ctx);
    SMContext *cx = ctx->rt->cx;
    JS::RootedValue f(cx, to_sm(fn)), t(cx, to_sm(thisv)), rv(cx);
    JS::RootedValueVector args(cx);
    if (!pack_args(ctx, argc, argv, args) || !JS::Call(cx, t, f, args, &rv)) return fail(ctx, "call failed");
    return from_sm(ctx, rv);
}
extern "C" JSValue JS_CallConstructor(JSContext *ctx, JSValueConst fn, int argc, JSValueConst *argv) {
    ENTER(ctx);
    SMContext *cx = ctx->rt->cx;
    JS::RootedValue f(cx, to_sm(fn));
    JS::RootedObject res(cx);
    JS::RootedValueVector args(cx);
    if (!pack_args(ctx, argc, argv, args) || !JS::Construct(cx, f, args, &res)) return fail(ctx, "construct failed");
    JS::RootedValue rv(cx, JS::ObjectValue(*res));
    return from_sm(ctx, rv);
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
    SMContext *cx = ctx->rt->cx;
    if ((flags & JS_EVAL_TYPE_MASK) == JS_EVAL_TYPE_MODULE) return eval_module(ctx, input, len, filename, flags);
    if (flags & JS_EVAL_FLAG_COMPILE_ONLY)
        return JS_ThrowInternalError(ctx, "JS_Eval: compile only is supported for modules, not for scripts");
    JS::CompileOptions options(cx);
    options.setFileAndLine(filename ? filename : "<input>", 1);
    if (flags & JS_EVAL_FLAG_STRICT) options.setForceStrictMode();
    JS::SourceText<mozilla::Utf8Unit> src;
    JS::RootedValue rv(cx);
    if (!src.init(cx, input, len, JS::SourceOwnership::Borrowed) || !JS::Evaluate(cx, options, src, &rv))
        return fail(ctx, "script failed");
    return from_sm(ctx, rv);
}
extern "C" JSValue JS_EvalThis(JSContext *c, JSValueConst, const char *input, size_t len, const char *file, int flags) {
    return JS_Eval(c, input, len, file, flags);
}

extern "C" int JS_ExecutePendingJob(JSRuntime *rt, JSContext **pctx) {
    if (rt->cur) { Scope s(rt->cur); js::RunJobs(rt->cx); }
    if (pctx) *pctx = rt->cur;
    return 0;                                   /* the queue is drained */
}
extern "C" void js_std_loop(JSContext *ctx) { ENTER(ctx); js::RunJobs(ctx->rt->cx); }

/* ----------------------------------------------------------------- JSON */

static bool json_cb(const char16_t *buf, uint32_t len, void *data) {
    ((std::u16string *)data)->append(buf, len);
    return true;
}

extern "C" JSValue JS_JSONStringify(JSContext *ctx, JSValueConst obj, JSValueConst replacer, JSValueConst space) {
    ENTER(ctx);
    SMContext *cx = ctx->rt->cx;
    JS::RootedValue v(cx, to_sm(obj)), rep(cx, to_sm(replacer)), sp(cx, to_sm(space));
    JS::RootedObject ro(cx, rep.isObject() ? &rep.toObject() : nullptr);
    std::u16string out;
    if (!JS_Stringify(cx, &v, ro, sp, json_cb, &out)) return fail(ctx, "stringify failed");
    if (v.isUndefined() && out.empty()) return JS_UNDEFINED;
    JS::RootedString s(cx, JS_NewUCStringCopyN(cx, out.data(), out.size()));
    if (!s) return JS_EXCEPTION;
    JS::RootedValue sv(cx, JS::StringValue(s));
    return from_sm(ctx, sv);
}

extern "C" JSValue JS_ParseJSON(JSContext *ctx, const char *buf, size_t len, const char *) {
    ENTER(ctx);
    SMContext *cx = ctx->rt->cx;
    JS::RootedString s(cx, new_utf8(ctx, buf, len));
    JS::RootedValue rv(cx);
    if (!s || !JS_ParseJSON(cx, s, &rv)) return fail(ctx, "invalid JSON");
    return from_sm(ctx, rv);
}

/* --------------------------------------------------- ArrayBuffer, typed */

struct ExtBuf { JSFreeArrayBufferDataFunc *fn; void *opaque; };
static void ext_buf_free(void *contents, void *user) {
    ExtBuf *e = (ExtBuf *)user;
    if (e->fn) e->fn(g_rt, e->opaque, contents);
    delete e;
}

extern "C" JSValue JS_NewArrayBufferCopy(JSContext *ctx, const uint8_t *buf, size_t len) {
    ENTER(ctx);
    JSObject *ab = JS::NewArrayBuffer(ctx->rt->cx, len);
    if (!ab) return JS_EXCEPTION;
    if (len) {
        bool shared;
        JS::AutoCheckCannotGC nogc;
        memcpy(JS::GetArrayBufferData(ab, &shared, nogc), buf, len);
    }
    JS::RootedValue v(ctx->rt->cx, JS::ObjectValue(*ab));
    return from_sm(ctx, v);
}

extern "C" JSValue JS_NewArrayBuffer(JSContext *ctx, uint8_t *buf, size_t len, JSFreeArrayBufferDataFunc *fn, void *opaque, JS_BOOL) {
    ENTER(ctx);
    ExtBuf *e = new ExtBuf{fn, opaque};
    mozilla::UniquePtr<void, JS::BufferContentsDeleter> contents(buf, JS::BufferContentsDeleter(ext_buf_free, e));
    JSObject *ab = JS::NewExternalArrayBuffer(ctx->rt->cx, len, std::move(contents));
    if (!ab) return JS_EXCEPTION;
    JS::RootedValue v(ctx->rt->cx, JS::ObjectValue(*ab));
    return from_sm(ctx, v);
}

extern "C" uint8_t *JS_GetArrayBuffer(JSContext *ctx, size_t *psize, JSValueConst obj) {
    if (is_obj(obj)) {
        JSObject *o = JS::UnwrapArrayBuffer(&to_sm(obj).toObject());
        if (o) {
            bool shared;
            uint8_t *data;
            JS::GetArrayBufferLengthAndData(o, psize, &shared, &data);
            return data;
        }
    }
    JS_ThrowTypeError(ctx, "not an ArrayBuffer");
    return nullptr;
}

extern "C" JSValue JS_GetTypedArrayBuffer(JSContext *ctx, JSValueConst obj, size_t *poff, size_t *plen, size_t *pbpe) {
    ENTER(ctx);
    SMContext *cx = ctx->rt->cx;
    JSObject *o = is_obj(obj) && JS_IsArrayBufferViewObject(&to_sm(obj).toObject()) ? &to_sm(obj).toObject() : nullptr;
    if (!o) return JS_ThrowTypeError(ctx, "not a TypedArray");
    JS::RootedObject view(cx, o);
    bool shared;
    JS::RootedObject buf(cx, JS_GetArrayBufferViewBuffer(cx, view, &shared));
    if (!buf) return JS_EXCEPTION;
    size_t bytes = JS_GetArrayBufferViewByteLength(view);
    JS::Scalar::Type t = JS_GetArrayBufferViewType(view);
    size_t bpe = t < JS::Scalar::MaxTypedArrayViewType ? JS::Scalar::byteSize(t) : 1;
    if (poff) *poff = JS_GetArrayBufferViewByteOffset(view);
    if (plen) *plen = bytes;
    if (pbpe) *pbpe = bpe;
    JS::RootedValue v(cx, JS::ObjectValue(*buf));
    return from_sm(ctx, v);
}

extern "C" void JS_DetachArrayBuffer(JSContext *ctx, JSValueConst obj) {
    ENTER(ctx);
    JS::RootedObject o(ctx->rt->cx, &to_sm(obj).toObject());
    JS::DetachArrayBuffer(ctx->rt->cx, o);
}

/* --------------------------------------------------------------- promises */

/* resolve and reject functions: slot 0 holds the promise, slot 1 the mode */
static bool sm_settle(SMContext *cx, unsigned argc, JS::Value *vp) {
    JS::CallArgs args = JS::CallArgsFromVp(argc, vp);
    JSObject *callee = &args.callee();
    JS::RootedObject p(cx, &js::GetFunctionNativeReserved(callee, 0).toObject());
    bool resolve = js::GetFunctionNativeReserved(callee, 1).toBoolean();
    JS::RootedValue v(cx, args.get(0));
    bool ok = resolve ? JS::ResolvePromise(cx, p, v) : JS::RejectPromise(cx, p, v);
    args.rval().setUndefined();
    return ok;
}

extern "C" JSValue JS_NewPromiseCapability(JSContext *ctx, JSValue *resolving_funcs) {
    ENTER(ctx);
    SMContext *cx = ctx->rt->cx;
    JS::RootedObject p(cx, JS::NewPromiseObject(cx, nullptr));
    if (!p) return JS_EXCEPTION;
    for (int i = 0; i < 2; i++) {
        JSFunction *fn = js::NewFunctionWithReserved(cx, sm_settle, 1, 0, i ? "reject" : "resolve");
        if (!fn) return JS_EXCEPTION;
        JSObject *fo = JS_GetFunctionObject(fn);
        js::SetFunctionNativeReserved(fo, 0, JS::ObjectValue(*p));
        js::SetFunctionNativeReserved(fo, 1, JS::BooleanValue(i == 0));
        JS::RootedValue fv(cx, JS::ObjectValue(*fo));
        resolving_funcs[i] = from_sm(ctx, fv);
    }
    JS::RootedValue pv(cx, JS::ObjectValue(*p));
    return from_sm(ctx, pv);
}

extern "C" JSPromiseStateEnum JS_PromiseState(JSContext *, JSValueConst v) {
    if (!is_obj(v)) return (JSPromiseStateEnum)-1;
    JSObject *o = &to_sm(v).toObject();
    JS::Handle<JSObject *> h = JS::Handle<JSObject *>::fromMarkedLocation(&o);
    if (!JS::IsPromiseObject(h)) return (JSPromiseStateEnum)-1;
    return (JSPromiseStateEnum)JS::GetPromiseState(h);
}
extern "C" JSValue JS_PromiseResult(JSContext *ctx, JSValueConst v) {
    if (JS_PromiseState(ctx, v) < 0) return JS_UNDEFINED;
    ENTER(ctx);
    JS::RootedObject p(ctx->rt->cx, &to_sm(v).toObject());
    JS::RootedValue r(ctx->rt->cx, JS::GetPromiseResult(p));
    return from_sm(ctx, r);
}

/* ---------------------------------------------------------- function lists */

static int apply_list(JSContext *ctx, JS::HandleObject obj, const JSCFunctionListEntry *tab, int len);

/* a data entry of a function list as a value, false for accessors */
static bool value_from_entry(JSContext *ctx, const JSCFunctionListEntry *e, JS::MutableHandleValue out) {
    SMContext *cx = ctx->rt->cx;
    switch (e->def_type) {
    case JS_DEF_CFUNC: {
        JSObject *fo = make_fn(ctx, (void *)e->u.func.cfunc.generic, e->name, e->u.func.length, e->u.func.cproto, e->magic);
        if (!fo) return false;
        out.setObject(*fo);
        return true;
    }
    case JS_DEF_PROP_INT32:     out.setInt32(e->u.i32); return true;
    case JS_DEF_PROP_INT64:     out.setDouble((double)e->u.i64); return true;
    case JS_DEF_PROP_DOUBLE:    out.setDouble(e->u.f64); return true;
    case JS_DEF_PROP_UNDEFINED: out.setUndefined(); return true;
    case JS_DEF_PROP_BOOL:      out.setBoolean(e->u.i32 != 0); return true;
    case JS_DEF_PROP_STRING: {
        JSString *s = new_utf8(ctx, e->u.str, strlen(e->u.str));
        if (!s) return false;
        out.setString(s);
        return true;
    }
    case JS_DEF_OBJECT: {
        JS::RootedObject o(cx, JS_NewPlainObject(cx));
        if (!o || apply_list(ctx, o, e->u.prop_list.tab, e->u.prop_list.len) < 0) return false;
        out.setObject(*o);
        return true;
    }
    default:
        JS_ThrowInternalError(ctx, "function list entry type %d not implemented", e->def_type);
        return false;
    }
}

static int apply_list(JSContext *ctx, JS::HandleObject obj, const JSCFunctionListEntry *tab, int len) {
    SMContext *cx = ctx->rt->cx;
    for (int i = 0; i < len; i++) {
        const JSCFunctionListEntry *e = &tab[i];
        JS::RootedValue v(cx);
        if (e->def_type == JS_DEF_CGETSET || e->def_type == JS_DEF_CGETSET_MAGIC) {
            bool mg = e->def_type == JS_DEF_CGETSET_MAGIC;
            JS::RootedObject g(cx), s(cx);
            if (e->u.getset.get.generic)
                g = make_fn(ctx, (void *)e->u.getset.get.generic, e->name, 0, mg ? JS_CFUNC_getter_magic : JS_CFUNC_getter, e->magic);
            if (e->u.getset.set.generic)
                s = make_fn(ctx, (void *)e->u.getset.set.generic, e->name, 1, mg ? JS_CFUNC_setter_magic : JS_CFUNC_setter, e->magic);
            JS::RootedId id(cx);
            JS::RootedString name(cx, JS_NewStringCopyZ(cx, e->name));
            if (!name || !JS_StringToId(cx, name, &id) || !JS_DefinePropertyById(cx, obj, id, g, s, attrs_of(e->prop_flags, true))) return -1;
            continue;
        }
        if (e->def_type == JS_DEF_ALIAS) {
            if (!JS_GetProperty(cx, obj, e->u.alias.name, &v)) return -1;
        } else if (!value_from_entry(ctx, e, &v)) {
            return -1;
        }
        if (!JS_DefineProperty(cx, obj, e->name, v, attrs_of(e->prop_flags, false))) return -1;
    }
    return 0;
}

extern "C" int JS_SetPropertyFunctionList(JSContext *ctx, JSValueConst objv, const JSCFunctionListEntry *tab, int len) {
    ENTER(ctx);
    JS::RootedObject o(ctx->rt->cx);
    return obj_of(ctx, objv, &o) ? apply_list(ctx, o, tab, len) : -1;
}

extern "C" int JS_SetConstructor(JSContext *ctx, JSValueConst func, JSValueConst proto) {
    ENTER(ctx);
    SMContext *cx = ctx->rt->cx;
    JS::RootedObject f(cx, &to_sm(func).toObject()), p(cx, &to_sm(proto).toObject());
    JS::RootedValue pv(cx, JS::ObjectValue(*p)), fv(cx, JS::ObjectValue(*f));
    if (!JS_DefineProperty(cx, f, "prototype", pv, JSPROP_READONLY | JSPROP_PERMANENT)) return -1;
    return JS_DefineProperty(cx, p, "constructor", fv, 0) ? 0 : -1;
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
    /* the API takes ownership of val.  A module may export one value under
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
        JS::RootedValue v(ctx->rt->cx);
        if (!value_from_entry(ctx, &tab[i], &v)) return -1;
        JS_SetModuleExport(ctx, m, tab[i].name, from_sm(ctx, v));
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
            if (dir.empty() || dir.size() >= 3 && dir.compare(dir.size() - 3, 3, "../") == 0 || dir == "..") { dir += "../"; i += 3; continue; }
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

static JSObject *compile_module(JSContext *ctx, JSModuleDef *m, const char *src, size_t len) {
    SMContext *cx = ctx->rt->cx;
    JS::CompileOptions options(cx);
    options.setFileAndLine(m->name.c_str(), 1);
    JS::SourceText<mozilla::Utf8Unit> st;
    if (!st.init(cx, src, len, JS::SourceOwnership::Borrowed)) return nullptr;
    JSObject *rec = JS::CompileModule(cx, options, st);
    if (!rec) return nullptr;
    JS::SetModulePrivate(rec, JS::PrivateValue(m));
    m->record = new JS::PersistentRooted<JSObject *>(cx, rec);
    return rec;
}

/* a C module: run its init, then a generated source module that re-exports what the init set */
static JSObject *record_of(JSContext *ctx, JSModuleDef *m) {
    if (m->record) return m->record->get();
    if (!m->is_c) { JS_ThrowInternalError(ctx, "module '%s' has no code", m->name.c_str()); return nullptr; }
    SMContext *cx = ctx->rt->cx;
    if (!m->inited) {
        m->inited = true;
        if (m->init && m->init(ctx, m) < 0) { if (!JS_IsExceptionPending(cx)) JS_ThrowInternalError(ctx, "module init failed"); return nullptr; }
        JS::RootedObject eo(cx, JS_NewPlainObject(cx));
        if (!eo) return nullptr;
        for (auto &e : m->exports) {
            JS::RootedValue v(cx, to_sm(e.second));
            if (!JS_DefineProperty(cx, eo, e.first.c_str(), v, JSPROP_ENUMERATE)) return nullptr;
        }
        m->exports_obj = new JS::PersistentRooted<JSObject *>(cx, eo);
    }
    std::string src = "const __m = globalThis.__qjs_sm_cmod(" + std::to_string(m->id) + ");\n";
    int i = 0;
    for (auto &e : m->exports) {
        std::string quoted = "\"" + e.first + "\"", v = "__v" + std::to_string(i++);
        if (e.first == "default") src += "export default __m[\"default\"];\n";
        else src += "const " + v + " = __m[" + quoted + "]; export { " + v + " as " + quoted + " };\n";
    }
    return compile_module(ctx, m, src.data(), src.size());
}

/* load the dependency graph (the hook answers at once), then link */
struct LoadState { bool done = false, failed = false; JS::PersistentRooted<JS::Value> *err = nullptr; };
static bool on_loaded(SMContext *, JS::Handle<JS::Value> host) { ((LoadState *)host.toPrivate())->done = true; return true; }
static bool on_failed(SMContext *cx, JS::Handle<JS::Value> host, JS::Handle<JS::Value> error) {
    LoadState *s = (LoadState *)host.toPrivate();
    s->done = s->failed = true;
    s->err = new JS::PersistentRooted<JS::Value>(cx, error);
    return true;
}

/* the loading hooks of the engine: SpiderMonkey asks for the module a request stands for, the QuickJS
   normalize and loader functions answer, and the answer is reported back at once (synchronous loading) */
static bool sm_module_load(SMContext *cx, JS::Handle<JSScript *> referrer, JS::Handle<JSObject *> request, JS::Handle<JS::Value>,
                           JS::Handle<JS::Value> payload, uint32_t, JS::ColumnNumberOneOrigin) {
    JSContext *ctx = g_cur;
    JS::RootedString spec(cx, JS::GetModuleRequestSpecifier(cx, request));
    std::string name, base, full;
    if (!spec || !utf8_of(ctx, spec, name)) return false;
    if (referrer) {
        JS::Value priv = JS::GetScriptPrivate(referrer);
        if (!priv.isUndefined()) base = ((JSModuleDef *)priv.toPrivate())->name;
    }
    if (!normalize_name(ctx, base, name, full)) return false;
    JSModuleDef *def = load_module_def(ctx, full);
    if (!def) return false;
    JS::RootedObject rec(cx, record_of(ctx, def));
    if (!rec) return false;
    JS::RootedObject po(cx, payload.isObject() ? &payload.toObject() : nullptr);
    if (po && JS::IsPromiseObject(po)) {
        /* import(): the graph below the module is loaded first, as the engine's own shell does */
        LoadState st;
        JS::RootedValue host(cx, JS::PrivateValue(&st));
        if (!JS::LoadRequestedModules(cx, rec, host, on_loaded, on_failed)) return JS::FinishLoadingImportedModuleFailedWithPendingException(cx, payload);
        if (st.failed) {
            JS::RootedValue e(cx, st.err->get());
            delete st.err;
            return JS::FinishLoadingImportedModuleFailed(cx, payload, e);
        }
        if (!st.done) {
            JS_ThrowInternalError(ctx, "module '%s': dependencies were not loaded synchronously", full.c_str());
            return JS::FinishLoadingImportedModuleFailedWithPendingException(cx, payload);
        }
        return JS::FinishLoadingImportedModule(cx, nullptr, request, payload, rec, false);
    }
    return JS::FinishLoadingImportedModule(cx, referrer, request, payload, rec, false);
}

/* import.meta: the properties the host put on the object JS_GetImportMeta returned */
static bool sm_module_meta(SMContext *cx, JS::Handle<JSObject *> record, JS::Handle<JSObject *> meta_object) {
    JSModuleDef *m = (JSModuleDef *)JS::GetModulePrivate(record).toPrivate();
    if (!m || !m->meta) return true;
    JS::RootedObject src(cx, m->meta->get());
    JS::RootedIdVector ids(cx);
    if (!js::GetPropertyKeys(cx, src, JSITER_OWNONLY, &ids)) return false;
    JS::RootedValue v(cx);
    JS::RootedId id(cx);
    for (size_t i = 0; i < ids.length(); i++) {
        id = ids[i];
        if (!JS_GetPropertyById(cx, src, id, &v) || !JS_DefinePropertyById(cx, meta_object, id, v, JSPROP_ENUMERATE)) return false;
    }
    return true;
}

static void install_module_hooks(SMContext *cx) {
    auto *srt = JS_GetRuntime(cx);
    JS::SetModuleLoadHook(srt, sm_module_load);
    JS::SetModuleMetadataHook(srt, sm_module_meta);
}

static void free_modules() {
    for (JSModuleDef *m : g_modules) {
        delete m->record; m->record = nullptr;
        delete m->meta; m->meta = nullptr;
        delete m->exports_obj; m->exports_obj = nullptr;
        JS_FreeValue(nullptr, m->priv);
        m->priv = JS_UNDEFINED;
    }
    g_modules.clear();
    g_mod_by_name.clear();
}

static bool link_module(JSContext *ctx, JSModuleDef *m) {
    if (m->status >= JS_MODULE_STATUS_LINKED) return true;
    SMContext *cx = ctx->rt->cx;
    JS::RootedObject rec(cx, record_of(ctx, m));
    if (!rec) return false;
    LoadState st;
    JS::RootedValue host(cx, JS::PrivateValue(&st));
    if (!JS::LoadRequestedModules(cx, rec, host, on_loaded, on_failed)) return false;
    if (st.failed) {
        JS::RootedValue e(cx, st.err->get());
        delete st.err;
        JS_SetPendingException(cx, e);
        return false;
    }
    if (!st.done) { JS_ThrowInternalError(ctx, "module '%s': dependencies were not loaded synchronously", m->name.c_str()); return false; }
    if (!JS::ModuleLink(cx, rec)) return false;
    m->status = JS_MODULE_STATUS_LINKED;
    return true;
}

static JSValue eval_module(JSContext *ctx, const char *input, size_t len, const char *filename, int flags) {
    ENTER(ctx);
    JSModuleDef *m = module_new(filename && *filename ? filename : "<input>");
    if (!compile_module(ctx, m, input, len)) return fail(ctx, "module did not compile");
    JSValue mv = module_value(m);
    return (flags & JS_EVAL_FLAG_COMPILE_ONLY) ? mv : JS_EvalFunction(ctx, mv);
}

/* a module evaluates into a promise, like in QuickJS: a load or link error is thrown, an evaluation error rejects */
extern "C" JSValue JS_EvalFunction(JSContext *ctx, JSValue fun) {
    JSModuleDef *m = def_of(fun);
    if (!m) { JS_FreeValue(ctx, fun); return JS_ThrowInternalError(ctx, "JS_EvalFunction: only modules can be evaluated by the SpiderMonkey adapter"); }
    ENTER(ctx);
    SMContext *cx = ctx->rt->cx;
    if (!link_module(ctx, m)) return JS_EXCEPTION;
    JS::RootedObject rec(cx, record_of(ctx, m));
    JS::RootedValue rv(cx);
    m->status = JS_MODULE_STATUS_EVALUATED;
    if (!JS::ModuleEvaluate(cx, rec, &rv)) {
        JS::RootedValue ex(cx);
        if (!JS_GetPendingException(cx, &ex)) return JS_EXCEPTION;
        JS_ClearPendingException(cx);
        JS::RootedObject rejected(cx, JS::CallOriginalPromiseReject(cx, ex));
        if (!rejected) return JS_EXCEPTION;
        rv.setObject(*rejected);
    } else if (!rv.isObject()) {
        JS::RootedValue undef(cx);
        JS::RootedObject resolved(cx, JS::CallOriginalPromiseResolve(cx, undef));
        if (!resolved) return JS_EXCEPTION;
        rv.setObject(*resolved);
    }
    return from_sm(ctx, rv);
}

/* JS_LoadModule answers a promise that settles with the module namespace (quickjs.c JS_LoadModuleInternal):
   func_data = resolve, reject, the module value; the evaluation promise is chained to them */
static JSValue load_module_fulfilled(JSContext *ctx, JSValueConst, int, JSValueConst *, int, JSValue *data) {
    JSModuleDef *m = def_of(data[2]);
    JSValue ns = m ? JS_GetModuleNamespace(ctx, m) : JS_UNDEFINED;
    JSValue ret;
    if (JS_IsException(ns)) {
        JSValue err = JS_GetException(ctx);
        ret = JS_Call(ctx, data[1], JS_UNDEFINED, 1, &err);
        JS_FreeValue(ctx, err);
    } else {
        ret = JS_Call(ctx, data[0], JS_UNDEFINED, 1, &ns);
        JS_FreeValue(ctx, ns);
    }
    JS_FreeValue(ctx, ret);
    return JS_UNDEFINED;
}

static JSValue load_module_rejected(JSContext *ctx, JSValueConst, int argc, JSValueConst *argv, int, JSValue *data) {
    JSValueConst none = JS_UNDEFINED;
    JSValue ret = JS_Call(ctx, data[1], JS_UNDEFINED, 1, argc > 0 ? argv : &none);
    JS_FreeValue(ctx, ret);
    return JS_UNDEFINED;
}

extern "C" JSValue JS_LoadModule(JSContext *ctx, const char *basename, const char *filename) {
    JSValue rf[2], promise = JS_NewPromiseCapability(ctx, rf);
    if (JS_IsException(promise)) return promise;
    std::string full;
    JSModuleDef *m = normalize_name(ctx, basename ? basename : "", filename, full) ? load_module_def(ctx, full) : nullptr;
    JSValue ev = m ? JS_EvalFunction(ctx, module_value(m)) : JS_EXCEPTION;
    if (JS_IsException(ev)) {
        JSValue err = JS_GetException(ctx), ret = JS_Call(ctx, rf[1], JS_UNDEFINED, 1, &err);
        JS_FreeValue(ctx, ret);
        JS_FreeValue(ctx, err);
    } else if (JS_PromiseState(ctx, ev) != JS_PROMISE_PENDING) {
        /* a module without top-level await is evaluated at once: settle the answer now, so a caller that is itself
           inside a job (where no job can be run from here) does not need one (requireModule, lws's os lookup) */
        JSValue data[3] = { rf[0], rf[1], module_value(m) };
        if (JS_PromiseState(ctx, ev) == JS_PROMISE_FULFILLED) {
            JSValue ret = load_module_fulfilled(ctx, JS_UNDEFINED, 0, nullptr, 0, data);
            JS_FreeValue(ctx, ret);
        } else {
            JSValue err = JS_PromiseResult(ctx, ev), ret = JS_Call(ctx, rf[1], JS_UNDEFINED, 1, &err);
            JS_FreeValue(ctx, ret);
            JS_FreeValue(ctx, err);
        }
        JS_FreeValue(ctx, ev);
    } else {
        JSValue data[3] = { rf[0], rf[1], module_value(m) };
        JSValue cb[2] = { JS_NewCFunctionData(ctx, load_module_fulfilled, 0, 0, 3, data), JS_NewCFunctionData(ctx, load_module_rejected, 0, 0, 3, data) };
        JSAtom then = JS_NewAtom(ctx, "then");
        JSValue ret = JS_Invoke(ctx, ev, then, 2, cb);
        JS_FreeAtom(ctx, then);
        JS_FreeValue(ctx, ret);
        JS_FreeValue(ctx, cb[0]);
        JS_FreeValue(ctx, cb[1]);
        JS_FreeValue(ctx, ev);
    }
    JS_FreeValue(ctx, rf[0]);
    JS_FreeValue(ctx, rf[1]);
    return promise;
}

extern "C" int JS_ResolveModule(JSContext *ctx, JSValueConst obj) {
    JSModuleDef *m = def_of(obj);
    if (!m) { JS_ThrowTypeError(ctx, "not a module"); return -1; }
    ENTER(ctx);
    return link_module(ctx, m) ? 0 : -1;
}

extern "C" JSValue JS_GetModuleNamespace(JSContext *ctx, JSModuleDef *m) {
    ENTER(ctx);
    SMContext *cx = ctx->rt->cx;
    if (!link_module(ctx, m)) return JS_EXCEPTION;
    JS::RootedObject rec(cx, record_of(ctx, m));
    JSObject *ns = JS::GetModuleNamespace(cx, rec);
    if (!ns) return JS_EXCEPTION;
    JS::RootedValue v(cx, JS::ObjectValue(*ns));
    return from_sm(ctx, v);
}

extern "C" int JS_GetModuleStatus(JSContext *, JSModuleDef *m) { return m->status; }
extern "C" JS_BOOL JS_IsModuleAsync(JSContext *, JSModuleDef *) { return 0; }   /* the engine does not say */

extern "C" JSValue JS_GetImportMeta(JSContext *ctx, JSModuleDef *m) {
    ENTER(ctx);
    if (!m->meta) {
        JSObject *o = JS_NewPlainObject(ctx->rt->cx);
        if (!o) return JS_EXCEPTION;
        m->meta = new JS::PersistentRooted<JSObject *>(ctx->rt->cx, o);
    }
    JS::RootedValue v(ctx->rt->cx, JS::ObjectValue(*m->meta->get()));
    return from_sm(ctx, v);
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
extern "C" JSValue JS_SM_ModuleExports(JSContext *ctx, JSModuleDef *m) {
    ENTER(ctx);
    if (!m || !record_of(ctx, m)) return JS_EXCEPTION;
    JS::RootedValue v(ctx->rt->cx, JS::ObjectValue(*m->exports_obj->get()));
    return from_sm(ctx, v);
}
extern "C" JSValue JS_ReadObject(JSContext *c, const uint8_t *, size_t, int) {
    return JS_ThrowInternalError(c, "JS_ReadObject: QuickJS bytecode is not supported by the SpiderMonkey adapter");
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

/* the file of the running script; the stack level is ignored */
extern "C" JSAtom JS_GetScriptOrModuleName(JSContext *ctx, int) {
    JS::AutoFilename file;
    if (!JS::DescribeScriptedCaller(&file, ctx->rt->cx) || !file.get()) return 0;
    return atom_str(file.get(), strlen(file.get()));
}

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


/* -------------------------------------------------------- exotic classes */

/* JSClassExoticMethods on a proxy: the proxy forwards to the classed object,
   and asks the QuickJS hooks about what the object itself does not have,
   the order QuickJS uses (ordinary properties first, then the hooks) */
struct ExoticHandler : public js::ForwardingProxyHandler {
    JSClassID id;
    const JSClassExoticMethods *em;
    ExoticHandler(JSClassID i, const JSClassExoticMethods *e) : js::ForwardingProxyHandler(&g_exotic_family), id(i), em(e) {}

    /* the hook caller's view: the QuickJS context, the proxy as a JSValue, the key as an atom */
    struct Call {
        JSContext *ctx;
        JSValue self;
        JSAtom atom;
        Call(SMContext *cx, JS::HandleObject proxy, JS::HandleId key) {
            ctx = g_cur;
            JS::RootedValue pv(cx, JS::ObjectValue(*proxy));
            self = from_sm(ctx, pv);
            atom = key.get().isVoid() ? 0 : atom_of_id(ctx, key);
        }
        ~Call() { JS_FreeValue(ctx, self); }
    };

    static bool own_on_target(SMContext *cx, JS::HandleObject proxy, JS::HandleId id, bool *found) {
        JS::RootedObject target(cx, js::GetProxyTargetObject(proxy));
        JS::Rooted<mozilla::Maybe<JS::PropertyDescriptor>> d(cx);
        if (!JS_GetOwnPropertyDescriptorById(cx, target, id, &d)) return false;
        *found = d.isSome();
        return true;
    }

    static bool hook_failed(SMContext *cx) {
        if (!JS_IsExceptionPending(cx)) JS_ReportErrorASCII(cx, "exotic method failed");
        return false;
    }

    /* the descriptor a get_own_property hook filled, as an engine descriptor */
    static void to_desc(Call &c, JSPropertyDescriptor &d, JS::MutableHandle<mozilla::Maybe<JS::PropertyDescriptor>> out) {
        SMContext *cx = c.ctx->rt->cx;
        bool acc = d.flags & JS_PROP_GETSET;
        JS::RootedValue v(cx, to_sm(d.value)), gv(cx, to_sm(d.getter)), sv(cx, to_sm(d.setter));
        unsigned attrs = attrs_of(d.flags, acc);
        if (acc) out.set(mozilla::Some(JS::PropertyDescriptor::Accessor(gv.isObject() ? &gv.toObject() : nullptr,
                                                                          sv.isObject() ? &sv.toObject() : nullptr, attrs)));
        else out.set(mozilla::Some(JS::PropertyDescriptor::Data(v, attrs)));
        JS_FreeValue(c.ctx, d.value);
        JS_FreeValue(c.ctx, d.getter);
        JS_FreeValue(c.ctx, d.setter);
    }

    bool getOwnPropertyDescriptor(SMContext *cx, JS::HandleObject proxy, JS::HandleId id,
                                  JS::MutableHandle<mozilla::Maybe<JS::PropertyDescriptor>> desc) const override {
        if (!js::ForwardingProxyHandler::getOwnPropertyDescriptor(cx, proxy, id, desc)) return false;
        if (desc.isSome() || !em->get_own_property) return true;
        Call c(cx, proxy, id);
        JSPropertyDescriptor d = { 0, JS_UNDEFINED, JS_UNDEFINED, JS_UNDEFINED };
        int r = em->get_own_property(c.ctx, &d, c.self, c.atom);
        if (r < 0) return hook_failed(cx);
        if (r > 0) to_desc(c, d, desc);
        return true;
    }

    bool ownPropertyKeys(SMContext *cx, JS::HandleObject proxy, JS::MutableHandleIdVector props) const override {
        if (!js::ForwardingProxyHandler::ownPropertyKeys(cx, proxy, props)) return false;
        if (!em->get_own_property_names) return true;
        JS::RootedId none(cx, JS::PropertyKey::Void());
        Call c(cx, proxy, none);
        JSPropertyEnum *tab = nullptr;
        uint32_t len = 0;
        if (em->get_own_property_names(c.ctx, &tab, &len, c.self) < 0) return hook_failed(cx);
        JS::RootedId key(cx);
        bool ok = true;
        for (uint32_t i = 0; ok && i < len; i++)
            ok = atom_id(c.ctx, tab[i].atom, &key) && props.append(key.get());
        JS_FreePropertyEnum(c.ctx, tab, len);
        return ok;
    }

    /* Object.keys and for-in ask for the own enumerable keys: the keys of ownPropertyKeys that are enumerable strings */
    bool getOwnEnumerablePropertyKeys(SMContext *cx, JS::HandleObject proxy, JS::MutableHandleIdVector props) const override {
        JS::RootedIdVector all(cx);
        if (!ownPropertyKeys(cx, proxy, &all)) return false;
        JS::RootedId id(cx);
        JS::Rooted<mozilla::Maybe<JS::PropertyDescriptor>> d(cx);
        for (size_t i = 0; i < all.length(); i++) {
            id = all[i];
            if (id.isSymbol()) continue;
            if (!getOwnPropertyDescriptor(cx, proxy, id, &d)) return false;
            if (d.isSome() && d->enumerable() && !props.append(id.get())) return false;
        }
        return true;
    }
    bool enumerate(SMContext *cx, JS::HandleObject proxy, JS::MutableHandleIdVector props) const override {
        return getOwnEnumerablePropertyKeys(cx, proxy, props);
    }

    bool hasOwn(SMContext *cx, JS::HandleObject proxy, JS::HandleId id, bool *bp) const override {
        JS::Rooted<mozilla::Maybe<JS::PropertyDescriptor>> d(cx);
        if (!getOwnPropertyDescriptor(cx, proxy, id, &d)) return false;
        *bp = d.isSome();
        return true;
    }

    bool has(SMContext *cx, JS::HandleObject proxy, JS::HandleId id, bool *bp) const override {
        if (!js::ForwardingProxyHandler::has(cx, proxy, id, bp)) return false;
        if (*bp) return true;
        if (!em->has_property && !em->get_own_property) return true;
        Call c(cx, proxy, id);
        if (em->has_property) {
            int r = em->has_property(c.ctx, c.self, c.atom);
            if (r < 0) return hook_failed(cx);
            *bp = r > 0;
            return true;
        }
        JSPropertyDescriptor d = { 0, JS_UNDEFINED, JS_UNDEFINED, JS_UNDEFINED };
        int r = em->get_own_property(c.ctx, &d, c.self, c.atom);
        if (r < 0) return hook_failed(cx);
        if (r > 0) { *bp = true; JS_FreeValue(c.ctx, d.value); JS_FreeValue(c.ctx, d.getter); JS_FreeValue(c.ctx, d.setter); }
        return true;
    }

    bool get(SMContext *cx, JS::HandleObject proxy, JS::HandleValue receiver, JS::HandleId id,
             JS::MutableHandleValue vp) const override {
        bool own;
        if (!own_on_target(cx, proxy, id, &own)) return false;
        if (own || (!em->get_property && !em->get_own_property))
            return js::ForwardingProxyHandler::get(cx, proxy, receiver, id, vp);
        Call c(cx, proxy, id);
        if (em->get_property) {
            JSValue rcv = from_sm_tmp(c.ctx, receiver);
            JSValue r = em->get_property(c.ctx, c.self, c.atom, rcv);
            JS_FreeValue(c.ctx, rcv);
            if (JS_IsException(r)) return hook_failed(cx);
            vp.set(to_sm(r));
            JS_FreeValue(c.ctx, r);        /* vp roots the engine value, the box was only a handle */
            return true;
        }
        JSPropertyDescriptor d = { 0, JS_UNDEFINED, JS_UNDEFINED, JS_UNDEFINED };
        int r = em->get_own_property(c.ctx, &d, c.self, c.atom);
        if (r < 0) return hook_failed(cx);
        if (r == 0) return js::ForwardingProxyHandler::get(cx, proxy, receiver, id, vp);
        bool ok = true;
        if (d.flags & JS_PROP_GETSET) {
            if (JS_IsUndefined(d.getter)) vp.setUndefined();
            else { JSValue g = JS_Call(c.ctx, d.getter, c.self, 0, nullptr); ok = !JS_IsException(g); if (ok) vp.set(to_sm(g)); JS_FreeValue(c.ctx, g); }
        } else {
            vp.set(to_sm(d.value));
        }
        JS_FreeValue(c.ctx, d.value);
        JS_FreeValue(c.ctx, d.getter);
        JS_FreeValue(c.ctx, d.setter);
        return ok;
    }

    bool set(SMContext *cx, JS::HandleObject proxy, JS::HandleId id, JS::HandleValue v, JS::HandleValue receiver,
             JS::ObjectOpResult &result) const override {
        bool own;
        if (!own_on_target(cx, proxy, id, &own)) return false;
        if (own || !em->set_property) return js::ForwardingProxyHandler::set(cx, proxy, id, v, receiver, result);
        Call c(cx, proxy, id);
        JSValue val = from_sm_tmp(c.ctx, v), rcv = from_sm_tmp(c.ctx, receiver);
        int r = em->set_property(c.ctx, c.self, c.atom, val, rcv, 0);
        JS_FreeValue(c.ctx, val);
        JS_FreeValue(c.ctx, rcv);
        if (r < 0) return hook_failed(cx);
        return r ? result.succeed() : result.failReadOnly();
    }

    bool delete_(SMContext *cx, JS::HandleObject proxy, JS::HandleId id, JS::ObjectOpResult &result) const override {
        bool own;
        if (!own_on_target(cx, proxy, id, &own)) return false;
        if (own || !em->delete_property) return js::ForwardingProxyHandler::delete_(cx, proxy, id, result);
        Call c(cx, proxy, id);
        int r = em->delete_property(c.ctx, c.self, c.atom);
        if (r < 0) return hook_failed(cx);
        return r ? result.succeed() : result.failCantDelete();
    }

    bool defineProperty(SMContext *cx, JS::HandleObject proxy, JS::HandleId id, JS::Handle<JS::PropertyDescriptor> desc,
                        JS::ObjectOpResult &result) const override {
        bool own;
        if (!own_on_target(cx, proxy, id, &own)) return false;
        if (own || !em->define_own_property) return js::ForwardingProxyHandler::defineProperty(cx, proxy, id, desc, result);
        Call c(cx, proxy, id);
        int flags = (desc.configurable() ? JS_PROP_CONFIGURABLE : 0) | (desc.enumerable() ? JS_PROP_ENUMERABLE : 0) |
                    JS_PROP_HAS_CONFIGURABLE | JS_PROP_HAS_ENUMERABLE;
        JSValue val = JS_UNDEFINED, get = JS_UNDEFINED, set = JS_UNDEFINED;
        if (desc.isAccessorDescriptor()) {
            JS::RootedValue gv(cx, desc.hasGetter() && desc.getter() ? JS::ObjectValue(*desc.getter()) : JS::UndefinedValue());
            JS::RootedValue sv(cx, desc.hasSetter() && desc.setter() ? JS::ObjectValue(*desc.setter()) : JS::UndefinedValue());
            get = from_sm_tmp(c.ctx, gv);
            set = from_sm_tmp(c.ctx, sv);
            flags |= JS_PROP_HAS_GET | JS_PROP_HAS_SET;
        } else {
            JS::RootedValue dv(cx, desc.hasValue() ? desc.value() : JS::UndefinedValue());
            val = from_sm_tmp(c.ctx, dv);
            flags |= JS_PROP_HAS_VALUE | JS_PROP_HAS_WRITABLE | (desc.writable() ? JS_PROP_WRITABLE : 0);
        }
        int r = em->define_own_property(c.ctx, c.self, c.atom, val, get, set, flags);
        JS_FreeValue(c.ctx, val);
        JS_FreeValue(c.ctx, get);
        JS_FreeValue(c.ctx, set);
        if (r < 0) return hook_failed(cx);
        return r ? result.succeed() : result.failCantDefineWindowNonConfigurable();
    }

    static JSValue from_sm_tmp(JSContext *ctx, JS::HandleValue v) { return from_sm(ctx, v); }
};

static JSObject *new_exotic_proxy(JSContext *ctx, JSClassID id, JS::HandleValue target, JS::HandleObject proto) {
    ClassInfo &ci = g_classes[id];
    if (!ci.handler) ci.handler = new ExoticHandler(id, ci.exotic);
    return js::NewProxyObject(ctx->rt->cx, (const ExoticHandler *)ci.handler, target, proto);
}

/* ------------------------------------------------- small quickjs.h functions */

extern "C" JSValue JS_ToString(JSContext *ctx, JSValueConst v) {
    ENTER(ctx);
    JS::RootedValue rv(ctx->rt->cx, to_sm(v));
    JSString *s = JS::ToString(ctx->rt->cx, rv);
    if (!s) return JS_EXCEPTION;
    JS::RootedValue sv(ctx->rt->cx, JS::StringValue(s));
    return from_sm(ctx, sv);
}

extern "C" JS_BOOL JS_IsError(JSContext *ctx, JSValueConst v) {
    if (!is_obj(v)) return 0;
    ENTER(ctx);
    JS::RootedObject o(ctx->rt->cx, &to_sm(v).toObject());
    js::ESClass cls = js::ESClass::Other;
    return JS::GetBuiltinClass(ctx->rt->cx, o, &cls) && cls == js::ESClass::Error;
}

extern "C" int JS_IsExtensible(JSContext *ctx, JSValueConst obj) {
    ENTER(ctx);
    JS::RootedObject o(ctx->rt->cx);
    bool ext = false;
    return obj_of(ctx, obj, &o) && JS_IsExtensible(ctx->rt->cx, o, &ext) ? ext : -1;
}

extern "C" JSValue JS_CallConstructor2(JSContext *ctx, JSValueConst fn, JSValueConst new_target, int argc, JSValueConst *argv) {
    ENTER(ctx);
    SMContext *cx = ctx->rt->cx;
    JS::RootedValue f(cx, to_sm(fn)), nt(cx, to_sm(new_target));
    JS::RootedObject res(cx), nto(cx, nt.isObject() ? &nt.toObject() : nullptr);
    JS::RootedValueVector args(cx);
    if (!nto || !pack_args(ctx, argc, argv, args) || !JS::Construct(cx, f, nto, args, &res)) return fail(ctx, "construct failed");
    JS::RootedValue rv(cx, JS::ObjectValue(*res));
    return from_sm(ctx, rv);
}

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

/* typed arrays through the global constructors, so the arguments mean what they mean in JS:
   (length), (array), (buffer, byteOffset, length) */
extern "C" JSValue JS_NewTypedArray(JSContext *ctx, int argc, JSValueConst *argv, JSTypedArrayEnum type) {
    static const char *const names[] = { "Uint8ClampedArray", "Int8Array", "Uint8Array", "Int16Array", "Uint16Array",
                                         "Int32Array", "Uint32Array", "BigInt64Array", "BigUint64Array", "Float16Array",
                                         "Float32Array", "Float64Array" };
    if ((unsigned)type >= sizeof names / sizeof *names) return JS_ThrowTypeError(ctx, "invalid typed array type");
    ENTER(ctx);
    SMContext *cx = ctx->rt->cx;
    JS::RootedObject global(cx, ctx->global->get());
    JS::RootedValue ctor(cx);
    if (!JS_GetProperty(cx, global, names[type], &ctor) || !ctor.isObject())
        return JS_ThrowTypeError(ctx, "%s is not available in this engine", names[type]);
    JSValue c = to_qjs_tmp(ctx, ctor);
    JSValue r = JS_CallConstructor(ctx, c, argc, argv);
    JS_FreeValue(ctx, c);
    return r;
}

/* ---------------------------------------------------------------- jobs, hooks */

struct Job { JSJobFunc *fn; std::vector<JSValue> argv; JSContext *ctx; };

static bool sm_job(SMContext *cx, unsigned, JS::Value *vp) {
    JS::CallArgs args = JS::CallArgsFromVp(0, vp);
    Job *j = (Job *)js::GetFunctionNativeReserved(&args.callee(), 0).toPrivate();
    JSValue r = j->fn(j->ctx, (int)j->argv.size(), j->argv.data());
    for (JSValue &a : j->argv) JS_FreeValue(j->ctx, a);
    JSContext *ctx = j->ctx;
    bool ok = !JS_IsException(r);
    JS_FreeValue(ctx, r);
    delete j;
    args.rval().setUndefined();
    return ok;
}

extern "C" int JS_EnqueueJob(JSContext *ctx, JSJobFunc *fn, int argc, JSValueConst *argv) {
    ENTER(ctx);
    SMContext *cx = ctx->rt->cx;
    Job *j = new Job{fn, {}, ctx};
    for (int i = 0; i < argc; i++) j->argv.push_back(JS_DupValue(ctx, argv[i]));
    JSFunction *f = js::NewFunctionWithReserved(cx, sm_job, 0, 0, "job");
    if (!f) return -1;
    JS::RootedObject fo(cx, JS_GetFunctionObject(f));
    js::SetFunctionNativeReserved(fo, 0, JS::PrivateValue(j));
    JS::RootedValue undef(cx);
    JS::RootedObject p(cx, JS::CallOriginalPromiseResolve(cx, undef));
    return p && JS::CallOriginalPromiseThen(cx, p, fo, nullptr) ? 0 : -1;
}

extern "C" JS_BOOL JS_IsJobPending(JSRuntime *) { return 0; }    /* the engine does not tell: jobs run in RunJobs */

static JSInterruptHandler *g_interrupt;
static void *g_interrupt_opaque;
static bool sm_interrupt(SMContext *) { return !g_interrupt || !g_interrupt(g_rt, g_interrupt_opaque); }

extern "C" void JS_SetInterruptHandler(JSRuntime *rt, JSInterruptHandler *cb, void *opaque) {
    g_interrupt = cb;
    g_interrupt_opaque = opaque;
    static bool added;
    if (!added) { JS_AddInterruptCallback(rt->cx, sm_interrupt); added = true; }
}

static JSHostPromiseRejectionTracker *g_reject_cb;
static void *g_reject_opaque;
static void sm_reject(SMContext *cx, bool, JS::HandleObject promise, JS::PromiseRejectionHandlingState state, void *) {
    JSContext *ctx = g_cur;
    if (!g_reject_cb || !ctx) return;
    JS::RootedValue pv(cx, JS::ObjectValue(*promise)), reason(cx, JS::GetPromiseResult(promise));
    JSValue p = from_sm(ctx, pv), r = from_sm(ctx, reason);
    g_reject_cb(ctx, p, r, state == JS::PromiseRejectionHandlingState::Handled, g_reject_opaque);
    JS_FreeValue(ctx, p);
    JS_FreeValue(ctx, r);
}

extern "C" void JS_SetHostPromiseRejectionTracker(JSRuntime *rt, JSHostPromiseRejectionTracker *cb, void *opaque) {
    g_reject_cb = cb;
    g_reject_opaque = opaque;
    JS::SetPromiseRejectionTrackerCallback(rt->cx, sm_reject);
}

extern "C" JSRuntime *JS_NewRuntime2(const JSMallocFunctions *, void *) { return JS_NewRuntime(); }   /* the engine owns its allocator */

extern "C" void JS_ComputeMemoryUsage(JSRuntime *, JSMemoryUsage *s) { memset(s, 0, sizeof *s); }
extern "C" void JS_DumpMemoryUsage(FILE *fp, const JSMemoryUsage *, JSRuntime *) {
    fprintf(fp, "memory usage: not available with the SpiderMonkey adapter\n");
}

/* bytecode and module introspection: QuickJS specific, they say so */
extern "C" uint8_t *JS_WriteObject2(JSContext *ctx, size_t *psize, JSValueConst, int, uint8_t ***, size_t *) {
    *psize = 0;
    JS_ThrowInternalError(ctx, "JS_WriteObject: QuickJS bytecode is not supported by the SpiderMonkey adapter");
    return nullptr;
}
extern "C" uint8_t *JS_WriteObject(JSContext *ctx, size_t *psize, JSValueConst obj, int flags) {
    return JS_WriteObject2(ctx, psize, obj, flags, nullptr, nullptr);
}
