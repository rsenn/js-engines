/* qjs-sm: a small QuickJS style interpreter for the SpiderMonkey adapter
 *
 *   qjs-sm [-m|--module] [-i] [--no-globals] [-e EXPR] [FILE [ARGS...]]
 *
 * without FILE and -e, or with -i, it opens the engine shell's own prompt
 * (qjs-repl.h)
 * It is quickjs-libc on top of libqjs-sm: the modules std and os, the module
 * loader (JS files and .so native modules found through QUICKJS_MODULE_PATH or
 * next to the importer), timers and the promise job loop.  The QuickJS
 * sources are used unmodified, only this file is new.  Before the script it
 * loads qjs-modules' `globals`, `console`, `node` and `bun` when they are on the module path
 * (as qjsm does: fetch, Bun, node: specifiers, file:// imports); --no-globals skips that.  registerHooks(),
 * requireModule(), locateModule() and builtins are defined here for them.
 */
#ifndef _GNU_SOURCE
#define _GNU_SOURCE /* RTLD_DEFAULT in qjs-repl.h */
#endif
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

#include "quickjs-libc.h"

/* bare module names ("opencv") are looked up on QUICKJS_MODULE_PATH, as qjs does */
char *js_module_normalize_path(JSContext *ctx, const char *base_name, const char *name, void *opaque);
JSModuleDef *js_module_loader_path(JSContext *ctx, const char *module_name, void *opaque, JSValueConst attributes);
char *js_find_module(JSContext *ctx, const char *module_name);

/* quickjs:<name> names qjs-modules' or the engine's own module <name> where the bare name is ambiguous (os, util, repl,
   process, ... are Node builtins on Bun and Node); qjsm's normalizer (qjs-modules src/qjsm.c) maps the same prefix */
static char *normalize_quickjs(JSContext *ctx, const char *base, const char *name, void *opaque) {
    if (!strncmp(name, "quickjs:", 8)) name += 8;
    return js_module_normalize_path(ctx, base, name, opaque);
}

/* ---- module customization hooks: registerHooks() as in qjsm and Node's module.registerHooks()
   Without a registered hook the loader is the plain one above.  With hooks every import goes through the JS
   below: resolve hooks give the module's key (a path or a bare name), load hooks may hand back the source.
   The globals the node and bun modules of qjs-modules expect (builtins, locateModule, requireModule) are here too. */
static JSValue hooks_obj = JS_UNDEFINED;

static int hooks_active(JSContext *ctx) {
    int32_t n = 0;
    if (!JS_IsObject(hooks_obj)) return 0;
    JSValue v = JS_GetPropertyStr(ctx, hooks_obj, "n");
    JS_ToInt32(ctx, &n, v);
    JS_FreeValue(ctx, v);
    return n > 0;
}

static char *hook_normalize(JSContext *ctx, const char *base, const char *name, void *opaque) {
    if (!hooks_active(ctx)) return normalize_quickjs(ctx, base, name, opaque);
    JSValue fn = JS_GetPropertyStr(ctx, hooks_obj, "resolve");
    JSValue args[2] = { JS_NewString(ctx, name), JS_NewString(ctx, base ? base : "") };
    JSValue r = JS_Call(ctx, fn, hooks_obj, 2, args);
    JS_FreeValue(ctx, fn);
    JS_FreeValue(ctx, args[0]);
    JS_FreeValue(ctx, args[1]);
    if (JS_IsException(r)) return NULL;
    const char *s = JS_ToCString(ctx, r);
    char *ret = s ? js_strdup(ctx, s) : NULL;
    if (s) JS_FreeCString(ctx, s);
    JS_FreeValue(ctx, r);
    return ret;
}

