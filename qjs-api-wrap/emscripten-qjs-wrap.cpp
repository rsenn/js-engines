/* QuickJS C API on the JS engine of an Emscripten host (browser, AudioWorklet, node): the C++ half.
 * The JS half is emscripten-qjs-lib.js (handle table, property access, calls, buffers).
 *
 * A QuickJS C module (point.c, quickjs-sndobj.cpp, ...) compiles unmodified against quickjs.h; its
 * js_init_module_<name> is called by qjs_load_module(name), which returns the exports object.
 *
 * JSValue is the 64-bit NaN-boxed value of wasm32. Numbers, booleans, null and undefined are
 * unboxed. A string, symbol, bigint or object points to a Box whose Body.h is a slot of the JS
 * handle table; the refcount sits at ptr-4 like the header's inline JS_DupValue/JS_FreeValue expect.
 * Library functions take pointers to JSValue and write results through an `out` pointer.
 */
#include <emscripten.h>
#include <cmath>
#include <cstdarg>
#include <cstdint>
#include <cstdio>
#include <cstdlib>
#include <cstring>
#include <malloc.h>
#include <string>
#include <vector>
#include "quickjs.h"

/* ------------------------------------------------------------ the JS half */

extern "C" {
void qjs_init(void);
void qjs_drop(int h);
void qjs_throw(int kind, const char *msg, size_t len);
void qjs_throw_value(const JSValue *v);
void qjs_get_exception(JSValue *out);
int qjs_has_exception(void);
void qjs_new_object(JSValue *out);
void qjs_new_array(JSValue *out);
void qjs_new_string(const char *p, size_t len, JSValue *out);
void qjs_new_error(JSValue *out);
void qjs_global(JSValue *out);
void qjs_new_object_proto(const JSValue *proto, JSValue *out);
void qjs_new_object_class(const JSValue *proto, int id, JSValue *out);
void qjs_set_opaque(const JSValue *o, void *p);
void *qjs_get_opaque(const JSValue *o, int id);
int qjs_class_id(const JSValue *o);
int qjs_atom(const char *p, size_t len);
int qjs_atom_symbol(const char *p, size_t len);
int qjs_atom_u32(uint32_t n);
int qjs_atom_value(const JSValue *v);
void qjs_atom_to_value(int a, JSValue *out);
int qjs_tostr(const JSValue *v);
int qjs_tostr_atom(int a);
void qjs_tostr_write(char *p, size_t cap);
int qjs_tonum(const JSValue *v, double *out);
int qjs_tobool(const JSValue *v);
void qjs_get(const JSValue *o, int a, JSValue *out);
int qjs_set(const JSValue *o, int a, const JSValue *v);
int qjs_has(const JSValue *o, int a);
int qjs_delete(const JSValue *o, int a);
int qjs_define(const JSValue *o, int a, const JSValue *v, int flags);
int qjs_define_getset(const JSValue *o, int a, const JSValue *g, const JSValue *s, int flags);
int qjs_is_array(const JSValue *v);
int qjs_is_function(const JSValue *v);
void qjs_get_proto(const JSValue *v, JSValue *out);
int qjs_set_proto(const JSValue *v, const JSValue *p);
int qjs_instanceof(const JSValue *v, const JSValue *c);
void qjs_set_constructor(const JSValue *f, const JSValue *p);
void qjs_new_function(int rec, const char *name, int length, int ctor, JSValue *out);
void qjs_call(const JSValue *f, const JSValue *t, int argc, const JSValue *argv, JSValue *out);
void qjs_construct(const JSValue *f, int argc, const JSValue *argv, JSValue *out);
void qjs_new_arraybuffer_copy(const uint8_t *p, size_t len, JSValue *out);
void qjs_new_callable(int rec, int id, const JSValue *proto, JSValue *out);
void qjs_cur_func(JSValue *out);
void qjs_new_promise(JSValue *promise, JSValue *resolve, JSValue *reject);
int qjs_promise_state(const JSValue *p);
void qjs_promise_result(const JSValue *p, JSValue *out);
void qjs_new_bigint(uint32_t lo, uint32_t hi, int uns, JSValue *out);
int qjs_to_bigint(const JSValue *v, uint32_t *p);
void qjs_eval(const char *src, size_t len, int flags, JSValue *out);
void qjs_eval_function(const JSValue *f, JSValue *out);
void qjs_json_parse(const char *p, size_t len, JSValue *out);
void qjs_json_stringify(const JSValue *o, const JSValue *r, const JSValue *s, JSValue *out);
int qjs_is_constructor(const JSValue *v);
int qjs_is_error(const JSValue *v);
void qjs_new_date(double ms, JSValue *out);
int qjs_own_names(const JSValue *o, int flags, JSPropertyEnum **ptab);
void qjs_new_extbuf(void *p, size_t len, void *rec, int live, JSValue *out);
intptr_t qjs_ab_data(const JSValue *v, size_t *psize);
int qjs_view_info(const JSValue *v, JSValue *out, size_t *poff, size_t *plen, size_t *pbpe);
}

/* ------------------------------------------------------------------ types */

