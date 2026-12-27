/* qjs-txiki: load a QuickJS native module into an unpatched tjs
 *
 * carries its own copy of the engine, so it must be built from the sources
 * and with the flags of the tjs binary (txiki.mk) */
#define _GNU_SOURCE
#include <dlfcn.h>
#include <ffi.h>
#include <link.h>
#include <stddef.h>
#include <stdint.h>
#include <stdio.h>
#include <string.h>
#include "quickjs.h"

/* mirrors js_ffi_closure in txiki's src/mod_ffi.c */
typedef struct {
  ffi_closure closure;
  void* code;
  JSValue cif;
  JSValue func;
  JSContext* ctx;
} js_ffi_closure;

/* the closure behind a JSCallback address holds the host's JSContext */
static JSContext*
find_context(void* code) {
  FILE* f = fopen("/proc/self/maps", "r");
  char line[512], perms[8];
  unsigned long lo, hi, inode;
  JSContext* found = NULL;
  int conflict = 0;

  while(f && fgets(line, sizeof(line), f)) {
    if(sscanf(line, "%lx-%lx %7s %*s %*s %lu", &lo, &hi, perms, &inode) != 4 || strncmp(perms, "rw", 2))
      continue;

    for(uintptr_t p = lo; p + sizeof(js_ffi_closure) <= hi; p += sizeof(void*)) {
      js_ffi_closure* c = (js_ffi_closure*)p;

      if(c->code == code && c->closure.user_data == (void*)c) {
        conflict |= found && found != c->ctx;
        found = c->ctx;
      }
    }
  }

  if(f)
    fclose(f);

  /* a stale closure of another context: refuse to guess */
  return conflict ? NULL : found;
}

/* a module linked to libquickjs was built for the fork, whose inline
 * functions do not match this engine: calling into it crashes */
static int
built_for_fork(void* lib) {
  struct link_map* map;
  const char* strtab = NULL;

  if(dlinfo(lib, RTLD_DI_LINKMAP, &map))
    return 0;

  for(ElfW(Dyn)* d = map->l_ld; d->d_tag != DT_NULL; d++)
    if(d->d_tag == DT_STRTAB)
      strtab = (const char*)d->d_un.d_ptr;

  for(ElfW(Dyn)* d = map->l_ld; strtab && d->d_tag != DT_NULL; d++)
    if(d->d_tag == DT_NEEDED && !strncmp(strtab + d->d_un.d_val, "libquickjs.", 11))
      return 1;

  return 0;
}

__attribute__((visibility("default"))) int
qjsx_load(void* code, const char* path, const char* name, const char* key) {
  typedef JSModuleDef* init_func(JSContext*, const char*);
  Dl_info self;
  JSContext* ctx = find_context(code);
  void* lib;
  init_func* init;
  JSModuleDef* m;

  if(!ctx)
    return 1;

  /* make the JS_* copy in this file visible to the module */
  if(!dladdr((void*)qjsx_load, &self) || !dlopen(self.dli_fname, RTLD_NOW | RTLD_GLOBAL | RTLD_NOLOAD))
    return 2;

  if(!(lib = dlopen(path, RTLD_NOW | RTLD_LOCAL)) || !(init = (init_func*)dlsym(lib, "js_init_module"))) {
    fprintf(stderr, "qjsx: %s\n", dlerror());
    return 3;
  }

  if(built_for_fork(lib))
    return 6;

  if(!(m = init(ctx, name)))
    return 4;

  JSValue mod = JS_DupValue(ctx, JS_MKPTR(JS_TAG_MODULE, m));
  JSValue ret = JS_EvalFunction(ctx, mod);

  if(JS_IsException(ret))
    return 5;

  JS_FreeValue(ctx, ret);

  JSValue global = JS_GetGlobalObject(ctx);
  JS_SetPropertyStr(ctx, global, key, JS_GetModuleNamespace(ctx, m));
  JS_FreeValue(ctx, global);
  return 0;
}