static JSModuleDef *hook_loader(JSContext *ctx, const char *name, void *opaque, JSValueConst attrs) {
    if (!hooks_active(ctx)) return js_module_loader_path(ctx, name, opaque, attrs);
    JSValue fn = JS_GetPropertyStr(ctx, hooks_obj, "load");
    JSValue arg = JS_NewString(ctx, name);
    JSValue r = JS_Call(ctx, fn, hooks_obj, 1, &arg);
    JS_FreeValue(ctx, fn);
    JS_FreeValue(ctx, arg);
    if (JS_IsException(r)) return NULL;
    JSValue src = JS_GetPropertyStr(ctx, r, "source"), fmt = JS_GetPropertyStr(ctx, r, "format");
    JS_FreeValue(ctx, r);
    if (!JS_IsString(src)) {
        JS_FreeValue(ctx, src);
        JS_FreeValue(ctx, fmt);
        return js_module_loader_path(ctx, name, opaque, attrs);
    }
    const char *f = JS_IsString(fmt) ? JS_ToCString(ctx, fmt) : NULL;
    int json = f && !strcmp(f, "json");
    if (f) JS_FreeCString(ctx, f);
    JS_FreeValue(ctx, fmt);
    size_t len;
    const char *s = JS_ToCStringLen(ctx, &len, src);
    JS_FreeValue(ctx, src);
    if (!s) return NULL;
    static const char pre[] = "export default ";
    size_t n = len + (json ? sizeof(pre) : 0) + 1;
    char *buf = js_malloc(ctx, n);
    if (!buf) { JS_FreeCString(ctx, s); return NULL; }
    if (json) { memcpy(buf, pre, sizeof(pre) - 1); memcpy(buf + sizeof(pre) - 1, s, len); buf[sizeof(pre) - 1 + len] = ';'; len += sizeof(pre); }
    else memcpy(buf, s, len);
    JS_FreeCString(ctx, s);
    JSValue func = JS_Eval(ctx, buf, len, name, JS_EVAL_TYPE_MODULE | JS_EVAL_FLAG_COMPILE_ONLY);
    js_free(ctx, buf);
    if (JS_IsException(func)) return NULL;
    js_module_set_import_meta(ctx, func, 1, 0);
    JSModuleDef *m = JS_VALUE_GET_PTR(func);
    JS_FreeValue(ctx, func);
    return m;
}

static JSValue js_hook_normalize(JSContext *ctx, JSValueConst this_val, int argc, JSValueConst argv[]) {
    const char *name = JS_ToCString(ctx, argv[0]), *base = JS_ToCString(ctx, argv[1]);
    JSValue ret = JS_EXCEPTION;
    if (name && base) {
        char *r = normalize_quickjs(ctx, base, name, NULL);
        if (r) { ret = JS_NewString(ctx, r); js_free(ctx, r); }
    }
    if (name) JS_FreeCString(ctx, name);
    if (base) JS_FreeCString(ctx, base);
    return ret;
}

static JSValue js_hook_read_file(JSContext *ctx, JSValueConst this_val, int argc, JSValueConst argv[]) {
    const char *path = JS_ToCString(ctx, argv[0]);
    if (!path) return JS_EXCEPTION;
    size_t len;
    uint8_t *buf = js_load_file(ctx, &len, path);
    JS_FreeCString(ctx, path);
    if (!buf) return JS_NULL;
    JSValue ret = JS_NewStringLen(ctx, (const char *)buf, len);
    js_free(ctx, buf);
    return ret;
}

/* locateModule(name): the file the module path has for name, else undefined */
static JSValue js_locate_module(JSContext *ctx, JSValueConst this_val, int argc, JSValueConst argv[]) {
    const char *name = JS_ToCString(ctx, argv[0]);
    if (!name) return JS_EXCEPTION;
    char *f = js_find_module(ctx, name);
    JS_FreeCString(ctx, name);
    if (!f) return JS_UNDEFINED;
    JSValue ret = JS_NewString(ctx, f);
    js_free(ctx, f);
    return ret;
}

/* requireModule(name): imports the module and runs jobs until it is loaded, returns its namespace */
static JSValue js_require_module(JSContext *ctx, JSValueConst this_val, int argc, JSValueConst argv[]) {
    const char *name = JS_ToCString(ctx, argv[0]);
    if (!name) return JS_EXCEPTION;
    JSRuntime *rt = JS_GetRuntime(ctx);
    JSContext *job_ctx;
    JSValue p = JS_LoadModule(ctx, ".", name);
    if (JS_IsException(p)) { JS_FreeCString(ctx, name); return p; }
    while (JS_PromiseState(ctx, p) == JS_PROMISE_PENDING && JS_ExecutePendingJob(rt, &job_ctx) > 0) {}
    int st = JS_PromiseState(ctx, p);
    JSValue ret = st == JS_PROMISE_FULFILLED ? JS_PromiseResult(ctx, p)
                : st == JS_PROMISE_REJECTED ? JS_Throw(ctx, JS_PromiseResult(ctx, p))
                : JS_ThrowReferenceError(ctx, "module '%s' did not finish loading", name);
    JS_FreeCString(ctx, name);
    JS_FreeValue(ctx, p);
    return ret;
}