struct Body {
    int h;                   /* slot of the JS handle table */
    int kind;                /* 0 plain, 1 FINAL: only fin_opaque is valid, the JS object is gone */
    JSClassID fin_id;
    void *fin_opaque;
};
struct Box { int32_t pad; int32_t rc; Body b; };     /* b at offset 8, rc at ptr-4 */

struct ClassInfo { std::string name; JSClassFinalizer *fin; JSValue proto; JSClassCall *call = nullptr; int callrec = -1; };
struct FnRec { void *fp; int cproto; int length; int magic; std::vector<JSValue> data; };
struct ExtRec { JSFreeArrayBufferDataFunc *fn; void *opaque; void *ptr; };

struct JSRuntime { void *opaque; };
struct JSContext { JSRuntime *rt; };
struct JSModuleDef {
    std::string name;
    JSModuleInitFunc *init;
    std::vector<std::pair<std::string, JSValue>> exports;
};

static JSRuntime g_rt;
static JSContext g_ctx = { &g_rt };
static std::vector<ClassInfo> g_classes(1, ClassInfo{"", nullptr, JS_UNDEFINED});
static std::vector<FnRec *> g_fns;
static JSClassID g_next_class_id = 1;

static Box *box_of(void *p) { return (Box *)((char *)p - 8); }

/* a value to hand to a library function that takes `const JSValue *` */
#define P(v) (&(JSValue &)(v))

/* last JS_FreeValue: the header's inline code calls this when the count reaches 0 */
/* C code may read a value after dropping the reference it got while another reference keeps the object alive (qjs-modules
   deep.c does); the box must survive until the outermost C call returns (qjs_drain, from the JS side), and is freed then
   unless C took a new reference; Box::pad marks a box that is on the list */
static std::vector<Box *> g_dead;
extern "C" void __JS_FreeValue(JSContext *, JSValue v) {
    Box *b = box_of(JS_VALUE_GET_PTR(v));
    if (!b->pad) { b->pad = 1; g_dead.push_back(b); }
}
extern "C" EMSCRIPTEN_KEEPALIVE void qjs_drain() {
    std::vector<Box *> d; d.swap(g_dead);
    for (Box *b : d) {
        if (b->rc > 0) { b->pad = 0; continue; }
        if (b->b.kind == 0) qjs_drop(b->b.h);
        free(b);
    }
}
extern "C" void __JS_FreeValueRT(JSRuntime *, JSValue v) { __JS_FreeValue(&g_ctx, v); }

/* ------------------------------------------------------ runtime / context */

extern "C" JSRuntime *JS_GetRuntime(JSContext *) { return &g_rt; }
extern "C" void *JS_GetRuntimeOpaque(JSRuntime *rt) { return rt->opaque; }
extern "C" void JS_SetRuntimeOpaque(JSRuntime *rt, void *o) { rt->opaque = o; }
extern "C" void *js_malloc(JSContext *, size_t n) { return malloc(n ? n : 1); }
extern "C" void *js_mallocz(JSContext *, size_t n) { return calloc(1, n ? n : 1); }
extern "C" void *js_realloc(JSContext *, void *p, size_t n) { return realloc(p, n ? n : 1); }
extern "C" void js_free(JSContext *, void *p) { free(p); }
extern "C" void *js_malloc_rt(JSRuntime *, size_t n) { return malloc(n ? n : 1); }
extern "C" void *js_mallocz_rt(JSRuntime *, size_t n) { return calloc(1, n ? n : 1); }
extern "C" void *js_realloc_rt(JSRuntime *, void *p, size_t n) { return realloc(p, n ? n : 1); }
extern "C" void js_free_rt(JSRuntime *, void *p) { free(p); }
extern "C" char *js_strdup(JSContext *, const char *s) { return strdup(s); }
extern "C" char *js_strndup(JSContext *, const char *s, size_t n) { return strndup(s, n); }
extern "C" size_t js_malloc_usable_size(JSContext *, const void *p) { return malloc_usable_size((void *)p); }
extern "C" void JS_FreeContext(JSContext *) {}
extern "C" JSContext *JS_DupContext(JSContext *c) { return c; }
extern "C" void JS_MarkValue(JSRuntime *, JSValueConst, JS_MarkFunc *) {}

/* ------------------------------------------------------------- exceptions */

static JSValue throw_with(int kind, const char *fmt, va_list ap) {
    char buf[256];
    int n = vsnprintf(buf, sizeof buf, fmt, ap);
    qjs_throw(kind, buf, n < 0 ? 0 : n < (int)sizeof buf ? n : (int)sizeof buf - 1);
    return JS_EXCEPTION;
}
#define THROWER(name, kind) \
    extern "C" JSValue name(JSContext *, const char *fmt, ...) { va_list ap; va_start(ap, fmt); JSValue r = throw_with(kind, fmt, ap); va_end(ap); return r; }
