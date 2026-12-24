/* qjs-repl.h: the prompt of each engine's own shell, for qjs-sm.c
 *
 *   QJS_REPL_D8   qjs-v8   as d8
 *   QJS_REPL_SM   qjs-sm   as SpiderMonkey's js
 *   QJS_REPL_JSC  qjs-jsc  as jsc
 *
 * the prompts live in the shell programs, not in the engine libraries, so
 * their behaviour is redone here on JS_Eval
 */

/* the d8 Stringify below follows V8's src/d8/d8-js.cc, under its license:
 *
 * Copyright 2008 the V8 project authors. All rights reserved.
 * Redistribution and use in source and binary forms, with or without
 * modification, are permitted provided that the following conditions are
 * met:
 *
 *     * Redistributions of source code must retain the above copyright
 *       notice, this list of conditions and the following disclaimer.
 *     * Redistributions in binary form must reproduce the above
 *       copyright notice, this list of conditions and the following
 *       disclaimer in the documentation and/or other materials provided
 *       with the distribution.
 *     * Neither the name of Google Inc. nor the names of its
 *       contributors may be used to endorse or promote products derived
 *       from this software without specific prior written permission.
 *
 * THIS SOFTWARE IS PROVIDED BY THE COPYRIGHT HOLDERS AND CONTRIBUTORS
 * "AS IS" AND ANY EXPRESS OR IMPLIED WARRANTIES, INCLUDING, BUT NOT
 * LIMITED TO, THE IMPLIED WARRANTIES OF MERCHANTABILITY AND FITNESS FOR
 * A PARTICULAR PURPOSE ARE DISCLAIMED. IN NO EVENT SHALL THE COPYRIGHT
 * OWNER OR CONTRIBUTORS BE LIABLE FOR ANY DIRECT, INDIRECT, INCIDENTAL,
 * SPECIAL, EXEMPLARY, OR CONSEQUENTIAL DAMAGES (INCLUDING, BUT NOT
 * LIMITED TO, PROCUREMENT OF SUBSTITUTE GOODS OR SERVICES; LOSS OF USE,
 * DATA, OR PROFITS; OR BUSINESS INTERRUPTION) HOWEVER CAUSED AND ON ANY
 * THEORY OF LIABILITY, WHETHER IN CONTRACT, STRICT LIABILITY, OR TORT
 * (INCLUDING NEGLIGENCE OR OTHERWISE) ARISING IN ANY WAY OUT OF THE USE
 * OF THIS SOFTWARE, EVEN IF ADVISED OF THE POSSIBILITY OF SUCH DAMAGE.
 */
#include <dlfcn.h>
#include <unistd.h>

/* returns { show(value), error(e, line), incomplete(source) } */
static const char repl_js[] =
#ifdef QJS_REPL_D8
    "(function() {\n"
    "  function show(x, depth = 4) {\n"
    "    if(depth === 0) return '...';\n"
    "    switch(typeof x) {\n"
    "      case 'string': return '\"' + x + '\"';\n"
    "      case 'bigint': return x + 'n';\n"
    "      case 'symbol': return x.toString();\n"
    "      case 'object': break;\n"
    "      default: return String(x);\n"
    "    }\n"
    "    if(x === null) return 'null';\n"
    "    if(x.constructor && x.constructor.name === 'Array')\n"
    "      return '[' + Array.from({ length: x.length }, (_, i) => Object.hasOwn(x, i) ? show(x[i], depth - 1) : '').join(', ') + ']';\n"
    "    try { const s = String(x); if(s && s !== '[object Object]') return s; } catch(e) {}\n"
    "    const props = [];\n"
    "    for(let name of [...Object.getOwnPropertyNames(x), ...Object.getOwnPropertySymbols(x)]) {\n"
    "      const d = Object.getOwnPropertyDescriptor(x, name);\n"
    "      if(!d) continue;\n"
    "      if(typeof name == 'symbol') name = '[' + name.toString() + ']';\n"
    "      if('value' in d) props.push(name + ': ' + show(d.value, depth - 1));\n"
    "      for(const k of ['get', 'set']) if(d[k]) { const f = String(d[k]); props.push(k + ' ' + name + f.slice(f.indexOf('('))); }\n"
    "    }\n"
    "    return '{' + props.join(', ') + '}';\n"
    "  }\n"
    "  return {\n"
    "    show,\n"
    "    error: (e, line) => '(d8):' + line + ': ' + e + (e?.stack ? '\\n' + String(e.stack).replace(/\\n\\s*at <repl>.*/g, '') : '') + '\\n',\n"
    "    incomplete: () => false,\n"
    "  };\n"
    "})()";
