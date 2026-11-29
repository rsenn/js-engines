/* qjs-app: a NativeActivity shell that runs QuickJS scripts on an EGL/GLES3 surface.
 *
 * - main.js is the entry module: <files dir>/main.js if present, else the APK asset main.js
 * - `import 'nanovg'` (any bare name) loads lib<name>.so from the APK's native library directory
 *   and calls its js_init_module, the same entry point qjsm's .so modules have
 * - the module 'android' is built in: log(), now(), size(), clearColor(), files()
 * - globalThis.frame(t, w, h) is called once per frame, globalThis.onTouch(action, x, y, id) per
 *   touch event (action: 0 down, 1 up, 2 move, 3 cancel)
 * - live scripting: a TCP socket on port 8765 evaluates whatever is sent to it as a new module
 *   (adb forward tcp:8765 tcp:8765; nc -N localhost 8765 < script.js) and answers ok or the error
 */
#include <quickjs-compat.h>

#include <android/asset_manager.h>
#include <android/log.h>
#include <android/looper.h>
#include <android/native_window.h>
#include <android_native_app_glue.h>
#include <EGL/egl.h>
#include <GLES3/gl3.h>

#include <arpa/inet.h>
#include <dlfcn.h>
#include <errno.h>
#include <fcntl.h>
#include <netinet/in.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <sys/socket.h>
#include <time.h>
#include <unistd.h>

#define TAG "qjs-app"
#define LOG(...) __android_log_print(ANDROID_LOG_INFO, TAG, __VA_ARGS__)
#define PUSH_PORT 8765
#define PUSH_MAX (1 << 20)

typedef struct {
  struct android_app* app;
  JSRuntime* rt;
  JSContext* ctx;
  EGLDisplay display;
  EGLSurface surface;
  EGLContext egl;
  EGLConfig config;
  int width, height;
  float clear[4];
  int server;
  int pushes;
  char files[512];
} App;

static App* the_app;

static int64_t
now_ms(void) {
  struct timespec ts;
  clock_gettime(CLOCK_MONOTONIC, &ts);
  return (int64_t)ts.tv_sec * 1000 + ts.tv_nsec / 1000000;
}

/* the file in the app's files directory, else the APK asset: a NUL terminated copy, or NULL */
static char*
load_source(App* a, const char* name, size_t* len) {
  char path[1024];
  char* buf = NULL;
  FILE* f;

  snprintf(path, sizeof(path), "%s/%s", a->files, name);

  if((f = fopen(path, "rb"))) {
    long n;
    fseek(f, 0, SEEK_END);
    n = ftell(f);
    fseek(f, 0, SEEK_SET);
    if(n >= 0 && (buf = malloc(n + 1))) {
      if(fread(buf, 1, n, f) != (size_t)n) {
        free(buf);
        buf = NULL;
      } else {
        buf[n] = 0;
        *len = n;
      }
    }
    fclose(f);
    if(buf)
      return buf;
  }

  {
    AAsset* as = AAssetManager_open(a->app->activity->assetManager, name, AASSET_MODE_BUFFER);
    if(as) {
      size_t n = AAsset_getLength(as);
      if((buf = malloc(n + 1))) {
        memcpy(buf, AAsset_getBuffer(as), n);
        buf[n] = 0;
        *len = n;
      }
      AAsset_close(as);
    }
  }

  return buf;
}

/* ./x.js relative to the importing module, other names unchanged */
static char*
module_normalize(JSContext* ctx, const char* base, const char* name, void* opaque) {
  size_t blen, nlen = strlen(name);
  const char* slash;
  char* r;

  if(name[0] != '.')
    return js_strdup(ctx, name);

  slash = strrchr(base, '/');
  blen = slash ? (size_t)(slash - base) + 1 : 0;

  while(!strncmp(name, "./", 2))
    name += 2, nlen -= 2;

  if(!(r = js_malloc(ctx, blen + nlen + 1)))
    return NULL;

  memcpy(r, base, blen);
  memcpy(r + blen, name, nlen + 1);
  return r;
}