THROWER(JS_ThrowTypeError, 0)
THROWER(JS_ThrowRangeError, 1)
THROWER(JS_ThrowInternalError, 5)
THROWER(JS_ThrowSyntaxError, 3)
THROWER(JS_ThrowReferenceError, 4)
extern "C" JSValue JS_ThrowOutOfMemory(JSContext *) { qjs_throw(5, "out of memory", 13); return JS_EXCEPTION; }
extern "C" JSValue JS_GetException(JSContext *) { JSValue v; qjs_get_exception(&v); return v; }
extern "C" JS_BOOL JS_HasException(JSContext *) { return qjs_has_exception(); }
extern "C" JSValue JS_Throw(JSContext *, JSValue obj) {
    qjs_throw_value(&obj);
    JS_FreeValue(&g_ctx, obj);
    return JS_EXCEPTION;
}
extern "C" JSValue JS_NewError(JSContext *) { JSValue v; qjs_new_error(&v); return v; }

/* ---------------------------------------------------------------- classes */

extern "C" JSClassID JS_NewClassID(JSClassID *pid) {
    if (!*pid) *pid = g_next_class_id++;
    return *pid;
}

extern "C" int JS_NewClass(JSRuntime *, JSClassID id, const JSClassDef *def) {
    if (g_classes.size() <= id) g_classes.resize(id + 1, ClassInfo{"", nullptr, JS_UNDEFINED});
    g_classes[id] = ClassInfo{def->class_name, def->finalizer, JS_UNDEFINED, def->call};
    return 0;
}
extern "C" int JS_IsRegisteredClass(JSRuntime *, JSClassID id) { return id < g_classes.size() && !g_classes[id].name.empty(); }

/* the class owns the reference it is given; callers keep using their own handle */
extern "C" void JS_SetClassProto(JSContext *, JSClassID id, JSValue obj) {
    if (g_classes.size() <= id) g_classes.resize(id + 1, ClassInfo{"", nullptr, JS_UNDEFINED});
    JS_FreeValue(&g_ctx, g_classes[id].proto);
    g_classes[id].proto = obj;
}
extern "C" JSValue JS_GetClassProto(JSContext *c, JSClassID id) {
    if (id >= g_classes.size()) return JS_UNDEFINED;
    return JS_DupValue(c, g_classes[id].proto);
}

/* the JS object is gone when the finalizer runs: it gets a FINAL box that only knows its opaque pointer */
extern "C" EMSCRIPTEN_KEEPALIVE void qjs_finalize(int id, void *opaque) {
    if ((size_t)id >= g_classes.size() || !g_classes[id].fin) return;
    Box b;
    b.pad = 0; b.rc = 1;
    b.b.h = 0; b.b.kind = 1; b.b.fin_id = id; b.b.fin_opaque = opaque;
    g_classes[id].fin(&g_rt, JS_MKPTR(JS_TAG_OBJECT, &b.b));
}

extern "C" JSValue JS_NewObjectProtoClass(JSContext *, JSValueConst proto, JSClassID id) {
    JSValue v;
    ClassInfo &ci = g_classes[id];
    if (ci.call) {                                           /* a class with a call hook: the object is a JS function */
        if (ci.callrec < 0) { g_fns.push_back(new FnRec{(void *)ci.call, 101, 0, 0, {}}); ci.callrec = (int)g_fns.size() - 1; }
        qjs_new_callable(ci.callrec, id, &proto, &v);
        return v;
    }
    qjs_new_object_class(&proto, id, &v);
    return v;
}
extern "C" JSValue JS_NewObjectClass(JSContext *c, int id) {
    JSValue p = JS_GetClassProto(c, id);
    JSValue o = JS_NewObjectProtoClass(c, p, id);
    JS_FreeValue(c, p);
    return o;
}

extern "C" void JS_SetOpaque(JSValue obj, void *opaque) { qjs_set_opaque(&obj, opaque); }

extern "C" void *JS_GetOpaque(JSValueConst obj, JSClassID id) {
    if (JS_VALUE_GET_TAG(obj) != JS_TAG_OBJECT) return nullptr;
    Box *b = box_of(JS_VALUE_GET_PTR(obj));
    if (b->b.kind == 1) return b->b.fin_id == id ? b->b.fin_opaque : nullptr;
    return qjs_get_opaque(&obj, id);
}
extern "C" void *JS_GetOpaque2(JSContext *ctx, JSValueConst obj, JSClassID id) {
    void *p = JS_GetOpaque(obj, id);
    if (!p) JS_ThrowTypeError(ctx, "not a %s object", id < g_classes.size() ? g_classes[id].name.c_str() : "?");
    return p;
}
extern "C" JSClassID JS_GetClassID(JSValue v) {
    if (JS_VALUE_GET_TAG(v) != JS_TAG_OBJECT) return 0;
    return qjs_class_id(&v);
}

/* -------------------------------------------------------- native functions */

