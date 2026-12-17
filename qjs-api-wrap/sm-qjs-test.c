/* Host for the SpiderMonkey adapter: built against the real quickjs.h,
 * linked against libqjs-sm.so.  Runs the QuickJS example module point.c
 * with test_point.js, then probes the API one function family at a time.
 *
 *   sm-qjs-test test_point.js
 */
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include "quickjs.h"
#include "cutils.h"
#include "libregexp.h"

JSModuleDef *js_init_module(JSContext *ctx, const char *name);
JSValue JS_SM_ModuleExports(JSContext *ctx, JSModuleDef *m);
int js_module_set_import_meta(JSContext *ctx, JSValueConst func_val, JS_BOOL use_realpath, JS_BOOL is_main);
uint8_t *js_load_file(JSContext *ctx, size_t *pbuf_len, const char *filename);

static int failures, checks;
#define CHECK(c) do { checks++; if (!(c)) { failures++; fprintf(stderr, "FAIL %s:%d: %s\n", __FILE__, __LINE__, #c); } } while (0)

static void dump_exception(JSContext *ctx) {
    JSValue e = JS_GetException(ctx);
    const char *s = JS_ToCString(ctx, e);
    fprintf(stderr, "exception: %s\n", s ? s : "?");
    JS_FreeCString(ctx, s);
    JS_FreeValue(ctx, e);
}

static JSValue eval(JSContext *ctx, const char *src) {
    return JS_Eval(ctx, src, strlen(src), "<test>", 0);
}

static int eval_int(JSContext *ctx, const char *src) {
    JSValue v = eval(ctx, src);
    int32_t r = -999999;
    if (JS_IsException(v)) dump_exception(ctx);
    else JS_ToInt32(ctx, &r, v);
    JS_FreeValue(ctx, v);
    return r;
}

static int fin_count;
static JSClassID counter_id;
static void counter_finalizer(JSRuntime *rt, JSValue val) {
    int *p = JS_GetOpaque(val, counter_id);
    if (p) { fin_count++; free(p); }
}
static JSClassDef counter_def = { "Counter", counter_finalizer };

static JSValue data_fn(JSContext *ctx, JSValueConst this_val, int argc, JSValueConst *argv, int magic, JSValue *data) {
    int32_t a = 0, b = 0;
    JS_ToInt32(ctx, &a, data[0]);
    if (argc) JS_ToInt32(ctx, &b, argv[0]);
    return JS_NewInt32(ctx, a * 100 + b + magic);
}

static JSValue add_fn(JSContext *ctx, JSValueConst this_val, int argc, JSValueConst *argv) {
    double a, b;
    if (JS_ToFloat64(ctx, &a, argv[0]) || JS_ToFloat64(ctx, &b, argv[1])) return JS_EXCEPTION;
    return JS_NewFloat64(ctx, a + b);
}

static JSValue job_fn(JSContext *ctx, int argc, JSValueConst *argv) {
    JSValue g = JS_GetGlobalObject(ctx);
    JS_SetPropertyStr(ctx, g, "tracker", JS_DupValue(ctx, argv[0]));
    JS_FreeValue(ctx, g);
    return JS_UNDEFINED;
}


/* exotic classes: ExA answers one virtual property, ExB intercepts get and set */
static JSClassID exa_id, exb_id;
static int exa_get_own_property(JSContext *ctx, JSPropertyDescriptor *desc, JSValueConst obj, JSAtom prop) {
    const char *n = JS_AtomToCString(ctx, prop);
    int is = n && !strcmp(n, "magic");
    JS_FreeCString(ctx, n);
    if (!is) return 0;
    if (desc) {
        desc->flags = JS_PROP_ENUMERABLE | JS_PROP_CONFIGURABLE;
        desc->value = JS_NewInt32(ctx, 42);
        desc->getter = desc->setter = JS_UNDEFINED;
    }
    return 1;
}
static int exa_get_own_property_names(JSContext *ctx, JSPropertyEnum **ptab, uint32_t *plen, JSValueConst obj) {
    JSPropertyEnum *tab = js_malloc(ctx, sizeof *tab);
    tab[0].is_enumerable = 1;
    tab[0].atom = JS_NewAtom(ctx, "magic");
    *ptab = tab;
    *plen = 1;
    return 0;
}
static JSClassExoticMethods exa_exotic = { .get_own_property = exa_get_own_property, .get_own_property_names = exa_get_own_property_names };
static JSClassDef exa_def = { "ExA", NULL, NULL, NULL, &exa_exotic };