#elif defined(QJS_REPL_SM)
    "(function() {\n"
    "  const key = k => /^[A-Za-z_$][\\w$]*$/.test(k) ? k : JSON.stringify(k);\n"
    "  function source(x, seen) {\n"
    "    switch(typeof x) {\n"
    "      case 'string': return JSON.stringify(x);\n"
    "      case 'bigint': return x + 'n';\n"
    "      case 'symbol': return x.description === undefined ? 'Symbol()' : 'Symbol(' + JSON.stringify(x.description) + ')';\n"
    "      case 'number': return Object.is(x, -0) ? '-0' : String(x);\n"
    "      case 'undefined': return '(void 0)';\n"
    "      case 'function': return String(x);\n"
    "      case 'object': break;\n"
    "      default: return String(x);\n"
    "    }\n"
    "    if(x === null) return 'null';\n"
    "    if(x instanceof RegExp) return String(x);\n"
    "    if(x instanceof Date) return '(new Date(' + x.getTime() + '))';\n"
    "    if(x instanceof Error) return '(new ' + x.name + '(' + JSON.stringify(x.message) + '))';\n"
    "    if(seen.has(x)) return Array.isArray(x) ? '[]' : '{}';\n"
    "    seen.add(x);\n"
    "    const s = Array.isArray(x)\n"
    "      ? '[' + Array.from({ length: x.length }, (_, i) => i in x ? source(x[i], seen) : '').join(', ') + ']'\n"
    "      : '{' + Object.keys(x).map(k => key(k) + ':' + source(x[k], seen)).join(', ') + '}';\n"
    "    seen.delete(x);\n"
    "    return s;\n"
    "  }\n"
    "  const parse = s => { try { new Function(s); } catch(e) { return e instanceof SyntaxError ? e.message : null; } return null; };\n"
    "  return {\n"
    "    show(x) {\n"
    "      if(x === undefined) return x;\n"
    "      const s = source(x, new Set());\n"
    "      return s[0] == '{' ? '(' + s + ')' : s;\n"
    "    },\n"
    "    error: (e, line) => e instanceof Error\n"
    "      ? 'typein:' + line + ' ' + e.name + ': ' + e.message + (e.stack ? '\\nStack:\\n  ' + String(e.stack).trim().replace(/\\n/g, '\\n  ') : '')\n"
    "      : 'uncaught exception: ' + source(e, new Set()),\n"
    "    /* an error at the end of the input changes when more text follows */\n"
    "    incomplete(s) {\n"
    "      const m = parse(s);\n"
    "      return m !== null && (/end of script|unterminated comment/.test(m) || parse(s + '\\n@') !== m);\n"
    "    },\n"
    "  };\n"
    "})()";
#else
    "({\n"
    "  show: x => typeof x == 'string' ? '\"' + x + '\"' : Array.isArray(x) ? '[' + x + ']' : typeof x == 'bigint' ? x + 'n' : String(x),\n"
    "  error: e => 'Exception: ' + String(e),\n"
    "  incomplete(s) {\n"
    "    try { new Function(s); } catch(e) { return /Unexpected end of script|Unexpected EOF|Multiline comment/.test(e.message); }\n"
    "    return false;\n"
    "  },\n"
    "})";
#endif