static void install_hooks(JSContext *ctx) {
    static const char src[] =
    "(function(g, normalize, readFile) {\n"
    "  const stack = [];\n"
    "  const hex = c => '%' + (c.charCodeAt(0) + 256).toString(16).slice(1).toUpperCase();\n"
    "  const bad = c => c.charCodeAt(0) <= 32 || c.charCodeAt(0) == 127 || '%#?'.includes(c);\n"
    "  const toURL = k => (k.startsWith('/') ? 'file://' + Array.from(k, c => (bad(c) ? hex(c) : c)).join('') : k);\n"
    "  const toKey = u => {\n"
    "    if(!u.startsWith('file://')) return u;\n"
    "    try { return decodeURIComponent(u.slice(7)); } catch(e) { return u.slice(7); }\n"
    "  };\n"
    "  const fail = (code, msg) => Object.assign(new Error(msg), { code });\n"
    "  const resolveFrom = i => (spec, ctx) => {\n"
    "    if(i < 0) {\n"
    "      const s = toKey(spec);\n"
    "      if(/^(data|https?):/.test(s)) return { url: s, shortCircuit: true };\n"
    "      return { url: toURL(normalize(s, ctx?.parentURL ? toKey(ctx.parentURL) : '')), shortCircuit: true };\n"
    "    }\n"
    "    const h = stack[i].resolve;\n"
    "    return h ? h(spec, ctx ?? {}, resolveFrom(i - 1)) : resolveFrom(i - 1)(spec, ctx);\n"
    "  };\n"
    "  const loadFrom = i => (url, ctx) => {\n"
    "    if(i < 0) {\n"
    "      const k = toKey(url);\n"
    "      if(k.endsWith('.so')) return { format: 'addon', source: null, shortCircuit: true };\n"
    "      if(!k.startsWith('/')) return { format: 'builtin', source: null, shortCircuit: true };\n"
    "      const source = readFile(k);\n"
    "      if(source === null) throw new ReferenceError(`could not load module '${k}'`);\n"
    "      return { format: k.endsWith('.json') ? 'json' : 'module', source, shortCircuit: true };\n"
    "    }\n"
    "    const h = stack[i].load;\n"
    "    return h ? h(url, ctx ?? {}, loadFrom(i - 1)) : loadFrom(i - 1)(url, ctx);\n"
    "  };\n"
    "  const hooks = {\n"
    "    n: 0,\n"
    "    resolve(spec, base) {\n"
    "      const r = resolveFrom(stack.length - 1)(spec, { parentURL: base ? toURL(base) : undefined, conditions: ['node', 'import'], importAttributes: {} });\n"
    "      if(typeof r?.url != 'string') throw fail('ERR_INVALID_RETURN_VALUE', 'a resolve hook must return { url }');\n"
    "      return toKey(r.url);\n"
    "    },\n"
    "    load(key) {\n"
    "      const r = loadFrom(stack.length - 1)(toURL(key), { format: undefined, conditions: ['node', 'import'], importAttributes: {} });\n"
    "      let source = r?.source;\n"
    "      if(source != null && typeof source != 'string') source = new TextDecoder().decode(source);\n"
    "      return { format: r?.format, source };\n"
    "    },\n"
    "  };\n"
    "  g.__hooks = hooks;\n"
    "  g.registerHooks = function registerHooks(h) {\n"
    "    if(typeof h?.resolve != 'function' && typeof h?.load != 'function') throw new TypeError('registerHooks needs a resolve or a load hook');\n"
    "    stack.push(h);\n"
    "    hooks.n = stack.length;\n"
    "    const deregister = () => {\n"
    "      const i = stack.indexOf(h);\n"
    "      if(i >= 0) stack.splice(i, 1);\n"
    "      hooks.n = stack.length;\n"
    "    };\n"
    "    return { deregister, [Symbol.dispose]: deregister };\n"
    "  };\n"
    "})(globalThis, __normalize, __readFile);\n";
    JSValue g = JS_GetGlobalObject(ctx);
    JS_SetPropertyStr(ctx, g, "__normalize", JS_NewCFunction(ctx, js_hook_normalize, "__normalize", 2));
    JS_SetPropertyStr(ctx, g, "__readFile", JS_NewCFunction(ctx, js_hook_read_file, "__readFile", 1));
    JS_SetPropertyStr(ctx, g, "locateModule", JS_NewCFunction(ctx, js_locate_module, "locateModule", 1));
    JS_SetPropertyStr(ctx, g, "requireModule", JS_NewCFunction(ctx, js_require_module, "requireModule", 1));
    JS_SetPropertyStr(ctx, g, "builtins", JS_NewArray(ctx));
    JSValue v = JS_Eval(ctx, src, sizeof(src) - 1, "<hooks>", JS_EVAL_TYPE_GLOBAL);
    if (JS_IsException(v)) js_std_dump_error(ctx);
    JS_FreeValue(ctx, v);
    hooks_obj = JS_GetPropertyStr(ctx, g, "__hooks");
    JS_FreeValue(ctx, g);
}

