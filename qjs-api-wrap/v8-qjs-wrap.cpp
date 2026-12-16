/* QuickJS C API on V8: the unmodified quickjs.h, so a QuickJS C module
 * (examples/point.c, quickjs-libc.c) links against this library and runs
 * on the V8 built by ../build-v8.sh.
 *
 * JSValue stays QuickJS's 16-byte struct, the design of sm-qjs-wrap.cpp:
 *   - scalars are unboxed
 *   - objects, strings, bigints and symbols point to a refcounted Box,
 *     refcount at ptr-4 where the header's inline JS_DupValue and
 *     JS_FreeValue expect it
 *   - a Box owns one v8::Global, so a value stays valid across calls
 *
 * One isolate exists per process. A QuickJS JSContext is a v8::Context,
 * a JSRuntime owns the isolate. Every entry point opens the isolate,
 * handle and context scopes (ENTER).
 *
 * Not supported: QuickJS bytecode, os.Worker, the interrupt handler,
 * finalizers at JS_FreeRuntime, memory statistics.
 */
#include <v8.h>
#include <libplatform/libplatform.h>

#include <dlfcn.h>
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

/* ------------------------------------------------------------------ types */

enum { LIVE, FINAL };

struct Body {
    int kind;
    v8::Global<v8::Value> *val;     /* LIVE */
    JSClassID fin_id;               /* FINAL: what a finalizer may look at */
    void *fin_opaque;
};
struct Box { int32_t pad; int32_t rc; Body b; };    /* b at offset 8 */

/* internal field 0 of every class object, freed by the weak callback */
struct ObjData {
    JSClassID id;
    void *opaque;
    v8::Global<v8::Object> weak;
};

struct ClassInfo {
    std::string name;
    JSClassFinalizer *fin = nullptr;
    JSClassCall *call = nullptr;
    JSValue proto = JS_UNDEFINED;     /* owned reference, like class_proto[] */
    const JSClassExoticMethods *exotic = nullptr;
    bool registered = false;
    v8::Global<v8::ObjectTemplate> *tmpl = nullptr;
};