static JSModuleDef*
module_loader(JSContext* ctx, const char* name, void* opaque) {
  App* a = opaque;
  size_t len = strlen(name);

  if(len > 3 && (!strcmp(name + len - 3, ".js") || (len > 4 && !strcmp(name + len - 4, ".mjs")))) {
    size_t n = 0;
    char* src = load_source(a, name, &n);
    JSValue func;

    if(!src) {
      JS_ThrowReferenceError(ctx, "could not load module '%s'", name);
      return NULL;
    }

    func = JS_Eval(ctx, src, n, name, JS_EVAL_TYPE_MODULE | JS_EVAL_FLAG_COMPILE_ONLY);
    free(src);
    if(JS_IsException(func))
      return NULL;

    {
      JSModuleDef* m = JS_VALUE_GET_PTR(func);
      JS_FreeValue(ctx, func);
      return m;
    }
  } else {
    char lib[300];
    void *h, *sym;

    snprintf(lib, sizeof(lib), "lib%s.so", name);

    if(!(h = dlopen(lib, RTLD_NOW | RTLD_LOCAL))) {
      JS_ThrowReferenceError(ctx, "could not load module '%s': %s", name, dlerror());
      return NULL;
    }
    if(!(sym = dlsym(h, "js_init_module"))) {
      JS_ThrowReferenceError(ctx, "%s has no js_init_module", lib);
      return NULL;
    }

    return ((JSModuleDef * (*)(JSContext*, const char*)) sym)(ctx, name);
  }
}

static JSValue
js_android_log(JSContext* ctx, JSValueConst this_val, int argc, JSValueConst argv[]) {
  for(int i = 0; i < argc; i++) {
    const char* s = JS_ToCString(ctx, argv[i]);
    if(s) {
      LOG("%s", s);
      JS_FreeCString(ctx, s);
    }
  }
  return JS_UNDEFINED;
}

static JSValue
js_android_now(JSContext* ctx, JSValueConst this_val, int argc, JSValueConst argv[]) {
  return JS_NewFloat64(ctx, (double)now_ms());
}

static JSValue
js_android_size(JSContext* ctx, JSValueConst this_val, int argc, JSValueConst argv[]) {
  JSValue o = JS_NewObject(ctx);
  JS_SetPropertyStr(ctx, o, "width", JS_NewInt32(ctx, the_app->width));
  JS_SetPropertyStr(ctx, o, "height", JS_NewInt32(ctx, the_app->height));
  return o;
}

static JSValue
js_android_clear_color(JSContext* ctx, JSValueConst this_val, int argc, JSValueConst argv[]) {
  for(int i = 0; i < 4 && i < argc; i++) {
    double d;
    if(JS_ToFloat64(ctx, &d, argv[i]))
      return JS_EXCEPTION;
    the_app->clear[i] = (float)d;
  }
  return JS_UNDEFINED;
}

static JSValue
js_android_files(JSContext* ctx, JSValueConst this_val, int argc, JSValueConst argv[]) {
  return JS_NewString(ctx, the_app->files);
}

static const JSCFunctionListEntry android_funcs[] = {
    JS_CFUNC_DEF("log", 1, js_android_log),
    JS_CFUNC_DEF("now", 0, js_android_now),
    JS_CFUNC_DEF("size", 0, js_android_size),
    JS_CFUNC_DEF("clearColor", 4, js_android_clear_color),
    JS_CFUNC_DEF("files", 0, js_android_files),
};

static int
android_module_init(JSContext* ctx, JSModuleDef* m) {
  return JS_SetModuleExportList(ctx, m, android_funcs, sizeof(android_funcs) / sizeof(android_funcs[0]));
}

static JSValue
js_console_log(JSContext* ctx, JSValueConst this_val, int argc, JSValueConst argv[]) {
  for(int i = 0; i < argc; i++) {
    const char* s = JS_ToCString(ctx, argv[i]);
    LOG("%s", s ? s : "?");
    if(s)
      JS_FreeCString(ctx, s);
  }
  return JS_UNDEFINED;
}

/* "name: message\n  stack" of the pending exception, in a malloc'd string */
static char*
exception_text(JSContext* ctx) {
  JSValue ex = JS_GetException(ctx);
  const char* s = JS_ToCString(ctx, ex);
  JSValue st = JS_GetPropertyStr(ctx, ex, "stack");
  const char* stack = JS_IsUndefined(st) ? NULL : JS_ToCString(ctx, st);
  size_t n = (s ? strlen(s) : 4) + (stack ? strlen(stack) : 0) + 4;
  char* r = malloc(n);

  if(r)
    snprintf(r, n, "%s\n%s", s ? s : "?", stack ? stack : "");
  if(s)
    JS_FreeCString(ctx, s);
  if(stack)
    JS_FreeCString(ctx, stack);
  JS_FreeValue(ctx, st);
  JS_FreeValue(ctx, ex);
  return r;
}

