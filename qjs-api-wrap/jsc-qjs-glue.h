/* the part of the JavaScriptCore adapter that needs WebKit internals: a
 * global object with the ES module hooks and the module loader entry
 * points. It uses only std types and the public C API, so the wrapper
 * (jsc-qjs-wrap.cpp) never sees the internal headers.
 */
#pragma once
#include <JavaScriptCore/JavaScript.h>
#include <string>

struct QGHooks {
    /* import specifier in the module referrer -> canonical module name */
    bool (*resolve)(JSContextRef ctx, const std::string &spec, const std::string &referrer, std::string &out, std::string &err);
    /* canonical module name -> source text */
    bool (*fetch)(JSContextRef ctx, const std::string &name, std::string &src, std::string &err);
    /* the host adds its properties to import.meta of a module */
    void (*meta)(JSContextRef ctx, const std::string &name, JSObjectRef meta);
    /* a promise was rejected without handler, or got one afterwards */
    void (*rejection)(JSContextRef ctx, JSObjectRef promise, JSValueRef reason, bool handled);
};

void qg_init(const QGHooks *hooks);
JSGlobalContextRef qg_new_context(JSContextGroupRef group);
/* load, link and evaluate a module by name, the promise of its evaluation */
JSObjectRef qg_load_module(JSContextRef ctx, const std::string &name, JSValueRef *exc);
/* import(name) from referrer: a promise for the namespace */
JSObjectRef qg_import(JSContextRef ctx, const std::string &name, const std::string &referrer, JSValueRef *exc);
bool qg_check_module(JSContextRef ctx, const std::string &name, const std::string &src, std::string &err);
/* 0 pending, 1 fulfilled, 2 rejected, -1 not a promise */
int qg_promise_state(JSContextRef ctx, JSObjectRef promise, JSValueRef *result);
/* run the pending promise jobs now (JSC otherwise drains them when the outermost API call returns) */
void qg_drain(JSContextRef ctx);
/* the url of the running script, empty when unknown */
std::string qg_current_script(JSContextRef ctx);
/* a synchronous full collection, finalizers included (JSGarbageCollect is asynchronous) */
void qg_gc(JSContextRef ctx);