/* called by the JS wrapper of a native function: blk = [this or new_target, args...], the result goes to out */
extern "C" EMSCRIPTEN_KEEPALIVE void qjs_dispatch(int rec, int constructing, int argc, JSValue *blk, JSValue *out) {
    FnRec *r = g_fns[rec];
    JSValue jthis = blk[0], *jargv = blk + 1;
    int n = argc > r->length ? argc : r->length;
    JSValue padded[16];
    if (n > argc && n <= 16) {                   /* the C code may read up to `length` arguments */
        for (int i = 0; i < argc; i++) padded[i] = jargv[i];
        for (int i = argc; i < n; i++) padded[i] = JS_UNDEFINED;
        jargv = padded;
    }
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
    case JS_CFUNC_iterator_next: {                          /* done: 0 more, 1 finished, 2 the result object is ready */
        int done = 0;
        res = f.iterator_next(&g_ctx, jthis, argc, jargv, &done, r->magic);
        if (!JS_IsException(res) && done != 2) {
            JSValue o = JS_NewObject(&g_ctx);
            JS_SetPropertyStr(&g_ctx, o, "value", res);          /* kept when done, as QuickJS does */
            JS_SetPropertyStr(&g_ctx, o, "done", JS_NewBool(&g_ctx, done));
            res = o;
        }
        break;
    }
    case 101: {                                              /* JSClassCall: func_obj, this (new.target), flags */
        JSValue fo; qjs_cur_func(&fo);
        res = ((JSClassCall *)r->fp)(&g_ctx, fo, jthis, argc, jargv, constructing ? JS_CALL_FLAG_CONSTRUCTOR : 0);
        JS_FreeValue(&g_ctx, fo); break;
    }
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
    *out = res;
}

static JSValue make_fn(void *fp, const char *name, int length, int cproto, int magic, int data_len = 0, JSValueConst *data = nullptr) {
    FnRec *r = new FnRec{fp, cproto, length, magic, {}};
    for (int i = 0; i < data_len; i++) r->data.push_back(JS_DupValue(&g_ctx, data[i]));
    g_fns.push_back(r);
    bool ctor = cproto == JS_CFUNC_constructor || cproto == JS_CFUNC_constructor_magic ||
                cproto == JS_CFUNC_constructor_or_func || cproto == JS_CFUNC_constructor_or_func_magic;
    JSValue v;
    qjs_new_function((int)g_fns.size() - 1, name, length, ctor, &v);
    return v;
}

extern "C" JSValue JS_NewCFunction2(JSContext *, JSCFunction *func, const char *name, int length, JSCFunctionEnum cproto, int magic) {
    return make_fn((void *)func, name, length, cproto, magic);
}
extern "C" JSValue JS_NewCFunctionData(JSContext *, JSCFunctionData *func, int length, int magic, int data_len, JSValueConst *data) {
    return make_fn((void *)func, "", length, 100, magic, data_len, data);
}

/* ---------------------------------------------------------------- atoms */

extern "C" JSAtom JS_NewAtomLen(JSContext *, const char *s, size_t n) { return qjs_atom(s, n); }
extern "C" JSAtom JS_NewAtom(JSContext *, const char *s) { return qjs_atom(s, strlen(s)); }
extern "C" JSAtom JS_NewAtomUInt32(JSContext *, uint32_t n) { return qjs_atom_u32(n); }
extern "C" void JS_FreeAtom(JSContext *, JSAtom) {}              /* interned for the life of the module */
extern "C" void JS_FreeAtomRT(JSRuntime *, JSAtom) {}
extern "C" JSAtom JS_DupAtom(JSContext *, JSAtom a) { return a; }
extern "C" JSAtom JS_ValueToAtom(JSContext *, JSValueConst v) { return qjs_atom_value(&v); }
extern "C" JSValue JS_AtomToValue(JSContext *, JSAtom a) { JSValue v; qjs_atom_to_value(a, &v); return v; }
extern "C" JSValue JS_AtomToString(JSContext *c, JSAtom a) { return JS_AtomToValue(c, a); }

static const char *copy_scratch_string(int n, size_t *plen) {
    if (n < 0) return nullptr;
    char *out = (char *)malloc(n + 1);
    qjs_tostr_write(out, n + 1);
    if (plen) *plen = n;
    return out;
}
extern "C" const char *JS_AtomToCStringLen(JSContext *, size_t *plen, JSAtom a) { return copy_scratch_string(qjs_tostr_atom(a), plen); }
extern "C" const char *JS_ToCStringLen2(JSContext *, size_t *plen, JSValueConst v, JS_BOOL) { return copy_scratch_string(qjs_tostr(&v), plen); }
extern "C" void JS_FreeCString(JSContext *, const char *p) { free((void *)p); }

/* ------------------------------------------------ values, properties, calls */