static JSValue exb_get_property(JSContext *ctx, JSValueConst obj, JSAtom prop, JSValueConst receiver) {
    size_t n;
    const char *s = JS_AtomToCStringLen(ctx, &n, prop);
    JSValue r = JS_NewInt32(ctx, (int)n);
    JS_FreeCString(ctx, s);
    return r;
}
static int exb_set_property(JSContext *ctx, JSValueConst obj, JSAtom prop, JSValueConst value, JSValueConst receiver, int flags) {
    JSValue g = JS_GetGlobalObject(ctx);
    JS_SetPropertyStr(ctx, g, "last_set", JS_AtomToValue(ctx, prop));
    JS_FreeValue(ctx, g);
    return 1;
}
static JSClassExoticMethods exb_exotic = { .get_property = exb_get_property, .set_property = exb_set_property };
static JSClassDef exb_def = { "ExB", NULL, NULL, NULL, &exb_exotic };


/* ES modules: a loader over a small table of sources, plus the point.c C module under the name "point" */
static const struct { const char *name, *src; } mod_table[] = {
    { "lib/b.js", "export const x = 21; export function twice(n) { return n * 2 }" },
    { "lib/a.js", "import { x, twice } from './b.js'; export const y = twice(x); export default 'dflt';" },
    { "lib/meta.js", "export const url = import.meta.url; export const main = import.meta.main;" },
    { "lib/usepoint.js", "import { Point } from 'point'; export const n = new Point(3, 4).norm();" },
    { "lib/bad.js", "import { nothing } from './b.js'; export const z = nothing;" },
    { "lib/plain.js", "export const p = 5;" },
    { "lib/tla.js", "await Promise.resolve(1); export const t = 6;" },
    { "lib/throws.js", "throw new Error('module body failed');" },
};
static int loads;
static JSModuleDef *test_loader(JSContext *ctx, const char *name, void *opaque) {
    loads++;
    if (!strcmp(name, "point")) return js_init_module(ctx, "point");
    for (size_t i = 0; i < sizeof mod_table / sizeof *mod_table; i++) {
        if (strcmp(name, mod_table[i].name)) continue;
        JSValue v = JS_Eval(ctx, mod_table[i].src, strlen(mod_table[i].src), name, JS_EVAL_TYPE_MODULE | JS_EVAL_FLAG_COMPILE_ONLY);
        if (JS_IsException(v)) return NULL;
        js_module_set_import_meta(ctx, v, 0, 0);
        JSModuleDef *m = JS_VALUE_GET_PTR(v);
        JS_FreeValue(ctx, v);
        return m;
    }
    JS_ThrowReferenceError(ctx, "could not load module '%s'", name);
    return NULL;
}

static JSValue throwing_fn(JSContext *ctx, JSValueConst this_val, int argc, JSValueConst *argv) {
    return JS_ThrowTypeError(ctx, "boom %d", 42);
}

