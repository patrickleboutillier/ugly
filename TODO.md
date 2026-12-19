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

Haskell is frozen (2026-12-14): it stays built, tested and in CI, as the
plugin that keeps the contract honest about languages with no eval,
immutable values and overloads chosen at the call, but it gets no new
features. Its audience for in-process embedding is too small to pay for
them.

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

Released as 2.2.0 (the first release) through 2.13.0; details in the
contract, in the pull requests, and in the release list of
[doc/history.md](doc/history.md).

- **`ugly`, the script interpreter** (2026-12-18, released as 2.13.0):
  `tools/ugly.c`, a C host that runs a script of blocks headed `py>`,
  `lua>`, `js>`, `pl>` (`tools/words.ugly`; guide: `doc/scripts.md`).
  Decided with the author: the REPL's markers, no value passing from block
  to block, sharing by each language's globals. It links libugly alone,
  loads only the languages a script has blocks in (a Lua script runs in a
  millisecond), and gives each language `args` as a list of its own.
  Installed as `<prefix>/bin/ugly`, and checked in the Docker image. It
  was first ugly-repl under another name (a Python host, in `examples/`).
  - **The direction** (the author, 2026-12-18): scripts and the REPL are
    for the interpreted languages (Python, Lua, JS, Perl), which eval
    through the core and share their globals by name; a compiled
    language (Java, C#, Haskell) is used from a script as a library
    (`ugly.module("java", "java.util.UUID")`, `("dotnet",
    "System.Guid")`, a Haskell export module on the `path`), and written
    as a program of its own with its binding, mostly one to one. So the
    `java>`, `cs>` and `hs>` lines and blocks were removed from the REPL
    and the interpreter (2026-12-18): their markers are refused with the
    way to use the language. `Primes`, a small lazy Haskell library,
    comes with the REPL to show Haskell as a library.
  - So, not planned: `hs.name` in the other languages (each block's
    top-level names exported, an `hs` object looking them up), `cs>`
    blocks as real C# (the SDK's compiler per block, or the scripting
    package), a Prelude export module for Haskell.