#ifdef QJS_REPL_D8
#define REPL_PROMPT "d8> "
#define REPL_MORE ""
#define REPL_NAME "(d8)"
#elif defined(QJS_REPL_SM)
#define REPL_PROMPT "js> "
#define REPL_MORE ""
#define REPL_NAME "typein"
#else
#define REPL_PROMPT ">>> "
#define REPL_MORE "... "
#define REPL_NAME "interpreter"
#endif

typedef void LineHandler(char *);

static struct {
    void (*install)(const char *, LineHandler *);
    void (*remove)(void);
    void (*read_char)(void);
    void (*add_history)(const char *);
} rl;

/* line editing as in js and jsc, for d8's prompt too. readline is loaded at
   run time, without it the terminal's own line editing is left */
static void repl_editor(void) {
    void *h = dlopen("libreadline.so.8", RTLD_NOW | RTLD_GLOBAL);

    if (!h)
        return;
    rl.install = (void (*)(const char *, LineHandler *))dlsym(h, "rl_callback_handler_install");
    rl.remove = (void (*)(void))dlsym(h, "rl_callback_handler_remove");
    rl.read_char = (void (*)(void))dlsym(h, "rl_callback_read_char");
    rl.add_history = (void (*)(const char *))dlsym(h, "add_history");
}

/* append line and a newline to *buf; 0 when out of memory */
static int repl_append(char **buf, size_t *len, const char *line) {
    size_t n = strlen(line);
    char *p = realloc(*buf, *len + n + 2);

    if (!p)
        return 0;
    memcpy(p + *len, line, n);
    memcpy(p + *len + n, "\n", 2);
    *buf = p;
    *len += n + 1;
    return 1;
}

static int repl_incomplete(JSContext *ctx, JSValueConst helper, const char *buf, size_t len) {
#ifdef QJS_REPL_D8
    /* d8 reads on only after a trailing backslash, which it drops */
    return len >= 2 && buf[len - 2] == '\\';
#else
    JSValue fn = JS_GetPropertyStr(ctx, helper, "incomplete"),
            arg = JS_NewStringLen(ctx, buf, len),
            ret = JS_Call(ctx, fn, JS_UNDEFINED, 1, &arg);
    int more = JS_ToBool(ctx, ret) > 0;

    JS_FreeValue(ctx, ret);
    JS_FreeValue(ctx, arg);
    JS_FreeValue(ctx, fn);
    return more;
#endif
}

/* print what helper[method](value[, line]) returns, nothing for undefined */
static void repl_print(JSContext *ctx, JSValueConst helper, const char *method, JSValueConst value, int lineno) {
    JSValue fn = JS_GetPropertyStr(ctx, helper, method),
            args[2] = {value, JS_NewInt32(ctx, lineno)},
            ret = JS_Call(ctx, fn, JS_UNDEFINED, 2, args);
    const char *s;

    if (JS_IsException(ret))
        js_std_dump_error(ctx);
    else if (!JS_IsUndefined(ret) && (s = JS_ToCString(ctx, ret))) {
        puts(s);
        JS_FreeCString(ctx, s);
    }
    JS_FreeValue(ctx, ret);
    JS_FreeValue(ctx, fn);
}

/* rejections nobody has handled yet, reported when the jobs are done */
typedef struct Rejection {
    JSValue promise, reason;
    struct Rejection *next;
} Rejection;

static Rejection *rejections;

static void repl_rejection(JSContext *ctx, JSValueConst promise, JSValueConst reason, int is_handled, void *opaque) {
    Rejection **p, *r;

    for (p = &rejections; *p && !JS_SameValue(ctx, (*p)->promise, promise); p = &(*p)->next)
        ;
    if (is_handled && (r = *p)) {
        *p = r->next;
        JS_FreeValue(ctx, r->promise);
        JS_FreeValue(ctx, r->reason);
        free(r);
    } else if (!is_handled && !*p && (r = malloc(sizeof(*r)))) {
        r->promise = JS_DupValue(ctx, promise); /* refcount: freed with r */
        r->reason = JS_DupValue(ctx, reason);
        r->next = NULL;
        *p = r;
    }
}

