/* see jsc-qjs-glue.h. Compiled with the flags of WebKit's jsc.cpp: the
 * hooks follow its GlobalObject (moduleLoaderResolve, Fetch, ImportModule,
 * CreateImportMetaProperties). Module names travel as the url qjs:<name>,
 * so a referrer comes back as that string.
 */
#include "config.h"
#include "APICast.h"
#include "CallFrame.h"
#include "Completion.h"
#include "GlobalObjectMethodTable.h"
#include "InitializeThreading.h"
#include "JSCInlines.h"
#include "Heap.h"
#include "JSGlobalObject.h"
#include "JSLock.h"
#include "JSModuleLoader.h"
#include "JSObjectInlines.h"
#include "JSPromise.h"
#include "JSSourceCode.h"
#include "ObjectConstructor.h"
#include "ParserError.h"
#include "SourceOrigin.h"
#include "SourceProvider.h"
#include "SourceProviderCache.h"
#include "TopExceptionScope.h"
#include "jsc-qjs-glue.h"

using namespace JSC;

static const QGHooks *g_hooks;

static std::string to_std(const String &s)
{
    auto u = s.utf8();
    return std::string(reinterpret_cast<const char *>(u.data()), u.length());
}
static String from_std(const std::string &s) { return String::fromUTF8(std::span<const char8_t>(reinterpret_cast<const char8_t *>(s.data()), s.size())); }

static std::string name_of_url(const String &url)
{
    std::string s = to_std(url);
    return s.compare(0, 4, "qjs:") == 0 ? s.substr(4) : s;
}

class QGlobal final : public JSGlobalObject {
public:
    using Base = JSGlobalObject;
    DECLARE_INFO;

    static QGlobal* create(VM& vm, Structure* structure)
    {
        auto* o = new (NotNull, allocateCell<QGlobal>(vm)) QGlobal(vm, structure);
        o->finishCreation(vm);
        return o;
    }
    static Structure* createStructure(VM& vm, JSValue prototype)
    {
        return Structure::create(vm, nullptr, prototype, TypeInfo(GlobalObjectType, StructureFlags), info());
    }

private:
    QGlobal(VM& vm, Structure* s) : Base(vm, s, table()) { }

    static const GlobalObjectMethodTable* table()
    {
        static constexpr GlobalObjectMethodTable t {
            &supportsRichSourceInfo, &shouldInterruptScript, &javaScriptRuntimeFlags, &shouldInterruptScriptBeforeTimeout,
            nullptr, &importModule_, &resolve_, &fetch_, &meta_, nullptr,
            &rejection_, &report_, &currentScriptExecutionOwner, &scriptExecutionStatus,
            &reportViolationForUnsafeEval, nullptr, nullptr, nullptr, &codeForEval, &canCompileStrings, &trustedScriptStructure,
        };
        return &t;
    }

    static void report_(JSGlobalObject*, Exception*) { }

    static void rejection_(JSGlobalObject* g, JSPromise* p, JSPromiseRejectionOperation op)
    {
        if (!g_hooks || !g_hooks->rejection) return;
        g_hooks->rejection(toRef(g), toRef(p), toRef(g, p->result()), op == JSPromiseRejectionOperation::Handle);
    }

    static JSPromise* importModule_(JSGlobalObject* g, JSModuleLoader*, JSString* nameValue, RefPtr<ScriptFetchParameters> fp, const SourceOrigin& so, bool deferred)
    {
        VM& vm = g->vm();
        auto scope = DECLARE_THROW_SCOPE(vm);
        auto spec = nameValue->value(g);
        if (scope.exception()) [[unlikely]] {
            auto* p = JSPromise::create(vm, g->promiseStructure());
            return p->rejectWithCaughtException(vm, scope);
        }
        auto referrer = from_std(so.url().isValid() || so.url().string().isEmpty() ? to_std(so.url().string()) : to_std(so.url().string()));
        auto* r = JSC::importModule(g, Identifier::fromString(vm, spec), Identifier::fromString(vm, referrer), WTF::move(fp), nullptr, deferred);
        if (scope.exception()) [[unlikely]] {
            auto* p = JSPromise::create(vm, g->promiseStructure());
            return p->rejectWithCaughtException(vm, scope);
        }
        return r;
    }

    static Identifier resolve_(JSGlobalObject* g, JSModuleLoader*, JSValue keyValue, JSValue referrerValue, RefPtr<ScriptFetcher>, bool)
    {
        VM& vm = g->vm();
        auto scope = DECLARE_THROW_SCOPE(vm);
        const Identifier key = keyValue.toPropertyKey(g);
        RETURN_IF_EXCEPTION(scope, { });
        if (key.isSymbol()) return key;
        String referrer;
        if (referrerValue.isString()) referrer = asString(referrerValue)->value(g);
        else if (!referrerValue.isUndefinedOrNull()) referrer = referrerValue.toWTFString(g);
        RETURN_IF_EXCEPTION(scope, { });
        std::string out, err;
        if (!g_hooks->resolve(toRef(g), to_std(key.string()), name_of_url(referrer), out, err)) {
            throwException(g, scope, createError(g, from_std(err.empty() ? "could not resolve module" : err)));
            return { };
        }
        return Identifier::fromString(vm, from_std(out));
    }