static int eval_buf(JSContext *ctx, const void *buf, size_t len, const char *name, int flags) {
    int module = flags & JS_EVAL_TYPE_MODULE;
    JSValue v = JS_Eval(ctx, buf, len, name, module ? flags | JS_EVAL_FLAG_COMPILE_ONLY : flags);
    if (module && !JS_IsException(v)) {
        /* import.meta.url and .main of the main module, as qjs does */
        js_module_set_import_meta(ctx, v, 1, 1);
        v = JS_EvalFunction(ctx, v);
        if (!JS_IsException(v))
            v = js_std_await(ctx, v);
    }
    int ret = 0;
    if (JS_IsException(v)) {
        js_std_dump_error(ctx);
        ret = -1;
    }
    JS_FreeValue(ctx, v);
    return ret;
}

static int has_import(const char *s, size_t n) {
    /* a file that starts a line with import/export is a module */
    for (size_t i = 0; i + 7 < n; i++)
        if ((i == 0 || s[i - 1] == '\n') && (!strncmp(s + i, "import ", 7) || !strncmp(s + i, "export ", 7) || !strncmp(s + i, "import{", 7) || !strncmp(s + i, "import*", 7)))
            return 1;
    return 0;
}

#ifdef QJS_SM_FAST_EXIT
#include <unistd.h>
/* SpiderMonkey's static destructors abort while the engine is live (a Mutex still in use):
   leave exit() through _exit() with the same status (glibc on_exit hands it over) */
static void fast_exit(int status, void *arg) { fflush(NULL); _exit(status); }
#endif

#ifdef QJS_SYNC_WASM
/* WebAssembly.compile and instantiate(bytes | module) finish their work on the engine's own task queue, which this host does
   not pump: on JavaScriptCore neither promise ever settles, on V8 only instantiate(module) does. The synchronous
   constructors work on all three, so the promise functions are made over them (the work blocks, the promises settle). */
static void sync_wasm(JSContext *ctx) {
    static const char src[] =
        "(function(W) {\n"
        "  if(!W || !W.Module || !W.Instance) return;\n"
        "  const def = (n, f) => Object.defineProperty(W, n, { value: f, writable: true, configurable: true });\n"
        "  def('compile', b => new Promise((res, rej) => { try { res(new W.Module(b)); } catch(e) { rej(e); } }));\n"
        "  def('instantiate', (src, imports) => new Promise((res, rej) => {\n"
        "    try {\n"
        "      if(src instanceof W.Module) res(new W.Instance(src, imports));\n"
        "      else { const module = new W.Module(src); res({ module, instance: new W.Instance(module, imports) }); }\n"
        "    } catch(e) { rej(e); }\n"
        "  }));\n"
        "})(globalThis.WebAssembly);\n";
    JSValue v = JS_Eval(ctx, src, sizeof(src) - 1, "<wasm>", JS_EVAL_TYPE_GLOBAL);
    if (JS_IsException(v)) JS_FreeValue(ctx, JS_GetException(ctx));
    JS_FreeValue(ctx, v);
}
#endif

/* what qjsm sets up before a script: the web globals (TextEncoder, ...) and qjs-modules' console (console.options).
   A silent no-op where the modules are not on QUICKJS_MODULE_PATH (a bare QuickJS tree) */
