# TODO

Open work, roughly in priority order within each section, with the reasons
behind each item; what's done is listed at the end. The contract,
[doc/contract.md](doc/contract.md), records every decision taken.

## Next steps (agreed 2026-12-14)

In this order:

1. **The plugin ABI out of tree** (Design questions), to decide before the
   next ABI bump: a `size` first in `ugly_plugin`, or "plugins ship with the core"
   written in the contract.
2. **The bash builtin, to a release** (Embedding in real hosts): the cheap
   fixes from the 2026-12-13 review (output lost when a function prints
   then fails, a sparse array's two lengths, `-n` past 64 bits), `-L`
   building the language's own list, installing it, the Docker image, a
   user guide. `@name`, `-H` and handles through bash wait for someone to
   ask. To settle first: **the builtin and the script interpreter are both
   named `ugly`** (found 2026-12-18). In a shell with the builtin enabled,
   `ugly script.ugly` is the builtin, not `<prefix>/bin/ugly`; a script
   run by its `#!` line isn't affected. One is renamed, or the builtin
   runs a script when its first argument is a file: for the author to
   choose.
3. **Lua 5.1 / LuaJIT** (Embedding in real hosts): the motivating case
   again, for OpenResty and Neovim. Ruby is the cheaper alternative.

Not now: deferred release as the core's default (the bug it prevents bit
once, in JS, and is fixed), the other languages, and everything under
"Parked".

## Embedding in real hosts

The motivating case: an application with Lua built in (HAProxy,
nginx/OpenResty, Neovim, Wireshark, game engines), with the logic you need
already written in Python. HAProxy works, in both of its Lua modes
([examples/haproxy/](examples/haproxy/)).

- [ ] **Lua 5.1 / LuaJIT**: OpenResty, Neovim, many games. A bigger API gap
  than 5.3 was (no integers, `lua_pcall` and registry differences,
  `luaL_setfuncs`), but it reaches the most embedded Luas. One Lua per
  process: it would be another `-Dlua_version`, and another binding.
