# Plugins and bindings

Notes for Claude Code, loaded when working in this directory. The project's rules are in the root `CLAUDE.md`. Each language has its own notes in `plugins/<lang>/CLAUDE.md`.

**`plugins/<lang>/`** holds the plugins, built as `ugly_<lang>.so` and exporting `ugly_plugin_<lang>()`. Each one's `meson.build` appends to `plugins`, `plugin_dirs` and `test_plugins`, and is optional (`-D<lang>=`).

- In all seven bindings a method call on a foreign value is `ugly_invoke` (`obj.m(x)` on a proxy; an explicit `invoke` in Java and Haskell, which have no dynamic dot), so it uses the foreign language's receiver rules.

- Rule 7 is complete: an error whose payload comes home is raised as the original object (`throw_ugly_error`, `raise_ugly`).

## Bindings

**Bindings** (`plugins/<lang>/binding/`) compile the plugin's own source again with `-DUGLY_BINDING`, as the native module `ugly`: `luaopen_ugly`, `PyInit_ugly` via `pyinst.extension_module`, and Java's `JNI_OnLoad` in `libugly_jni.so` (.NET's is `Ugly.dll` itself, see `dotnet/`; Haskell's is `binding.c` inside `libugly_hs.so`, see `haskell/`). They link **no interpreter library**, because Debian's `python3` and `lua5.4` are statically linked and a second interpreter in the process would be fatal.

- On import, a binding calls `ugly_lang_register` (no dlopen) and `ugly_rt_attach` on the host interpreter. The Lua binding does it on the first use of `ugly` instead (`binding_attach`), on that thread, attaching the state's main thread: HAProxy loads states on its main thread and runs them on workers. Teardown is a `__gc` sentinel in Lua and `atexit` in Python.
- Every runtime, embedded or attached, preloads the same `ugly` module: `ugly.module(lang, name)`, `ugly.eval(lang, code)` and `ugly.globals(lang)` (all seven bindings, 2026-12-09: `ugly_rt_globals`; JS and Perl refuse their own, as for `module`), which use `ugly_rt_get`, plus `is_error`/`is_proxy` in Lua and `Error`/`Proxy`/`rethrow` in Python. `language(p)` and `traits(p)` (all seven bindings, libugly 2.9) are `ugly_handle_rt` and `ugly_describe` with `ugly_trait_name`, so the names are the core's; a non-foreign argument is refused.
- The Lua plugin keeps its runtime in the registry (`ugly.rt`), not `LUA_EXTRASPACE`, and converts on the `lua_State` it was given, so it works inside coroutines.
- A binding that asks a value's traits before an operation (to construct a class that can't be called: Java's `Foreign.call`, Perl's `&{}`, Python's `proxy_traits`) must not swallow `UGLY_ERR_INTERRUPTED` from that `ugly_describe`: every protocol call takes a pending interrupt, so it gives it back with `ugly_interrupt(ctx)` and the operation itself is refused. Without it, `interrupt-attach-java` hung 18 times in 20 (the loop's first call out lost the interrupt).