extern "C" JSValue JS_NewObject(JSContext *) { JSValue v; qjs_new_object(&v); return v; }
extern "C" JSValue JS_NewArray(JSContext *) { JSValue v; qjs_new_array(&v); return v; }
extern "C" JSValue JS_NewStringLen(JSContext *, const char *s, size_t n) { JSValue v; qjs_new_string(s, n, &v); return v; }
extern "C" JSValue JS_GetGlobalObject(JSContext *) { JSValue v; qjs_global(&v); return v; }
extern "C" JSValue JS_NewObjectProto(JSContext *, JSValueConst proto) { JSValue v; qjs_new_object_proto(&proto, &v); return v; }
extern "C" JSValue JS_GetPrototype(JSContext *, JSValueConst o) { JSValue v; qjs_get_proto(&o, &v); return v; }
extern "C" int JS_SetPrototype(JSContext *, JSValueConst o, JSValueConst p) { return qjs_set_proto(&o, &p); }
extern "C" int JS_IsArray(JSContext *, JSValueConst v) { return qjs_is_array(&v); }
extern "C" JS_BOOL JS_IsFunction(JSContext *, JSValueConst v) { return qjs_is_function(&v); }
extern "C" JS_BOOL JS_IsConstructor(JSContext *, JSValueConst v) { return qjs_is_constructor(&v); }
extern "C" JS_BOOL JS_IsError(JSContext *, JSValueConst v) { return qjs_is_error(&v); }
extern "C" JSValue JS_NewDate(JSContext *, double ms) { JSValue v; qjs_new_date(ms, &v); return v; }

/* Promise: the host runs the microtasks, so there is never a pending job here; the state of a promise is known
   only when it was made by JS_NewPromiseCapability (other promises read as pending) */
extern "C" JSValue JS_NewPromiseCapability(JSContext *, JSValue *resolving_funcs) {
    JSValue p; qjs_new_promise(&p, &resolving_funcs[0], &resolving_funcs[1]); return p;
}
extern "C" JSPromiseStateEnum JS_PromiseState(JSContext *, JSValue p) { return (JSPromiseStateEnum)qjs_promise_state(&p); }
extern "C" JSValue JS_PromiseResult(JSContext *, JSValue p) { JSValue v; qjs_promise_result(&p, &v); return v; }
extern "C" int JS_ExecutePendingJob(JSRuntime *, JSContext **) { return 0; }
extern "C" JS_BOOL JS_IsJobPending(JSRuntime *) { return 0; }
extern "C" void JS_SetHostPromiseRejectionTracker(JSRuntime *, JSHostPromiseRejectionTracker *, void *) {}

extern "C" int JS_ToInt64Clamp(JSContext *c, int64_t *pres, JSValueConst v, int64_t min, int64_t max, int64_t neg_offset) {
    if (JS_ToInt64(c, pres, v)) return -1;
    if (*pres < 0) *pres += neg_offset;
    if (*pres < min) *pres = min; else if (*pres > max) *pres = max;
    return 0;
}
extern "C" JSAtom JS_GetModuleName(JSContext *, JSModuleDef *m) { return qjs_atom(m->name.c_str(), m->name.size()); }
/* the host cannot detach a buffer in place: the contents stay (the mirror is dropped on collection as usual) */
extern "C" void JS_DetachArrayBuffer(JSContext *, JSValueConst) {}

/* libregexp.c (compiled in unchanged) needs these three */
extern "C" void *lre_realloc(void *, void *p, size_t n) { return realloc(p, n); }
extern "C" int lre_check_stack_overflow(void *, size_t) { return 0; }
extern "C" int lre_check_timeout(void *) { return 0; }

extern "C" JSValue JS_NewBigInt64(JSContext *, int64_t v) { JSValue r; qjs_new_bigint((uint32_t)v, (uint32_t)((uint64_t)v >> 32), 0, &r); return r; }
extern "C" JSValue JS_NewBigUint64(JSContext *, uint64_t v) { JSValue r; qjs_new_bigint((uint32_t)v, (uint32_t)(v >> 32), 1, &r); return r; }
extern "C" int JS_ToBigInt64(JSContext *, int64_t *pres, JSValueConst v) {
    uint32_t w[2];
    if (qjs_to_bigint(&v, w)) return -1;
    *pres = (int64_t)(((uint64_t)w[1] << 32) | w[0]);
    return 0;
}

extern "C" JSValue JS_Eval(JSContext *, const char *input, size_t len, const char *, int flags) {
    JSValue v; qjs_eval(input, len, flags, &v); return v;
}
extern "C" JSValue JS_EvalThis(JSContext *c, JSValueConst, const char *input, size_t len, const char *file, int flags) {
    return JS_Eval(c, input, len, file, flags);              /* `this` is the global object */
}
extern "C" JSValue JS_EvalFunction(JSContext *c, JSValue f) { JSValue v; qjs_eval_function(&f, &v); JS_FreeValue(c, f); return v; }
extern "C" JSValue JS_ParseJSON(JSContext *, const char *buf, size_t len, const char *) { JSValue v; qjs_json_parse(buf, len, &v); return v; }
extern "C" JSValue JS_ParseJSON2(JSContext *c, const char *buf, size_t len, const char *file, int) { return JS_ParseJSON(c, buf, len, file); }
extern "C" JSValue JS_JSONStringify(JSContext *, JSValueConst o, JSValueConst r, JSValueConst sp) {
    JSValue v; qjs_json_stringify(&o, &r, &sp, &v); return v;
}

