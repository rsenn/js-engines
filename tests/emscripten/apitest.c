/* a tiny QuickJS module that calls the parts of the C API added for qjs-modules, to test them in isolation */
#include <quickjs.h>
#include <string.h>

#define countof(x) (sizeof(x) / sizeof((x)[0]))

/* bigint(v): JS_ToBigInt64 then JS_NewBigInt64/Uint64 */
static JSValue js_bigint(JSContext *ctx, JSValueConst this_val, int argc, JSValueConst argv[]) {
  int64_t i;
  if(JS_ToBigInt64(ctx, &i, argv[0])) return JS_EXCEPTION;
  JSValue a = JS_NewBigInt64(ctx, i), b = JS_NewBigUint64(ctx, (uint64_t)i), r = JS_NewArray(ctx);
  JS_SetPropertyUint32(ctx, r, 0, a);
  JS_SetPropertyUint32(ctx, r, 1, b);
  return r;
}

/* json(text): parse then stringify with indentation */
static JSValue js_json(JSContext *ctx, JSValueConst this_val, int argc, JSValueConst argv[]) {
  size_t len;
  const char *s = JS_ToCStringLen(ctx, &len, argv[0]);
  JSValue o = JS_ParseJSON(ctx, s, len, "<json>");
  JS_FreeCString(ctx, s);
  if(JS_IsException(o)) return o;
  JSValue r = JS_JSONStringify(ctx, o, JS_UNDEFINED, JS_NewInt32(ctx, 2));
  JS_FreeValue(ctx, o);
  return r;
}

/* eval(code, compile): JS_Eval global; compile != 0 goes through JS_EVAL_FLAG_COMPILE_ONLY and JS_EvalFunction */
static JSValue js_eval(JSContext *ctx, JSValueConst this_val, int argc, JSValueConst argv[]) {
  size_t len;
  const char *s = JS_ToCStringLen(ctx, &len, argv[0]);
  int compile = argc > 1 && JS_ToBool(ctx, argv[1]);
  JSValue v = JS_Eval(ctx, s, len, "<eval>", compile ? JS_EVAL_FLAG_COMPILE_ONLY : 0);
  JS_FreeCString(ctx, s);
  if(compile && !JS_IsException(v)) return JS_EvalFunction(ctx, v);
  return v;
}

/* promise(settle, value): a promise settled from C; returns [promise, state, result] */
static JSValue js_promise(JSContext *ctx, JSValueConst this_val, int argc, JSValueConst argv[]) {
  JSValue funcs[2], p = JS_NewPromiseCapability(ctx, funcs);
  int reject = JS_ToBool(ctx, argv[0]);
  JSValue r = JS_Call(ctx, funcs[reject ? 1 : 0], JS_UNDEFINED, 1, &argv[1]), res = JS_NewArray(ctx);
  JS_FreeValue(ctx, r);
  JS_FreeValue(ctx, funcs[0]);
  JS_FreeValue(ctx, funcs[1]);
  JS_SetPropertyUint32(ctx, res, 0, JS_DupValue(ctx, p));
  JS_SetPropertyUint32(ctx, res, 1, JS_NewInt32(ctx, JS_PromiseState(ctx, p)));
  JS_SetPropertyUint32(ctx, res, 2, JS_PromiseResult(ctx, p));
  JS_FreeValue(ctx, p);
  return res;
}

/* misc(obj): constructor and error tests, own property names, a Date */
static JSValue js_misc(JSContext *ctx, JSValueConst this_val, int argc, JSValueConst argv[]) {
  JSPropertyEnum *tab;
  uint32_t n, i;
  JSValue r = JS_NewArray(ctx), names = JS_NewArray(ctx);
  JS_SetPropertyUint32(ctx, r, 0, JS_NewBool(ctx, JS_IsConstructor(ctx, argv[1])));
  JS_SetPropertyUint32(ctx, r, 1, JS_NewBool(ctx, JS_IsError(ctx, argv[2])));
  if(JS_GetOwnPropertyNames(ctx, &tab, &n, argv[0], JS_GPN_STRING_MASK | JS_GPN_ENUM_ONLY)) return JS_EXCEPTION;
  for(i = 0; i < n; i++) {
    JS_SetPropertyUint32(ctx, names, i, JS_AtomToValue(ctx, tab[i].atom));
    JS_FreeAtom(ctx, tab[i].atom);
  }
  js_free(ctx, tab);
  JS_SetPropertyUint32(ctx, r, 2, names);
  JS_SetPropertyUint32(ctx, r, 3, JS_NewDate(ctx, 86400000.0));
  return r;
}

static const JSCFunctionListEntry funcs[] = {
    JS_CFUNC_DEF("bigint", 1, js_bigint),
    JS_CFUNC_DEF("json", 1, js_json),
    JS_CFUNC_DEF("eval", 2, js_eval),
    JS_CFUNC_DEF("promise", 2, js_promise),
    JS_CFUNC_DEF("misc", 3, js_misc),
};

static int init(JSContext *ctx, JSModuleDef *m) { return JS_SetModuleExportList(ctx, m, funcs, countof(funcs)); }

JSModuleDef *js_init_module(JSContext *ctx, const char *module_name) {
  JSModuleDef *m = JS_NewCModule(ctx, module_name, init);
  if(m) JS_AddModuleExportList(ctx, m, funcs, countof(funcs));
  return m;
}