static void
run_jobs(App* a) {
  JSContext* c;
  int r;

  while((r = JS_ExecutePendingJob(a->rt, &c)) > 0) {}
  if(r < 0 && c) {
    char* t = exception_text(c);
    LOG("job failed: %s", t ? t : "?");
    free(t);
  }
}

/* evaluate source as a module named name; returns NULL on success, else a malloc'd error text */
static char*
eval_module(App* a, const char* src, size_t len, const char* name) {
  JSContext* ctx = a->ctx;
  JSValue v = JS_Eval(ctx, src, len, name, JS_EVAL_TYPE_MODULE);
  char* err = NULL;

  if(JS_IsException(v)) {
    err = exception_text(ctx);
  } else {
    run_jobs(a);
    if(JS_PromiseState(ctx, v) == JS_PROMISE_REJECTED) {
      JSValue r = JS_PromiseResult(ctx, v);
      const char* s = JS_ToCString(ctx, r);
      err = strdup(s ? s : "module promise rejected");
      if(s)
        JS_FreeCString(ctx, s);
      JS_FreeValue(ctx, r);
    }
  }

  JS_FreeValue(ctx, v);
  return err;
}

static int
js_start(App* a) {
  static const char* const console_names[] = {"log", "info", "warn", "error", "debug"};
  JSContext* ctx;
  JSModuleDef* m;
  JSValue global, console;
  size_t len = 0;
  char *src, *err;

  if(a->rt)
    return 0;

  a->rt = JS_NewRuntime();
  a->ctx = ctx = JS_NewContext(a->rt);
  JS_SetModuleLoaderFunc(a->rt, module_normalize, module_loader, a);

  m = JS_NewCModule(ctx, "android", android_module_init);
  JS_AddModuleExportList(ctx, m, android_funcs, sizeof(android_funcs) / sizeof(android_funcs[0]));

  global = JS_GetGlobalObject(ctx);
  console = JS_NewObject(ctx);
  for(size_t i = 0; i < sizeof(console_names) / sizeof(console_names[0]); i++)
    JS_SetPropertyStr(ctx, console, console_names[i], JS_NewCFunction(ctx, js_console_log, console_names[i], 1));
  JS_SetPropertyStr(ctx, global, "console", console);
  JS_FreeValue(ctx, global);

  if(!(src = load_source(a, "main.js", &len))) {
    LOG("no main.js in %s or in the APK assets", a->files);
    return -1;
  }

  err = eval_module(a, src, len, "main.js");
  free(src);

  if(err) {
    LOG("main.js: %s", err);
    free(err);
    return -1;
  }

  return 0;
}

/* globalThis.<name>(args) if it is a function; a throwing handler is removed so it does not flood the log */
static void
js_call_global(App* a, const char* name, int argc, JSValue* argv) {
  JSContext* ctx = a->ctx;
  JSValue global = JS_GetGlobalObject(ctx);
  JSValue f = JS_GetPropertyStr(ctx, global, name);

  if(JS_IsFunction(ctx, f)) {
    JSValue r = JS_Call(ctx, f, JS_UNDEFINED, argc, argv);

    if(JS_IsException(r)) {
      char* t = exception_text(ctx);
      LOG("%s: %s (handler removed, push a new one)", name, t ? t : "?");
      free(t);
      JS_SetPropertyStr(ctx, global, name, JS_UNDEFINED);
    }

    JS_FreeValue(ctx, r);
  }

  JS_FreeValue(ctx, f);
  JS_FreeValue(ctx, global);
  for(int i = 0; i < argc; i++)
    JS_FreeValue(ctx, argv[i]);
}

static void
touch(App* a, int kind, float x, float y, int id) {
  JSContext* ctx = a->ctx;
  JSValue args[4] = {JS_NewInt32(ctx, kind), JS_NewFloat64(ctx, x), JS_NewFloat64(ctx, y), JS_NewInt32(ctx, id)};
  js_call_global(a, "onTouch", 4, args);
  run_jobs(a);
}