extern "C" int JS_GetOwnPropertyNames(JSContext *, JSPropertyEnum **ptab, uint32_t *plen, JSValueConst o, int flags) {
    int n = qjs_own_names(&o, flags, ptab);
    if (n < 0) return -1;
    *plen = (uint32_t)n;
    return 0;
}
extern "C" void JS_FreePropertyEnum(JSContext *, JSPropertyEnum *tab, uint32_t) { free(tab); }
extern "C" int JS_IsInstanceOf(JSContext *, JSValueConst v, JSValueConst c) { return qjs_instanceof(&v, &c); }

extern "C" JSValue JS_GetPropertyInternal(JSContext *, JSValueConst obj, JSAtom prop, JSValueConst, JS_BOOL) {
    JSValue v; qjs_get(&obj, prop, &v); return v;
}
extern "C" JSValue JS_GetPropertyStr(JSContext *c, JSValueConst obj, const char *name) {
    return JS_GetPropertyInternal(c, obj, qjs_atom(name, strlen(name)), obj, 0);
}
extern "C" JSValue JS_GetPropertyUint32(JSContext *c, JSValueConst obj, uint32_t idx) {
    return JS_GetPropertyInternal(c, obj, qjs_atom_u32(idx), obj, 0);
}
extern "C" int JS_SetPropertyInternal(JSContext *, JSValueConst obj, JSAtom prop, JSValue val, JSValueConst, int) {
    int r = qjs_set(&obj, prop, &val);
    JS_FreeValue(&g_ctx, val);
    return r;
}
extern "C" int JS_SetPropertyStr(JSContext *c, JSValueConst obj, const char *name, JSValue val) {
    return JS_SetPropertyInternal(c, obj, qjs_atom(name, strlen(name)), val, obj, 0);
}
extern "C" int JS_SetPropertyUint32(JSContext *c, JSValueConst obj, uint32_t idx, JSValue val) {
    return JS_SetPropertyInternal(c, obj, qjs_atom_u32(idx), val, obj, 0);
}
extern "C" int JS_SetPropertyInt64(JSContext *c, JSValueConst obj, int64_t idx, JSValue val) {
    return JS_SetPropertyInternal(c, obj, qjs_atom_u32((uint32_t)idx), val, obj, 0);
}
extern "C" int JS_HasProperty(JSContext *, JSValueConst obj, JSAtom prop) { return qjs_has(&obj, prop); }
extern "C" int JS_DeleteProperty(JSContext *, JSValueConst obj, JSAtom prop, int) { return qjs_delete(&obj, prop); }

static int define_value(JSValueConst obj, JSAtom a, JSValue val, int flags) {
    int r = qjs_define(&obj, a, &val, flags);
    JS_FreeValue(&g_ctx, val);
    return r;
}
extern "C" int JS_DefinePropertyValue(JSContext *, JSValueConst obj, JSAtom prop, JSValue val, int flags) {
    return define_value(obj, prop, val, flags);
}
extern "C" int JS_DefinePropertyValueStr(JSContext *, JSValueConst obj, const char *prop, JSValue val, int flags) {
    return define_value(obj, qjs_atom(prop, strlen(prop)), val, flags);
}
extern "C" int JS_DefinePropertyValueUint32(JSContext *, JSValueConst obj, uint32_t idx, JSValue val, int flags) {
    return define_value(obj, qjs_atom_u32(idx), val, flags);
}
extern "C" int JS_DefinePropertyGetSet(JSContext *, JSValueConst obj, JSAtom prop, JSValue getter, JSValue setter, int flags) {
    int r = qjs_define_getset(&obj, prop, &getter, &setter, flags);
    JS_FreeValue(&g_ctx, getter);
    JS_FreeValue(&g_ctx, setter);
    return r;
}

extern "C" JSValue JS_Call(JSContext *, JSValueConst fn, JSValueConst thisv, int argc, JSValueConst *argv) {
    JSValue v; qjs_call(&fn, &thisv, argc, argv, &v); return v;
}
extern "C" JSValue JS_CallConstructor(JSContext *, JSValueConst fn, int argc, JSValueConst *argv) {
    JSValue v; qjs_construct(&fn, argc, argv, &v); return v;
}
extern "C" JSValue JS_Invoke(JSContext *c, JSValueConst thisv, JSAtom atom, int argc, JSValueConst *argv) {
    JSValue fn = JS_GetPropertyInternal(c, thisv, atom, thisv, 0);
    if (JS_IsException(fn)) return fn;
    JSValue r = JS_Call(c, fn, thisv, argc, argv);
    JS_FreeValue(c, fn);
    return r;
}

/* ------------------------------------------------------------ conversions */

static int to_double(JSValueConst v, double *out) {
    switch (JS_VALUE_GET_NORM_TAG(v)) {
    case JS_TAG_INT:     *out = JS_VALUE_GET_INT(v); return 0;
    case JS_TAG_BOOL:    *out = JS_VALUE_GET_BOOL(v); return 0;
    case JS_TAG_FLOAT64: *out = JS_VALUE_GET_FLOAT64(v); return 0;
    case JS_TAG_NULL:    *out = 0; return 0;
    case JS_TAG_UNDEFINED: *out = NAN; return 0;
    default:             return qjs_tonum(&v, out);
    }
}