static void preload_globals(JSContext *ctx) {
    /* the second module is the Node and Bun layer of qjsm (registerHooks above); where it does not load, the network
       globals of a browser come lazily from the qjs-lws modules. DOMException is read here, outside of any module graph:
       lws/streams.js reads it while it evaluates, and a module loaded from inside a graph with top-level await
       never finishes on JavaScriptCore (TODO.md 21.9) */
    static const char *const src[] = {
        "import 'globals';\nimport ConsoleSetup from 'console';\nimport process from 'process';\nConsoleSetup();\nglobalThis.process ??= process;\n",
        "try {\n"
        "  await import('node');\n"
        "  const bun = await import('bun');\n"
        "  globalThis.Bun ??= bun.default;\n"
        "} catch(e) {}\n"
        "try { void globalThis.DOMException; } catch(e) {}\n"
        "for(const [n, spec] of [['fetch', 'fetch'], ['Request', 'serve'], ['Response', 'serve'], ['Headers', 'lws/headers'], ['FormData', 'lws/formdata'], ['WebSocket', 'websocket']]) {\n"
        "  if(n in globalThis) continue;\n"
        "  const set = value => Object.defineProperty(globalThis, n, { value, writable: true, configurable: true });\n"
        "  Object.defineProperty(globalThis, n, { configurable: true, set, get() {\n"
        "    let v;\n"
        "    try { v = requireModule(spec)[n]; } catch(e) {}\n"
        "    if(v === undefined) delete globalThis[n]; else set(v);\n"
        "    return v;\n"
        "  } });\n"
        "}\n",
    };
    for (size_t i = 0; i < sizeof(src) / sizeof(*src); i++) {
        char name[16];
        snprintf(name, sizeof(name), "<preload%zu>", i);
        JSValue v = JS_Eval(ctx, src[i], strlen(src[i]), name, JS_EVAL_TYPE_MODULE);
        if (!JS_IsException(v)) v = js_std_await(ctx, v);
        int failed = JS_IsException(v);
        if (failed) JS_FreeValue(ctx, JS_GetException(ctx));
        JS_FreeValue(ctx, v);
        if (i == 0 && failed) break;
    }
}

#if defined(QJS_REPL_D8) || defined(QJS_REPL_SM) || defined(QJS_REPL_JSC)
#define QJS_REPL
#include "qjs-repl.h"
#endif

int main(int argc, char **argv) {
    const char *expr = NULL, *file = NULL;
    int module = -1, i = 1, globals = 1, interactive = 0;
    for (; i < argc && argv[i][0] == '-' && argv[i][1]; i++) {
        if (!strcmp(argv[i], "-m") || !strcmp(argv[i], "--module")) module = 1;
        else if (!strcmp(argv[i], "--script")) module = 0;
        else if (!strcmp(argv[i], "-i") || !strcmp(argv[i], "--interactive")) interactive = 1;
        else if (!strcmp(argv[i], "--no-globals")) globals = 0;
        else if ((!strcmp(argv[i], "-e") || !strcmp(argv[i], "--eval")) && i + 1 < argc) expr = argv[++i];
        else if (!strcmp(argv[i], "-q")) return 0;
        else { fprintf(stderr, "usage: qjs-sm [-m|--script] [-i] [--no-globals] [-e EXPR] [FILE [ARGS...]]\n"); return 1; }
    }
    if (i < argc) file = argv[i++];

#ifdef QJS_SM_FAST_EXIT
    on_exit(fast_exit, NULL);
#endif
    JSRuntime *rt = JS_NewRuntime();
    if (!rt) { fprintf(stderr, "qjs-sm: cannot create the runtime\n"); return 1; }
    js_std_set_worker_new_context_func(NULL);
    js_std_init_handlers(rt);
    JSContext *ctx = JS_NewContext(rt);
    if (!ctx) { fprintf(stderr, "qjs-sm: cannot create the context\n"); return 1; }
    JS_SetModuleLoaderFunc2(rt, hook_normalize, hook_loader, js_module_check_attributes, NULL);
    js_std_add_helpers(ctx, argc - i + (file != NULL), argv + i - (file != NULL));
    js_init_module_std(ctx, "std");
    js_init_module_os(ctx, "os");
    JS_SetHostPromiseRejectionTracker(rt, js_std_promise_rejection_tracker, NULL);
    install_hooks(ctx);
#ifdef QJS_SYNC_WASM
    sync_wasm(ctx);
#endif
    if (globals) preload_globals(ctx);

    int ret = 0;
    if (expr) ret = eval_buf(ctx, expr, strlen(expr), "<cmdline>", JS_EVAL_TYPE_GLOBAL);
    if (!ret && file) {
        size_t len;
        uint8_t *buf = js_load_file(ctx, &len, file);
        if (!buf) { fprintf(stderr, "qjs-sm: cannot read '%s'\n", file); ret = 1; }
        else {
            int mod = module >= 0 ? module : (has_import((const char *)buf, len) || (strlen(file) > 4 && !strcmp(file + strlen(file) - 4, ".mjs")));
            ret = eval_buf(ctx, buf, len, file, mod ? JS_EVAL_TYPE_MODULE : JS_EVAL_TYPE_GLOBAL);
            js_free(ctx, buf);
        }
    }
#ifdef QJS_REPL
    if (!ret && (interactive || (!file && !expr))) ret = repl(ctx, interactive);
#endif
    if (!ret) js_std_loop(ctx);
    js_std_free_handlers(rt);
    JS_FreeContext(ctx);
    JS_FreeRuntime(rt);
    return ret ? 1 : 0;
}