- [ ] **The bash builtin** (prototype, [examples/bash/](examples/bash/),
  2026-12-12): `enable -f ugly.so ugly`, then `ugly [-v VAR | -a ARRAY | -A
  ASSOC] [-m MODULE] [-lnL] LANG CODE [ARG...]`. CODE's value is called
  with the arguments (an expression's value, a lambda, is kept for the next
  call, up to 64 of them; a name is looked up each time, as it can be
  defined again); `-l` adds stdin's lines,
  `-n` makes numbers numbers, and `-L` passes one list, so
  `grep ... | ugly -lnL py sum` sums. A boolean result is the exit status.
  About 9 µs a call against about 11 ms for `python3 -c`. A subshell is a
  fork: Python, Lua, JS and Perl carry on in it, while a JVM, a CLR or GHC
  the shell started before the fork is refused there and not shut down at
  its exit (one the subshell starts is its own). C# and Haskell have no
  eval: `-m` reaches a module's functions (Haskell's built as a module
  library: `seq 1 10 | ugly -lnL -m Stats hs total`).
  The shell is a language too (`bash_plugin.c`, attach only, compiled into
  the builtin): each language has `bash`, whose variables are members
  (arrays live, by name; assigning a list or a dict makes an array) and
  whose functions run in this shell, returning what they printed (a memfd
  on fd 1, as bash 5.3's `${ f; }`; null if nothing; a status other than 0
  raises). `exit` and `set -e` in a callback are caught at each call, unwind
  the languages between as an error, and are made again from the builtin's
  frame (`bash_rethrow`). All seven languages call back: Python, Lua, JS
  and Perl through `bash`, Java too (`bash.invoke("f", ...)`, declared in
  JShell, as Java has no globals), and
  C# and Haskell (no eval, so no code of theirs from the builtin) given a
  bash function. Ctrl-C stops Python's and Perl's code (their own SIGINT
  handler, captured at first use, is in place while the builtin is in
  their code, and the shell's the rest of the time, shell code they call
  included), then reaches the shell; Lua, JS and Haskell are stopped
  through `ugly_interrupt`. Still to decide or do:
  - Ctrl-C for Java and C#: they have no interruption (Parked), so a loop
    of theirs runs to its end before the shell acts on the signal. Lua, JS
    and Haskell are stopped through `ugly_interrupt` (2026-12-18), which
    stops a loop but not a wait; Python's handler is only checked once
    control is back in Python, when it has called another language.
  - From the 2026-12-13 review, not fixed: the subshell check only knows
    the VMs the builtin started (not one Python started with
    `ugly.runtime("java")`); a function that prints then fails loses what
    it printed (`status` carries only the number); a sparse array is 6 long
    by index and 2 by iteration; `-n` makes an integer past 64 bits a
    float; `$1`, `$@` and `$?` are reached only by eval; nothing tests an
    interactive shell (job control, readline) with a JVM or a CLR loaded,
    bash 5.2 or 5.3, or the plugin's splice, set-index, delete and member
    names (the conformance suite can't attach to a shell).
  - Signals and threads: only the VMs' threads the builtin can see at a
    fork are made to block the shell's signals, so a signal bash has
    blocked between a thread's start and the next fork can still land
    there; and a host other than bash has the same problem and no such
    code (the core could hold a mask the host gives it while a runtime
    starts: not decided). What was fixed is under "Done".
  - Passing a foreign value through bash: it arrives as its text. A token
    the builtin would take back (`ugly py f "$obj"`) would make handles
    round-trip.
  - Predicates: a function's status is only a boolean where BOOL is wanted,
    which no binding asks for; `bash.f(...)` raises on 1.
  - Installing it (Debian's loadables live in `/usr/lib/bash`), in the
    Docker image too, a user guide, and whether it becomes `plugins/bash/`.
    Not before its name is settled: `ugly` is the script interpreter's
    too (Next steps, 2).
  - `-L` makes a core list, which Python sees as a proxy:
    `seq 1 10 | ugly -lnL py print` prints `<ugly.Proxy list>` (it iterates,
    sums and sorts, but has no text). Build the target language's own list
    instead, by eval of its empty one and `ugly_splice` (`[]` in Python, JS
    and Perl, `{}` in Lua, an `ArrayList` in Java; a core list for C# and
    Haskell, which have no eval).
  - `@name` arguments: a bash function as the argument, so C# and Haskell
    get one without another language between (`ugly -m conformance cs
    call_twice @double 5`). Behind a flag, so a literal `@x` stays a string.
  - `-H HINT`: call options' hint, to pick a Haskell instantiation or a Java
    overload (`ugly_call_opts`).
  - Haskell from the shell: under "Parked".

## Design questions (2026-11-27)

From a read of the design after the review, for consideration: none is
decided. Unlike the next section, the first would change what existing
plugins do.

Open by choice, to decide when they come up: `isa`, `can`, `DOES` and
`VERSION` on a Perl proxy are Perl's own; `bool()` of an empty foreign
sequence is false in Python; a member hides an entry of the same name in
Lua and JS.

- [ ] **Deferred release as the core's default.** Rule: `release` "must be
  safe to re-enter, or defer the work itself". JS got it wrong (a
  destructor re-entering inside QuickJS's collection), and the any-thread
  languages are always queued already. The core could queue every release
  that arrives while the home runtime is inside a call, and drain when the
  outermost call returns, as it enforces borrows instead of documenting
  them. Immediate release would be a capability: Perl needs it (decision
  12, `DESTROY` when the last reference goes).
- [ ] **No fourth thread mode before the races are closed.** Three exist
  (the owner's thread, `UGLY_CAP_ANY_THREAD`, host-serialized), the last on
  a promise the core can't check, and both of the core's races were
  here (`ugly_rt_get`, and deleting a shared runtime, both fixed). Worth
  a pass over §6 as one state machine, rather than as three relaxations.
- [ ] **The plugin ABI when plugins live out of tree.** An exact match and
  twin slots (`call` and `call_opts`) are right while all eight are built
  with the core. A plugin released on its own (Wasm, written in Rust)
  breaks at every bump: four in the first four days. Options: a `size` first in
  `ugly_plugin`, as `ugly_opts` has, with slots past it read as NULL; or
  keep the exact match and say that plugins ship with the core.

## The contract

All additive: none of it breaks existing plugins (contract, "Scope").

- [ ] **Async and coroutines across runtimes.** Hard; probably needs each
  plugin to expose its scheduler.
- [ ] **Python subinterpreters** (a GIL per interpreter, 3.12+), which would
  give Python `UGLY_CAP_MULTI_RUNTIME`.
- [ ] **Cross-runtime cycles** leak by design (contract §3). Revisit only
  with a real use case.
- [ ] **Sandboxing**: out of scope unless a host needs it.

## Languages

- [ ] **Perl booleans** use a heuristic before perl 5.36 (no `SvIsBOOL`).
  Revisit when 5.36+ is the norm.
- [ ] **Ruby (CRuby)**: closest in shape to Python (`ruby_init` once per
  process, the GVL, objects, exceptions, blocks), so the Python plugin is
  the template. Big ecosystem, low cost.
- [ ] **Node.js**, for the npm ecosystem, which QuickJS can't run (no `fs`,
  `http`, CommonJS packages).
  - Start with the binding: Node as host, through an N-API addon, a stable
    C ABI with references, finalizers and calls. `require("ugly")` from
    `node` would then use Python and Lua.
  - Calls from other threads need `napi_threadsafe_function`.
  - Embedding Node as a plugin is the harder half: libnode's C++ API, an
    event loop Node owns, one instance per process. Later, if ever.
- [ ] **WebAssembly** (wasmtime's C API, Component Model). One plugin brings
  every language that compiles to Wasm (Rust, Go, C, Zig, AssemblyScript).
  UGLY's own/borrow already follow WIT resources, so it would bridge the
  two worlds the essay compares. The first plugin where memory isn't
  shared, so values are copied.
  - Components, not core modules: a core module exports only numbers and
    a linear memory. WIT's strings, lists, records, options and results
    map onto `ugly_val` and core lists and maps.
  - A guest has no object model, so it sees foreign values through a WIT
    package for UGLY itself: a `foreign` resource with get, set, call and
    invoke, imported by the guest. Its callables, and its own resources,
    are what the other languages see.
  - The one runtime that is isolated: a trap fails the call, not the
    process, and WASI capabilities are granted per runtime (`ugly_configure`).
  - Check how much of wasmtime's component API its C API covers; if too
    little, write the plugin in Rust against the C vtable.
- [ ] **NuGet packages for .NET modules.** A .NET program has its packages
  already; C# reached from another language finds assemblies on the module
  path only. Resolving a package's dependencies (`*.deps.json`) would let
  `ugly.module("dotnet", ...)` use NuGet libraries directly. Until then,
  `dotnet publish` of a project that references the package makes a
  directory the module path takes (doc/languages/dotnet.md, "Using a NuGet
  package").
- [ ] **.NET's lazy signal handlers.** Starting the CLR leaves the host's
  signals alone, but C# code that uses `Console` or `Process` makes .NET's
  System.Native install terminal and child-process handlers (SIGCHLD,
  SIGCONT, SIGWINCH...) at that point. Test it, and decide whether the
  plugin should do anything (it can't take them back without breaking
  `Process`).
- [ ] **Where the bindings and the guides disagreed** (found by the
  2026-12-18 review of the docs; the guides now say what the code does,
  and each is the binding's to fix or to keep):
  - Calling a class that is only instantiable constructs it from Python
    and Lua (contract §11), but not from JS without `new`, nor from Perl
    (`$cls->(@args)` on a Java or JS class dies; only a class bound by
    `use Ugly` has `new`). Java's and Haskell's bindings have no `new`
    at all.
  - `tools/ugly.c`'s JS `print` doesn't flush, so on a pipe its output
    comes after what another language printed when called from the same
    block. And `ugly <directory>` exits 0, silently.
  - Python's `ugly.rethrow(e)` raises an `ugly.Error` with only `.payload`
    set while in Python.
  - Lua's `ugly.tostring` and `ugly.is_proxy` take a foreign function read
    as a member (`mod.f`, a method closure) for a plain Lua function.
  - Python's `xs.append(x)` asks a foreign sequence's length before the
    splice, so it never returns on an infinite Haskell list.
  - A C# method that recurses on its own overflows the stack and ends
    the process: the plugin only checks on entry.
  - The Docker image has no `bash-builtins`, so its build doesn't run
    `bash-builtin`.
- [ ] **A Perl string of characters 128 to 255 held as bytes** (`chr 233`)
  crosses as bytes, not text (the plugin's rule for what isn't UTF-8),
  which surprises in a script; `doc/scripts.md` says so.
- [ ] **`eval` for C#**: it would need Roslyn's scripting package (NuGet).
  ugly-repl had a way without it (Python syntax over reflection) until
  2026-12-18; C# is now used from scripts as a library
  (`ugly.module("dotnet", ...)`), so this is less wanted. Java's
  is done, through JShell; Haskell's is under "Parked".
- [ ] **Java through Panama FFM** for the helper side, once JDK 22+ is the
  baseline. Creating the JVM still needs the JNI invocation API.
- [ ] **R** (`Rf_initEmbeddedR`): the data-science ecosystem. Everything is a
  vector (the elements protocol), and `NA` isn't null.
- [ ] **Tcl**: the HAProxy pattern again. Chip-design tools (Vivado, Quartus)
  have Tcl built in, and teams want Python from it. Everything is a string,
  a stress test for "exact or refused".
- [ ] **Guile Scheme**: built for embedding. Continuations that jump across
  foreign frames must be detected and refused, a re-entry rule the contract
  doesn't state yet.
- [ ] **Julia** (`jl_init`): numerical work, the same once-per-process shape
  as Python.
- [ ] **Bindings for compiled languages**, with no plugin: a safe Rust crate,
  a C++ header, Go and Zig wrappers over `ugly.h`. Cheap, and they bring
  every embedded language to programs in those languages.

## Engineering

- [ ] **Python called from many threads.** Every call takes the GIL, which
  changes hands on every call when several threads call at once (about
  8 µs per call with 4 threads). Nothing UGLY can do short of a
  free-threaded CPython (3.13t), but a binding could offer a batch call
  (many calls under one GIL hold).
- [ ] **Packages**: the Docker image stands in for them. A `.deb` per
  Ubuntu LTS (binaries are valid per distro release), a LuaRocks rock or a
  Python wheel per binding, if anyone wants them.

## Docs

- [ ] **Design essay epilogue.** `doc/design-essay.md` ends with "what a v2
  would have to decide first". A short epilogue could say which decisions
  held, and what building it changed (the depth limit, receivers across
  languages, rule 7, static interpreters and bindings, threads, call
  options).

## Parked

Haskell was frozen on 2026-12-14 (no new features), and the freeze was
lifted on 2026-12-20: since 2026-12-18 it is one of the compiled
languages, used as a library like Java and C#, and treated as they are.
Its items below stay parked on their own merits.

- **Interruption in Java and C#** (parked 2026-12-18; the design was
  agreed that day). Neither VM stops a loop from outside, so the
  capability would mean "at the language's own interruption points"
  (waits, sleeps, I/O, a check), said so in the contract, with a `spin`
  fixture that waits or checks. Java: a call out that was interrupted
  throws an unchecked `ugly.Interrupted` with the thread's interrupt flag
  set again; `InterruptedException`, `ugly.Interrupted` and
  `ClosedByInterruptException` leaving Java are `UGLY_ERR_INTERRUPTED`.
  C#: an ambient `CancellationToken` cancelled and `Thread.Interrupt`
  both; `OperationCanceledException` and `ThreadInterruptedException`
  map to the status; never `ControlledExecution.Run`. Both need a helper
  thread woken through a pipe (the slot runs in a signal handler), the
  pattern that cost Python and Haskell several bugs each (hangs, a fork's
  child, a process killed, two slowdowns): not worth it until someone
  needs a sleep or a wait cut short.
- **Haskell from the shell** (2026-12-12): `seq 1 10 | ugly -lnL hs sum` can't
  work, as Haskell has no eval, and `-m` reaches only a module library's
  functions (`-m Stats hs total` works, with the module built by hand).
  Three pieces, all for the Haskell plugin rather than the builtin:
  - **Rank instantiations by a foreign list's elements when they tie.**
    A list from bash or Python is a handle, matched by type alone, so
    every `Num a`/`Ord a` instance of `sum`, `sort`, `maximum`, `nub`
    ties and the call is refused (Python's `P.sum([1, 2, 3])` too). Ints
    would rank as `Int`, a mix with a float as `Double`, strings as
    `Text`; the elements are converted anyway, and no Haskell runs early.
    Changes how the plugin picks: for the author to agree.
  - **A curated `Prelude` module library** (the author passed on it again
    on 2026-12-18, for scripts), built and installed with the
    plugin and on its default module path: about 40 functions
    specialized to lists (`sum`, `product`, `maximum`, `sort`, `nub`,
    `words`, `lines`, `map`, `filter`, `show`, `read`...), since
    `Foldable t` is higher-kinded and the export splice refuses it. A
    spike of 16 compiled in under a second (190 KB); `words`, `length`,
    `show` and `map(bash.double, ...)` worked, the rest tied (above).
  - **`eval` by compiling**, as ugly-repl's Haskell lines did until
    2026-12-18 (removed with the direction above: in git before PR #165): the code in
    a small module, built with `ghc`, loaded, and cached on disk by its
    hash, so `ugly hs 'sum . map read . lines'` composes, and a script's
    second run is instant. Defaulting as in a module (`Integer`), or an
    annotation. Needs `ghc` where it runs, as module libraries do. A
    pipeline `x . y . z` needs this: `-m` calls one function.
- **`eval` for Haskell**: the GHC API or `hint`. Less wanted since
  2026-12-18: the REPL and scripts use Haskell as a library.

## Done

By release, newest first. What each release holds is in the release list
of [doc/history.md](doc/history.md); the rules that came out of this work
are in the contract and in the notes beside the code, and the detail of
each fix is in its pull request.

- **2.13.0** (2026-12-18)
  - **Interrupting a call, with the blocking model** (contract §6,
    decisions 27 to 34; libugly 2.10.0, plugin ABI 7): the core and the
    mock, then Lua (its own thread only), JS, Python, Perl and Haskell,
    each raising its own interruption; Java and C# are parked. The bash
    builtin's Ctrl-C goes through it. A pass over §6 for the five
    languages found one breach, in Haskell. Each language's edges are in
    its guide.
  - **`ugly`, the script interpreter**: `tools/ugly.c`, a C host that runs
    blocks headed `py>`, `lua>`, `js>`, `pl>` (`doc/scripts.md`). It links
    libugly alone and loads only the languages a script uses.
  - **The direction** (the author): scripts and the REPL are for the
    interpreted languages; a compiled one (Java, C#, Haskell) is used from
    a script as a library, and written as a program of its own with its
    binding. So `java>`, `cs>` and `hs>` went from the REPL, and `Primes`
    shows Haskell as a library. Not planned, for the same reason: `hs.name`
    in the other languages, `cs>` blocks as real C#, a Prelude export
    module.
  - **`bash-builtin` failing CI at random**: a subshell's SIGCHLD landed on
    a VM's thread, so the shell's own wait found no child. A runtime now
    starts with the shell's signals blocked, and threads made since are
    masked before each fork (`mask_threads`, `ugly_builtin.c`). The other
    symptom, a hang, was a fork's child running the Haskell plugin's flush
    at exit.
- **2.12.0** (2026-12-11): Perl's remaining sugar. What a class package's
  `new` makes is blessed into that package; a proxy used as a number is
  the number its text spells, or dies; the `modules` option. The plugin
  helper directory stays (`init(ctx, dir)` is how Java and .NET find
  their files).
- **2.11.1** (2026-12-11): attach mode tested from C for Lua, Perl, JS,
  Python and Java (`tests/<lang>/attach.h`, `tests/attach.c`). Fixed: a
  second attach is refused, a host's calls after a detach raise the
  language's error, and Perl's and JS's attach no longer rely on the
  binding.
- **2.11.0** (2026-12-11): the teardown race (#130: runtime structs are
  recycled with an incarnation, test `rt-race`), Java's `eval` through
  JShell (#131), and `meson install` with every part where its language
  looks (#132, `doc/install.md`).
- **2.10.0** (2026-12-10): `ugly.globals(lang)` in all seven bindings;
  Java packages and .NET namespaces as modules (#127); Haskell's output on
  a pipe kept at exit (#125); a Java object CALLABLE only when it is a
  function (#126); JS's `JSON.stringify` of a foreign value and Python's
  `ugly.Method`; Java's calls in one JNI call (C → Java 419 → 225 ns);
  Haskell's `withUgly` on several threads; what was left of the
  2026-11-27 review.
- **2.9.0** (2026-12-08): ugly-repl (`examples/repl/`, seven languages
  then, four since 2.13.0) and what it found: JS `Array` methods on
  foreign sequences, one meaning for `eval` (an expression's value, Lua
  included), an int subscript on a Lua table (decision 26), and a handle's
  language and traits by name (libugly 2.9). The relay
  (`examples/relay/`, 2026-11-30).
- **2.8.2** (2026-11-29): the review's last crashes. Haskell checks the C
  stack on every entry, Perl frees what an entry holds when perl dies and
  runs a tied array's `STORE`, and a JS release after the teardown is
  safe.
- **2.8.1** (2026-11-29): the Docker image finds modules beside a program;
  `doc/docker.md`.
- **2.8.0** (2026-11-29): the 2026-11-27 review's fixes (#74 and after:
  crashes, leaks, wrong results, lost errors; libugly exports only
  `ugly_*`), the first-hour papercuts (#82), resizing and deleting from
  Python and JS (#83), the members/entries split (#84 and after: `ENTRIES`
  in every language, a key is any value), and the Docker image.
- **2.7.0** (2026-11-27): iteration and stringification (contract §2,
  decisions 18 to 25; plugin ABI 5) in the core and all eight languages,
  each binding hooking proxies into its own loop.
- **2.6.0** (2026-11-27): Haskell, the language that tested the contract's
  assumptions most: compiled export tables in module libraries, overloads
  chosen at the call, the binding (`Ugly.withUgly`), music-diatonic from
  Python and Lua. `UGLY_TRAIT_FIXED_SIZE`, so splicing an infinite list is
  refused.
- **2.5.0 to 2.5.2** (2026-11-26): C# on the CLR through `hostfxr`, and
  its binding; the language guides; the benchmarks and what they fixed (a
  lock-free handle lookup, cached reflection in .NET and Java, a closure
  per call in Perl); forking after Python started.
- **2.2.0 to 2.4.0** (2026-11-25), and before: QuickJS and Perl 5 (with
  namespace import and complete ties); Java through JNI, with its
  binding; Lua 5.3 beside 5.4; threads (`UGLY_CAP_ANY_THREAD`, shared
  runtimes, `ugly_ctx_thread`, host-serialized runtimes); options for
  runtimes created on demand (`ugly_configure`); `ugly_splice` and
  `ugly_delete_member`; call options (§11); foreign functions as real Lua
  functions, classes that construct when called; HAProxy in both of its
  Lua modes, and in master-worker mode; CI and source releases.
  Apache-2.0 after 2.4.0 (GPL v3 before).