struct JSContext;
struct JSRuntime {
    void *opaque;
    v8::Isolate *iso;
    JSContext *cur;
    v8::Global<v8::Value> *exc;       /* the pending exception */
};
struct JSContext {
    JSRuntime *rt;
    void *opaque;
    v8::Global<v8::Context> *ctx;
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

/* a module is either a C module (JS_NewCModule, exports set by its init)
   or a source module. A C module becomes a v8 synthetic module */
struct JSModuleDef {
    std::string name;
    JSModuleInitFunc *init = nullptr;
    std::vector<std::pair<std::string, JSValue>> exports;
    bool is_c = false, inited = false;
    int status = JS_MODULE_STATUS_UNLINKED;
    size_t id = 0;
    v8::Global<v8::Module> *mod = nullptr;
    v8::Global<v8::Object> *meta = nullptr;     /* import.meta */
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
static bool g_alive;                          /* the isolate exists */
static std::vector<ClassInfo> g_classes(1);
static JSClassID g_next_class_id = 1;

static Box *box_of(void *p) { return (Box *)((char *)p - 8); }

static v8::Isolate *iso_of(JSContext *c) { return c->rt->iso; }
static v8::Local<v8::Context> lc_of(JSContext *c) { return c->ctx->Get(c->rt->iso); }

/* run the following API call inside ctx: isolate, handles, context */
struct Scope {
    v8::Isolate::Scope is;
    v8::HandleScope hs;
    v8::Context::Scope cs;
    explicit Scope(JSContext *c) : is(c->rt->iso), hs(c->rt->iso), cs(c->ctx->Get(c->rt->iso)) { g_cur = c; }
};
#define ENTER(ctx) Scope scope_(ctx)

typedef v8::Local<v8::Value> LV;

/* ------------------------------------------------------------ conversions */

static JSValue box_new(JSContext *ctx, int tag, LV v) {
    Box *b = new Box;
    b->pad = 0;
    b->rc = 1;
    b->b.kind = LIVE;
    b->b.val = new v8::Global<v8::Value>(iso_of(ctx), v);
    b->b.fin_id = 0;
    b->b.fin_opaque = nullptr;
    return JS_MKPTR(tag, &b->b);
}

static JSValue from_v8(JSContext *ctx, LV v) {
    if (v.IsEmpty() || v->IsUndefined()) return JS_UNDEFINED;
    if (v->IsNull()) return JS_NULL;
    if (v->IsBoolean()) return JS_NewBool(ctx, v.As<v8::Boolean>()->Value());
    if (v->IsInt32()) return JS_NewInt32(ctx, v.As<v8::Int32>()->Value());
    if (v->IsNumber()) {
        double d = v.As<v8::Number>()->Value();
        if (d >= INT32_MIN && d <= INT32_MAX && d == (double)(int32_t)d && !(d == 0 && std::signbit(d)))
            return JS_NewInt32(ctx, (int32_t)d);
        return JS_NewFloat64(ctx, d);
    }
    if (v->IsString()) return box_new(ctx, JS_TAG_STRING, v);
    if (v->IsBigInt()) return box_new(ctx, JS_TAG_BIG_INT, v);
    if (v->IsSymbol()) return box_new(ctx, JS_TAG_SYMBOL, v);
    if (v->IsObject()) return box_new(ctx, JS_TAG_OBJECT, v);
    return JS_UNDEFINED;
}

/* the value as v8 sees it, needs a live HandleScope */
static LV to_v8(JSContext *ctx, JSValueConst v) {
    v8::Isolate *iso = iso_of(ctx);
    switch (JS_VALUE_GET_TAG(v)) {
    case JS_TAG_INT:     return v8::Integer::New(iso, JS_VALUE_GET_INT(v));
    case JS_TAG_FLOAT64: return v8::Number::New(iso, JS_VALUE_GET_FLOAT64(v));
    case JS_TAG_BOOL:    return v8::Boolean::New(iso, JS_VALUE_GET_BOOL(v));
    case JS_TAG_NULL:    return v8::Null(iso);
    case JS_TAG_STRING:
    case JS_TAG_BIG_INT:
    case JS_TAG_SYMBOL:
    case JS_TAG_OBJECT: {
        Box *b = box_of(JS_VALUE_GET_PTR(v));
        return b->b.val ? b->b.val->Get(iso) : LV(v8::Undefined(iso));
    }
    default:             return v8::Undefined(iso);
    }
}

/* last JS_FreeValue: the header's inline code calls this when rc reaches 0 */
extern "C" void __JS_FreeValue(JSContext *, JSValue v) {
    if (JS_VALUE_GET_TAG(v) == JS_TAG_MODULE) return;       /* owned by the runtime */
    Box *b = box_of(JS_VALUE_GET_PTR(v));
    if (b->b.kind == FINAL) return;
    if (g_alive) delete b->b.val;     /* a handle of a dead isolate cannot be released */
    delete b;
}
extern "C" void __JS_FreeValueRT(JSRuntime *, JSValue v) { __JS_FreeValue(nullptr, v); }

static bool is_obj(JSValueConst v) { return JS_VALUE_GET_TAG(v) == JS_TAG_OBJECT; }

/* the object of a value, primitives become wrapper objects like in JS */
static bool obj_of(JSContext *ctx, JSValueConst v, v8::Local<v8::Object> *out) {
    LV x = to_v8(ctx, v);
    if (x->IsObject()) { *out = x.As<v8::Object>(); return true; }
    v8::Local<v8::Object> o;
    if (!x->ToObject(lc_of(ctx)).ToLocal(&o)) return false;
    *out = o;
    return true;
}

static v8::Local<v8::String> new_str(JSContext *ctx, const char *s, size_t n) {
    v8::Local<v8::String> r;
    if (!v8::String::NewFromUtf8(iso_of(ctx), s, v8::NewStringType::kNormal, (int)n).ToLocal(&r)) return v8::Local<v8::String>();
    return r;
}

static std::string utf8_of(JSContext *ctx, LV s) {
    v8::String::Utf8Value u(iso_of(ctx), s);
    return std::string(*u ? *u : "", *u ? (size_t)u.length() : 0);
}

/* ------------------------------------------------------ exceptions */

static void set_pending(JSContext *ctx, LV e) {
    JSRuntime *rt = ctx->rt;
    delete rt->exc;
    rt->exc = new v8::Global<v8::Value>(rt->iso, e);
}

/* a failed engine call: its exception is in tc, or make one */
static JSValue fail(JSContext *ctx, v8::TryCatch &tc, const char *msg) {
    if (tc.HasCaught() && !tc.Exception().IsEmpty()) set_pending(ctx, tc.Exception());
    else if (!ctx->rt->exc) {
        v8::Local<v8::String> m = new_str(ctx, msg, strlen(msg));
        set_pending(ctx, v8::Exception::Error(m));
    }
    return JS_EXCEPTION;
}

static JSValue throw_named(JSContext *ctx, const char *name, const char *fmt, va_list ap) {
    ENTER(ctx);
    char buf[512];
    vsnprintf(buf, sizeof buf, fmt, ap);
    if (getenv("QJS_ADAPTER_DEBUG")) fprintf(stderr, "[adapter] throw %s: %s\n", name, buf);
    v8::Local<v8::String> m = new_str(ctx, buf, strlen(buf));
    LV e;
    if (!strcmp(name, "TypeError")) e = v8::Exception::TypeError(m);
    else if (!strcmp(name, "RangeError")) e = v8::Exception::RangeError(m);
    else if (!strcmp(name, "SyntaxError")) e = v8::Exception::SyntaxError(m);
    else if (!strcmp(name, "ReferenceError")) e = v8::Exception::ReferenceError(m);
    else {
        e = v8::Exception::Error(m);
        if (!strcmp(name, "InternalError"))
            e.As<v8::Object>()->Set(lc_of(ctx), new_str(ctx, "name", 4), new_str(ctx, name, strlen(name))).Check();
    }
    set_pending(ctx, e);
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
extern "C" JSValue JS_ThrowOutOfMemory(JSContext *c) {
    return JS_ThrowInternalError(c, "out of memory");
}

extern "C" JSValue JS_Throw(JSContext *ctx, JSValue obj) {
    ENTER(ctx);
    set_pending(ctx, to_v8(ctx, obj));
    JS_FreeValue(ctx, obj);
    return JS_EXCEPTION;
}

extern "C" JSValue JS_GetException(JSContext *ctx) {
    ENTER(ctx);
    if (!ctx->rt->exc) return JS_NULL;
    LV e = ctx->rt->exc->Get(iso_of(ctx));
    delete ctx->rt->exc;
    ctx->rt->exc = nullptr;
    return from_v8(ctx, e);
}

extern "C" JS_BOOL JS_HasException(JSContext *ctx) { return ctx->rt->exc != nullptr; }

extern "C" JSValue JS_NewError(JSContext *ctx) {
    ENTER(ctx);
    return from_v8(ctx, v8::Exception::Error(new_str(ctx, "", 0)));
}

/* the pending exception goes back to v8 when a native function fails */
static void rethrow(JSContext *ctx, const char *dflt) {
    v8::Isolate *iso = iso_of(ctx);
    if (ctx->rt->exc) {
        LV e = ctx->rt->exc->Get(iso);
        delete ctx->rt->exc;
        ctx->rt->exc = nullptr;
        iso->ThrowException(e);
    } else
        iso->ThrowException(v8::Exception::Error(new_str(ctx, dflt, strlen(dflt))));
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

/* ------------------------------------------------------ runtime / context */

static void install_hooks(v8::Isolate *iso);
static void free_modules();

static bool g_inited;
static std::unique_ptr<v8::Platform> g_platform;
static v8::ArrayBuffer::Allocator *g_ab_alloc;

/* icudtl.dat sits next to this library, QJS_V8_ICU overrides */
static std::string icu_path() {
    if (const char *e = getenv("QJS_V8_ICU")) return e;
    Dl_info info;
    if (dladdr((void *)&icu_path, &info) && info.dli_fname) {
        std::string p = info.dli_fname;
        size_t s = p.rfind('/');
        return (s == std::string::npos ? std::string() : p.substr(0, s + 1)) + "icudtl.dat";
    }
    return "icudtl.dat";
}

extern "C" JSRuntime *JS_NewRuntime(void) {
    if (g_rt) return nullptr;                 /* one isolate per process */
    if (!g_inited) {
        std::string icu = icu_path();
        v8::V8::InitializeICUDefaultLocation("", icu.c_str());
        v8::V8::SetFlagsFromString("--no-freeze-flags-after-init");
        g_platform = v8::platform::NewDefaultPlatform();
        v8::V8::InitializePlatform(g_platform.get());
        if (!v8::V8::Initialize()) return nullptr;
        g_ab_alloc = v8::ArrayBuffer::Allocator::NewDefaultAllocator();
        g_inited = true;
    }
    v8::Isolate::CreateParams params;
    params.array_buffer_allocator = g_ab_alloc;
    v8::Isolate *iso = v8::Isolate::New(params);
    if (!iso) return nullptr;
    iso->SetMicrotasksPolicy(v8::MicrotasksPolicy::kExplicit);
    install_hooks(iso);
    g_alive = true;
    g_rt = new JSRuntime{nullptr, iso, nullptr, nullptr};
    return g_rt;
}

extern "C" void JS_FreeRuntime(JSRuntime *rt) {
    if (!rt) return;
    {
        v8::Isolate::Scope is(rt->iso);
        free_modules();
        for (auto &c : g_classes) {
            JS_FreeValue(nullptr, c.proto);
            c.proto = JS_UNDEFINED;
            delete c.tmpl;
            c.tmpl = nullptr;
        }
        delete rt->exc;
        rt->exc = nullptr;
    }
    g_alive = false;
    rt->iso->Dispose();
    if (g_rt == rt) g_rt = nullptr;
    delete rt;
}

extern "C" void JS_SetRuntimeOpaque(JSRuntime *rt, void *o) { rt->opaque = o; }
extern "C" void *JS_GetRuntimeOpaque(JSRuntime *rt) { return rt->opaque; }
extern "C" void JS_SetContextOpaque(JSContext *c, void *o) { c->opaque = o; }
extern "C" void *JS_GetContextOpaque(JSContext *c) { return c->opaque; }
extern "C" JSRuntime *JS_GetRuntime(JSContext *c) { return c->rt; }
extern "C" JSContext *JS_DupContext(JSContext *c) { c->ref++; return c; }
extern "C" void JS_RunGC(JSRuntime *rt) {
    v8::Isolate::Scope is(rt->iso);
    rt->iso->LowMemoryNotification();
}
extern "C" void JS_SetMemoryLimit(JSRuntime *, size_t) {}
extern "C" void JS_SetGCThreshold(JSRuntime *, size_t) {}
extern "C" void JS_SetMaxStackSize(JSRuntime *, size_t) {}
extern "C" void JS_UpdateStackTop(JSRuntime *) {}
extern "C" void JS_SetCanBlock(JSRuntime *, JS_BOOL) {}

extern "C" JSContext *JS_NewContext(JSRuntime *rt) {
    v8::Isolate::Scope is(rt->iso);
    v8::HandleScope hs(rt->iso);
    v8::Local<v8::Context> c = v8::Context::New(rt->iso);
    if (c.IsEmpty()) return nullptr;
    JSContext *ctx = new JSContext{rt, nullptr, new v8::Global<v8::Context>(rt->iso, c)};
    rt->cur = g_cur = ctx;
    return ctx;
}

extern "C" void JS_FreeContext(JSContext *ctx) {
    if (!ctx) return;
    if (--ctx->ref > 0) return;
    if (g_alive) delete ctx->ctx;
    if (g_cur == ctx) g_cur = nullptr;
    if (ctx->rt->cur == ctx) ctx->rt->cur = nullptr;
    delete ctx;
}

extern "C" JSValue JS_GetGlobalObject(JSContext *ctx) {
    ENTER(ctx);
    return from_v8(ctx, lc_of(ctx)->Global());
}

/* ------------------------------------------------------------------ atoms */

/* a JSAtom is an index into a table of interned keys: a UTF-8 string, an
   array index or a symbol. The table lives as long as the process */
struct AtomEnt {
    int kind;                                     /* 0 string, 1 index, 2 symbol */
    std::string s;
    uint32_t n;
    v8::Global<v8::Value> *sym;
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
static JSAtom atom_sym(JSContext *ctx, LV sym) {
    for (size_t i = 1; i < g_atoms.size(); i++)
        if (g_atoms[i].kind == 2 && g_atoms[i].sym->Get(iso_of(ctx))->StrictEquals(sym)) return (JSAtom)i;
    g_atoms.push_back(AtomEnt{2, std::string(), 0, new v8::Global<v8::Value>(iso_of(ctx), sym)});
    return (JSAtom)(g_atoms.size() - 1);
}
static const AtomEnt &atom_at(JSAtom a) { return g_atoms[a < g_atoms.size() ? a : 0]; }

/* the key of an atom as a v8 value: string, number or symbol */
static LV atom_key(JSContext *ctx, JSAtom a) {
    const AtomEnt &e = atom_at(a);
    if (e.kind == 1) return v8::Integer::NewFromUnsigned(iso_of(ctx), e.n);
    if (e.kind == 2) return e.sym->Get(iso_of(ctx));
    v8::Local<v8::String> s;
    if (!v8::String::NewFromUtf8(iso_of(ctx), e.s.data(), v8::NewStringType::kInternalized, (int)e.s.size()).ToLocal(&s))
        return v8::Undefined(iso_of(ctx));
    return s;
}

/* the same as a Name, for the property definition calls */
static v8::Local<v8::Name> atom_name(JSContext *ctx, JSAtom a) {
    LV k = atom_key(ctx, a);
    if (k->IsName()) return k.As<v8::Name>();
    v8::Local<v8::String> s;
    if (!k->ToString(lc_of(ctx)).ToLocal(&s)) return v8::Local<v8::Name>();
    return s;
}

static JSAtom atom_of_key(JSContext *ctx, LV k) {
    if (k->IsNumber()) {
        double d = k.As<v8::Number>()->Value();
        if (d >= 0 && d <= 4294967294.0 && d == (double)(uint32_t)d) return atom_num((uint32_t)d);
        std::string t = utf8_of(ctx, k->ToString(lc_of(ctx)).ToLocalChecked());
        return atom_str(t.data(), t.size());
    }
    if (k->IsSymbol()) return atom_sym(ctx, k);
    if (!k->IsString()) return 0;
    std::string s = utf8_of(ctx, k);
    return atom_str(s.data(), s.size());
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
        ENTER(ctx);
        return atom_sym(ctx, to_v8(ctx, v));
    }
    size_t n;
    const char *c = JS_ToCStringLen2(ctx, &n, v, 0);
    if (!c) return 0;
    JSAtom a = atom_str(c, n);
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
    const AtomEnt &e = atom_at(a);
    if (e.kind == 1) return e.n <= INT32_MAX ? JS_NewInt32(ctx, (int32_t)e.n) : JS_NewFloat64(ctx, e.n);
    return from_v8(ctx, atom_key(ctx, a));
}
extern "C" JSValue JS_AtomToString(JSContext *ctx, JSAtom a) {
    ENTER(ctx);
    const AtomEnt &e = atom_at(a);
    if (e.kind != 1) return from_v8(ctx, atom_key(ctx, a));
    std::string t = std::to_string(e.n);
    v8::Local<v8::String> s = new_str(ctx, t.data(), t.size());
    return s.IsEmpty() ? JS_EXCEPTION : from_v8(ctx, s);
}

/* -------------------------------------------------------------- primitives */

extern "C" JSValue JS_NewStringLen(JSContext *ctx, const char *s, size_t n) {
    ENTER(ctx);
    v8::Local<v8::String> str = new_str(ctx, s, n);
    return str.IsEmpty() ? JS_EXCEPTION : from_v8(ctx, str);
}

extern "C" JSValue JS_NewBigInt64(JSContext *ctx, int64_t i) {
    ENTER(ctx);
    return from_v8(ctx, v8::BigInt::New(iso_of(ctx), i));
}
extern "C" JSValue JS_NewBigUint64(JSContext *ctx, uint64_t i) {
    ENTER(ctx);
    return from_v8(ctx, v8::BigInt::NewFromUnsigned(iso_of(ctx), i));
}
extern "C" int JS_ToBigInt64(JSContext *ctx, int64_t *pres, JSValueConst v) {
    if (JS_VALUE_GET_TAG(v) != JS_TAG_BIG_INT) { JS_ThrowTypeError(ctx, "not a BigInt"); return -1; }
    ENTER(ctx);
    *pres = to_v8(ctx, v).As<v8::BigInt>()->Int64Value();
    return 0;
}

extern "C" JSValue JS_NewDate(JSContext *ctx, double ms) {
    ENTER(ctx);
    v8::Local<v8::Value> d;
    if (!v8::Date::New(lc_of(ctx), ms).ToLocal(&d)) return JS_EXCEPTION;
    return from_v8(ctx, d);
}

extern "C" const char *JS_ToCStringLen2(JSContext *ctx, size_t *plen, JSValueConst v, JS_BOOL) {
    ENTER(ctx);
    v8::TryCatch tc(iso_of(ctx));
    LV x = to_v8(ctx, v);
    v8::Local<v8::String> s;
    if (!(x->IsString() ? (s = x.As<v8::String>(), true) : x->ToString(lc_of(ctx)).ToLocal(&s))) { fail(ctx, tc, "cannot convert to string"); return nullptr; }
    std::string t = utf8_of(ctx, s);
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
        v8::TryCatch tc(iso_of(ctx));
        v8::Maybe<double> m = to_v8(ctx, v)->NumberValue(lc_of(ctx));
        if (m.IsNothing()) { fail(ctx, tc, "cannot convert to number"); return false; }
        *out = m.FromJust();
        return true;
    }
    }
}

extern "C" int JS_ToFloat64(JSContext *ctx, double *pres, JSValueConst v) { return to_double(ctx, v, pres) ? 0 : -1; }

extern "C" int JS_ToInt32(JSContext *ctx, int32_t *pres, JSValueConst v) {
    if (JS_VALUE_GET_TAG(v) == JS_TAG_INT) { *pres = JS_VALUE_GET_INT(v); return 0; }
    ENTER(ctx);
    v8::TryCatch tc(iso_of(ctx));
    v8::Maybe<int32_t> m = to_v8(ctx, v)->Int32Value(lc_of(ctx));
    if (m.IsNothing()) { fail(ctx, tc, "cannot convert to int32"); return -1; }
    *pres = m.FromJust();
    return 0;
}

extern "C" int JS_ToBool(JSContext *ctx, JSValueConst v) {
    switch (JS_VALUE_GET_TAG(v)) {
    case JS_TAG_BOOL: return JS_VALUE_GET_BOOL(v);
    case JS_TAG_INT:  return JS_VALUE_GET_INT(v) != 0;
    case JS_TAG_NULL:
    case JS_TAG_UNDEFINED: return 0;
    default: { ENTER(ctx); return to_v8(ctx, v)->BooleanValue(iso_of(ctx)); }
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
    return to_v8(ctx, a)->SameValue(to_v8(ctx, b));
}
extern "C" int JS_StrictEq(JSContext *ctx, JSValueConst a, JSValueConst b) {
    ENTER(ctx);
    return to_v8(ctx, a)->StrictEquals(to_v8(ctx, b));
}

extern "C" JSValue JS_ToString(JSContext *ctx, JSValueConst v) {
    ENTER(ctx);
    v8::TryCatch tc(iso_of(ctx));
    v8::Local<v8::String> s;
    if (!to_v8(ctx, v)->ToString(lc_of(ctx)).ToLocal(&s)) return fail(ctx, tc, "cannot convert to string");
    return from_v8(ctx, s);
}

extern "C" JS_BOOL JS_IsError(JSContext *ctx, JSValueConst v) {
    if (!is_obj(v)) return 0;
    ENTER(ctx);
    return to_v8(ctx, v)->IsNativeError();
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

/* the class data of an object, null for a builtin or foreign object */
static ObjData *data_of(v8::Local<v8::Object> o) {
    if (o->InternalFieldCount() < 1) return nullptr;
    return (ObjData *)o->GetAlignedPointerFromInternalField(0, v8::kEmbedderDataTypeTagDefault);
}

/* the collector found the object: the class finalizer runs in the second
   pass, where engine calls are allowed. It gets a FINAL box that only knows
   its opaque pointer */
static void weak_second(const v8::WeakCallbackInfo<ObjData> &info) {
    ObjData *d = info.GetParameter();
    ClassInfo &ci = g_classes[d->id];
    if (ci.fin) {
        Box b;
        b.pad = 0; b.rc = 1;
        b.b.kind = FINAL; b.b.val = nullptr;
        b.b.fin_id = d->id;
        b.b.fin_opaque = d->opaque;
        ci.fin(g_rt, JS_MKPTR(JS_TAG_OBJECT, &b.b));
    }
    delete d;
}
static void weak_first(const v8::WeakCallbackInfo<ObjData> &info) {
    info.GetParameter()->weak.Reset();
    info.SetSecondPassCallback(weak_second);
}

static void class_call_cb(const v8::FunctionCallbackInfo<v8::Value> &info);
static void install_exotic(v8::Local<v8::ObjectTemplate> t, JSClassID id);

extern "C" int JS_NewClass(JSRuntime *, JSClassID id, const JSClassDef *def) {
    ClassInfo &ci = class_at(id);
    ci.name = def->class_name;
    ci.fin = def->finalizer;
    ci.call = def->call;
    ci.exotic = def->exotic;
    ci.registered = true;
    delete ci.tmpl;
    ci.tmpl = nullptr;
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
    v8::Isolate *iso = iso_of(ctx);
    if (id >= g_classes.size() || !g_classes[id].registered) return JS_ThrowInternalError(ctx, "class %u is not registered", id);
    ClassInfo &ci = g_classes[id];
    if (!ci.tmpl) {
        v8::Local<v8::ObjectTemplate> t = v8::ObjectTemplate::New(iso);
        t->SetInternalFieldCount(1);
        if (ci.call) t->SetCallAsFunctionHandler(class_call_cb);
        if (ci.exotic) install_exotic(t, id);
        ci.tmpl = new v8::Global<v8::ObjectTemplate>(iso, t);
    }
    v8::Local<v8::Object> o;
    if (!ci.tmpl->Get(iso)->NewInstance(lc_of(ctx)).ToLocal(&o)) return JS_EXCEPTION;
    ObjData *d = new ObjData{id, nullptr, {}};
    o->SetAlignedPointerInInternalField(0, d, v8::kEmbedderDataTypeTagDefault);
    d->weak.Reset(iso, o);
    d->weak.SetWeak(d, weak_first, v8::WeakCallbackType::kParameter);
    LV pv = to_v8(ctx, proto);
    if (pv->IsObject() || pv->IsNull()) o->SetPrototype(lc_of(ctx), pv).Check();
    return from_v8(ctx, o);
}

extern "C" JSValue JS_NewObjectClass(JSContext *c, int id) {
    JSValue p = JS_GetClassProto(c, id);
    JSValue o = JS_NewObjectProtoClass(c, p, id);
    JS_FreeValue(c, p);
    return o;
}

extern "C" JSValue JS_NewObject(JSContext *ctx) {
    ENTER(ctx);
    return from_v8(ctx, v8::Object::New(iso_of(ctx)));
}

extern "C" JSValue JS_NewObjectProto(JSContext *ctx, JSValueConst proto) {
    ENTER(ctx);
    v8::Isolate *iso = iso_of(ctx);
    LV pv = to_v8(ctx, proto);
    if (!pv->IsObject()) pv = v8::Null(iso);
    return from_v8(ctx, v8::Object::New(iso, pv, nullptr, nullptr, 0));
}

extern "C" void JS_SetOpaque(JSValue obj, void *opaque) {
    if (!is_obj(obj) || !g_cur) return;
    ENTER(g_cur);
    ObjData *d = data_of(to_v8(g_cur, obj).As<v8::Object>());
    if (d) d->opaque = opaque;
}

extern "C" void *JS_GetOpaque(JSValueConst obj, JSClassID id) {
    if (!is_obj(obj)) return nullptr;
    Box *b = box_of(JS_VALUE_GET_PTR(obj));
    if (b->b.kind == FINAL) return b->b.fin_id == id ? b->b.fin_opaque : nullptr;
    if (!g_cur) return nullptr;
    ENTER(g_cur);
    ObjData *d = data_of(to_v8(g_cur, obj).As<v8::Object>());
    return d && d->id == id ? d->opaque : nullptr;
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
    ENTER(g_cur);
    v8::Local<v8::Object> o = to_v8(g_cur, v).As<v8::Object>();
    if (ObjData *d = data_of(o)) return d->id;
    static std::unordered_map<std::string, JSClassID> kinds;
    std::string n = utf8_of(g_cur, o->GetConstructorName());
    auto it = kinds.find(n);
    if (it != kinds.end()) return it->second;
    return kinds[n] = 0x10000 + (JSClassID)kinds.size();
}

/* ------------------------------------------------------- native functions */

enum { MAXARGS = 32 };

static void dispatch(const v8::FunctionCallbackInfo<v8::Value> &info) {
    FnRec *r = (FnRec *)info.DataV2().As<v8::External>()->Value(v8::kExternalPointerTypeTagDefault);
    JSContext *ctx = r->ctx;
    g_cur = ctx;
    bool constructing = info.IsConstructCall();
    LV thisv = constructing ? LV(info.NewTarget()) : LV(info.This());
    JSValue jthis = from_v8(ctx, thisv);
    int len = info.Length();
    int n = len > r->length ? len : r->length;
    if (n > MAXARGS) n = MAXARGS;
    JSValue jargv[MAXARGS];
    for (int i = 0; i < n; i++) jargv[i] = i < len ? from_v8(ctx, info[i]) : JS_UNDEFINED;
    int ac = len > MAXARGS ? MAXARGS : len;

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

    if (!JS_IsException(res)) info.GetReturnValue().Set(to_v8(ctx, res));
    else rethrow(ctx, "native function failed");
    JS_FreeValue(ctx, jthis);
    for (int i = 0; i < n; i++) JS_FreeValue(ctx, jargv[i]);
    JS_FreeValue(ctx, res);
}

/* a class with a call hook has callable instances, the hook gets
   (function object, this, args) like QuickJS does */
static void class_call_cb(const v8::FunctionCallbackInfo<v8::Value> &info) {
    JSContext *ctx = g_cur;
    /* v8 does not hand over the called object: the receiver stands in for it */
    JSValue self = from_v8(ctx, info.This()), jthis = JS_DupValue(ctx, self);
    JSClassID id = JS_GetClassID(self);
    int n = info.Length() > MAXARGS ? MAXARGS : info.Length();
    JSValue jargv[MAXARGS];
    for (int i = 0; i < n; i++) jargv[i] = from_v8(ctx, info[i]);
    JSValue res = g_classes[id].call(ctx, self, jthis, n, jargv, 0);
    if (!JS_IsException(res)) info.GetReturnValue().Set(to_v8(ctx, res));
    else rethrow(ctx, "native call failed");
    JS_FreeValue(ctx, res);
    for (int i = 0; i < n; i++) JS_FreeValue(ctx, jargv[i]);
    JS_FreeValue(ctx, self);
    JS_FreeValue(ctx, jthis);
}

static v8::Local<v8::Function> make_fn(JSContext *ctx, void *fp, const char *name, int length, int cproto, int magic, FnRec **out = nullptr) {
    bool ctor = cproto == JS_CFUNC_constructor || cproto == JS_CFUNC_constructor_magic ||
                cproto == JS_CFUNC_constructor_or_func || cproto == JS_CFUNC_constructor_or_func_magic;
    FnRec *r = new FnRec{fp, cproto, length, magic, ctx, {}};
    v8::Local<v8::Function> fn;
    v8::Local<v8::External> data = v8::External::New(iso_of(ctx), r, v8::kExternalPointerTypeTagDefault);
    if (!v8::Function::New(lc_of(ctx), dispatch, data, length,
                           ctor ? v8::ConstructorBehavior::kAllow : v8::ConstructorBehavior::kThrow).ToLocal(&fn)) {
        delete r;
        return v8::Local<v8::Function>();
    }
    fn->SetName(new_str(ctx, name, strlen(name)));
    if (out) *out = r;
    return fn;
}

extern "C" JSValue JS_NewCFunction2(JSContext *ctx, JSCFunction *func, const char *name, int length,
                                    JSCFunctionEnum cproto, int magic) {
    ENTER(ctx);
    v8::Local<v8::Function> fn = make_fn(ctx, (void *)func, name, length, cproto, magic);
    return fn.IsEmpty() ? JS_EXCEPTION : from_v8(ctx, fn);
}

extern "C" JSValue JS_NewCFunctionData(JSContext *ctx, JSCFunctionData *func, int length, int magic, int data_len,
                                       JSValueConst *data) {
    ENTER(ctx);
    FnRec *r;
    v8::Local<v8::Function> fn = make_fn(ctx, (void *)func, "", length, 100, magic, &r);
    if (fn.IsEmpty()) return JS_EXCEPTION;
    for (int i = 0; i < data_len; i++) r->data.push_back(JS_DupValue(ctx, data[i]));
    return from_v8(ctx, fn);
}

extern "C" JS_BOOL JS_IsFunction(JSContext *ctx, JSValueConst v) {
    if (!is_obj(v)) return 0;
    ENTER(ctx);
    return to_v8(ctx, v).As<v8::Object>()->IsCallable();
}
extern "C" JS_BOOL JS_IsConstructor(JSContext *ctx, JSValueConst v) {
    if (!is_obj(v)) return 0;
    ENTER(ctx);
    return to_v8(ctx, v).As<v8::Object>()->IsConstructor();
}

/* ------------------------------------------------------ property access */

/* define a data property with QuickJS flags */
static bool define_data(JSContext *ctx, v8::Local<v8::Object> o, v8::Local<v8::Name> key, LV val, int flags) {
    v8::PropertyDescriptor d(val, (flags & JS_PROP_WRITABLE) != 0);
    d.set_enumerable((flags & JS_PROP_ENUMERABLE) != 0);
    d.set_configurable((flags & JS_PROP_CONFIGURABLE) != 0);
    return o->DefineProperty(lc_of(ctx), key, d).FromMaybe(false);
}
static bool define_getset(JSContext *ctx, v8::Local<v8::Object> o, v8::Local<v8::Name> key, LV g, LV s, int flags) {
    v8::PropertyDescriptor d(g, s);
    d.set_enumerable((flags & JS_PROP_ENUMERABLE) != 0);
    d.set_configurable((flags & JS_PROP_CONFIGURABLE) != 0);
    return o->DefineProperty(lc_of(ctx), key, d).FromMaybe(false);
}

static LV reflect_fn(JSContext *ctx, const char *name) {
    v8::Local<v8::Context> c = lc_of(ctx);
    LV r = c->Global()->Get(c, new_str(ctx, "Reflect", 7)).ToLocalChecked();
    return r->IsObject() ? r.As<v8::Object>()->Get(c, new_str(ctx, name, strlen(name))).ToLocalChecked() : LV(v8::Undefined(iso_of(ctx)));
}

extern "C" JSValue JS_GetPropertyInternal(JSContext *ctx, JSValueConst obj, JSAtom prop, JSValueConst receiver, JS_BOOL) {
    ENTER(ctx);
    v8::TryCatch tc(iso_of(ctx));
    v8::Local<v8::Object> o;
    if (!obj_of(ctx, obj, &o)) return fail(ctx, tc, "cannot convert to object");
    LV r;
    if (JS_VALUE_GET_PTR(receiver) != JS_VALUE_GET_PTR(obj) && is_obj(receiver)) {
        LV f = reflect_fn(ctx, "get");
        LV args[3] = { o, atom_key(ctx, prop), to_v8(ctx, receiver) };
        if (!f->IsFunction() || !f.As<v8::Function>()->Call(lc_of(ctx), v8::Undefined(iso_of(ctx)), 3, args).ToLocal(&r))
            return fail(ctx, tc, "cannot read property");
    } else if (!o->Get(lc_of(ctx), atom_key(ctx, prop)).ToLocal(&r))
        return fail(ctx, tc, "cannot read property");
    return from_v8(ctx, r);
}

extern "C" int JS_SetPropertyInternal(JSContext *ctx, JSValueConst obj, JSAtom prop, JSValue val, JSValueConst receiver, int flags) {
    ENTER(ctx);
    v8::TryCatch tc(iso_of(ctx));
    v8::Local<v8::Object> o;
    int ret = -1;
    if (obj_of(ctx, obj, &o)) {
        LV v = to_v8(ctx, val);
        if (JS_VALUE_GET_PTR(receiver) != JS_VALUE_GET_PTR(obj) && is_obj(receiver)) {
            LV f = reflect_fn(ctx, "set"), r;
            LV args[4] = { o, atom_key(ctx, prop), v, to_v8(ctx, receiver) };
            if (f->IsFunction() && f.As<v8::Function>()->Call(lc_of(ctx), v8::Undefined(iso_of(ctx)), 4, args).ToLocal(&r))
                ret = r->BooleanValue(iso_of(ctx)) ? 1 : 0;
        } else {
            v8::Maybe<bool> m = o->Set(lc_of(ctx), atom_key(ctx, prop), v);
            if (m.IsJust()) ret = m.FromJust() ? 1 : 0;
        }
        if (ret < 0) fail(ctx, tc, "cannot set property");
        else if (ret == 0 && (flags & JS_PROP_THROW)) { JS_ThrowTypeError(ctx, "cannot set property"); ret = -1; }
    }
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
    v8::TryCatch tc(iso_of(ctx));
    v8::Local<v8::Object> o;
    if (!obj_of(ctx, obj, &o)) { fail(ctx, tc, "cannot convert to object"); return -1; }
    v8::Maybe<bool> m = o->Has(lc_of(ctx), atom_key(ctx, prop));
    if (m.IsNothing()) { fail(ctx, tc, "cannot test property"); return -1; }
    return m.FromJust();
}

extern "C" int JS_DeleteProperty(JSContext *ctx, JSValueConst obj, JSAtom prop, int flags) {
    ENTER(ctx);
    v8::TryCatch tc(iso_of(ctx));
    v8::Local<v8::Object> o;
    if (!obj_of(ctx, obj, &o)) { fail(ctx, tc, "cannot convert to object"); return -1; }
    v8::Maybe<bool> m = o->Delete(lc_of(ctx), atom_key(ctx, prop));
    if (m.IsNothing()) { fail(ctx, tc, "cannot delete property"); return -1; }
    if (!m.FromJust() && (flags & JS_PROP_THROW)) { JS_ThrowTypeError(ctx, "cannot delete property"); return -1; }
    return m.FromJust();
}

extern "C" int JS_DefinePropertyValue(JSContext *ctx, JSValueConst obj, JSAtom prop, JSValue val, int flags) {
    ENTER(ctx);
    v8::TryCatch tc(iso_of(ctx));
    v8::Local<v8::Object> o;
    bool ok = obj_of(ctx, obj, &o) && define_data(ctx, o, atom_name(ctx, prop), to_v8(ctx, val), flags);
    JS_FreeValue(ctx, val);
    if (!ok) { fail(ctx, tc, "cannot define property"); return -1; }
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
    v8::TryCatch tc(iso_of(ctx));
    v8::Local<v8::Object> o;
    bool ok = obj_of(ctx, obj, &o) && define_getset(ctx, o, atom_name(ctx, prop), to_v8(ctx, getter), to_v8(ctx, setter), flags);
    JS_FreeValue(ctx, getter);
    JS_FreeValue(ctx, setter);
    if (!ok) { fail(ctx, tc, "cannot define property"); return -1; }
    return 1;
}

extern "C" JSValue JS_NewArray(JSContext *ctx) {
    ENTER(ctx);
    return from_v8(ctx, v8::Array::New(iso_of(ctx), 0));
}
extern "C" int JS_IsArray(JSContext *ctx, JSValueConst v) {
    if (!is_obj(v)) return 0;
    ENTER(ctx);
    return to_v8(ctx, v)->IsArray();
}

extern "C" JSValue JS_GetPrototype(JSContext *ctx, JSValueConst v) {
    ENTER(ctx);
    v8::Local<v8::Object> o;
    if (!obj_of(ctx, v, &o)) return JS_EXCEPTION;
    return from_v8(ctx, o->GetPrototype());
}
extern "C" int JS_SetPrototype(JSContext *ctx, JSValueConst v, JSValueConst proto) {
    ENTER(ctx);
    v8::Local<v8::Object> o;
    LV p = to_v8(ctx, proto);
    if (!p->IsObject()) p = v8::Null(iso_of(ctx));
    return obj_of(ctx, v, &o) && o->SetPrototype(lc_of(ctx), p).FromMaybe(false) ? 1 : -1;
}
extern "C" int JS_PreventExtensions(JSContext *ctx, JSValueConst obj) {
    ENTER(ctx);
    v8::Local<v8::Object> o;
    return obj_of(ctx, obj, &o) && o->SetIntegrityLevel(lc_of(ctx), v8::IntegrityLevel::kFrozen).FromMaybe(false) ? 1 : -1;
}
extern "C" int JS_IsExtensible(JSContext *ctx, JSValueConst obj) {
    ENTER(ctx);
    v8::Local<v8::Object> o;
    if (!obj_of(ctx, obj, &o)) return -1;
    LV f = reflect_fn(ctx, "isExtensible"), r;
    LV a[1] = { o };
    if (!f->IsFunction() || !f.As<v8::Function>()->Call(lc_of(ctx), v8::Undefined(iso_of(ctx)), 1, a).ToLocal(&r)) return -1;
    return r->BooleanValue(iso_of(ctx));
}
extern "C" int JS_IsInstanceOf(JSContext *ctx, JSValueConst v, JSValueConst ctor) {
    ENTER(ctx);
    v8::TryCatch tc(iso_of(ctx));
    LV c = to_v8(ctx, ctor);
    if (!c->IsObject()) { JS_ThrowTypeError(ctx, "invalid 'instanceof' right operand"); return -1; }
    v8::Maybe<bool> m = to_v8(ctx, v)->InstanceOf(lc_of(ctx), c.As<v8::Object>());
    if (m.IsNothing()) { fail(ctx, tc, "instanceof failed"); return -1; }
    return m.FromJust();
}

extern "C" int JS_GetOwnPropertyNames(JSContext *ctx, JSPropertyEnum **ptab, uint32_t *plen, JSValueConst obj, int flags) {
    ENTER(ctx);
    v8::TryCatch tc(iso_of(ctx));
    v8::Local<v8::Object> o;
    if (!obj_of(ctx, obj, &o)) { fail(ctx, tc, "cannot convert to object"); return -1; }
    int filter = v8::ALL_PROPERTIES;
    if (!(flags & JS_GPN_STRING_MASK)) filter |= v8::SKIP_STRINGS;
    if (!(flags & JS_GPN_SYMBOL_MASK)) filter |= v8::SKIP_SYMBOLS;
    v8::Local<v8::Array> all, en;
    v8::Local<v8::Context> lc = lc_of(ctx);
    if (!o->GetPropertyNames(lc, v8::KeyCollectionMode::kOwnOnly, (v8::PropertyFilter)filter,
                             v8::IndexFilter::kIncludeIndices, v8::KeyConversionMode::kKeepNumbers).ToLocal(&all) ||
        !o->GetPropertyNames(lc, v8::KeyCollectionMode::kOwnOnly, (v8::PropertyFilter)(filter | v8::ONLY_ENUMERABLE),
                             v8::IndexFilter::kIncludeIndices, v8::KeyConversionMode::kKeepNumbers).ToLocal(&en)) {
        fail(ctx, tc, "cannot list properties");
        return -1;
    }
    uint32_t n = all->Length(), ne = en->Length();
    std::vector<JSAtom> enum_atoms;
    for (uint32_t i = 0; i < ne; i++) enum_atoms.push_back(atom_of_key(ctx, en->Get(lc, i).ToLocalChecked()));
    JSPropertyEnum *tab = (JSPropertyEnum *)calloc(n ? n : 1, sizeof *tab);
    uint32_t k = 0;
    for (uint32_t i = 0; i < n; i++) {
        JSAtom a = atom_of_key(ctx, all->Get(lc, i).ToLocalChecked());
        if (!a) continue;
        bool is_enum = false;
        for (JSAtom e : enum_atoms) if (e == a) { is_enum = true; break; }
        if ((flags & JS_GPN_ENUM_ONLY) && !is_enum) continue;
        tab[k].is_enumerable = is_enum;
        tab[k].atom = a;
        k++;
    }
    *ptab = tab;
    *plen = k;
    return 0;
}

/* ------------------------------------------------------------ call, eval */

static bool pack_args(JSContext *ctx, int argc, JSValueConst *argv, std::vector<LV> &out) {
    for (int i = 0; i < argc; i++) out.push_back(to_v8(ctx, argv[i]));
    return true;
}

extern "C" JSValue JS_Call(JSContext *ctx, JSValueConst fn, JSValueConst thisv, int argc, JSValueConst *argv) {
    ENTER(ctx);
    v8::TryCatch tc(iso_of(ctx));
    LV f = to_v8(ctx, fn), r;
    std::vector<LV> args;
    pack_args(ctx, argc, argv, args);
    if (!f->IsObject() || !f.As<v8::Object>()->CallAsFunction(lc_of(ctx), to_v8(ctx, thisv), argc, args.data()).ToLocal(&r)) {
        if (!tc.HasCaught() && !f->IsObject()) return JS_ThrowTypeError(ctx, "not a function");
        return fail(ctx, tc, "call failed");
    }
    return from_v8(ctx, r);
}
extern "C" JSValue JS_CallConstructor(JSContext *ctx, JSValueConst fn, int argc, JSValueConst *argv) {
    ENTER(ctx);
    v8::TryCatch tc(iso_of(ctx));
    LV f = to_v8(ctx, fn), r;
    std::vector<LV> args;
    pack_args(ctx, argc, argv, args);
    if (!f->IsObject() || !f.As<v8::Object>()->CallAsConstructor(lc_of(ctx), argc, args.data()).ToLocal(&r)) {
        if (!tc.HasCaught() && !f->IsObject()) return JS_ThrowTypeError(ctx, "not a constructor");
        return fail(ctx, tc, "construct failed");
    }
    return from_v8(ctx, r);
}
extern "C" JSValue JS_CallConstructor2(JSContext *ctx, JSValueConst fn, JSValueConst new_target, int argc, JSValueConst *argv) {
    ENTER(ctx);
    v8::TryCatch tc(iso_of(ctx));
    LV f = reflect_fn(ctx, "construct"), r;
    std::vector<LV> args;
    pack_args(ctx, argc, argv, args);
    LV a[3] = { to_v8(ctx, fn), v8::Array::New(iso_of(ctx), args.data(), args.size()), to_v8(ctx, new_target) };
    if (!f->IsFunction() || !f.As<v8::Function>()->Call(lc_of(ctx), v8::Undefined(iso_of(ctx)), 3, a).ToLocal(&r))
        return fail(ctx, tc, "construct failed");
    return from_v8(ctx, r);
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
    v8::TryCatch tc(iso_of(ctx));
    const char *fname = filename ? filename : "<input>";
    v8::Local<v8::String> src = new_str(ctx, input, len), name = new_str(ctx, fname, strlen(fname));
    v8::ScriptOrigin origin(name);
    v8::Local<v8::Script> script;
    LV rv;
    if (src.IsEmpty() || !v8::Script::Compile(lc_of(ctx), src, &origin).ToLocal(&script) || !script->Run(lc_of(ctx)).ToLocal(&rv))
        return fail(ctx, tc, "script failed");
    return from_v8(ctx, rv);
}
extern "C" JSValue JS_EvalThis(JSContext *c, JSValueConst, const char *input, size_t len, const char *file, int flags) {
    return JS_Eval(c, input, len, file, flags);
}

/* ----------------------------------------------------------------- JSON */

extern "C" JSValue JS_JSONStringify(JSContext *ctx, JSValueConst obj, JSValueConst replacer, JSValueConst space) {
    ENTER(ctx);
    v8::TryCatch tc(iso_of(ctx));
    v8::Local<v8::Context> c = lc_of(ctx);
    LV json = c->Global()->Get(c, new_str(ctx, "JSON", 4)).ToLocalChecked(), f, r;
    if (!json->IsObject() || !json.As<v8::Object>()->Get(c, new_str(ctx, "stringify", 9)).ToLocal(&f) || !f->IsFunction())
        return JS_ThrowInternalError(ctx, "no JSON.stringify");
    LV a[3] = { to_v8(ctx, obj), to_v8(ctx, replacer), to_v8(ctx, space) };
    if (!f.As<v8::Function>()->Call(c, json, 3, a).ToLocal(&r)) return fail(ctx, tc, "stringify failed");
    return from_v8(ctx, r);
}

extern "C" JSValue JS_ParseJSON(JSContext *ctx, const char *buf, size_t len, const char *) {
    ENTER(ctx);
    v8::TryCatch tc(iso_of(ctx));
    v8::Local<v8::String> s = new_str(ctx, buf, len);
    LV r;
    if (s.IsEmpty() || !v8::JSON::Parse(lc_of(ctx), s).ToLocal(&r)) return fail(ctx, tc, "invalid JSON");
    return from_v8(ctx, r);
}

/* --------------------------------------------------- ArrayBuffer, typed */

struct ExtBuf { JSFreeArrayBufferDataFunc *fn; void *opaque; };
static void ext_buf_free(void *data, size_t, void *user) {
    ExtBuf *e = (ExtBuf *)user;
    if (e->fn) e->fn(g_rt, e->opaque, data);
    delete e;
}

extern "C" JSValue JS_NewArrayBufferCopy(JSContext *ctx, const uint8_t *buf, size_t len) {
    ENTER(ctx);
    v8::Local<v8::ArrayBuffer> ab = v8::ArrayBuffer::New(iso_of(ctx), len);
    if (len) memcpy(ab->Data(), buf, len);
    return from_v8(ctx, ab);
}

extern "C" JSValue JS_NewArrayBuffer(JSContext *ctx, uint8_t *buf, size_t len, JSFreeArrayBufferDataFunc *fn, void *opaque, JS_BOOL) {
    ENTER(ctx);
    ExtBuf *e = new ExtBuf{fn, opaque};
    std::unique_ptr<v8::BackingStore> bs = v8::ArrayBuffer::NewBackingStore(buf, len, ext_buf_free, e);
    return from_v8(ctx, v8::ArrayBuffer::New(iso_of(ctx), std::move(bs)));
}

extern "C" uint8_t *JS_GetArrayBuffer(JSContext *ctx, size_t *psize, JSValueConst obj) {
    if (is_obj(obj)) {
        ENTER(ctx);
        LV v = to_v8(ctx, obj);
        if (v->IsArrayBuffer()) {
            v8::Local<v8::ArrayBuffer> ab = v.As<v8::ArrayBuffer>();
            *psize = ab->ByteLength();
            return (uint8_t *)ab->Data();
        }
        if (v->IsSharedArrayBuffer()) {
            v8::Local<v8::SharedArrayBuffer> ab = v.As<v8::SharedArrayBuffer>();
            *psize = ab->ByteLength();
            return (uint8_t *)ab->Data();
        }
    }
    JS_ThrowTypeError(ctx, "not an ArrayBuffer");
    return nullptr;
}

extern "C" JSValue JS_GetTypedArrayBuffer(JSContext *ctx, JSValueConst obj, size_t *poff, size_t *plen, size_t *pbpe) {
    ENTER(ctx);
    LV v = to_v8(ctx, obj);
    if (!v->IsArrayBufferView()) return JS_ThrowTypeError(ctx, "not a TypedArray");
    v8::Local<v8::ArrayBufferView> view = v.As<v8::ArrayBufferView>();
    size_t bpe = 1;
    if (v->IsInt16Array() || v->IsUint16Array() || v->IsFloat16Array()) bpe = 2;
    else if (v->IsInt32Array() || v->IsUint32Array() || v->IsFloat32Array()) bpe = 4;
    else if (v->IsFloat64Array() || v->IsBigInt64Array() || v->IsBigUint64Array()) bpe = 8;
    if (poff) *poff = view->ByteOffset();
    if (plen) *plen = view->ByteLength();
    if (pbpe) *pbpe = bpe;
    return from_v8(ctx, view->Buffer());
}

extern "C" void JS_DetachArrayBuffer(JSContext *ctx, JSValueConst obj) {
    ENTER(ctx);
    LV v = to_v8(ctx, obj);
    if (v->IsArrayBuffer()) v.As<v8::ArrayBuffer>()->Detach(v8::Local<v8::Value>()).Check();
}

/* typed arrays through the global constructors, so the arguments mean what
   they mean in JS: (length), (array), (buffer, byteOffset, length) */
extern "C" JSValue JS_NewTypedArray(JSContext *ctx, int argc, JSValueConst *argv, JSTypedArrayEnum type) {
    static const char *const names[] = { "Uint8ClampedArray", "Int8Array", "Uint8Array", "Int16Array", "Uint16Array",
                                         "Int32Array", "Uint32Array", "BigInt64Array", "BigUint64Array", "Float16Array",
                                         "Float32Array", "Float64Array" };
    if ((unsigned)type >= sizeof names / sizeof *names) return JS_ThrowTypeError(ctx, "invalid typed array type");
    ENTER(ctx);
    v8::Local<v8::Context> c = lc_of(ctx);
    LV ctor = c->Global()->Get(c, new_str(ctx, names[type], strlen(names[type]))).ToLocalChecked();
    if (!ctor->IsObject()) return JS_ThrowTypeError(ctx, "%s is not available in this engine", names[type]);
    JSValue cv = from_v8(ctx, ctor);
    JSValue r = JS_CallConstructor(ctx, cv, argc, argv);
    JS_FreeValue(ctx, cv);
    return r;
}

/* --------------------------------------------------------------- promises */

static void settle_resolve(const v8::FunctionCallbackInfo<v8::Value> &info) {
    v8::Local<v8::Context> c = info.GetIsolate()->GetCurrentContext();
    LV a = info.Length() ? LV(info[0]) : LV(v8::Undefined(info.GetIsolate()));
    info.DataV2().As<v8::Promise::Resolver>()->Resolve(c, a).FromMaybe(false);
}
static void settle_reject(const v8::FunctionCallbackInfo<v8::Value> &info) {
    v8::Local<v8::Context> c = info.GetIsolate()->GetCurrentContext();
    LV a = info.Length() ? LV(info[0]) : LV(v8::Undefined(info.GetIsolate()));
    info.DataV2().As<v8::Promise::Resolver>()->Reject(c, a).FromMaybe(false);
}

extern "C" JSValue JS_NewPromiseCapability(JSContext *ctx, JSValue *resolving_funcs) {
    ENTER(ctx);
    v8::Local<v8::Promise::Resolver> r;
    if (!v8::Promise::Resolver::New(lc_of(ctx)).ToLocal(&r)) return JS_EXCEPTION;
    v8::Local<v8::Function> res, rej;
    if (!v8::Function::New(lc_of(ctx), settle_resolve, r, 1).ToLocal(&res) ||
        !v8::Function::New(lc_of(ctx), settle_reject, r, 1).ToLocal(&rej)) return JS_EXCEPTION;
    resolving_funcs[0] = from_v8(ctx, res);
    resolving_funcs[1] = from_v8(ctx, rej);
    return from_v8(ctx, r->GetPromise());
}

extern "C" JSPromiseStateEnum JS_PromiseState(JSContext *ctx, JSValueConst v) {
    if (!is_obj(v)) return (JSPromiseStateEnum)-1;
    ENTER(ctx);
    LV p = to_v8(ctx, v);
    if (!p->IsPromise()) return (JSPromiseStateEnum)-1;
    return (JSPromiseStateEnum)(int)p.As<v8::Promise>()->State();
}
extern "C" JSValue JS_PromiseResult(JSContext *ctx, JSValueConst v) {
    if (JS_PromiseState(ctx, v) < 0) return JS_UNDEFINED;
    ENTER(ctx);
    return from_v8(ctx, to_v8(ctx, v).As<v8::Promise>()->Result());
}

/* ---------------------------------------------------------- function lists */

static int apply_list(JSContext *ctx, v8::Local<v8::Object> obj, const JSCFunctionListEntry *tab, int len);

/* a data entry of a function list as a value, false for accessors */
static bool value_from_entry(JSContext *ctx, const JSCFunctionListEntry *e, LV *out) {
    v8::Isolate *iso = iso_of(ctx);
    switch (e->def_type) {
    case JS_DEF_CFUNC: {
        v8::Local<v8::Function> fn = make_fn(ctx, (void *)e->u.func.cfunc.generic, e->name, e->u.func.length, e->u.func.cproto, e->magic);
        if (fn.IsEmpty()) return false;
        *out = fn;
        return true;
    }
    case JS_DEF_PROP_INT32:     *out = v8::Integer::New(iso, e->u.i32); return true;
    case JS_DEF_PROP_INT64:     *out = v8::Number::New(iso, (double)e->u.i64); return true;
    case JS_DEF_PROP_DOUBLE:    *out = v8::Number::New(iso, e->u.f64); return true;
    case JS_DEF_PROP_UNDEFINED: *out = v8::Undefined(iso); return true;
    case JS_DEF_PROP_BOOL:      *out = v8::Boolean::New(iso, e->u.i32 != 0); return true;
    case JS_DEF_PROP_STRING: {
        v8::Local<v8::String> s = new_str(ctx, e->u.str, strlen(e->u.str));
        if (s.IsEmpty()) return false;
        *out = s;
        return true;
    }
    case JS_DEF_OBJECT: {
        v8::Local<v8::Object> o = v8::Object::New(iso);
        if (apply_list(ctx, o, e->u.prop_list.tab, e->u.prop_list.len) < 0) return false;
        *out = o;
        return true;
    }
    default:
        JS_ThrowInternalError(ctx, "function list entry type %d not implemented", e->def_type);
        return false;
    }
}

static int apply_list(JSContext *ctx, v8::Local<v8::Object> obj, const JSCFunctionListEntry *tab, int len) {
    for (int i = 0; i < len; i++) {
        const JSCFunctionListEntry *e = &tab[i];
        v8::Local<v8::Name> key = new_str(ctx, e->name, strlen(e->name));
        LV v;
        if (e->def_type == JS_DEF_CGETSET || e->def_type == JS_DEF_CGETSET_MAGIC) {
            bool mg = e->def_type == JS_DEF_CGETSET_MAGIC;
            LV g = v8::Undefined(iso_of(ctx)), s = g;
            if (e->u.getset.get.generic)
                g = make_fn(ctx, (void *)e->u.getset.get.generic, e->name, 0, mg ? JS_CFUNC_getter_magic : JS_CFUNC_getter, e->magic);
            if (e->u.getset.set.generic)
                s = make_fn(ctx, (void *)e->u.getset.set.generic, e->name, 1, mg ? JS_CFUNC_setter_magic : JS_CFUNC_setter, e->magic);
            if (!define_getset(ctx, obj, key, g, s, e->prop_flags)) return -1;
            continue;
        }
        if (e->def_type == JS_DEF_ALIAS) {
            if (!obj->Get(lc_of(ctx), new_str(ctx, e->u.alias.name, strlen(e->u.alias.name))).ToLocal(&v)) return -1;
        } else if (!value_from_entry(ctx, e, &v)) {
            return -1;
        }
        if (!define_data(ctx, obj, key, v, e->prop_flags)) return -1;
    }
    return 0;
}

extern "C" int JS_SetPropertyFunctionList(JSContext *ctx, JSValueConst objv, const JSCFunctionListEntry *tab, int len) {
    ENTER(ctx);
    v8::Local<v8::Object> o;
    return obj_of(ctx, objv, &o) ? apply_list(ctx, o, tab, len) : -1;
}

extern "C" int JS_SetConstructor(JSContext *ctx, JSValueConst func, JSValueConst proto) {
    ENTER(ctx);
    v8::Local<v8::Object> f = to_v8(ctx, func).As<v8::Object>(), p = to_v8(ctx, proto).As<v8::Object>();
    if (!define_data(ctx, f, new_str(ctx, "prototype", 9), p, 0)) return -1;
    return define_data(ctx, p, new_str(ctx, "constructor", 11), f, JS_PROP_WRITABLE | JS_PROP_CONFIGURABLE) ? 0 : -1;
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
        LV v;
        if (!value_from_entry(ctx, &tab[i], &v)) return -1;
        JS_SetModuleExport(ctx, m, tab[i].name, from_v8(ctx, v));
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

static JSModuleDef *def_of_module(v8::Local<v8::Module> mod) {
    for (JSModuleDef *m : g_modules)
        if (m->mod && m->mod->Get(g_rt->iso) == mod) return m;
    return nullptr;
}

/* the steps of a C module's synthetic module: set the exports its init made */
static v8::MaybeLocal<v8::Promise> cmod_steps(v8::Local<v8::Context> c, v8::Local<v8::Module> mod) {
    JSContext *ctx = g_cur;
    v8::Isolate *iso = iso_of(ctx);
    JSModuleDef *m = def_of_module(mod);
    if (m)
        for (auto &e : m->exports) {
            v8::Local<v8::String> n = new_str(ctx, e.first.data(), e.first.size());
            if (mod->SetSyntheticModuleExport(iso, n, to_v8(ctx, e.second)).IsNothing()) return v8::MaybeLocal<v8::Promise>();
        }
    v8::Local<v8::Promise::Resolver> r;
    if (!v8::Promise::Resolver::New(c).ToLocal(&r)) return v8::MaybeLocal<v8::Promise>();
    r->Resolve(c, v8::Undefined(iso)).Check();
    return r->GetPromise();
}

/* a module as a v8 module: the compiled one, or a C module run through its init */
static bool module_of(JSContext *ctx, JSModuleDef *m, v8::Local<v8::Module> *out) {
    v8::Isolate *iso = iso_of(ctx);
    if (m->mod) { *out = m->mod->Get(iso); return true; }
    if (!m->is_c) { JS_ThrowInternalError(ctx, "module '%s' has no code", m->name.c_str()); return false; }
    if (!m->inited) {
        m->inited = true;
        if (m->init && m->init(ctx, m) < 0) { if (!ctx->rt->exc) JS_ThrowInternalError(ctx, "module init failed"); return false; }
    }
    std::vector<v8::Local<v8::String>> names;
    for (auto &e : m->exports) names.push_back(new_str(ctx, e.first.data(), e.first.size()));
    v8::Local<v8::Module> mod = v8::Module::CreateSyntheticModule(iso, new_str(ctx, m->name.data(), m->name.size()),
                                                                  std::span<const v8::Local<v8::String>>(names), cmod_steps);
    m->mod = new v8::Global<v8::Module>(iso, mod);
    *out = mod;
    return true;
}

/* import specifier -> module, for InstantiateModule: the QuickJS normalize and loader functions answer */
static v8::MaybeLocal<v8::Module> resolve_cb(v8::Local<v8::Context>, v8::Local<v8::String> spec, v8::Local<v8::FixedArray>,
                                             v8::Local<v8::Module> referrer) {
    JSContext *ctx = g_cur;
    std::string name = utf8_of(ctx, spec), base, full;
    if (JSModuleDef *r = def_of_module(referrer)) base = r->name;
    v8::Local<v8::Module> mod;
    JSModuleDef *def;
    if (!normalize_name(ctx, base, name, full) || !(def = load_module_def(ctx, full)) || !module_of(ctx, def, &mod)) {
        rethrow(ctx, "cannot load module");
        return v8::MaybeLocal<v8::Module>();
    }
    return mod;
}

static bool link_module(JSContext *ctx, JSModuleDef *m) {
    if (m->status >= JS_MODULE_STATUS_LINKED) return true;
    v8::TryCatch tc(iso_of(ctx));
    v8::Local<v8::Module> mod;
    if (!module_of(ctx, m, &mod)) return false;
    if (mod->InstantiateModule(lc_of(ctx), resolve_cb).IsNothing()) { fail(ctx, tc, "cannot link module"); return false; }
    m->status = JS_MODULE_STATUS_LINKED;
    return true;
}

/* import.meta: the properties the host put on the object JS_GetImportMeta returned */
static void meta_cb(v8::Local<v8::Context> c, v8::Local<v8::Module> mod, v8::Local<v8::Object> meta) {
    JSModuleDef *m = def_of_module(mod);
    if (!m || !m->meta) return;
    v8::Isolate *iso = v8::Isolate::GetCurrent();
    v8::Local<v8::Object> src = m->meta->Get(iso);
    v8::Local<v8::Array> keys;
    if (!src->GetOwnPropertyNames(c).ToLocal(&keys)) return;
    for (uint32_t i = 0; i < keys->Length(); i++) {
        LV k = keys->Get(c, i).ToLocalChecked();
        meta->CreateDataProperty(c, k.As<v8::Name>(), src->Get(c, k).ToLocalChecked()).Check();
    }
}

/* import(): load and evaluate like a static import, then resolve with the namespace */
static v8::MaybeLocal<v8::Promise> dynamic_import_cb(v8::Local<v8::Context> c, v8::Local<v8::Data>, v8::Local<v8::Value> resource,
                                                     v8::Local<v8::String> spec, v8::Local<v8::FixedArray>) {
    JSContext *ctx = g_cur;
    v8::Isolate *iso = iso_of(ctx);
    v8::Local<v8::Promise::Resolver> r;
    if (!v8::Promise::Resolver::New(c).ToLocal(&r)) return v8::MaybeLocal<v8::Promise>();
    std::string name = utf8_of(ctx, spec), base = resource->IsString() ? utf8_of(ctx, resource) : std::string(), full;
    JSModuleDef *def = nullptr;
    v8::Local<v8::Module> mod;
    v8::TryCatch tc(iso);
    LV ev;
    bool ok = normalize_name(ctx, base, name, full) && (def = load_module_def(ctx, full)) && link_module(ctx, def) && module_of(ctx, def, &mod) &&
              mod->Evaluate(c).ToLocal(&ev);
    if (!ok) {
        LV e = ctx->rt->exc ? ctx->rt->exc->Get(iso) : (tc.HasCaught() ? tc.Exception() : LV(v8::Undefined(iso)));
        delete ctx->rt->exc;
        ctx->rt->exc = nullptr;
        r->Reject(c, e).Check();
        return r->GetPromise();
    }
    def->status = JS_MODULE_STATUS_EVALUATED;
    v8::Local<v8::Promise> done = ev.As<v8::Promise>();
    /* resolve with the namespace once the module's own promise settles: a promise returned from the
       resolver chains onto it, so the namespace is delivered after top-level await finished */
    v8::Local<v8::Value> ns = mod->GetModuleNamespace();
    (void)done;
    r->Resolve(c, ns).Check();
    return r->GetPromise();
}

static JSHostPromiseRejectionTracker *g_reject_cb;
static void *g_reject_opaque;
static void reject_cb(v8::PromiseRejectMessage msg) {
    JSContext *ctx = g_cur;
    if (!g_reject_cb || !ctx) return;
    v8::PromiseRejectEvent ev = msg.GetEvent();
    if (ev != v8::kPromiseRejectWithNoHandler && ev != v8::kPromiseHandlerAddedAfterReject) return;
    v8::HandleScope hs(iso_of(ctx));
    JSValue p = from_v8(ctx, msg.GetPromise());
    JSValue r = from_v8(ctx, ev == v8::kPromiseRejectWithNoHandler ? msg.GetValue() : LV(v8::Undefined(iso_of(ctx))));
    g_reject_cb(ctx, p, r, ev == v8::kPromiseHandlerAddedAfterReject, g_reject_opaque);
    JS_FreeValue(ctx, p);
    JS_FreeValue(ctx, r);
}

static void install_hooks(v8::Isolate *iso) {
    iso->SetHostInitializeImportMetaObjectCallback(meta_cb);
    iso->SetHostImportModuleDynamicallyCallback(dynamic_import_cb);
}

static void free_modules() {
    for (JSModuleDef *m : g_modules) {
        delete m->mod; m->mod = nullptr;
        delete m->meta; m->meta = nullptr;
        JS_FreeValue(nullptr, m->priv);
        m->priv = JS_UNDEFINED;
    }
    g_modules.clear();
    g_mod_by_name.clear();
}

static JSValue eval_module(JSContext *ctx, const char *input, size_t len, const char *filename, int flags) {
    ENTER(ctx);
    v8::Isolate *iso = iso_of(ctx);
    v8::TryCatch tc(iso);
    JSModuleDef *m = module_new(filename && *filename ? filename : "<input>");
    v8::Local<v8::String> src = new_str(ctx, input, len), name = new_str(ctx, m->name.data(), m->name.size());
    v8::ScriptOrigin origin(name, 0, 0, false, -1, v8::Local<v8::Value>(), false, false, true);
    v8::ScriptCompiler::Source source(src, origin);
    v8::Local<v8::Module> mod;
    if (src.IsEmpty() || !v8::ScriptCompiler::CompileModule(iso, &source).ToLocal(&mod)) return fail(ctx, tc, "module did not compile");
    m->mod = new v8::Global<v8::Module>(iso, mod);
    JSValue mv = module_value(m);
    return (flags & JS_EVAL_FLAG_COMPILE_ONLY) ? mv : JS_EvalFunction(ctx, mv);
}

/* a module evaluates into a promise, like in QuickJS: a load or link error is thrown, an evaluation error rejects */
extern "C" JSValue JS_EvalFunction(JSContext *ctx, JSValue fun) {
    JSModuleDef *m = def_of(fun);
    if (!m) { JS_FreeValue(ctx, fun); return JS_ThrowInternalError(ctx, "JS_EvalFunction: only modules can be evaluated by the V8 adapter"); }
    ENTER(ctx);
    v8::TryCatch tc(iso_of(ctx));
    if (!link_module(ctx, m)) return JS_EXCEPTION;
    v8::Local<v8::Module> mod;
    if (!module_of(ctx, m, &mod)) return JS_EXCEPTION;
    LV rv;
    m->status = JS_MODULE_STATUS_EVALUATED;
    if (!mod->Evaluate(lc_of(ctx)).ToLocal(&rv)) return fail(ctx, tc, "module evaluation failed");
    return from_v8(ctx, rv);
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
    v8::Local<v8::Module> mod;
    if (!link_module(ctx, m) || !module_of(ctx, m, &mod)) return JS_EXCEPTION;
    return from_v8(ctx, mod->GetModuleNamespace());
}

extern "C" int JS_GetModuleStatus(JSContext *, JSModuleDef *m) { return m->status; }
extern "C" JS_BOOL JS_IsModuleAsync(JSContext *, JSModuleDef *) { return 0; }   /* the engine does not say */

extern "C" JSValue JS_GetImportMeta(JSContext *ctx, JSModuleDef *m) {
    ENTER(ctx);
    if (!m->meta) m->meta = new v8::Global<v8::Object>(iso_of(ctx), v8::Object::New(iso_of(ctx)));
    return from_v8(ctx, m->meta->Get(iso_of(ctx)));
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
extern "C" JSValue JS_V8_ModuleExports(JSContext *ctx, JSModuleDef *m) {
    ENTER(ctx);
    v8::Local<v8::Module> mod;
    if (!m || !module_of(ctx, m, &mod)) return JS_EXCEPTION;
    v8::Local<v8::Object> o = v8::Object::New(iso_of(ctx));
    for (auto &e : m->exports)
        o->Set(lc_of(ctx), new_str(ctx, e.first.data(), e.first.size()), to_v8(ctx, e.second)).Check();
    return from_v8(ctx, o);
}

extern "C" JSValue JS_ReadObject(JSContext *c, const uint8_t *, size_t, int) {
    return JS_ThrowInternalError(c, "JS_ReadObject: QuickJS bytecode is not supported by the V8 adapter");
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

/* the file of the running script, the stack level is ignored */
extern "C" JSAtom JS_GetScriptOrModuleName(JSContext *ctx, int) {
    ENTER(ctx);
    v8::Local<v8::StackTrace> st = v8::StackTrace::CurrentStackTrace(iso_of(ctx), 1);
    if (st.IsEmpty() || st->GetFrameCount() < 1) return 0;
    v8::Local<v8::String> n = st->GetFrame(iso_of(ctx), 0)->GetScriptName();
    if (n.IsEmpty()) return 0;
    std::string s = utf8_of(ctx, n);
    return atom_str(s.data(), s.size());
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

struct Job { JSJobFunc *fn; std::vector<JSValue> argv; JSContext *ctx; };

static void job_cb(void *data) {
    Job *j = (Job *)data;
    JSContext *ctx = j->ctx;
    g_cur = ctx;
    JSValue r = j->fn(ctx, (int)j->argv.size(), j->argv.data());
    for (JSValue &a : j->argv) JS_FreeValue(ctx, a);
    if (JS_IsException(r)) JS_FreeValue(ctx, JS_GetException(ctx));
    JS_FreeValue(ctx, r);
    delete j;
}

extern "C" int JS_EnqueueJob(JSContext *ctx, JSJobFunc *fn, int argc, JSValueConst *argv) {
    Job *j = new Job{fn, {}, ctx};
    for (int i = 0; i < argc; i++) j->argv.push_back(JS_DupValue(ctx, argv[i]));
    v8::Isolate::Scope is(iso_of(ctx));
    iso_of(ctx)->EnqueueMicrotask(job_cb, j);
    return 0;
}

/* the queue is drained in one call: the engine does not tell what is pending */
extern "C" int JS_ExecutePendingJob(JSRuntime *rt, JSContext **pctx) {
    if (rt->cur) { Scope s(rt->cur); rt->iso->PerformMicrotaskCheckpoint(); }
    if (pctx) *pctx = rt->cur;
    return 0;
}
extern "C" JS_BOOL JS_IsJobPending(JSRuntime *) { return 0; }

/* no interrupt: a signal ends the process, the handler is kept for JS_SetInterruptHandler callers */
extern "C" void JS_SetInterruptHandler(JSRuntime *, JSInterruptHandler *, void *) {}

extern "C" void JS_SetHostPromiseRejectionTracker(JSRuntime *rt, JSHostPromiseRejectionTracker *cb, void *opaque) {
    g_reject_cb = cb;
    g_reject_opaque = opaque;
    rt->iso->SetPromiseRejectCallback(reject_cb);
}

extern "C" JSRuntime *JS_NewRuntime2(const JSMallocFunctions *, void *) { return JS_NewRuntime(); }   /* the engine owns its allocator */

extern "C" void JS_ComputeMemoryUsage(JSRuntime *, JSMemoryUsage *s) { memset(s, 0, sizeof *s); }
extern "C" void JS_DumpMemoryUsage(FILE *fp, const JSMemoryUsage *, JSRuntime *) {
    fprintf(fp, "memory usage: not available with the V8 adapter\n");
}

/* bytecode: QuickJS specific */
extern "C" uint8_t *JS_WriteObject2(JSContext *ctx, size_t *psize, JSValueConst, int, uint8_t ***, size_t *) {
    *psize = 0;
    JS_ThrowInternalError(ctx, "JS_WriteObject: QuickJS bytecode is not supported by the V8 adapter");
    return nullptr;
}
extern "C" uint8_t *JS_WriteObject(JSContext *ctx, size_t *psize, JSValueConst obj, int flags) {
    return JS_WriteObject2(ctx, psize, obj, flags, nullptr, nullptr);
}

/* -------------------------------------------------------- exotic classes */

/* JSClassExoticMethods as v8 interceptors. kNonMasking makes v8 ask the
   hooks only for what the object and its prototypes do not have, the order
   QuickJS uses. Named keys (strings, symbols) and indexes share the code
   through atoms */
struct XCall {
    JSContext *ctx;
    JSValue self;
    const JSClassExoticMethods *em;
    JSAtom atom;
    template <class I> XCall(const I &info, JSAtom a) : ctx(g_cur), atom(a) {
        JSClassID id = (JSClassID)info.DataV2().template As<v8::Integer>()->Value();
        em = g_classes[id].exotic;
        self = from_v8(ctx, info.Holder());
    }
    ~XCall() { JS_FreeValue(ctx, self); }
};

static void free_desc(JSContext *ctx, JSPropertyDescriptor &d) {
    JS_FreeValue(ctx, d.value);
    JS_FreeValue(ctx, d.getter);
    JS_FreeValue(ctx, d.setter);
}

static int attrs_of_flags(int flags) {
    int a = 0;
    if (!(flags & JS_PROP_ENUMERABLE)) a |= v8::DontEnum;
    if (!(flags & JS_PROP_CONFIGURABLE)) a |= v8::DontDelete;
    if (!(flags & JS_PROP_GETSET) && !(flags & JS_PROP_WRITABLE)) a |= v8::ReadOnly;
    return a;
}

template <class I> static v8::Intercepted x_get(JSAtom a, const I &info) {
    XCall c(info, a);
    if (c.em->get_property) {
        JSValue rcv = JS_DupValue(c.ctx, c.self);   /* v8 does not hand over the receiver */
        JSValue r = c.em->get_property(c.ctx, c.self, a, rcv);
        JS_FreeValue(c.ctx, rcv);
        if (JS_IsException(r)) { rethrow(c.ctx, "exotic get failed"); return v8::Intercepted::kYes; }
        info.GetReturnValue().Set(to_v8(c.ctx, r));
        JS_FreeValue(c.ctx, r);
        return v8::Intercepted::kYes;
    }
    if (!c.em->get_own_property) return v8::Intercepted::kNo;
    JSPropertyDescriptor d = { 0, JS_UNDEFINED, JS_UNDEFINED, JS_UNDEFINED };
    int r = c.em->get_own_property(c.ctx, &d, c.self, a);
    if (r < 0) { rethrow(c.ctx, "exotic get failed"); return v8::Intercepted::kYes; }
    if (r == 0) return v8::Intercepted::kNo;
    if (d.flags & JS_PROP_GETSET) {
        if (!JS_IsUndefined(d.getter)) {
            JSValue g = JS_Call(c.ctx, d.getter, c.self, 0, nullptr);
            if (JS_IsException(g)) rethrow(c.ctx, "exotic getter failed");
            else info.GetReturnValue().Set(to_v8(c.ctx, g));
            JS_FreeValue(c.ctx, g);
        }
    } else
        info.GetReturnValue().Set(to_v8(c.ctx, d.value));
    free_desc(c.ctx, d);
    return v8::Intercepted::kYes;
}

template <class I> static v8::Intercepted x_set(JSAtom a, LV v, const I &info) {
    XCall c(info, a);
    if (!c.em->set_property) return v8::Intercepted::kNo;
    JSValue val = from_v8(c.ctx, v), rcv = JS_DupValue(c.ctx, c.self);
    int r = c.em->set_property(c.ctx, c.self, a, val, rcv, 0);
    JS_FreeValue(c.ctx, val);
    JS_FreeValue(c.ctx, rcv);
    if (r < 0) rethrow(c.ctx, "exotic set failed");
    else info.GetReturnValue().Set(r > 0);
    return v8::Intercepted::kYes;
}

template <class I> static v8::Intercepted x_query(JSAtom a, const I &info) {
    XCall c(info, a);
    if (c.em->has_property) {
        int r = c.em->has_property(c.ctx, c.self, a);
        if (r < 0) { rethrow(c.ctx, "exotic has failed"); return v8::Intercepted::kYes; }
        if (!r) return v8::Intercepted::kNo;
        info.GetReturnValue().Set(0);
        return v8::Intercepted::kYes;
    }
    if (!c.em->get_own_property) return v8::Intercepted::kNo;
    JSPropertyDescriptor d = { 0, JS_UNDEFINED, JS_UNDEFINED, JS_UNDEFINED };
    int r = c.em->get_own_property(c.ctx, &d, c.self, a);
    if (r < 0) { rethrow(c.ctx, "exotic has failed"); return v8::Intercepted::kYes; }
    if (r == 0) return v8::Intercepted::kNo;
    info.GetReturnValue().Set(attrs_of_flags(d.flags));
    free_desc(c.ctx, d);
    return v8::Intercepted::kYes;
}

template <class I> static v8::Intercepted x_delete(JSAtom a, const I &info) {
    XCall c(info, a);
    if (!c.em->delete_property) return v8::Intercepted::kNo;
    int r = c.em->delete_property(c.ctx, c.self, a);
    if (r < 0) rethrow(c.ctx, "exotic delete failed");
    else info.GetReturnValue().Set(r > 0);
    return v8::Intercepted::kYes;
}

template <class I> static v8::Intercepted x_define(JSAtom a, const v8::PropertyDescriptor &pd, const I &info) {
    XCall c(info, a);
    if (!c.em->define_own_property) return v8::Intercepted::kNo;
    int flags = JS_PROP_HAS_CONFIGURABLE | JS_PROP_HAS_ENUMERABLE;
    if (pd.has_configurable() && pd.configurable()) flags |= JS_PROP_CONFIGURABLE;
    if (pd.has_enumerable() && pd.enumerable()) flags |= JS_PROP_ENUMERABLE;
    JSValue val = JS_UNDEFINED, get = JS_UNDEFINED, set = JS_UNDEFINED;
    if (pd.has_get() || pd.has_set()) {
        if (pd.has_get()) get = from_v8(c.ctx, pd.get());
        if (pd.has_set()) set = from_v8(c.ctx, pd.set());
        flags |= JS_PROP_HAS_GET | JS_PROP_HAS_SET;
    } else {
        if (pd.has_value()) val = from_v8(c.ctx, pd.value());
        flags |= JS_PROP_HAS_VALUE | JS_PROP_HAS_WRITABLE;
        if (pd.has_writable() && pd.writable()) flags |= JS_PROP_WRITABLE;
    }
    int r = c.em->define_own_property(c.ctx, c.self, a, val, get, set, flags);
    JS_FreeValue(c.ctx, val);
    JS_FreeValue(c.ctx, get);
    JS_FreeValue(c.ctx, set);
    if (r < 0) rethrow(c.ctx, "exotic define failed");
    else info.GetReturnValue().Set(r > 0);
    return v8::Intercepted::kYes;
}

template <class I> static v8::Intercepted x_descriptor(JSAtom a, const I &info) {
    XCall c(info, a);
    if (!c.em->get_own_property) return v8::Intercepted::kNo;
    JSPropertyDescriptor d = { 0, JS_UNDEFINED, JS_UNDEFINED, JS_UNDEFINED };
    int r = c.em->get_own_property(c.ctx, &d, c.self, a);
    if (r < 0) { rethrow(c.ctx, "exotic descriptor failed"); return v8::Intercepted::kYes; }
    if (r == 0) return v8::Intercepted::kNo;
    v8::Local<v8::Context> lc = lc_of(c.ctx);
    v8::Local<v8::Object> o = v8::Object::New(info.GetIsolate());
    auto put = [&](const char *k, LV v) { o->Set(lc, new_str(c.ctx, k, strlen(k)), v).Check(); };
    if (d.flags & JS_PROP_GETSET) { put("get", to_v8(c.ctx, d.getter)); put("set", to_v8(c.ctx, d.setter)); }
    else { put("value", to_v8(c.ctx, d.value)); put("writable", v8::Boolean::New(info.GetIsolate(), (d.flags & JS_PROP_WRITABLE) != 0)); }
    put("enumerable", v8::Boolean::New(info.GetIsolate(), (d.flags & JS_PROP_ENUMERABLE) != 0));
    put("configurable", v8::Boolean::New(info.GetIsolate(), (d.flags & JS_PROP_CONFIGURABLE) != 0));
    info.GetReturnValue().Set(o);
    free_desc(c.ctx, d);
    return v8::Intercepted::kYes;
}

/* the keys of get_own_property_names, named keys or indexes */
template <class I> static void x_enum(const I &info, bool indexes) {
    XCall c(info, 0);
    if (!c.em->get_own_property_names) return;
    JSPropertyEnum *tab = nullptr;
    uint32_t len = 0;
    if (c.em->get_own_property_names(c.ctx, &tab, &len, c.self) < 0) { rethrow(c.ctx, "exotic keys failed"); return; }
    std::vector<LV> keys;
    for (uint32_t i = 0; i < len; i++)
        if ((atom_at(tab[i].atom).kind == 1) == indexes) keys.push_back(atom_key(c.ctx, tab[i].atom));
    JS_FreePropertyEnum(c.ctx, tab, len);
    info.GetReturnValue().Set(v8::Array::New(info.GetIsolate(), keys.data(), keys.size()));
}

static JSAtom named_atom(v8::Local<v8::Name> n) { return atom_of_key(g_cur, n); }

static v8::Intercepted n_get(v8::Local<v8::Name> n, const v8::PropertyCallbackInfo<v8::Value> &i) { return x_get(named_atom(n), i); }
static v8::Intercepted n_set(v8::Local<v8::Name> n, LV v, const v8::PropertyCallbackInfo<v8::Boolean> &i) { return x_set(named_atom(n), v, i); }
static v8::Intercepted n_query(v8::Local<v8::Name> n, const v8::PropertyCallbackInfo<v8::Integer> &i) { return x_query(named_atom(n), i); }
static v8::Intercepted n_delete(v8::Local<v8::Name> n, const v8::PropertyCallbackInfo<v8::Boolean> &i) { return x_delete(named_atom(n), i); }
static void n_enum(const v8::PropertyCallbackInfo<v8::Array> &i) { x_enum(i, false); }
static v8::Intercepted n_define(v8::Local<v8::Name> n, const v8::PropertyDescriptor &d, const v8::PropertyCallbackInfo<v8::Boolean> &i) { return x_define(named_atom(n), d, i); }
static v8::Intercepted n_descr(v8::Local<v8::Name> n, const v8::PropertyCallbackInfo<v8::Value> &i) { return x_descriptor(named_atom(n), i); }

static v8::Intercepted i_get(uint32_t n, const v8::PropertyCallbackInfo<v8::Value> &i) { return x_get(atom_num(n), i); }
static v8::Intercepted i_set(uint32_t n, LV v, const v8::PropertyCallbackInfo<v8::Boolean> &i) { return x_set(atom_num(n), v, i); }
static v8::Intercepted i_query(uint32_t n, const v8::PropertyCallbackInfo<v8::Integer> &i) { return x_query(atom_num(n), i); }
static v8::Intercepted i_delete(uint32_t n, const v8::PropertyCallbackInfo<v8::Boolean> &i) { return x_delete(atom_num(n), i); }
static void i_enum(const v8::PropertyCallbackInfo<v8::Array> &i) { x_enum(i, true); }
static v8::Intercepted i_define(uint32_t n, const v8::PropertyDescriptor &d, const v8::PropertyCallbackInfo<v8::Boolean> &i) { return x_define(atom_num(n), d, i); }
static v8::Intercepted i_descr(uint32_t n, const v8::PropertyCallbackInfo<v8::Value> &i) { return x_descriptor(atom_num(n), i); }

static void install_exotic(v8::Local<v8::ObjectTemplate> t, JSClassID id) {
    v8::Local<v8::Value> data = v8::Integer::NewFromUnsigned(v8::Isolate::GetCurrent(), id);
    t->SetHandler(v8::NamedPropertyHandlerConfiguration(n_get, n_set, n_query, n_delete, n_enum, n_define, n_descr, data,
                                                        v8::PropertyHandlerFlags::kNonMasking));
    t->SetHandler(v8::IndexedPropertyHandlerConfiguration(i_get, i_set, i_query, i_delete, i_enum, i_define, i_descr, data,
                                                          v8::PropertyHandlerFlags::kNonMasking));
}
