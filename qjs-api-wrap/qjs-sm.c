/* qjs-sm: a small QuickJS style interpreter for the SpiderMonkey adapter
 *
 *   qjs-sm [-m|--module] [--no-globals] [-e EXPR] [FILE [ARGS...]]
 *
 * It is quickjs-libc on top of libqjs-sm: the modules std and os, the module
 * loader (JS files and .so native modules found through QUICKJS_MODULE_PATH or
 * next to the importer), timers and the promise job loop.  The QuickJS
 * sources are used unmodified, only this file is new.  Before the script it
 * loads qjs-modules' `globals` and `console` when they are on the module path
 * (as qjsm does); --no-globals skips that.
 */
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

#include "quickjs-libc.h"

/* bare module names ("opencv") are looked up on QUICKJS_MODULE_PATH, as qjs does */
char *js_module_normalize_path(JSContext *ctx, const char *base_name, const char *name, void *opaque);
JSModuleDef *js_module_loader_path(JSContext *ctx, const char *module_name, void *opaque, JSValueConst attributes);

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

/* what qjsm sets up before a script: the web globals (TextEncoder, ...) and qjs-modules' console (console.options).
   A silent no-op where the modules are not on QUICKJS_MODULE_PATH (a bare QuickJS tree) */
static void preload_globals(JSContext *ctx) {
    static const char src[] = "import 'globals';\nimport ConsoleSetup from 'console';\nimport process from 'process';\nConsoleSetup();\nglobalThis.process ??= process;\n";
    JSValue v = JS_Eval(ctx, src, sizeof(src) - 1, "<preload>", JS_EVAL_TYPE_MODULE);
    if (!JS_IsException(v)) v = js_std_await(ctx, v);
    if (JS_IsException(v)) JS_FreeValue(ctx, JS_GetException(ctx));
    JS_FreeValue(ctx, v);
}

int main(int argc, char **argv) {
    const char *expr = NULL, *file = NULL;
    int module = -1, i = 1, globals = 1;
    for (; i < argc && argv[i][0] == '-' && argv[i][1]; i++) {
        if (!strcmp(argv[i], "-m") || !strcmp(argv[i], "--module")) module = 1;
        else if (!strcmp(argv[i], "--script")) module = 0;
        else if (!strcmp(argv[i], "--no-globals")) globals = 0;
        else if ((!strcmp(argv[i], "-e") || !strcmp(argv[i], "--eval")) && i + 1 < argc) expr = argv[++i];
        else if (!strcmp(argv[i], "-q")) return 0;
        else { fprintf(stderr, "usage: qjs-sm [-m|--script] [--no-globals] [-e EXPR] [FILE [ARGS...]]\n"); return 1; }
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
    JS_SetModuleLoaderFunc2(rt, js_module_normalize_path, js_module_loader_path, js_module_check_attributes, NULL);
    js_std_add_helpers(ctx, argc - i + (file != NULL), argv + i - (file != NULL));
    js_init_module_std(ctx, "std");
    js_init_module_os(ctx, "os");
    JS_SetHostPromiseRejectionTracker(rt, js_std_promise_rejection_tracker, NULL);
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
    if (!ret) js_std_loop(ctx);
    js_std_free_handlers(rt);
    JS_FreeContext(ctx);
    JS_FreeRuntime(rt);
    return ret ? 1 : 0;
}
