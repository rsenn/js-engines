/* PoC host: plain C written against quickjs.h only.  It loads a QuickJS C
   module (.so) with dlopen, runs a script and reports the result. */
#include <dlfcn.h>
#include <stdio.h>
#include <stdlib.h>
#include "qjs-poc.h"

static char *slurp(const char *path) {
    FILE *f = fopen(path, "rb");
    if (!f) { perror(path); exit(2); }
    fseek(f, 0, SEEK_END);
    long n = ftell(f);
    rewind(f);
    char *s = malloc(n + 1);
    if (fread(s, 1, n, f) != (size_t)n) exit(2);
    s[n] = 0;
    fclose(f);
    return s;
}

static int check(JSContext *ctx, JSValue v, const char *what) {
    if (!JS_IsException(v)) return 0;
    JSValue ex = JS_GetException(ctx);
    const char *s = JS_ToCString(ctx, ex);
    fprintf(stderr, "FAIL %s: %s\n", what, s ? s : "(exception)");
    JS_FreeCString(ctx, s);
    JS_FreeValue(ctx, ex);
    return 1;
}

int main(int argc, char **argv) {
    if (argc < 4) { fprintf(stderr, "usage: %s module.so global script.js\n", argv[0]); return 2; }
    void *h = dlopen(argv[1], RTLD_NOW);
    if (!h) { fprintf(stderr, "dlopen: %s\n", dlerror()); return 2; }
    JSModuleDef *(*init)(JSContext *, const char *) = dlsym(h, "js_init_module");
    if (!init) { fprintf(stderr, "no js_init_module in %s\n", argv[1]); return 2; }

    JSRuntime *rt = JS_NewRuntime();
    JSContext *ctx = JS_NewContext(rt);
    JSModuleDef *m = init(ctx, argv[2]);
    if (!m || QJS_PoC_ExposeModule(ctx, m, argv[2]) < 0) { fprintf(stderr, "module init failed\n"); return 1; }

    char *src = slurp(argv[3]);
    JSValue r = JS_Eval(ctx, src, strlen(src), argv[3], 0);
    int bad = check(ctx, r, argv[3]);
    if (!bad) {
        const char *s = JS_ToCString(ctx, r);
        printf("%s => %s\n", argv[3], s ? s : "?");
        JS_FreeCString(ctx, s);
        JS_FreeValue(ctx, r);
        puts("PASS");
    }
    free(src);
    JS_FreeContext(ctx);
    JS_FreeRuntime(rt);
    return bad;
}
