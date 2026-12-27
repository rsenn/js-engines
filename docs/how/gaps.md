# Known gaps

| Feature | SpiderMonkey | V8 | JavaScriptCore | N-API (Bun, Node, Deno) |
|---|---|---|---|---|
| QuickJS bytecode and object serialization | no | no | no | no |
| `os.Worker` | no | no | no | no |
| interrupt handler | partly | no | no | no |
| memory statistics | no | no | no | no |
| `JS_DetachArrayBuffer` | yes | yes | no | yes |
| exotic classes | yes | yes | partly | partly |
| `JS_Eval` of a module, `JS_EvalFunction` | yes | yes | yes | no |
| `JS_LoadModule` | yes | yes | yes | yes |
| bigints beyond 64 bits passed through C | | | | no |

An empty cell has not been recorded either way. "Partly" on JavaScriptCore: no `define_own_property` hook and no
symbol property names. On N-API: no prototype or extensibility hooks,
virtual properties are always configurable. An interrupt handler on SpiderMonkey is
registered but called only when the engine interrupts itself.

A missing function makes a module fail when it is loaded (`undefined symbol`). A function that exists but cannot
work throws when it is called, or does nothing: the interrupt handler on V8 and JavaScriptCore is accepted and
never called.

## Limits of all wrappers

- A native function call passes on at most 32 arguments.
- One runtime per process.
- Atoms are never freed.