- **`bash-builtin` failed CI at random** (found 2026-12-14, fixed
  2026-12-18). The cause: the kernel gives a process's signal to the
  main thread unless it has blocked it, and bash blocks SIGCHLD around
  each fork and wait, so a subshell's SIGCHLD went to a VM's thread,
  bash's handler reaped the child there, and the shell's own wait found
  no child and took the status for 0 (`y=$(ugly java '3') || echo
  refused` printed nothing: 6 runs in 90, six at a time). Now a runtime
  starts with the shell's signals blocked, and before each fork the
  threads made since (from the shell's thread, in a language's code)
  are made to block them (`mask_threads`, in `ugly_builtin.c`, which
  says why the simpler ways don't hold); the test checks no other
  thread has SIGCHLD unblocked. 0 runs in 120 since. CI's other symptom,
  a hang near check 69 on Ubuntu 22.04, was another bug, found on
  2026-12-18 in two processes left hung here: a subshell (a fork's
  child) ran the Haskell plugin's flush at its exit, which waits for a
  capability of an RTS whose threads stayed in the parent. The flush
  now runs only in the process the RTS started in.
- **Interrupting a call, with the blocking model** (2026-12-14 to 2026-12-18,
  released as 2.13.0): the contract (§6,
  "Blocking and interruption", decisions 27 to 32), the core and the mock
  are done (2026-12-14; libugly 2.10.0, plugin ABI 7: `ugly_interrupt`,
  `UGLY_ERR_INTERRUPTED`, `UGLY_CAP_INTERRUPT`, the `interrupt` slot and
  `ugly_interrupted`). Then a language per pull request, each with its
  `spin`/`spin_after` fixtures and its binding raising the language's own
  interruption for the status:
  - Lua: done (2026-12-14). Its hook can only be set on its own thread,
    so there are two capabilities (`UGLY_CAP_INTERRUPT`, and
    `_ANY_THREAD`, which Lua lacks) and the core owns no signal: a host
    forwards its own (decision 33, the author's choice). Open: a loop
    inside a coroutine isn't stopped until it yields.
  - JS: done (2026-12-18). QuickJS's interrupt handler and a flag, so
    any thread. Its interruption is QuickJS's own, which JS can't catch
    and which runs no `finally`; one that comes back from a call out is
    thrown the same way. Open: an attached context's handler is taken
    (QuickJS has no way to read the host's), and an interruption thrown
    inside a job is dropped with the job's other errors.
  - Python: done (2026-12-18). A thread of the plugin's own sets
    `KeyboardInterrupt` in the target thread
    (`PyThreadState_SetAsyncExc`: a pending call only runs on Python's
    main thread), and the binding raises `KeyboardInterrupt` for the
    status too, not an `ugly.Error` (the author's choice, 2026-12-14, so
    `except Exception` doesn't swallow it). Any `KeyboardInterrupt` that
    escapes is `UGLY_ERR_INTERRUPTED`. The first any-thread language:
    the test that only the interrupted thread stops is in. Open: code
    blocked in C (`time.sleep`) finishes that call first.
  - Perl: done (2026-12-18). Its deferred signals: the slot sets the
    interpreter's `sig_pending` and a flag, and our signal hook dies
    with an `Ugly::Error` (`$e->interrupted`), perl's own hook kept.
    From any thread after all: both are plain stores, unlike Lua's
    hook.
  - Haskell: done (2026-12-18). A waker thread throws `UserInterrupt`
    (`throwTo`) to the Haskell thread running the ctx's call; a call out
    that was interrupted throws it too. Open, GHC's: a loop that
    allocates nothing isn't stopped.
  - Java and C#: parked (2026-12-18, see Parked). The core already
    stops them at their next call out.
  - The one host that must outlive Ctrl-C, an interactive bash: done
    (2026-12-18). The builtin's SIGINT handler calls `ugly_interrupt`
    for Lua, JS and Haskell; Python and Perl keep their own handlers,
    which the builtin already forwarded to and which end a sleep too.
    ugly-repl stays as it is, and a script interpreter takes the default
    (the process dies), which the author is fine with for both.
  - The pass over §6, a read-through over the five languages that have
    it (2026-12-18): it found one breach, in Haskell (a throw landing
    just after an entry's code had finished threw its result away), and
    the contract now says who has interruption and what each raises.

- **Perl instances are blessed into their class's package** (2026-12-11,
  released as 2.12.0 with the next item):
  `ref($obj)` is `java::util::ArrayList` for what its `new` made, and the
  package is an `Ugly::Proxy`. `Class::f($obj)` and `$obj->f` being one
  Perl call, the instance wins; a static is `Class->f($obj)`.
- **Perl's numbers and `modules`** (2026-12-11): a proxy used as a number
  is the number its text spells, or dies (`0+`; `<=>` and arithmetic
  follow, `cmp` is the texts'); `ugly_configure("perl5", "modules", ...)`
  requires modules when a runtime starts.
- **Plugin helper directory** (2026-12-11): kept. `init(ctx, dir)` is how
  Java finds `ugly.jar` and .NET finds `Ugly.dll` and its runtime config,
  both beside the plugin; the item predated them. The other plugins have
  no helper files (Perl's `helper.pm` is compiled in, so the binding has
  it too).
- **Attach tests in C** (2026-12-11, released as 2.11.1), for Lua, Perl, JS, Python and Java
  (Haskell and .NET attach only as bindings): the 11 conformance groups
  against an interpreter the test makes and attaches to
  (`tests/<lang>/attach.h`, suite `attach`), and `tests/attach.c` for the
  host's side. Found and fixed: a second attach to an attached interpreter
  was accepted everywhere (now `IN_USE`, or `NOT_SUPPORTED` from the core
  for Python and Java); after a detach the host's code could still call
  through `ugly` with no runtime in Lua, Perl, JS and Python (now the
  language's error); Perl's attach relied on the binding to define its
  helper packages, and JS's on the host's loader knowing `ugly`.
- **The 2026-12-10 next steps** (released as 2.11.0, 2026-12-11): the
  teardown race (#130), Java's `eval` through JShell (#131), and
  `meson install` (#132).
- **The 2026-12-09 next steps** (released as 2.10.0, 2026-12-10): the two
  bugs (Haskell's output on a pipe #125, Java's CALLABLE #126), and Java
  packages and .NET namespaces as modules (#127).
- **The 2026-11-27 next steps** (released as 2.8.0, 2026-11-29: people can
  play with UGLY from several languages): the first-hour papercuts (#82),
  resizing and deleting from Python and JS (#83), the members/entries split
  (#84 and after: every language has `ENTRIES`, every binding reads them,
  and the pairwise suite checks each pair; a key is any value, so this is
  also the hash protocol for non-string keys), and the Docker image
  (`ghcr.io/patrickleboutillier/ugly`; it installed nothing then: see "Install
  layout").
- **Languages:** QuickJS, Perl 5 (with namespace import and complete ties),
  Java through JNI (with a binding, and any thread), Lua 5.3 beside 5.4,
  C# on the CLR through `hostfxr` (any thread, keyword arguments as named
  arguments, hints), and its binding (`Ugly.dll` in any .NET program,
  through `dynamic`).
- **Haskell** (GHC, 2026-11-26): the language that tested the contract's
  assumptions most. Modules are compiled export tables Template Haskell
  generates, in module libraries on a path; polymorphic functions are
  expanded per instance and chosen at the call (a hint is a type
  application, `want` picks by result); foreign values and callbacks in
  Haskell; the conformance suite and pairwise; music-diatonic from Python
  and Lua; the binding (`Ugly.withUgly`, a Haskell program as host). Guide:
  [doc/languages/haskell.md](doc/languages/haskell.md).
- **Hosts:** HAProxy, in `lua-load-per-thread` and `lua-load` on several
  threads, and in master-worker mode with Python started in the master;
  options for runtimes created on demand (`ugly_configure`). Forking after
  Python started: the plugin brackets every fork like `os.fork()`, and the
  core holds its locks across it.
- **Threads:** `UGLY_CAP_ANY_THREAD` (Python, Java), runtimes shared between
  threads, `ugly_ctx_thread`, and host-serialized runtimes (contract §6).
- **Contract:** call options (keyword arguments, Perl's context, Java's
  hints; §11), `ugly_splice` and `ugly_delete_member` (and
  `UGLY_TRAIT_FIXED_SIZE`, so splicing an infinite list is refused rather
  than hanging), foreign functions as
  real Lua functions, classes that construct when called.
- **Iteration and stringification** (contract §2, decisions 18 to 25;
  libugly 2.7, plugin ABI 5; 2026-11-27): `ugly_iter`, `ugly_next` (batches
  that never run ahead) and `ugly_to_string`, in the core, core lists, the
  mock and all eight languages, each binding hooking proxies into its own
  loop (Perl: `Ugly::iter`, objects with a `next` method), with the
  `iterators` group and pairwise checks for every pair.
- **Engineering:** CI (two Ubuntu releases, valgrind, helgrind, a build
  without each language, Lua 5.3), source releases from a tag. Benchmarks
  (`tests/bench.c`, doc/benchmarks.md), which found the core's lock
  serializing every call (now a lock-free lookup), and uncached reflection
  in .NET and Java, and a closure per call in Perl.
- **Review fixes, what was left** (2026-12-08): Perl's `isa`, `DOES` and
  `VERSION` stay Perl's own on a proxy (Perl code calls them on any
  object), and `Ugly::invoke($p, $name, @args)` invokes a method of any
  name. Lua: an `ugly.error` keeps its fields when it escapes (it still
  reads, and raises its payload again), and the binding's teardown is
  final (a later finalizer gets an error, not a new attach). Java: strings
  in are strict UTF-8 (no overlongs, encoded surrogates or code points past
  U+10FFFF); a name with a NUL is refused rather than cut, and `eval`
  passes its code whole; `getMember(obj, "")` is NOT_FOUND; a thread the
  plugin attached is detached when it ends; a batch whose conversion fails
  gives the values after it, and the iterator's error, to the next batch;
  a Java thread using a `Foreign` after the runtime was deleted gets an
  `IllegalStateException` (it crashed in `ugly_fail`). Seen while testing
  them: a method of a public class in a package its module doesn't export
  (`sun.management.ThreadImpl`) is called through its public interface.
  C#: `Conv.Export` no longer releases again after a failed `ugly_export`;
  `Errors.Fail` never throws out of an `[UnmanagedCallersOnly]` entry (a
  stale payload is no payload; it aborted the process); a multi-dimensional
  array has no ELEMENTS; a C# thread using a `Foreign` after the runtime
  was deleted gets an `InvalidOperationException`. JS: a `done` getter
  that throws is the iterator's error, not its end; `ugly.opts` with a
  hint or context that isn't a string is a `TypeError`. Mock: `want =
  STRING` on BYTES that aren't UTF-8 is `TYPE` (`values` checks it in
  every language: refused, or valid UTF-8). Core: the "c" language's INT to
  DOUBLE is lossless only (2^53 + 1 is `TYPE`); `ugly_ctx_delete` clears
  `ugly_ctx_thread`'s key, so a ctx made later at the same address isn't
  deleted at the thread's exit (test `core-rules`). Haskell: `withUgly` on
  several threads at once is safe; it locks, and the attaching thread
  detaches, after the others, with its own ctx; before, the last thread
  out tore down with the first one's ctx, which the core refused, leaking
  it all. `withUgly` runs in a bound thread. Python: the binding imported
  first on another thread tears down at exit anyway (Python's runtime is
  deleted with the main thread's ctx; it did nothing). Perl: on 5.36+ a
  string used as a number goes out as a string (POK first, as
  `builtin::created_as_string`); before, IOK stays first, and the guide
  says so (the author's choice).
- **Found writing README's wish list** (2026-12-09): JS's
  `JSON.stringify` of a foreign value gives what it holds, through a
  `toJSON` on the proxies' prototypes: a Python list or Perl array was
  `{}`, and a dict lost an entry its member hid (`"items"`). In Python, `p.m`
  is an `ugly.Method` whose repr names it, not `<built-in method method of
  tuple object>`; a name that isn't a member still is one, as Haskell's
  module functions and the mock's methods are reached only by `invoke`.
- **Haskell's output on a pipe** (2026-12-09): it was lost at exit, as
  GHC's stdout is block-buffered there and the RTS is never stopped. The
  plugin flushes stdout and stderr when a runtime is deleted and at exit
  (`ugly_hs_flush`, `BRIDGE_ABI` 9; test `haskell-flush`).
- **Install layout** (2026-12-10): `meson install` puts every part under
  the prefix, where its language looks by default under `/usr/local`:
  Lua's binding in `<prefix>/lib/lua/<v>` (pkg-config's `INSTALL_CMOD` was
  the system's, outside the prefix), Python's in the site directory inside
  the prefix (Meson's default wasn't on `sys.path`), Perl's and JS's (not
  installed before) in perl's site arch directory and `<libdir>/ugly/js`,
  `qjs` and `ugly-repl` in `bin`, and Java's `libugly_jni.so` beside
  `ugly.jar`, which now loads it from there. The bindings have an rpath to
  `<libdir>`. The Docker image installs and runs its checks against the
  install, on every change CI runs on. `doc/install.md`.
- **`eval` for Java, through JShell** (2026-12-10): JShell in the
  plugin's JVM, with an execution engine that runs snippets on the calling
  thread and keeps their values and exceptions themselves; declarations
  stay, compile errors are `CompileError`, a nested eval is refused.
  `Ugly.eval("java", ...)` works from Java too. ugly-repl's Java lines are
  Java, with `it` declared as JShell typed it (`Eval.lastType()`). Tests
  in `java-plugin`, the Java binding test and `lifecycle-java`.
- **The teardown race** (2026-12-10, the review's last finding): a thread
  that looked a handle up just before its runtime (one any thread may
  enter) was deleted entered the freed `ugly_rt`, or a runtime made since
  in its memory. Runtime structs are recycled, never freed, with an
  incarnation each handle records and `rt_enter` checks; language names
  are interned. No counter on the lookup, and no measurable cost. Test
  `rt-race` (it crashed every run before).
- **Java packages and .NET namespaces as modules** (2026-12-10):
  `ugly.module("java", "java.util")` and `("dotnet", "System.IO")` give a
  `package` (`namespace`) whose members are its classes (types) and the
  packages below it, found by loading `<package>.<name>`; it lists what an
  index has (the JDK's exported packages and the class path for Java, the
  loaded assemblies for .NET, which loads the ones a name could be in).
  A class's (type's) members are its static ones, then its `Class`
  (`Type`) object's, unlisted (`String.getName()`, `Math.FullName`).
  ugly-repl's own `Package` went. Tests in `java-plugin`, `dotnet-plugin`.
- **Java's functions** (2026-12-09): CALLABLE only for a lambda or a
  class implementing a `@FunctionalInterface`. Any interface with one
  abstract method had counted, so `System.out` (`Closeable`) was callable
  from Python and Lua, and calling it closed the process's stdout.
- **Two pitfalls written down** (2026-12-09): a Haskell export without
  arguments needs a signature or a module of its own (the monomorphism
  restriction leaves its type open until after `uglyModule` runs;
  doc/languages/haskell.md), and each language buffers its own output, so
  a pipe gets lines out of order (README, Tradeoffs; doc/plugin-guide.md,
  what a plugin flushes).
- **Globals by name** (2026-12-09): `ugly.globals(lang)` in all seven
  bindings (`ugly_rt_globals`); a global namespace's members are its
  variables, so JS's global object reaches top-level `let` and `const`, and
  Perl's packages have their variables by sigil (`$x`, `@x`, `%x`; a bare
  name is the scalar). Perl missed subs kept in a stash as bare code
  references (5.22+): `invoke` on `main::` didn't find them. ugly-repl
  names each language's globals `py`, `lua`, `js`, `pl` in the others, and
  defines `ugly` in Lua and JS.
  ugly-repl: `--quiet` shows a session's results without its lines, and a
  blank line ends a Python block in a session (it was skipped as a comment,
  so a `def` swallowed the next line).
- **Java's call cost** (2026-12-08): one JNI call into Java per call
  instead of about five. Primitives and ASCII strings cross in a
  per-thread direct buffer that both sides share (`Bridge.fast` for calls
  into Java, `Bridge.out` for Java calling out), and Java boxes and
  classifies itself. C → Java 419 → 225 ns (int), 437 → 248 ns (string),
  614 → 434 ns (an object); Java → Lua 331 → 99 ns. Panama upcalls
  (JDK 22+) remain an option.
- **Review fixes** (2026-11-27, PR #74): Lua's stack is asked for room
  before a call's arguments are pushed (a heap overflow past the free
  slots); Python reads `proxy[key] = v`'s key before releasing the GIL
  (`proxy[-1] = v` was a segfault); libugly exports only `ugly_*`
  (`src/ugly.map`), so a host can't interpose its internals.
- **Review fixes, leaks** (2026-11-27): the any-thread languages' bindings
  run the releases queued for their runtime wherever their own code uses
  `ugly` (a Python, Java, C# or Haskell program that only called out never
  freed what it passed); Java's `Foreign` cache drops collected entries;
  every entry into Perl is a scope for temporaries (a caller that isn't
  Perl leaked an RV per call of a package's sub, and kept arrays it had
  iterated); Lua's `proxy[key] = v` reads the key before converting the
  value.
- **Review fixes, the other crashes** (2026-11-27): JS queues what a
  QuickJS finalizer has to release and runs it where JS may run (a
  destructor re-entering JS inside the collection was a segfault), and a
  job run after a failed call no longer erases its error; every entry into
  Perl runs under `eval` (a croak in perl's API ended the process, or
  jumped over the core's frames), `keys %$proxy` re-reads perl's stack
  pointer, and ithreads don't clone proxies; Haskell's calls out run on one
  OS thread from start to end (a `forkIO` thread used another thread's
  ctx), `raise` can't throw, the stack check works on small stacks, and
  `set_index` on an infinite list is refused before its length is asked.
- **Review fixes, wrong results** (2026-11-27): threads asking together
  for an any-thread language's first runtime all share the one made;
  Python: a class held as a member is the class, `bool()` of a value
  without a length, traits not cached from a failed describe; Perl: hash
  keys beyond ASCII, `!=` and `ne`, the XS functions out of `Ugly::Proxy`'s
  way (`Ugly::Core`); Java: narrowing checked for fields, elements and
  results, a hint never left for the next call; C#: an enumerable that is
  its own enumerator can be iterated again, a wide integer's DOUBLE;
  Haskell: identity keyed on the type too; JS: no symbol-keyed stores.
  Then, with no users to break: a JS class is INSTANTIABLE and not
  CALLABLE, so calling it from Python or Lua constructs it; Lua keeps a
  callable class member's owner, as Python does (`this` for a JS function
  member); Python's `bool()` asks for a first element, not a length.
- **Review fixes, lost errors** (2026-11-27): an error's language, type
  and message are valid UTF-8 whatever they were made from (the core drops
  a character cut by the end of the text and puts U+FFFD for other bytes
  that aren't UTF-8), so Python no longer raises `UnicodeDecodeError` in
  place of the error; a Perl `die` with Latin-1 text keeps its characters.
- **A handle's language** (2026-12-08, libugly 2.9): `ugly_handle_rt`
  (its home runtime, so its language) and `ugly_trait_name` in the core,
  and `language` and `traits` in all seven bindings (`ugly.language(p)`
  in Python, Lua and JS, `Ugly::language($p)` in Perl, `Ugly.language(x)`
  in Java, `Interop.Language(x)` in C#, `Ugly.language f` in Haskell). ugly-repl asks for
  them instead of remembering who gave a value back and guessing a list
  from a dict. Found writing it.
- **An int subscript on a Lua table** (2026-12-08, contract decision 26):
  an element, 0-based, in Python as in JS; `get(k)` and `items()` read
  Lua's keys. Documented and tested; no code changed.
- **One meaning for `eval`** (2026-12-08): an expression's value in every
  language that evals (contract §2; `lifecycle` checks `6 * 7` in each).
  Lua compiles `return <code>` first, as `lua.c` does, so
  `ugly.eval("lua", "1 + 2")` is 3; what compiled before runs the same.
- **JS: a foreign sequence has `Array`'s methods** (2026-12-08): its
  proxy's prototype inherits `Array.prototype`, so `xs.map(f)`, `filter`,
  `slice`, `sort`... work on a Python, Haskell or Lua list, own members
  first; `concat` spreads it, and `Array.isArray` stays false. Found in
  ugly-repl (`_.map(...)` on a Haskell list was "not a function").
- **The REPL** (2026-12-08): `examples/repl/`, ugly-repl, one prompt
  for all seven languages with the last result shared (`_`, `$_`, `it`):
  `eval` for Lua, JS and Perl, Python syntax with names resolved by
  reflection for Java and C#, and a module library compiled by `ghc` for
  each Haskell line, its `it` typed from the value. `tour.txt` is its test.
  In README, `doc/docker.md` and the image's checks. Four languages since
  2026-12-18 (Python, Lua, JS, Perl): see the script interpreter's entry.
- **The relay** (2026-11-30): `examples/relay/`, one call through all
  seven languages, each leg calling the next; a Python list goes down and
  comes back as itself, and an exception raised at the bottom comes up
  through the six others to Python as itself. In README, `doc/docker.md`
  and the image's checks.
- **Review fixes, what was left of the crashes** (2026-11-29): Haskell
  checks the C stack on every entry, not only `call` and `invoke`: a lazy
  value whose evaluation calls back (a list of a foreign function's
  results) re-entered through `get_index`, `next`, `to_string` or
  `get_entry` until the stack ran out (a segfault on a 1 MB thread).
  Perl: what an entry or an XS function holds while perl may die (a tied
  `FETCH`, a tied hash's `NEXTKEY`) belongs to perl's scope, so the die
  frees it; arguments converted before one whose `FETCH` died, and keyword
  arguments, had leaked. `&ST(1)` was safe: tied and overload calls run on
  a stack of their own. Found on the way: a store into a tied array from
  another language never ran `STORE`, a splice of one lost its tail, and
  both leaked the value.
  JS: a finalizer that runs after the binding's teardown releases on the
  spot, inside QuickJS's collection, and a foreign destructor may then run
  there. Not a crash: every JS handle is stale by then and `tearing_down`
  refuses JS, so a destructor calling back gets an error; the JS binding
  test now exits holding such objects, under valgrind.
- **First-hour papercuts** (2026-11-27): Java and C# rank `double` first
  for an integer (`Math.signum(2)`, `Math.Round(5)` were "ambiguous");
  Python's buffered output is flushed when its runtime goes and at exit
  (lost when piped); error messages cross whole (Lua, Python, Perl and JS
  cut them at 511 bytes); a Python exception that comes home keeps its
  traceback; `Map()` and `Set()` construct when called from another
  language; Lua's `ugly.tostring(f)` for a foreign function, and
  `p[1.0]` is `p[1]`.
- **Resizing and deleting from Python and JS** (2026-11-27): a foreign
  sequence takes `del p[i]`, slices (read, assigned, deleted), negative
  indexes and a list's `append`, `extend`, `insert`, `pop` and `clear` in
  Python; `push`, `pop`, `shift`, `unshift` and `splice` in JS; and
  `del p.k`, `del p["k"]`, `delete p.k` remove a member. A member of that
  name on the foreign value comes first.
- **Docs:** the README's tradeoffs (isolation, the blocking model, cycles,
  local builds); Apache-2.0 after 2.4.0 (GPL v3 before).
