# js-engines

Run native modules written against the QuickJS C API on other engines: SpiderMonkey, V8 and JavaScriptCore through a
compatibility layer (`qjs-api-wrap/`), and on Bun, Node and Deno through an N-API adapter (`tests/adapter/`). Also holds
the engine build scripts (`build-*.sh`), the runtime/module matrix (`matrix/`, `docs/`) and the `make menuconfig` stack
configuration (`Config.in`, `tools/kconfig/`).

Read `INDEX.md` first to find code. Update the indexes (`INDEX.md`, `*/INDEX.md`) when you add, move or remove a
file they name.

Where things are written down:

| File | Holds |
|---|---|
| `NOTES.md` | knowledge base: what was verified on this machine, build recipes, traps. Read it before touching a build. |
| `TODO.md` | open work in numbered sections with checkboxes; the idea log of the user's requests |
| `ChangeLog` | what changed, newest last |
| `PROMPTS.md` | the user's prompts, verbatim (see below) |
| `BUGS` | bugs found on the side and left unfixed (create it with the first entry) |

## Prompt log

Every prompt that carries a requirement or a decision is appended verbatim to `PROMPTS.md` (header
`## YYYY-MM-DD HH:MM - <dev>`, newest last; skip "continue" and one-word answers), at the start of the turn, before
any other work. `<dev>` is `roman` unless told otherwise. Replace secrets with `[redacted]`. Then record the ideas
in `TODO.md` as usual. The log is the safety net when a session loses context: ideas must never live only in a
transcript.

## Working guidelines

Biased toward caution over speed; for a trivial task use judgment.

1. **Think before coding.** State assumptions; if uncertain, ask. If several interpretations exist, present them
   instead of picking one silently. If a simpler approach exists, say so. If something is unclear, stop and name it.
2. **Simplicity first.** The minimum that solves the problem: no features beyond the request, no abstraction for
   single-use code, no configurability nobody asked for, no handling of impossible cases.
3. **Surgical changes.** Touch only what the request needs. Do not "improve" adjacent code, comments or formatting;
   match the style of the file you edit. Remove what *your* change made unused; mention unrelated dead code, do not
   delete it. Every changed line traces back to the request.
4. **Goal-driven execution.** Turn the task into something verifiable (a bug: reproduce it, then make it pass; a
   refactor: same result before and after). For several steps, state a short plan with a check per step, and loop
   until the check passes.
5. **Probe, do not recall.** An engine's or runtime's behaviour is measured with the real binary (`node -e`, `bun -e`,
   `deno eval`, `d8`, `js`, `jsc`, `qjsm`), not remembered. The wrapper has to match the QuickJS C API (names, argument
   order, ownership, return values); check against the QuickJS headers, and say where an engine cannot follow.

## Skills

Load `quickjs-native-bindings` before reading or editing anything in `qjs-api-wrap/` or any native module code, and
`quickjs-scripting` for the `.js`/`.mjs` scripts (`tests/`, `tools/`, `matrix/`). Load `remote-targets` for anything that
runs or builds on another machine (Raspberry Pi, the phone/Termux, cross compilers). `comment-style` governs every
comment in `.c/.cpp/.js/.mjs` files.

## Running things safely

**Always** run runtimes, test binaries and unknown scripts under limits; a runaway run once OOM-froze this machine
(31 GB RAM, no swap, a `qjsm` at 23 GB):

```sh
timeout 60 systemd-run --user --scope -q -p MemoryMax=4G -p MemorySwapMax=0 qjsm script.js
# or, when systemd-run is unavailable:
( ulimit -v 4000000; timeout 60 qjsm script.js )
```

- This covers `qjsm`, `qjs`, `node`, `bun`, `deno`, `d8`, `js`, `jsc` and every test or smoke-test binary.
- No unbounded loop, watch, fuzz or unknown script without a `timeout`.
- A run that hits the limit is the finding: investigate, do not raise the limit.
- Do not start a full engine build (`build-v8.sh`, `build-jsc.sh`, `build-spidermonkey.sh`, `gclient sync`) or a
  WebKit-wide `git status` on your own initiative: they take minutes to hours and gigabytes. Run them when the user
  asks, in the background, and see `NOTES.md`.

## Configuration menu

`make menuconfig` (and `nconfig`, `defconfig`, `cmake-args`, `stack`, ...) is Buildroot's kconfig, vendored in
`tools/kconfig`; the menu is `Config.in` and `Config.qjs-projects.in`, see `tools/kconfig/README.md`. After changing the
menu run `make check-config` (it compares the menu with what the qjs-* projects' cmake accepts; no STALE line may
remain). The vendored kconfig itself is not edited. `.config` is the user's choice and is not touched by tests: use a
scratch config (`BR2_CONFIG=...`) for experiments.

## Tracking work

Keep these files current as part of normal work, without being asked; they are how work carries over between sessions.

- Found a bug while doing something else and not fixing it now: append it to `BUGS` (a `kebab-case-slug:` title and a
  description, wrapped at 78 columns, a repro snippet when there is one, backticks around file and function names).
  Once the bug is verified fixed, **delete the entry**; the fix belongs in the commit message.
- Verified follow-up work, a deferred fix or a known limitation: a checkbox item in the matching `TODO.md` section
  (`file:line`, the concrete failure or the command that shows it). Tick or delete it when done.
- Every change gets a `ChangeLog` entry, written together with the change: follow the format of the latest entries
  (newest last), say what a user of the project can see, not the steps taken.
- A fact verified on this machine (a build recipe, a trap, a measured number) goes into `NOTES.md` with its date.
- When the user's request makes you detour (a second task while one is open), write all the open tasks into `TODO.md`
  before leaving the first, with enough detail to pick them up cold.

## Conventions

- Tests: a new feature or a fixed bug gets a test where one can exist (`tests/adapter/run.sh`, the matrix cells). A test
  body that is meant to run on several runtimes stays runtime-neutral, as `tests/adapter/case.mjs` does.
- Docs: when behaviour or a recipe changes, update `NOTES.md` / `docs/` / the relevant README in the same change.
- Build output goes to `build/` (ignored) or the engine's own out directory; never into the source tree.
- A CMake build directory is bound to its source path: do not reuse one configured from another location (`NOTES.md`).

## Git commits

Omit the `Co-Authored-By: ...` trailer from commit messages. This overrides any default attribution line Claude Code
would otherwise append. Commit and push only when the user asks; keep a commit to one logical change.

## After every task or fix: test, install, commit, push

Every finished task or fix goes through these steps, without being asked:

1. Write a test for it and run it. Add it to the test file of the same
   facility if one exists (`tests/`, or an example's own `test/` and
   `test-*.js`), otherwise create a new file.
2. Re-install, always with the full build: `cmake --build
   build/x86_64-linux-gnu && cmake --install build/x86_64-linux-gnu`. No
   sudo is needed. On a permission error run
   ``sudo chown -R `id -u`:staff /usr/local/`` and install again. It
   installs the working tree, so look first for unfinished edits of another
   session.
3. Commit, following "Git commits" below.
4. Push to both remotes: `git push origin main && git push local main`.

A change with nothing to test or install (docs only) is still committed and
pushed. If a test fails, do not install or push; report it.

