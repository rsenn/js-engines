/* classes with exotic methods, one binary for qjsm and the N-API adapter
   (exotic.mjs). List answers indexes and "length" from C, Trap has the get,
   set and has hooks, Fun is callable and exotic */
#include <quickjs.h>
#include <stdio.h>
#include <string.h>

#define MAXITEMS 8

typedef struct {
  int n, items[MAXITEMS];
} List;

static JSClassID list_id, trap_id, fun_id;
static int finalized;

/* "3" -> 3, -1 for a name that is no index */
static int
index_of(JSContext* ctx, JSAtom atom) {
  int i = -1;
  const char* s = JS_AtomToCString(ctx, atom);
  char c;

  if(!s)
    return -1;

  if(sscanf(s, "%d%c", &i, &c) != 1)
    i = -1;

  JS_FreeCString(ctx, s);
  return i;
}

static int
name_is(JSContext* ctx, JSAtom atom, const char* name) {
  const char* s = JS_AtomToCString(ctx, atom);
  int r = s && !strcmp(s, name);

  if(s)
    JS_FreeCString(ctx, s);

  return r;
}

static int
list_get_own_property(JSContext* ctx, JSPropertyDescriptor* d, JSValueConst obj, JSAtom atom) {
  List* l = JS_GetOpaque(obj, list_id);
  int i = index_of(ctx, atom), v, flags = JS_PROP_CONFIGURABLE | JS_PROP_ENUMERABLE | JS_PROP_WRITABLE;

  if(!l)
    return 0;

  if(name_is(ctx, atom, "boom")) {
    JS_ThrowRangeError(ctx, "boom");
    return -1;
  }

  if(i >= 0 && i < l->n) {
    v = l->items[i];
  } else if(name_is(ctx, atom, "length")) {
    v = l->n;
    flags = JS_PROP_CONFIGURABLE;
  } else {
    return 0;
  }

  if(d) {
    d->flags = flags;
    d->value = JS_NewInt32(ctx, v);
    d->getter = d->setter = JS_UNDEFINED;
  }

  return 1;
}

static int
list_get_own_property_names(JSContext* ctx, JSPropertyEnum** ptab, uint32_t* plen, JSValueConst obj) {
  List* l = JS_GetOpaque(obj, list_id);
  uint32_t i, n = l ? l->n : 0;
  JSPropertyEnum* tab = js_malloc(ctx, sizeof(*tab) * (n + 1));

  if(!tab)
    return -1;

  for(i = 0; i < n; i++)
    tab[i].atom = JS_NewAtomUInt32(ctx, i);

  tab[n].atom = JS_NewAtom(ctx, "length");
  *ptab = tab;
  *plen = n + 1;
  return 0;
}

static int
list_delete_property(JSContext* ctx, JSValueConst obj, JSAtom atom) {
  List* l = JS_GetOpaque(obj, list_id);
  int i = index_of(ctx, atom);

  if(!l || i < 0 || i >= l->n)
    return 1;

  memmove(&l->items[i], &l->items[i + 1], sizeof(int) * (--l->n - i));
  return 1;
}

/* indexes go to the C array, anything else becomes a real property */
static int
list_define_own_property(JSContext* ctx,
                         JSValueConst obj,
                         JSAtom atom,
                         JSValueConst val,
                         JSValueConst getter,
                         JSValueConst setter,
                         int flags) {
  List* l = JS_GetOpaque(obj, list_id);
  int i = index_of(ctx, atom);

  if(l && i >= 0 && i <= l->n && i < MAXITEMS && (flags & JS_PROP_HAS_VALUE)) {
    if(JS_ToInt32(ctx, &l->items[i], val))
      return -1;

    if(i == l->n)
      l->n++;

    return 1;
  }

  return JS_DefineProperty(ctx, obj, atom, val, getter, setter, flags | JS_PROP_NO_EXOTIC);
}

static JSValue
trap_get_property(JSContext* ctx, JSValueConst obj, JSAtom atom, JSValueConst receiver) {
  JSValue r;
  const char* s;

  if(name_is(ctx, atom, "self"))
    return JS_DupValue(ctx, obj);

  if(name_is(ctx, atom, "receiver"))
    return JS_DupValue(ctx, receiver);

  if(name_is(ctx, atom, "boom"))
    return JS_ThrowRangeError(ctx, "boom");

  /* an index is a tagged atom, and its value is a string */
  if(atom & (1u << 31)) {
    r = JS_AtomToValue(ctx, atom);
    int string = JS_IsString(r);
    JS_FreeValue(ctx, r);
    return JS_NewString(ctx, string ? "int atom, string value" : "int atom, other value");
  }

  if(!(s = JS_AtomToCString(ctx, atom)))
    return JS_EXCEPTION;

  r = JS_NewString(ctx, s);
  JS_FreeCString(ctx, s);
  return r;
}

/* "ro" is refused, everything else is stored under "_" + name */
static int
trap_set_property(JSContext* ctx, JSValueConst obj, JSAtom atom, JSValueConst val, JSValueConst receiver, int flags) {
  char name[64];
  const char* s;

  if(name_is(ctx, atom, "ro"))
    return 0;

  if(!(s = JS_AtomToCString(ctx, atom)))
    return -1;

  snprintf(name, sizeof(name), "_%s", s);
  JS_FreeCString(ctx, s);
  return JS_DefinePropertyValueStr(ctx, obj, name, JS_DupValue(ctx, val), JS_PROP_C_W_E | JS_PROP_NO_EXOTIC);
}