int main(int argc, char **argv) {
    JSRuntime *rt = JS_NewRuntime();
    if (!rt) { fprintf(stderr, "JS_NewRuntime failed\n"); return 2; }
    JSContext *ctx = JS_NewContext(rt);
    if (!ctx) { fprintf(stderr, "JS_NewContext failed\n"); return 2; }

    /* eval and primitives */
    CHECK(eval_int(ctx, "1 + 2") == 3);
    CHECK(eval_int(ctx, "'héllo'.length") == 5);
    {
        JSValue v = eval(ctx, "'héllo wörld'");
        size_t n;
        const char *s = JS_ToCStringLen(ctx, &n, v);
        CHECK(s && n == strlen("héllo wörld") && !strcmp(s, "héllo wörld"));
        JS_FreeCString(ctx, s);
        JS_FreeValue(ctx, v);
    }
    {
        /* an embedded NUL stays in the string (JavaScriptCore built it from a C string and cut it there) */
        JSValue v = JS_NewStringLen(ctx, "a\0b\xc3\xa9", 5);
        size_t n = 0;
        const char *s = JS_ToCStringLen(ctx, &n, v);
        CHECK(s && n == 5 && !memcmp(s, "a\0b\xc3\xa9", 5));
        JS_FreeCString(ctx, s);
        JS_FreeValue(ctx, v);
        CHECK(eval_int(ctx, "'a\\0b'.length") == 3);
    }
    {
        JSValue v = eval(ctx, "({a: 1, b: [1, 2, 3]})");
        CHECK(JS_IsObject(v));
        JSValue b = JS_GetPropertyStr(ctx, v, "b");
        CHECK(JS_IsArray(ctx, b) == 1);
        JSValue e2 = JS_GetPropertyUint32(ctx, b, 2);
        CHECK(JS_VALUE_GET_TAG(e2) == JS_TAG_INT && JS_VALUE_GET_INT(e2) == 3);
        JS_FreeValue(ctx, e2);
        JS_FreeValue(ctx, b);
        JS_FreeValue(ctx, v);
    }

    /* exceptions */
    {
        JSValue v = eval(ctx, "throw new RangeError('bad')");
        CHECK(JS_IsException(v));
        CHECK(JS_HasException(ctx));
        JSValue e = JS_GetException(ctx);
        CHECK(!JS_HasException(ctx));
        JSValue m = JS_GetPropertyStr(ctx, e, "message");
        const char *s = JS_ToCString(ctx, m);
        CHECK(s && !strcmp(s, "bad"));
        JS_FreeCString(ctx, s);
        JS_FreeValue(ctx, m);
        JS_FreeValue(ctx, e);
        v = eval(ctx, "1 +");
        CHECK(JS_IsException(v));
        JS_FreeValue(ctx, JS_GetException(ctx));
    }

    /* C functions, function data, and errors thrown from C */
    {
        JSValue g = JS_GetGlobalObject(ctx);
        JS_SetPropertyStr(ctx, g, "add", JS_NewCFunction(ctx, add_fn, "add", 2));
        JS_SetPropertyStr(ctx, g, "boom", JS_NewCFunction(ctx, throwing_fn, "boom", 0));
        JSValue d = JS_NewInt32(ctx, 7);
        JS_SetPropertyStr(ctx, g, "withdata", JS_NewCFunctionData(ctx, data_fn, 1, 5, 1, &d));
        JS_FreeValue(ctx, d);
        JS_FreeValue(ctx, g);
        CHECK(eval_int(ctx, "add(40, 2)") == 42);
        CHECK(eval_int(ctx, "withdata(3)") == 708);
        CHECK(eval_int(ctx, "try { boom() } catch (e) { (e instanceof TypeError && e.message === 'boom 42') ? 1 : 0 }") == 1);
        CHECK(eval_int(ctx, "add.length") == 2);
        CHECK(eval_int(ctx, "add.name === 'add' ? 1 : 0") == 1);
    }

    /* call, construct, invoke */
    {
        JSValue f = eval(ctx, "(function (a, b) { return this.k + a * b })");
        JSValue t = JS_NewObject(ctx);
        JS_SetPropertyStr(ctx, t, "k", JS_NewInt32(ctx, 1));
        JSValue args[2] = { JS_NewInt32(ctx, 6), JS_NewInt32(ctx, 7) };
        JSValue r = JS_Call(ctx, f, t, 2, args);
        CHECK(JS_VALUE_GET_TAG(r) == JS_TAG_INT && JS_VALUE_GET_INT(r) == 43);
        JS_FreeValue(ctx, r);
        JS_FreeValue(ctx, f);
        JS_FreeValue(ctx, t);
        JSValue D = eval(ctx, "Date");
        JSValue a0 = JS_NewInt32(ctx, 0);
        JSValue d = JS_CallConstructor(ctx, D, 1, &a0);
        CHECK(JS_IsObject(d));
        JSAtom getTime = JS_NewAtom(ctx, "getTime");
        JSValue tm = JS_Invoke(ctx, d, getTime, 0, NULL);
        CHECK(JS_VALUE_GET_TAG(tm) == JS_TAG_INT && JS_VALUE_GET_INT(tm) == 0);
        JS_FreeValue(ctx, tm);
        JS_FreeValue(ctx, d);
        JS_FreeValue(ctx, D);
    }

    /* class with opaque data and finalizer */
    {
        JS_NewClassID(&counter_id);
        CHECK(JS_NewClass(rt, counter_id, &counter_def) == 0);
        JSValue proto = JS_NewObject(ctx);
        JS_SetClassProto(ctx, counter_id, proto);
        JSValue o = JS_NewObjectClass(ctx, counter_id);
        int *p = malloc(sizeof *p);
        *p = 5;
        JS_SetOpaque(o, p);
        CHECK(JS_GetOpaque(o, counter_id) == p);
        CHECK(JS_GetOpaque(o, counter_id + 1) == NULL);
        CHECK(JS_GetClassID(o) == counter_id);
        JS_FreeValue(ctx, o);
        for (int i = 0; i < 100; i++) {
            JSValue x = JS_NewObjectClass(ctx, counter_id);
            JS_SetOpaque(x, malloc(sizeof(int)));
            JS_FreeValue(ctx, x);
        }
        JS_RunGC(rt);
        CHECK(fin_count > 0);
    }

    /* atoms, properties, enumeration */
    {
        JSValue o = eval(ctx, "({x: 1, y: 2, [Symbol.iterator]: 3})");
        JSAtom ax = JS_NewAtom(ctx, "x"), az = JS_NewAtom(ctx, "z");
        CHECK(JS_HasProperty(ctx, o, ax) == 1);
        CHECK(JS_HasProperty(ctx, o, az) == 0);
        JS_DefinePropertyValue(ctx, o, az, JS_NewInt32(ctx, 9), JS_PROP_C_W_E);
        JSValue zv = JS_GetPropertyStr(ctx, o, "z");
        CHECK(JS_VALUE_GET_INT(zv) == 9);
        JS_FreeValue(ctx, zv);
        CHECK(JS_DeleteProperty(ctx, o, az, 0) == 1);
        JSPropertyEnum *tab;
        uint32_t len;
        CHECK(JS_GetOwnPropertyNames(ctx, &tab, &len, o, JS_GPN_STRING_MASK | JS_GPN_ENUM_ONLY) == 0);
        CHECK(len == 2);
        JS_FreePropertyEnum(ctx, tab, len);
        JS_FreeValue(ctx, o);
    }

    /* small quickjs.h functions */
    {
        JSValue n = JS_NewInt32(ctx, 123);
        JSValue str = JS_ToString(ctx, n);
        const char *c = JS_ToCString(ctx, str);
        CHECK(c && !strcmp(c, "123"));
        JS_FreeCString(ctx, c);
        JS_FreeValue(ctx, str);
        JS_FreeValue(ctx, n);

        JSValue err = eval(ctx, "new TypeError('x')");
        CHECK(JS_IsError(ctx, err));
        JSValue plain = eval(ctx, "({})");
        CHECK(!JS_IsError(ctx, plain));
        CHECK(JS_IsExtensible(ctx, plain) == 1);
        JS_PreventExtensions(ctx, plain);
        CHECK(JS_IsExtensible(ctx, plain) == 0);
        JS_FreeValue(ctx, plain);
        JS_FreeValue(ctx, err);

        JSValue o = JS_NewObject(ctx);
        JSAtom k = JS_NewAtom(ctx, "k");
        CHECK(JS_DefineProperty(ctx, o, k, JS_NewInt32(ctx, 5), JS_UNDEFINED, JS_UNDEFINED, JS_PROP_HAS_VALUE | JS_PROP_ENUMERABLE) >= 0);
        JSValue kv = JS_GetPropertyStr(ctx, o, "k");
        CHECK(JS_VALUE_GET_INT(kv) == 5);
        JS_FreeValue(ctx, kv);
        JS_FreeValue(ctx, o);

        JSValue len = JS_NewInt32(ctx, 4);
        JSValue ta = JS_NewTypedArray(ctx, 1, &len, JS_TYPED_ARRAY_FLOAT32);
        CHECK(JS_IsObject(ta));
        size_t off, blen, bpe;
        JSValue buf = JS_GetTypedArrayBuffer(ctx, ta, &off, &blen, &bpe);
        CHECK(!JS_IsException(buf) && blen == 16 && bpe == 4);
        JS_FreeValue(ctx, buf);
        JS_FreeValue(ctx, ta);
        JS_FreeValue(ctx, len);

        JSValue g = JS_GetGlobalObject(ctx);
        JS_SetPropertyStr(ctx, g, "tracker", JS_NewInt32(ctx, 0));
        JS_FreeValue(ctx, g);
        JSValue arg = JS_NewInt32(ctx, 77);
        CHECK(JS_EnqueueJob(ctx, job_fn, 1, &arg) == 0);
        JS_FreeValue(ctx, arg);
        JSContext *c2;
        JS_ExecutePendingJob(rt, &c2);
        CHECK(eval_int(ctx, "tracker") == 77);
    }

    /* QuickJS helper sources linked into the library: dbuf, utf-8, regexp */
    {
        DynBuf db;
        dbuf_init(&db);
        dbuf_putstr(&db, "ab");
        dbuf_printf(&db, "%d", 12);
        CHECK(db.size == 4 && !memcmp(db.buf, "ab12", 4));
        dbuf_free(&db);
        uint8_t u[8];
        CHECK(unicode_to_utf8(u, 0x20ac) == 3 && u[0] == 0xe2);
        const uint8_t *p = u;
        CHECK(unicode_from_utf8(u, 3, &p) == 0x20ac && p == u + 3);
        char err[64];
        int clen = 0;
        uint8_t *bc = lre_compile(&clen, err, sizeof err, "a(b+)c", 6, 0, NULL);
        CHECK(bc != NULL && lre_get_capture_count(bc) == 2);
        uint8_t *caps[4];
        CHECK(lre_exec(caps, bc, (const uint8_t *)"xabbc", 0, 5, 0, NULL) == 1);
        free(bc);
    }

    /* exotic classes */
    {
        JS_NewClassID(&exa_id);
        JS_NewClassID(&exb_id);
        CHECK(JS_NewClass(rt, exa_id, &exa_def) == 0);
        CHECK(JS_NewClass(rt, exb_id, &exb_def) == 0);
        JS_SetClassProto(ctx, exa_id, JS_NewObject(ctx));
        JS_SetClassProto(ctx, exb_id, JS_NewObject(ctx));
        JSValue g = JS_GetGlobalObject(ctx);
        JSValue a = JS_NewObjectClass(ctx, exa_id), b = JS_NewObjectClass(ctx, exb_id);
        int marker;
        JS_SetOpaque(a, &marker);
        CHECK(JS_GetOpaque(a, exa_id) == &marker);
        CHECK(JS_GetClassID(a) == exa_id);
        JS_SetPropertyStr(ctx, g, "ea", a);
        JS_SetPropertyStr(ctx, g, "eb", b);
        JS_FreeValue(ctx, g);
        CHECK(eval_int(ctx, "ea.magic") == 42);
        CHECK(eval_int(ctx, "ea.nothing === undefined ? 1 : 0") == 1);
        CHECK(eval_int(ctx, "('magic' in ea) ? 1 : 0") == 1);
        CHECK(eval_int(ctx, "('nothing' in ea) ? 1 : 0") == 0);
        CHECK(eval_int(ctx, "Object.keys(ea).join()==='magic' ? 1 : 0") == 1);
        CHECK(eval_int(ctx, "ea.plain = 7; ea.plain") == 7);
        CHECK(eval_int(ctx, "eb.hello") == 5);
        CHECK(eval_int(ctx, "eb.xy") == 2);
        CHECK(eval_int(ctx, "eb.fresh = 1; last_set === 'fresh' ? 1 : 0") == 1);
    }

    /* ES modules */
    {
        JS_SetModuleLoaderFunc(rt, NULL, test_loader, NULL);
        /* a module from source, compiled first and evaluated later */
        const char *src = "export const answer = 42; export default function f() { return 7 }";
        JSValue mv = JS_Eval(ctx, src, strlen(src), "inline.js", JS_EVAL_TYPE_MODULE | JS_EVAL_FLAG_COMPILE_ONLY);
        CHECK(!JS_IsException(mv));
        JSModuleDef *m = JS_VALUE_GET_PTR(mv);
        CHECK(JS_GetModuleStatus(ctx, m) == JS_MODULE_STATUS_UNLINKED);
        JSValue p = JS_EvalFunction(ctx, mv);
        CHECK(!JS_IsException(p));
        JSContext *c2;
        JS_ExecutePendingJob(rt, &c2);
        CHECK(JS_PromiseState(ctx, p) == JS_PROMISE_FULFILLED);
        JS_FreeValue(ctx, p);
        JSValue ns = JS_GetModuleNamespace(ctx, m);
        CHECK(JS_IsObject(ns));
        JSValue ans = JS_GetPropertyStr(ctx, ns, "answer");
        CHECK(JS_VALUE_GET_INT(ans) == 42);
        JS_FreeValue(ctx, ans);
        JSValue dflt = JS_GetPropertyStr(ctx, ns, "default");
        CHECK(JS_IsFunction(ctx, dflt));
        JS_FreeValue(ctx, dflt);
        JS_FreeValue(ctx, ns);
        const char *nm = JS_AtomToCString(ctx, JS_GetModuleName(ctx, m));
        CHECK(nm && !strcmp(nm, "inline.js"));
        JS_FreeCString(ctx, nm);

        /* imports through the loader: relative names, default exports, a chain of two */
        JSValue pa = JS_LoadModule(ctx, "", "lib/a.js");
        CHECK(!JS_IsException(pa));
        if (JS_IsException(pa)) dump_exception(ctx);
        JS_ExecutePendingJob(rt, &c2);
        CHECK(JS_PromiseState(ctx, pa) == JS_PROMISE_FULFILLED);
        JS_FreeValue(ctx, pa);
        /* a module without top-level await settles its answer at once (callers inside a job cannot run one); one
           with it answers after a job */
        JSValue pp = JS_LoadModule(ctx, "", "lib/plain.js");
        CHECK(JS_PromiseState(ctx, pp) == JS_PROMISE_FULFILLED);
        JS_FreeValue(ctx, pp);
        JSValue pt2 = JS_LoadModule(ctx, "", "lib/tla.js");
        JS_ExecutePendingJob(rt, &c2);
        CHECK(JS_PromiseState(ctx, pt2) == JS_PROMISE_FULFILLED);
        JS_FreeValue(ctx, pt2);
        JSValue pe = eval(ctx, "'ok'");
        JS_FreeValue(ctx, pe);
        {
            const char *use = "import { y } from 'lib/a.js'; import dflt from 'lib/a.js'; globalThis.chain = y + dflt.length;";
            JSValue u = JS_Eval(ctx, use, strlen(use), "use.js", JS_EVAL_TYPE_MODULE);
            CHECK(!JS_IsException(u));
            JS_ExecutePendingJob(rt, &c2);
            JS_FreeValue(ctx, u);
            CHECK(eval_int(ctx, "chain") == 42 + 4);
        }
        int before = loads;
        {
            const char *again = "import { x } from 'lib/b.js'; globalThis.again = x;";
            JSValue u = JS_Eval(ctx, again, strlen(again), "again.js", JS_EVAL_TYPE_MODULE);
            JS_ExecutePendingJob(rt, &c2);
            JS_FreeValue(ctx, u);
            CHECK(eval_int(ctx, "again") == 21 && loads == before);   /* a loaded module is not loaded twice */
        }

        /* import.meta */
        {
            const char *mm = "import { url, main } from 'lib/meta.js'; globalThis.murl = url; globalThis.mmain = main;";
            JSValue u = JS_Eval(ctx, mm, strlen(mm), "mm.js", JS_EVAL_TYPE_MODULE);
            JS_ExecutePendingJob(rt, &c2);
            JS_FreeValue(ctx, u);
            CHECK(eval_int(ctx, "murl.startsWith('file://') && murl.endsWith('lib/meta.js') ? 1 : 0") == 1);
            CHECK(eval_int(ctx, "mmain === false ? 1 : 0") == 1);
        }

        /* a C module imported by name from a source module */
        {
            JSValue pp = JS_LoadModule(ctx, "", "lib/usepoint.js");
            CHECK(!JS_IsException(pp));
            if (JS_IsException(pp)) dump_exception(ctx);
            JS_FreeValue(ctx, pp);
            const char *up = "import { n } from 'lib/usepoint.js'; globalThis.pn = n;";
            JSValue u = JS_Eval(ctx, up, strlen(up), "up.js", JS_EVAL_TYPE_MODULE);
            JS_ExecutePendingJob(rt, &c2);
            JS_FreeValue(ctx, u);
            CHECK(eval_int(ctx, "pn") == 5);
        }

        /* dynamic import */
        {
            JS_FreeValue(ctx, eval(ctx, "globalThis.dyn = 0; import('lib/b.js').then(m => { dyn = m.twice(m.x) })"));
            JS_ExecutePendingJob(rt, &c2);
            CHECK(eval_int(ctx, "dyn") == 42);
        }

        /* failures: a missing module and a missing export are thrown, a throwing body rejects */
        {
            JSValue pm = JS_LoadModule(ctx, "", "lib/missing.js");
            CHECK(!JS_IsException(pm));
            JSValue pb = JS_LoadModule(ctx, "", "lib/bad.js");
            CHECK(!JS_IsException(pb));
            JS_ExecutePendingJob(rt, &c2);
            CHECK(JS_PromiseState(ctx, pm) == JS_PROMISE_REJECTED);
            CHECK(JS_PromiseState(ctx, pb) == JS_PROMISE_REJECTED);
            JS_FreeValue(ctx, pm);
            JS_FreeValue(ctx, pb);
            JSValue pt = JS_LoadModule(ctx, "", "lib/throws.js");
            CHECK(!JS_IsException(pt));
            JS_ExecutePendingJob(rt, &c2);
            CHECK(JS_PromiseState(ctx, pt) == JS_PROMISE_REJECTED);
            JS_FreeValue(ctx, pt);
        }
    }

    /* BigInt, JSON */
    {
        JSValue b = JS_NewBigInt64(ctx, -1234567890123LL);
        int64_t r = 0;
        CHECK(JS_ToBigInt64(ctx, &r, b) == 0 && r == -1234567890123LL);
        JS_FreeValue(ctx, b);
        JSValue j = JS_ParseJSON(ctx, "{\"a\":[1,2,{\"b\":null}]}", 22, "<json>");
        CHECK(JS_IsObject(j));
        JSValue s = JS_JSONStringify(ctx, j, JS_UNDEFINED, JS_UNDEFINED);
        const char *c = JS_ToCString(ctx, s);
        CHECK(c && !strcmp(c, "{\"a\":[1,2,{\"b\":null}]}"));
        JS_FreeCString(ctx, c);
        JS_FreeValue(ctx, s);
        JS_FreeValue(ctx, j);
    }

    /* ArrayBuffer */
    {
        uint8_t src[4] = { 1, 2, 3, 4 };
        JSValue ab = JS_NewArrayBufferCopy(ctx, src, 4);
        size_t n = 0;
        uint8_t *p = JS_GetArrayBuffer(ctx, &n, ab);
        CHECK(p && n == 4 && p[3] == 4);
        JSValue g = JS_GetGlobalObject(ctx);
        JS_SetPropertyStr(ctx, g, "ab", ab);
        JS_FreeValue(ctx, g);
        CHECK(eval_int(ctx, "new Uint8Array(ab)[2]") == 3);
        JSValue ta = eval(ctx, "new Uint16Array(ab, 2, 1)");
        size_t off, len, bpe;
        JSValue buf = JS_GetTypedArrayBuffer(ctx, ta, &off, &len, &bpe);
        CHECK(!JS_IsException(buf) && off == 2 && len == 2 && bpe == 2);
        JS_FreeValue(ctx, buf);
        JS_FreeValue(ctx, ta);
    }

    /* promises */
    {
        JSValue fns[2];
        JSValue p = JS_NewPromiseCapability(ctx, fns);
        CHECK(JS_PromiseState(ctx, p) == JS_PROMISE_PENDING);
        JSValue g = JS_GetGlobalObject(ctx);
        JS_SetPropertyStr(ctx, g, "p", JS_DupValue(ctx, p));
        JS_FreeValue(ctx, g);
        JS_FreeValue(ctx, eval(ctx, "var got = 0; p.then(v => { got = v })"));
        JSValue v = JS_NewInt32(ctx, 11);
        JS_FreeValue(ctx, JS_Call(ctx, fns[0], JS_UNDEFINED, 1, &v));
        CHECK(JS_PromiseState(ctx, p) == JS_PROMISE_FULFILLED);
        JSContext *c2;
        JS_ExecutePendingJob(rt, &c2);
        CHECK(eval_int(ctx, "got") == 11);
        JSValue r = JS_PromiseResult(ctx, p);
        CHECK(JS_VALUE_GET_INT(r) == 11);
        JS_FreeValue(ctx, r);
        JS_FreeValue(ctx, p);
        JS_FreeValue(ctx, fns[0]);
        JS_FreeValue(ctx, fns[1]);
    }

    /* debugging aid: sm-qjs-test FILE EXPR prints EXPR after the exotic objects exist */
    if (argc > 2) {
        JSValue v = eval(ctx, argv[2]);
        const char *s = JS_ToCString(ctx, v);
        printf("%s => %s\n", argv[2], s ? s : "(exception)");
        if (!s) dump_exception(ctx);
        JS_FreeCString(ctx, s);
        JS_FreeValue(ctx, v);
    }

    /* the example module point.c: a class with a constructor, getters and subclassing from JS */
    if (argc > 1) {
        JSModuleDef *m = js_init_module(ctx, "point");
        JSValue exports = JS_SM_ModuleExports(ctx, m);
        if (JS_IsException(exports)) { dump_exception(ctx); failures++; }
        JSValue g = JS_GetGlobalObject(ctx);
        JSValue Point = JS_GetPropertyStr(ctx, exports, "Point");
        CHECK(JS_IsFunction(ctx, Point));
        JS_SetPropertyStr(ctx, g, "Point", Point);
        JS_FreeValue(ctx, g);
        JS_FreeValue(ctx, exports);
        size_t len;
        uint8_t *src = js_load_file(ctx, &len, argv[1]);
        CHECK(src != NULL);
        if (src) {
            JSValue r = JS_Eval(ctx, (char *)src, len, argv[1], 0);
            if (JS_IsException(r)) { dump_exception(ctx); failures++; }
            else printf("test_point.js ok\n");
            JS_FreeValue(ctx, r);
            js_free(ctx, src);
        }
    }

    JS_FreeContext(ctx);
    JS_FreeRuntime(rt);
    printf("%s: %d checks, %d failures\n", failures ? "FAIL" : "PASS", checks, failures);
    return failures != 0;
}