static void repl_report(JSContext *ctx) {
    while (rejections) {
        Rejection *r = rejections;
        const char *s = JS_ToCString(ctx, r->reason);

        rejections = r->next;
        if (s) {
            fprintf(stderr, "Possibly unhandled promise rejection: %s\n", s);
            JS_FreeCString(ctx, s);
        }
        JS_FreeValue(ctx, r->promise);
        JS_FreeValue(ctx, r->reason);
        free(r);
    }
}

/* leave without static destructors: JavaScriptCore's do not return while
   timers are live */
static void repl_exit(int status) {
    fflush(NULL);
    _exit(status);
}

static JSValue repl_quit(JSContext *ctx, JSValueConst this_val, int argc, JSValueConst argv[]) {
    int32_t status = 0;

    if (argc > 0 && JS_ToInt32(ctx, &status, argv[0]))
        return JS_EXCEPTION;
    if (rl.remove)
        rl.remove(); /* gives the terminal back */
    repl_exit(status);
    return JS_UNDEFINED;
}

static void repl_banner(void) {
#ifdef QJS_REPL_D8
    const char *(*version)(void) = (const char *(*)(void))dlsym(RTLD_DEFAULT, "_ZN2v82V810GetVersionEv");

    if (version)
        printf("V8 version %s\n", version());
#endif
}

#ifdef QJS_REPL_SM
/* js runs a piped stdin as one script, without prompts */
static int repl_piped(JSContext *ctx) {
    char *buf = NULL, *line;
    size_t len = 0;
    int ret = 0;

    size_t size = 0;
    ssize_t n;

    line = NULL;
    while ((n = getline(&line, &size, stdin)) >= 0) {
        if (n && line[n - 1] == '\n')
            line[n - 1] = '\0';
        if (!repl_append(&buf, &len, line))
            break;
    }
    free(line);
    if (buf) {
        JSValue v = JS_Eval(ctx, buf, len, "typein", JS_EVAL_TYPE_GLOBAL);

        if (JS_IsException(v)) {
            js_std_dump_error(ctx);
            ret = -1;
        }
        JS_FreeValue(ctx, v);
        free(buf);
    }
    return ret;
}
#endif

/* the statement being typed */
static struct {
    JSValue helper;
    char *buf, *edited;
    size_t len;
    int lineno, start, done;
} input = {.lineno = 1, .start = 1};

/* take one line, evaluate and print once the statement is complete */
static void repl_feed(JSContext *ctx, const char *line) {
    int give_up = 0;

#ifdef QJS_REPL_JSC
    give_up = *line == '\0'; /* an empty line ends jsc's continuation */
#endif
    if (!repl_append(&input.buf, &input.len, line))
        return;
    input.lineno++;
    if (!give_up && repl_incomplete(ctx, input.helper, input.buf, input.len)) {
#ifdef QJS_REPL_D8
        input.buf[input.len - 2] = '\n';
        input.buf[--input.len] = '\0';
#endif
        return;
    }

    JSValue v = JS_Eval(ctx, input.buf, input.len, REPL_NAME, JS_EVAL_TYPE_GLOBAL);

    if (JS_IsException(v)) {
        JSValue e = JS_GetException(ctx);
#ifdef QJS_REPL_D8
        int at = 1; /* d8 compiles each input as a script of its own */
#else
        int at = input.start;
#endif

        repl_print(ctx, input.helper, "error", e, at);
        JS_FreeValue(ctx, e);
    } else {
        repl_print(ctx, input.helper, "show", v, input.start);
        JS_FreeValue(ctx, v);
    }
    input.len = 0;
    input.start = input.lineno;
    fflush(stdout);
}

static void repl_end(void) {
    if (rl.remove)
        rl.remove();
    putchar('\n');
    repl_exit(0);
}

static void repl_edited(char *line) {
    rl.remove(); /* no prompt until the jobs of this line are done */
    if (!line)
        repl_end();
    if (*line && rl.add_history)
        rl.add_history(line);
    input.edited = line;
    input.done = 1;
}