static int32_t
on_input(struct android_app* app, AInputEvent* ev) {
  App* a = app->userData;
  int32_t act;
  int kind;
  size_t idx;

  if(!a->ctx || AInputEvent_getType(ev) != AINPUT_EVENT_TYPE_MOTION)
    return 0;

  act = AMotionEvent_getAction(ev);
  idx = (act & AMOTION_EVENT_ACTION_POINTER_INDEX_MASK) >> AMOTION_EVENT_ACTION_POINTER_INDEX_SHIFT;

  switch(act & AMOTION_EVENT_ACTION_MASK) {
    case AMOTION_EVENT_ACTION_DOWN:
    case AMOTION_EVENT_ACTION_POINTER_DOWN: kind = 0; break;
    case AMOTION_EVENT_ACTION_UP:
    case AMOTION_EVENT_ACTION_POINTER_UP: kind = 1; break;
    case AMOTION_EVENT_ACTION_MOVE: kind = 2; break;
    case AMOTION_EVENT_ACTION_CANCEL: kind = 3; break;
    default: return 0;
  }

  if(kind == 2) {
    for(size_t i = 0; i < AMotionEvent_getPointerCount(ev); i++)
      touch(a, kind, AMotionEvent_getX(ev, i), AMotionEvent_getY(ev, i), AMotionEvent_getPointerId(ev, i));
  } else {
    touch(a, kind, AMotionEvent_getX(ev, idx), AMotionEvent_getY(ev, idx), AMotionEvent_getPointerId(ev, idx));
  }

  return 1;
}

static int
egl_context(App* a) {
  static const EGLint config_attrs[] = {EGL_RENDERABLE_TYPE, EGL_OPENGL_ES3_BIT, EGL_SURFACE_TYPE, EGL_WINDOW_BIT, EGL_RED_SIZE, 8,
                                        EGL_GREEN_SIZE, 8, EGL_BLUE_SIZE, 8, EGL_ALPHA_SIZE, 8, EGL_DEPTH_SIZE, 16,
                                        EGL_STENCIL_SIZE, 8, EGL_NONE};
  static const EGLint context_attrs[] = {EGL_CONTEXT_CLIENT_VERSION, 3, EGL_NONE};
  EGLint n = 0;

  if(a->egl != EGL_NO_CONTEXT)
    return 0;

  a->display = eglGetDisplay(EGL_DEFAULT_DISPLAY);
  if(!eglInitialize(a->display, NULL, NULL) || !eglChooseConfig(a->display, config_attrs, &a->config, 1, &n) || n < 1) {
    LOG("EGL: no ES3 config (error 0x%x)", eglGetError());
    return -1;
  }

  if((a->egl = eglCreateContext(a->display, a->config, EGL_NO_CONTEXT, context_attrs)) == EGL_NO_CONTEXT) {
    LOG("EGL: no ES3 context (error 0x%x)", eglGetError());
    return -1;
  }

  return 0;
}

static int
egl_surface(App* a) {
  EGLint format = 0, w = 0, h = 0;

  if(egl_context(a))
    return -1;

  eglGetConfigAttrib(a->display, a->config, EGL_NATIVE_VISUAL_ID, &format);
  ANativeWindow_setBuffersGeometry(a->app->window, 0, 0, format);

  if((a->surface = eglCreateWindowSurface(a->display, a->config, a->app->window, NULL)) == EGL_NO_SURFACE ||
     !eglMakeCurrent(a->display, a->surface, a->surface, a->egl)) {
    LOG("EGL: no window surface (error 0x%x)", eglGetError());
    return -1;
  }

  eglQuerySurface(a->display, a->surface, EGL_WIDTH, &w);
  eglQuerySurface(a->display, a->surface, EGL_HEIGHT, &h);
  a->width = w;
  a->height = h;
  eglSwapInterval(a->display, 1);
  LOG("surface %dx%d, GL %s, %s", w, h, (const char*)glGetString(GL_VERSION), (const char*)glGetString(GL_RENDERER));
  return 0;
}

static void
egl_release_surface(App* a) {
  if(a->display == EGL_NO_DISPLAY)
    return;

  eglMakeCurrent(a->display, EGL_NO_SURFACE, EGL_NO_SURFACE, EGL_NO_CONTEXT);
  if(a->surface != EGL_NO_SURFACE)
    eglDestroySurface(a->display, a->surface);
  a->surface = EGL_NO_SURFACE;
}

