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

JSModuleDef *js_init_module(JSContext *ctx, const char *name);
JSValue JS_SM_ModuleExports(JSContext *ctx, JSModuleDef *m);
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
        free(tab);
        JS_FreeValue(ctx, o);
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