/* JS thread only: show the prompt, called from the event loop */
static JSValue repl_prompt(JSContext *ctx, JSValueConst this_val, int argc, JSValueConst argv[]) {
    const char *prompt = input.len ? REPL_MORE : REPL_PROMPT;

    repl_report(ctx);
    fflush(stdout);
    if (rl.read_char) {
        rl.install(prompt, repl_edited);
    } else {
        fputs(prompt, stdout);
        fflush(stdout);
    }
    return JS_UNDEFINED;
}

/* stdin is readable: true once a whole line has been taken */
static JSValue repl_input(JSContext *ctx, JSValueConst this_val, int argc, JSValueConst argv[]) {
    static char *line;
    static size_t len;
    char c;

    if (rl.read_char) {
        input.done = 0;
        rl.read_char();
        if (!input.done)
            return JS_FALSE;
        repl_feed(ctx, input.edited);
        free(input.edited);
        return JS_TRUE;
    }
    /* byte by byte, so what follows stays readable */
    if (read(0, &c, 1) != 1)
        repl_end();
    if (c != '\n') {
        char *p = realloc(line, len + 2);

        if (p) {
            line = p;
            line[len++] = c;
            line[len] = '\0';
        }
        return JS_FALSE;
    }
    repl_feed(ctx, len ? line : "");
    len = 0;
    return JS_TRUE;
}

/* a terminal is read from the event loop, so timers and servers go on while
   the prompt waits. A pipe is read line by line, running the jobs between */
static int repl(JSContext *ctx, int forced) {
    static const char drive[] =
        "import * as os from 'os';\n"
        "const { prompt, input } = globalThis.__repl;\n"
        "delete globalThis.__repl;\n"
        "const next = () => {\n"
        "  prompt();\n"
        "  os.setReadHandler(0, () => { if(input()) { os.setReadHandler(0, null); os.setTimeout(next, 0); } });\n"
        "};\n"
        "os.setTimeout(next, 0);\n";
    JSValue global = JS_GetGlobalObject(ctx), api;
    char *line = NULL;
    size_t size = 0;
    ssize_t n;

    JS_SetPropertyStr(ctx, global, "quit", JS_NewCFunction(ctx, repl_quit, "quit", 0));
#ifdef QJS_REPL_SM
    if (!forced && !isatty(0)) {
        JS_FreeValue(ctx, global);
        return repl_piped(ctx);
    }
#endif
    input.helper = JS_Eval(ctx, repl_js, sizeof(repl_js) - 1, "<repl>", JS_EVAL_TYPE_GLOBAL);
    if (JS_IsException(input.helper)) {
        JS_FreeValue(ctx, global);
        js_std_dump_error(ctx);
        return -1;
    }
    JS_SetHostPromiseRejectionTracker(JS_GetRuntime(ctx), (JSHostPromiseRejectionTracker *)repl_rejection, NULL);
    repl_banner();

    if (isatty(0)) {
        api = JS_NewObject(ctx);
        JS_SetPropertyStr(ctx, api, "prompt", JS_NewCFunction(ctx, repl_prompt, "prompt", 0));
        JS_SetPropertyStr(ctx, api, "input", JS_NewCFunction(ctx, repl_input, "input", 0));
        JS_SetPropertyStr(ctx, global, "__repl", api);
        JS_FreeValue(ctx, global);
        repl_editor();
        return eval_buf(ctx, drive, sizeof(drive) - 1, "<repl>", JS_EVAL_TYPE_MODULE);
    }

    JS_FreeValue(ctx, global);
    fputs(REPL_PROMPT, stdout);
    while ((n = getline(&line, &size, stdin)) >= 0) {
        JSContext *job;

        if (n && line[n - 1] == '\n')
            line[n - 1] = '\0';
        repl_feed(ctx, line);
        while (JS_ExecutePendingJob(JS_GetRuntime(ctx), &job) > 0)
            ;
        repl_report(ctx);
        fputs(input.len ? REPL_MORE : REPL_PROMPT, stdout);
    }
    free(line);
    putchar('\n');
    return 0;
}