static void
on_cmd(struct android_app* app, int32_t cmd) {
  App* a = app->userData;

  switch(cmd) {
    case APP_CMD_INIT_WINDOW:
      if(app->window && !egl_surface(a))
        js_start(a);
      break;
    case APP_CMD_TERM_WINDOW: egl_release_surface(a); break;
  }
}

/* loopback only: adb forward tcp:8765 tcp:8765 reaches it, the network does not */
static void
server_start(App* a) {
  struct sockaddr_in sa = {0};
  int one = 1;

  if((a->server = socket(AF_INET, SOCK_STREAM, 0)) < 0)
    return;

  setsockopt(a->server, SOL_SOCKET, SO_REUSEADDR, &one, sizeof(one));
  sa.sin_family = AF_INET;
  sa.sin_port = htons(PUSH_PORT);
  sa.sin_addr.s_addr = htonl(INADDR_LOOPBACK);

  if(bind(a->server, (struct sockaddr*)&sa, sizeof(sa)) || listen(a->server, 1)) {
    LOG("script socket: %s", strerror(errno));
    close(a->server);
    a->server = -1;
    return;
  }

  fcntl(a->server, F_SETFL, fcntl(a->server, F_GETFL) | O_NONBLOCK);
  LOG("script socket on 127.0.0.1:%d", PUSH_PORT);
}

static void
server_poll(App* a) {
  struct timeval tv = {0, 500000};
  char *buf, name[32], *err = NULL;
  size_t total = 0;
  int c;

  if(a->server < 0 || (c = accept(a->server, NULL, NULL)) < 0)
    return;

  setsockopt(c, SOL_SOCKET, SO_RCVTIMEO, &tv, sizeof(tv));

  if((buf = malloc(PUSH_MAX + 1))) {
    ssize_t n;

    while(total < PUSH_MAX && (n = read(c, buf + total, PUSH_MAX - total)) > 0)
      total += n;
    buf[total] = 0;

    if(!a->ctx) {
      err = strdup("no runtime yet (no window)");
    } else if(total) {
      snprintf(name, sizeof(name), "push-%d.js", ++a->pushes);
      err = eval_module(a, buf, total, name);
      LOG("%s: %zu bytes, %s", name, total, err ? err : "ok");
    }

    free(buf);
  }

  if(err) {
    write(c, err, strlen(err));
    write(c, "\n", 1);
    free(err);
  } else {
    write(c, "ok\n", 3);
  }

  close(c);
}

static void
render(App* a) {
  glViewport(0, 0, a->width, a->height);
  glClearColor(a->clear[0], a->clear[1], a->clear[2], a->clear[3]);
  glClear(GL_COLOR_BUFFER_BIT | GL_DEPTH_BUFFER_BIT | GL_STENCIL_BUFFER_BIT);

  if(a->ctx) {
    JSValue args[3] = {JS_NewFloat64(a->ctx, (double)now_ms()), JS_NewInt32(a->ctx, a->width), JS_NewInt32(a->ctx, a->height)};
    js_call_global(a, "frame", 3, args);
    run_jobs(a);
  }

  eglSwapBuffers(a->display, a->surface);
}

void
android_main(struct android_app* app) {
  App a = {0};

  the_app = &a;
  a.app = app;
  a.display = EGL_NO_DISPLAY;
  a.surface = EGL_NO_SURFACE;
  a.egl = EGL_NO_CONTEXT;
  a.server = -1;
  a.clear[0] = 0.05f;
  a.clear[1] = 0.06f;
  a.clear[2] = 0.09f;
  a.clear[3] = 1.0f;
  snprintf(a.files, sizeof(a.files), "%s", app->activity->internalDataPath);

  app->userData = &a;
  app->onAppCmd = on_cmd;
  app->onInputEvent = on_input;
  server_start(&a);

  for(;;) {
    struct android_poll_source* source;
    int events, timeout = a.surface != EGL_NO_SURFACE ? 0 : 100;

    while(ALooper_pollOnce(timeout, NULL, &events, (void**)&source) >= 0) {
      if(source)
        source->process(app, source);
      timeout = 0;
    }

    if(app->destroyRequested)
      break;

    server_poll(&a);

    if(a.surface != EGL_NO_SURFACE)
      render(&a);
  }

  egl_release_surface(&a);
  if(a.egl != EGL_NO_CONTEXT)
    eglDestroyContext(a.display, a.egl);
  if(a.server >= 0)
    close(a.server);
}
