# Landscape: explorers, fiddles and analysis tools (2026-11-18)

Purpose: know what exists before building the js-engines explorer (TODO section 8), find unique features worth copying, and
find the gap we fill. **Verification marks:** `[S]` = confirmed by a web search result in this session (link given),
`[K]` = from general knowledge, NOT verified this session (check the site before relying on it).
The searches returned thin results for several tools, so treat `[K]` entries as leads.

## A. Compiler-Explorer class (source in, what the machine does out)

| Tool | Feature set | Unique / worth copying |
|---|---|---|
| [Compiler Explorer (godbolt)](https://godbolt.org) | many compilers/languages, assembly with source-line colouring, execute the program, tools (llvm-mca, opt pipeline), diff view, shared short links, public API, private/local instance `[S]` ([FOSDEM 2024 slides](https://archive.fosdem.org/2024/events/attachments/fosdem-2024-2759-what-can-compiler-explorer-do-for-gcc/slides/22603/What_can_Compiler_Explorer_do_for_GCC_WyaJj0f.pdf), [Arm MCA guide](https://learn.arm.com/learning-paths/cross-platform/mca-godbolt/mca_on_godbolt/)) | layout of panes you can multiply (editor, output, tool, diff); the API and short links; libraries picker; the sponsor model. No JavaScript engines (`[S]`: language list shows none) |
| [LLVM Explorer](https://pypi.org/project/llvm-explorer/0.10.0/) | browser-only (no server): C, C++, LLVM IR, MLIR; AST, IR before/after passes, analysis, function graphs, assembly; user-chosen pass pipeline `[S]` | everything runs client side: no abuse problem, no server cost (cf. our wasm sandbox idea, 8.9) |
| Rust Playground | build/run/test Rust, view assembly, LLVM IR, MIR, WASM; Miri, Clippy, rustfmt, crates from a fixed list `[S]` for asm/IR, `[K]` for the rest | a fixed, curated crate set instead of arbitrary installs: the same "predefined server-side" policy as our abuse policy (8.3) |
| [SharpLab](https://wiert.me/2024/05/08/sharplab-io-ashmind-sharplab-net-language-playground/) | .NET: C#/VB/F#, shows lowered C#, IL, JIT assembly, AST; experimental execution with limits `[S]` | shows the *intermediate lowering steps* of the language, not only the final asm |
| [Quick Bench](https://github.com/FredTingaud/quick-bench-front-end) | micro benchmark of two or more C++ snippets (Google Benchmark API) with charts; sibling Build Bench compares build times across compilers `[S]` | comparison of variants as the primary view; results as a shareable chart |
| Alive2 explorer | verifies that an LLVM optimization is correct, pre/post IR `[S]` (search summary) | analysis of *correctness*, not output |
| V8 [bytecode-explorer](https://github.com/v8-disassembler/bytecode-explorer) | "Compiler Explorer" for V8 Ignition bytecode, code left, bytecode with comments right; minimal subset only, last update Dec 2021 `[S]` | proves the JS-engine explorer niche is empty: the only attempt is a stale toy |
| Dogbolt (decompiler explorer) | upload a binary, see the output of several decompilers side by side `[K]` | N engines/tools on one input, results side by side: exactly our "same snippet on N runtimes" |
| Enzyme Explorer (MIT) | compile with automatic differentiation, view LLVM/asm `[S]` (search listing) | a research tool delivered as an explorer: the form is reusable |

## B. Fiddles and playgrounds (edit, run, share)

| Tool | Feature set | Unique / worth copying |
|---|---|---|
| JSFiddle | HTML/CSS/JS panes plus result, external resources, collab, ads unless Pro `[S]` ([roundup](https://playcode.io/blog/best-react-online-editor-2026)) | the original 4-pane layout; fast bug-repro sharing |
| CodePen | front-end demos, community, "Pens" gallery; 2.0 reported to add multi-file projects and npm in package.json `[S]`, single source, unverified | social/gallery discovery, embeddable pens |
| [StackBlitz](https://developer.stackblitz.com/platform/webcontainers/) | runs Node in the tab via WebContainers (WASM + virtual FS + network shim); needs SharedArrayBuffer/cross-origin isolation; no native binaries/modules unless WASM ports `[S]` | no server at all for Node projects. Its limit (no native modules) is precisely what our N-API/wasm cells add |
| CodeSandbox | full-stack cloud sandboxes, PR previews, team review `[S]` (roundup) | server-side VMs per project (`[K]` microVM snapshots): the heavy-server alternative |
| Replit | multi-language backends, AI code generation `[S]` (roundup) | persistent workspaces and deploy |
| JS Bin | collaborative debugging, console panel `[S]` (roundup) | live-reloading console pane next to the editor |
| MDN Playground / PlayCode | documentation-led experiments / quick prototypes `[S]` (roundup) | examples tied to docs |
| TypeScript Playground, Babel REPL, Svelte REPL, Vue SFC Playground | show the transformed output next to the input, config toggles in the URL `[K]` | "compiler output" panes for JS tooling; state in the URL hash |
| Cloudflare Workers Playground, Deno Deploy playground | edit a worker, preview and devtools next to it, deploy `[K]` | edge runtime semantics shown in the playground; a **real runtime** behind a fiddle, as ours |
| RunKit, Val Town, Observable | notebooks on a real Node/server, npm packages preinstalled, reactive cells `[K]` | server-side execution with a package set, shareable notebooks |

## C. Engineering / analysis tools (understand what code does)

| Tool | Feature set | Unique / worth copying |
|---|---|---|
| [Python Tutor](https://pythontutor.com/) | step-by-step visual debugger: variables, objects, pointers, stack frames; Python, Java, C, C++, JavaScript; runtime cap because it runs on the server `[S]` | stepping with a drawn memory/stack model; the free-tier runtime cap is the same abuse trade-off as ours |
| [regex101](https://regex101.com/) | regex tester/debugger for several flavours, backtracking debugger, explanation, export of matches `[S]` | flavour (= engine) switch on the same input, explanation pane |
| [Firefox Profiler](https://hacks.mozilla.org/?p=46178) | call tree, stack chart, flame graph, reads other profilers' JSON, filter/zoom state in a shareable URL `[S]` | upload-and-share profiles; URL carries the view state |
| [speedscope](https://tessl.io/registry/tessl/npm-speedscope) | flame graph viewer for large profiles, auto-detects Chrome/Firefox/perf/collapsed formats `[S]` | one viewer, many input formats: our profile pane can reuse it instead of writing one |
| [Perfetto UI](https://perfetto.dev/docs/getting-started/other-formats) | timeline of huge traces, opens Chrome and Firefox profiler JSON, SQL queries over traces `[S]` | SQL over trace data (call trace/metrics queries) |
| AST Explorer | parse with many parsers, view/tree-walk the AST, run codemods/transforms `[K]` | parser switch and live transform |
| jsbench.me / jsPerf-style | JS micro benchmarks, comparison of snippets in the visitor's browser `[K]` | runs in the user's engine; no server |
| Wokwi | in-browser simulator for microcontrollers/electronics `[K]` | simulation as the "output" pane; relevant to our PIC/firmware work |
| Algorithm Visualizer, Code Visualizer, JS execution visualizers | call stack / event loop / memory views for JS `[S]` ([search result](https://www.stacktools.in/js-execution-visualizer)) | event-loop and stack animations for teaching |
| Jupyter/Binder, Pyodide/Marimo | notebooks on server or compiled-to-wasm Python `[K]` | wasm Python is the same "server in the browser" idea as 8.9 |

## What the landscape shows (for js-engines)

1. **Nobody does JS engines.** The only JS-engine explorer found is a stale 2021 V8 bytecode toy `[S]`. Godbolt has no JS.
   Cross-engine comparison of one snippet (Dogbolt-style, `[K]` for Dogbolt) is the open slot.
2. **Nobody offers native modules in a fiddle.** StackBlitz states the limit explicitly (no native binaries) `[S]`;
   Replit/CodeSandbox get there by server VMs `[S]`. Our adapter/wasm cells give native-module isomorphism at fiddle cost.
3. **Profiling is a separate product everywhere** (Firefox Profiler, speedscope, Perfetto `[S]`). Reuse them (export a
   profile format they read, link or embed) instead of writing a viewer; add call trace/metrics panes on top.
4. **Abuse policy precedents:** Python Tutor caps runtime `[S]`; Rust Playground fixes the crate set `[K]`;
   LLVM Explorer avoids servers entirely `[S]`; StackBlitz runs client side `[S]`. Ours (predefined server features, reviewed
   subscriptions for custom server code, wasm sandbox) combines these.
5. **Features worth copying:** shareable short links with the whole state in the URL (godbolt, Firefox Profiler), multiple
   pane types per session, an HTTP API, diff view between two runs/targets, examples tied to docs, local/private instance
   (`docker run`), per-tool "Add tool" menu (analysis panes as plugins).

## Layout decided for our web UI (user, 2026-11-18)

```
+----------------+---------------------------------+-----------------------------+
| project /      |  editor (code, tabs)            |  output                     |
| examples tree  |                                 |  (console, result, canvas)  |
| (left)         |                                 |  + analysis tabs: profile,  |
|                |                                 |  call trace, metrics, diff  |
+----------------+---------------------------------+-----------------------------+
```

From the left: project/examples tree, edit pane with code, output window. Runtime/target selector and the Run/Share
controls sit in a top bar; analysis panes (8.7) are tabs of the output side, godbolt-style panes can be split later.