static int
trap_has_property(JSContext* ctx, JSValueConst obj, JSAtom atom) {
  return name_is(ctx, atom, "yes");
}

static JSClassExoticMethods list_exotic = {
    .get_own_property = list_get_own_property,
    .get_own_property_names = list_get_own_property_names,
    .delete_property = list_delete_property,
    .define_own_property = list_define_own_property,
};

static JSClassExoticMethods trap_exotic = {
    .get_property = trap_get_property,
    .set_property = trap_set_property,
    .has_property = trap_has_property,
};

static void
list_finalizer(JSRuntime* rt, JSValue val) {
  js_free_rt(rt, JS_GetOpaque(val, list_id));
  finalized++;
}

static JSValue
object_for(JSContext* ctx, JSValueConst new_target, JSClassID id) {
  JSValue obj, proto = JS_GetPropertyStr(ctx, new_target, "prototype");

  if(JS_IsException(proto))
    return proto;

  obj = JS_NewObjectProtoClass(ctx, proto, id);
  JS_FreeValue(ctx, proto);
  return obj;
}

static JSValue
list_ctor(JSContext* ctx, JSValueConst new_target, int argc, JSValueConst argv[]) {
  JSValue obj;
  List* l = js_mallocz(ctx, sizeof(*l));

  if(!l)
    return JS_EXCEPTION;

  while(l->n < argc && l->n < MAXITEMS && !JS_ToInt32(ctx, &l->items[l->n], argv[l->n]))
    l->n++;

  obj = object_for(ctx, new_target, list_id);

  if(JS_IsException(obj))
    js_free(ctx, l);
  else
    JS_SetOpaque(obj, l);

  return obj;
}

/* a prototype method: needs the opaque pointer of the Proxy */
static JSValue
list_sum(JSContext* ctx, JSValueConst this_val, int argc, JSValueConst argv[]) {
  int i, sum = 0;
  List* l = JS_GetOpaque2(ctx, this_val, list_id);

  if(!l)
    return JS_EXCEPTION;

  for(i = 0; i < l->n; i++)
    sum += l->items[i];

  return JS_NewInt32(ctx, sum);
}

static JSValue
trap_ctor(JSContext* ctx, JSValueConst new_target, int argc, JSValueConst argv[]) {
  return object_for(ctx, new_target, trap_id);
}

static JSValue
fun_call(JSContext* ctx, JSValueConst func, JSValueConst this_val, int argc, JSValueConst argv[], int flags) {
  return JS_NewInt32(ctx, argc);
}

static int
fun_get_own_property(JSContext* ctx, JSPropertyDescriptor* d, JSValueConst obj, JSAtom atom) {
  if(!name_is(ctx, atom, "virtual"))
    return 0;

  if(d) {
    d->flags = JS_PROP_ENUMERABLE;
    d->value = JS_NewInt32(ctx, 42);
    d->getter = d->setter = JS_UNDEFINED;
  }

  return 1;
}

static JSClassExoticMethods fun_exotic = {.get_own_property = fun_get_own_property};

static JSValue
make_fun(JSContext* ctx, JSValueConst this_val, int argc, JSValueConst argv[]) {
  return JS_NewObjectProtoClass(ctx, argv[0], fun_id);
}

static JSValue
get_finalized(JSContext* ctx, JSValueConst this_val, int argc, JSValueConst argv[]) {
  return JS_NewInt32(ctx, finalized);
}

static JSClassDef list_class = {"List", .finalizer = list_finalizer, .exotic = &list_exotic};
static JSClassDef trap_class = {"Trap", .exotic = &trap_exotic};
static JSClassDef fun_class = {"Fun", .call = fun_call, .exotic = &fun_exotic};

static void
add_class(JSContext* ctx, JSModuleDef* m, JSClassID* id, JSClassDef* def, JSCFunction* ctor, const char* name) {
  JSValue proto = JS_NewObject(ctx), c = JS_NewCFunction2(ctx, ctor, name, 0, JS_CFUNC_constructor, 0);

  JS_NewClassID(id);
  JS_NewClass(JS_GetRuntime(ctx), *id, def);

  if(*id == list_id)
    JS_SetPropertyStr(ctx, proto, "sum", JS_NewCFunction(ctx, list_sum, "sum", 0));

  JS_SetConstructor(ctx, c, proto);
  JS_SetClassProto(ctx, *id, proto);
  JS_SetModuleExport(ctx, m, name, c);
}

static int
init(JSContext* ctx, JSModuleDef* m) {
  add_class(ctx, m, &list_id, &list_class, list_ctor, "List");
  add_class(ctx, m, &trap_id, &trap_class, trap_ctor, "Trap");
  JS_NewClassID(&fun_id);
  JS_NewClass(JS_GetRuntime(ctx), fun_id, &fun_class);
  JS_SetModuleExport(ctx, m, "fun", JS_NewCFunction(ctx, make_fun, "fun", 1));
  JS_SetModuleExport(ctx, m, "finalized", JS_NewCFunction(ctx, get_finalized, "finalized", 0));
  return 0;
}

JSModuleDef*
js_init_module(JSContext* ctx, const char* module_name) {
  JSModuleDef* m;

  if(!(m = JS_NewCModule(ctx, module_name, init)))
    return 0;

  JS_AddModuleExport(ctx, m, "List");
  JS_AddModuleExport(ctx, m, "Trap");
  JS_AddModuleExport(ctx, m, "fun");
  JS_AddModuleExport(ctx, m, "finalized");
  return m;
}
