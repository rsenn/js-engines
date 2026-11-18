/* PoC-only extension to the QuickJS API: real QuickJS runs a C module's
   init function when a script imports it; the PoC has no ES module loader
   yet, so the host runs it and exposes the exports as a global object */
#ifndef QJS_POC_H
#define QJS_POC_H
#include "quickjs.h"
#ifdef __cplusplus
extern "C" {
#endif
int QJS_PoC_ExposeModule(JSContext *ctx, JSModuleDef *m, const char *global_name);
#ifdef __cplusplus
}
#endif
#endif