    static JSPromise* fetch_(JSGlobalObject* g, JSModuleLoader*, JSValue key, const String&, RefPtr<ScriptFetchParameters>, RefPtr<ScriptFetcher>)
    {
        VM& vm = g->vm();
        JSPromise* p = JSPromise::create(vm, g->promiseStructure());
        auto scope = DECLARE_THROW_SCOPE(vm);
        String k = key.toWTFString(g);
        RETURN_IF_EXCEPTION(scope, p->rejectWithCaughtException(vm, scope));
        std::string src, err;
        if (!g_hooks->fetch(toRef(g), to_std(k), src, err)) {
            p->reject(vm, createError(g, from_std(err.empty() ? "could not load module" : err)));
            return p;
        }
        auto sc = SourceCode(StringSourceProvider::create(from_std(src), SourceOrigin { URL({ }, makeString("qjs:"_s, k)) }, String(k),
                                                          SourceTaintedOrigin::Untainted, TextPosition(), SourceProviderSourceType::Module));
        scope.release();
        p->resolve(g, vm, JSSourceCode::create(vm, WTF::move(sc)));
        return p;
    }

    static JSObject* meta_(JSGlobalObject* g, JSModuleLoader*, JSValue key, JSModuleRecord*, RefPtr<ScriptFetcher>)
    {
        VM& vm = g->vm();
        auto scope = DECLARE_THROW_SCOPE(vm);
        JSObject* o = constructEmptyObject(vm, g->nullPrototypeObjectStructure());
        String k = key.toWTFString(g);
        RETURN_IF_EXCEPTION(scope, nullptr);
        if (g_hooks->meta) g_hooks->meta(toRef(g), to_std(k), toRef(o));
        return o;
    }
};
const ClassInfo QGlobal::s_info = { "global"_s, &JSGlobalObject::s_info, nullptr, nullptr, CREATE_METHOD_TABLE(QGlobal) };

void qg_init(const QGHooks *hooks) { g_hooks = hooks; }

JSGlobalContextRef qg_new_context(JSContextGroupRef group)
{
    VM& vm = *toJS(group);
    JSLockHolder locker(vm);
    QGlobal* g = QGlobal::create(vm, QGlobal::createStructure(vm, jsNull()));
    JSGlobalContextRef ref = toGlobalRef(g);
    return JSGlobalContextRetain(ref);
}

static JSGlobalObject* global_of(JSContextRef ctx) { return toJS(ctx); }

JSObjectRef qg_load_module(JSContextRef ctx, const std::string &name, JSValueRef *exc)
{
    JSGlobalObject* g = global_of(ctx);
    VM& vm = g->vm();
    JSLockHolder locker(vm);
    auto scope = DECLARE_TOP_EXCEPTION_SCOPE(vm);
    JSPromise* p = loadAndEvaluateModule(g, from_std(name), nullptr, nullptr);
    if (scope.exception()) {
        if (exc) *exc = toRef(g, scope.exception()->value());
        scope.clearException();
        return nullptr;
    }
    return toRef(p);
}

JSObjectRef qg_import(JSContextRef ctx, const std::string &name, const std::string &referrer, JSValueRef *exc)
{
    JSGlobalObject* g = global_of(ctx);
    VM& vm = g->vm();
    JSLockHolder locker(vm);
    auto scope = DECLARE_TOP_EXCEPTION_SCOPE(vm);
    JSPromise* p = JSC::importModule(g, Identifier::fromString(vm, from_std(name)), Identifier::fromString(vm, from_std(referrer)), nullptr, nullptr, false);
    if (scope.exception()) {
        if (exc) *exc = toRef(g, scope.exception()->value());
        scope.clearException();
        return nullptr;
    }
    return toRef(p);
}

bool qg_check_module(JSContextRef ctx, const std::string &name, const std::string &src, std::string &err)
{
    JSGlobalObject* g = global_of(ctx);
    VM& vm = g->vm();
    JSLockHolder locker(vm);
    auto sc = SourceCode(StringSourceProvider::create(from_std(src), SourceOrigin { URL({ }, makeString("qjs:"_s, from_std(name))) }, from_std(name),
                                                      SourceTaintedOrigin::Untainted, TextPosition(), SourceProviderSourceType::Module));
    ParserError error;
    if (checkModuleSyntax(g, sc, error)) return true;
    err = to_std(error.message());
    return false;
}

int qg_promise_state(JSContextRef ctx, JSObjectRef promise, JSValueRef *result)
{
    JSGlobalObject* g = global_of(ctx);
    JSLockHolder locker(g->vm());
    JSPromise* p = dynamicDowncast<JSPromise>(toJS(promise));
    if (!p) return -1;
    if (result) *result = toRef(g, p->result());
    switch (p->status()) {
    case JSPromise::Status::Pending: return 0;
    case JSPromise::Status::Fulfilled: return 1;
    default: return 2;
    }
}

void qg_drain(JSContextRef ctx)
{
    JSGlobalObject* g = global_of(ctx);
    VM& vm = g->vm();
    JSLockHolder locker(vm);
    vm.drainMicrotasks();
}

std::string qg_current_script(JSContextRef)
{
    return std::string();
}

void qg_gc(JSContextRef ctx)
{
    JSGlobalObject* g = global_of(ctx);
    VM& vm = g->vm();
    JSLockHolder locker(vm);
    vm.heap.collectNow(Synchronousness::Sync, CollectionScope::Full);
    vm.heap.sweepSynchronously();
}