extern "C" int JS_ToFloat64(JSContext *, double *pres, JSValueConst v) { return to_double(v, pres); }

extern "C" int JS_ToInt32(JSContext *, int32_t *pres, JSValueConst v) {
    if (JS_VALUE_GET_TAG(v) == JS_TAG_INT) { *pres = JS_VALUE_GET_INT(v); return 0; }
    double d;
    if (to_double(v, &d)) return -1;
    if (!std::isfinite(d)) { *pres = 0; return 0; }
    d = std::fmod(std::trunc(d), 4294967296.0);          /* ECMAScript ToInt32 */
    if (d < 0) d += 4294967296.0;
    *pres = (int32_t)(uint32_t)d;
    return 0;
}

extern "C" int JS_ToInt64(JSContext *, int64_t *pres, JSValueConst v) {
    double d;
    if (to_double(v, &d)) return -1;
    *pres = std::isnan(d) ? 0 : d >= 9223372036854775807.0 ? INT64_MAX : d <= -9223372036854775808.0 ? INT64_MIN : (int64_t)d;
    return 0;
}
extern "C" int JS_ToInt64Ext(JSContext *c, int64_t *pres, JSValueConst v) { return JS_ToInt64(c, pres, v); }

extern "C" int JS_ToIndex(JSContext *ctx, uint64_t *pres, JSValueConst v) {
    double d;
    if (to_double(v, &d)) return -1;
    if (std::isnan(d)) d = 0;
    d = std::trunc(d);
    if (d < 0 || d > 9007199254740991.0) { JS_ThrowRangeError(ctx, "invalid array index"); return -1; }
    *pres = (uint64_t)d;
    return 0;
}

extern "C" int JS_ToBool(JSContext *, JSValueConst v) {
    switch (JS_VALUE_GET_NORM_TAG(v)) {
    case JS_TAG_INT:     return JS_VALUE_GET_INT(v) != 0;
    case JS_TAG_BOOL:    return JS_VALUE_GET_BOOL(v);
    case JS_TAG_NULL:
    case JS_TAG_UNDEFINED: return 0;
    case JS_TAG_FLOAT64: return JS_VALUE_GET_FLOAT64(v) != 0 && !std::isnan(JS_VALUE_GET_FLOAT64(v));
    default:             return qjs_tobool(&v);
    }
}

/* ------------------------------------------------- function lists, modules */

static JSAtom list_atom(const char *name) {
    size_t n = strlen(name);
    if (n > 9 && !strncmp(name, "[Symbol.", 8) && name[n - 1] == ']') return qjs_atom_symbol(name + 8, n - 9);
    return qjs_atom(name, n);
}

static int apply_list(JSValueConst obj, const JSCFunctionListEntry *tab, int len);

/* a data entry of a function list as a value; false for accessors (they need the property) */
static bool value_from_entry(const JSCFunctionListEntry *e, JSValue *out) {
    switch (e->def_type) {
    case JS_DEF_CFUNC:
        *out = make_fn((void *)e->u.func.cfunc.generic, e->name, e->u.func.length, e->u.func.cproto, e->magic);
        return true;
    case JS_DEF_PROP_INT32:     *out = JS_NewInt32(&g_ctx, e->u.i32); return true;
    case JS_DEF_PROP_INT64:     *out = JS_NewFloat64(&g_ctx, (double)e->u.i64); return true;
    case JS_DEF_PROP_DOUBLE:    *out = JS_NewFloat64(&g_ctx, e->u.f64); return true;
    case JS_DEF_PROP_UNDEFINED: *out = JS_UNDEFINED; return true;
    case JS_DEF_PROP_STRING:    *out = JS_NewString(&g_ctx, e->u.str); return true;
    case JS_DEF_PROP_BOOL:      *out = JS_NewBool(&g_ctx, e->u.i32 != 0); return true;
    case JS_DEF_OBJECT:
        *out = JS_NewObject(&g_ctx);
        return apply_list(*out, e->u.prop_list.tab, e->u.prop_list.len) == 0;
    default:                    return false;
    }
}

static int apply_list(JSValueConst obj, const JSCFunctionListEntry *tab, int len) {
    for (int i = 0; i < len; i++) {
        const JSCFunctionListEntry *e = &tab[i];
        JSAtom a = list_atom(e->name);
        if (e->def_type == JS_DEF_CGETSET || e->def_type == JS_DEF_CGETSET_MAGIC) {
            bool mg = e->def_type == JS_DEF_CGETSET_MAGIC;
            JSValue g = JS_UNDEFINED, s = JS_UNDEFINED;
            if (e->u.getset.get.generic)
                g = make_fn((void *)e->u.getset.get.generic, e->name, 0, mg ? JS_CFUNC_getter_magic : JS_CFUNC_getter, e->magic);
            if (e->u.getset.set.generic)
                s = make_fn((void *)e->u.getset.set.generic, e->name, 1, mg ? JS_CFUNC_setter_magic : JS_CFUNC_setter, e->magic);
            if (JS_DefinePropertyGetSet(&g_ctx, obj, a, g, s, e->prop_flags) < 0) return -1;
            continue;
        }
        JSValue v;
        if (e->def_type == JS_DEF_ALIAS) {
            v = JS_GetPropertyInternal(&g_ctx, obj, qjs_atom(e->u.alias.name, strlen(e->u.alias.name)), obj, 0);
            if (JS_IsException(v)) return -1;
        } else if (!value_from_entry(e, &v)) {
            JS_ThrowInternalError(&g_ctx, "function list entry type %d not implemented", e->def_type);
            return -1;
        }
        if (JS_DefinePropertyValue(&g_ctx, obj, a, v, e->prop_flags) < 0) {
            fprintf(stderr, "[qjs-wrap] function list entry '%s' (type %d, flags %d) failed\n", e->name, e->def_type, e->prop_flags);
            return -1;
        }
    }
    return 0;
}

extern "C" int JS_SetPropertyFunctionList(JSContext *, JSValueConst obj, const JSCFunctionListEntry *tab, int len) {
    return apply_list(obj, tab, len);
}

extern "C" int JS_SetConstructor(JSContext *, JSValueConst func, JSValueConst proto) {
    qjs_set_constructor(&func, &proto);
    return 0;
}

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
extern "C" int JS_AddModuleExportList(JSContext *c, JSModuleDef *m, const JSCFunctionListEntry *tab, int len) {
    for (int i = 0; i < len; i++) JS_AddModuleExport(c, m, tab[i].name);
    return 0;
}
extern "C" int JS_SetModuleExportList(JSContext *c, JSModuleDef *m, const JSCFunctionListEntry *tab, int len) {
    for (int i = 0; i < len; i++) {
        JSValue v;
        if (!value_from_entry(&tab[i], &v)) return -1;
        JS_SetModuleExport(c, m, tab[i].name, v);
    }
    return 0;
}

/* ---------------------------------------------------- ArrayBuffer, TypedArray */

extern "C" EMSCRIPTEN_KEEPALIVE void qjs_ext_free(ExtRec *e) {
    if (e->fn) e->fn(&g_rt, e->opaque, e->ptr);
    delete e;
}

extern "C" JSValue JS_NewArrayBufferCopy(JSContext *, const uint8_t *buf, size_t len) {
    JSValue v; qjs_new_arraybuffer_copy(buf, len, &v); return v;
}

/* C memory handed to JS: the JS side makes an ArrayBuffer that mirrors it (copied in when C returns, copied out when
   JS calls C again, only the bytes that changed); the free callback runs when the ArrayBuffer is collected */
extern "C" JSValue JS_NewArrayBuffer(JSContext *, uint8_t *buf, size_t len, JSFreeArrayBufferDataFunc *fn, void *opaque, JS_BOOL) {
    JSValue v;
    /* a free callback without opaque data means the block was handed over (js_typedarray_malloc): C keeps no pointer, so
       no mirror; with no callback or with opaque data (StkFrames.buffer) C still owns the memory and may change it */
    qjs_new_extbuf(buf, len, new ExtRec{fn, opaque, buf}, !fn || opaque, &v);
    return v;
}

extern "C" uint8_t *JS_GetArrayBuffer(JSContext *ctx, size_t *psize, JSValueConst obj) {
    intptr_t p = qjs_ab_data(&obj, psize);
    if (p == -1) {
        JS_ThrowTypeError(ctx, "not an ArrayBuffer");
        return nullptr;
    }
    return (uint8_t *)p;
}

extern "C" JSValue JS_GetTypedArrayBuffer(JSContext *ctx, JSValueConst obj, size_t *poff, size_t *plen, size_t *pbpe) {
    JSValue v;
    size_t off, len, bpe;
    if (qjs_view_info(&obj, &v, &off, &len, &bpe) < 0) return JS_ThrowTypeError(ctx, "not a TypedArray");
    if (poff) *poff = off;
    if (plen) *plen = len;
    if (pbpe) *pbpe = bpe;
    return v;
}

/* ---------------------------------------------------------------- loader */

#ifndef QJS_MODULE_LIST
#define QJS_MODULE_LIST
#endif
#define X(n) extern "C" JSModuleDef *js_init_module_##n(JSContext *, const char *);
QJS_MODULE_LIST
#undef X

/* qjs_load_module(name): run the init function of a linked module, the exports object goes to *out */
extern "C" EMSCRIPTEN_KEEPALIVE void qjs_load_module(const char *name, JSValue *out) {
    JSModuleDef *m = nullptr;
    qjs_init();
#define X(n) if (!m && !strcmp(name, #n)) m = js_init_module_##n(&g_ctx, #n);
    QJS_MODULE_LIST
#undef X
    if (!m || m->init(&g_ctx, m) < 0) {
        JS_ThrowInternalError(&g_ctx, "module '%s' is not linked or failed to initialize", name);
        *out = JS_EXCEPTION;
        return;
    }
    JSValue exports = JS_NewObject(&g_ctx);
    for (auto &e : m->exports) JS_SetPropertyStr(&g_ctx, exports, e.first.c_str(), e.second);
    delete m;
    *out = exports;
}
