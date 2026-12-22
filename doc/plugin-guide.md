# Writing a plugin

For someone adding a language to UGLY, or maintaining a plugin. The
contract, [doc/contract.md](contract.md), says what a plugin must do, and
[include/ugly_plugin.h](../include/ugly_plugin.h) lists the rules. This
guide is how to get there: the order that has worked, the rules that are
easy to get wrong, and what each plugin so far taught the hard way.

Plugins ship with the core (contract §7): a plugin is built from the same
`ugly_plugin.h` as the core that loads it, which refuses any other ABI. One
kept outside this tree is rebuilt at each change of `UGLY_PLUGIN_ABI`.

## The order of work

1. **A skeleton first.** The plugin builds, `init` starts the interpreter,
   runtimes come and go, and every operation fails with
   `UGLY_ERR_NOT_SUPPORTED`. The .NET plugin started this way
   (`dotnet: a skeleton plugin`, PR #37). It settles the build, the
   interpreter's startup, signals and CI before any protocol code.
2. **The build.** `plugins/<lang>/meson.build` finds the language (a Meson
   option `-D<lang>=auto|enabled|disabled`; in `auto`, skip quietly if
   something is missing, such as a too-old SDK), builds `ugly_<lang>.so`
   exporting `ugly_plugin_<lang>()`, and appends to `plugins`,
   `plugin_dirs` and `test_plugins`. CI gets the language in the full jobs,
   a job without it, and any setup step it needs (`actions/setup-dotnet`).
3. **The fixtures.** The `conformance` module of contract §9, in the
   language, in `tests/<lang>/`, including `bench` and `bench_self`. Each
   test group then runs against the plugin as `<group>-<lang>`, and
   `pairwise.c` pairs it with every other language.
4. **The protocol**, until the conformance suite and pairwise pass. The
   suite is the contract: an expectation that depends on the language is
   "exact or refused", and a capability the plugin doesn't claim is a SKIP.
5. **The binding**: the same plugin in attach mode, so a program in that
   language can be the host (§8). Then its test, `tests/<lang>/test_binding.*`.
6. **The docs**: the language's column in contract §10 and its rows in §11,
   a guide in `doc/languages/<lang>.md`, an entry in §10's "What each
   language taught", the README, and CLAUDE.md.

The mock plugin (`plugins/mock/`) implements every rule in under two
thousand lines of C, with no interpreter in the way: read it first.

## The rules that are easy to get wrong

- **Arguments are borrowed; results are owned.** A handle argument dies
  when the call returns (the core revokes it). Keep one, in a proxy or a
  closure, only through `ugly_dup`. Strings and bytes in arguments are
  borrowed too; results are copied with `ugly_val_set_string`.
- **Rule 5: unwrap.** A proxy going back to its home language must arrive as
  the original object, never a proxy of a proxy: emit the proxied handle.
  A handle whose home is your runtime resolves (`ugly_resolve`) to your
  native value. A wrapper you made for a foreign value (a Java dynamic
  proxy, a C# delegate) must unwrap too: keep a weak map from wrapper to
  foreign value.
- **A sequence that may be unbounded reports `UGLY_TRAIT_FIXED_SIZE`.**
  The core asks for the length before a `splice` (its range check) unless
  `describe` reports that trait, and a lazy list's length doesn't return
  (Haskell's `[0..]` hung there until libugly 2.6).
- **Iteration never runs ahead** (ABI 5). `next` runs at most `max` steps,
  stopping early only at the end, so a batch is the same as that many
  single steps; pulling ahead would run a generator's code the caller never
  asked for. `iter` on an iterator exports that same object (same identity
  key, so the same handle), and `release` of the last reference closes it
  as a `break` would. Values made before an error stay in `out` with `*got`
  counting them: the core hands them to the caller with the error.
  What each language taught is under [Iteration](#iteration), below.
- **A text that `to_string` returns is read when asked,** not when the
  box was made: a mutable value's changes (Haskell's `infoShow` is
  `IO String` for that).
- **A proxy's `can` (or `hasattr`, or `respondsTo`) answers no for a
  member that doesn't exist.** Perl's `Carp` asks every argument of a
  `croak` for `CARP_TRACE`, and a `can` that says yes to every name turns
  an error message into a call into the foreign language.
- **Identity.** Export the same object with the same identity key, so the
  core gives back the same handle. A moving GC needs a stable key: an id
  table (Java's `IdentityHashMap`), or a pinned handle whose address is the
  key (.NET's `GCHandle`, counted per object).
- **Give a foreign sequence your language's sequence idioms**, by the
  language's own means. JS's are `Array.prototype` methods, which are
  generic over `length` and indexes, so a sequence's proxy inherits
  `Array.prototype` and `xs.map(f)` works; Python gives a list proxy
  `append` and the rest. The value's own members still come first, and
  the proxy doesn't claim to be native (`Array.isArray` stays false), so
  it still goes out as the foreign value.
- **`globals`' members are the language's global variables**, all of them,
  so `ugly.globals("perl5").x` reads `$x` with no `eval`. The object you
  return is often not enough on its own. JS keeps top-level `let` and
  `const` outside `globalThis`, so the plugin's `member` falls back to a
  global binding lookup for an identifier on the global object only, and
  `set_member` assigns through a closure (so assigning a `const` throws its
  own `TypeError`). A Perl stash holds globs, not values: a package's
  members are its subs and nested packages, then its variables by sigil
  (`$x` gives the value, `@x` and `%x` give references, and a bare name is
  the scalar). Check what your interpreter keeps in the namespace too:
  perl 5.22+ may keep a sub as a bare code reference instead of a glob.
  A language with no run-time global namespace (Haskell) refuses
  `globals` with `UGLY_ERR_NOT_SUPPORTED`.
- **Every name the language's dot reaches imports**, packages included,
  even where the platform can't list them. A Java package or a .NET
  namespace is a module (`package`, `namespace`) whose member is found by
  loading `<package>.<name>` as a class, else as a package below; what it
  lists comes from an index of what can be known cheaply (the JDK's
  exported packages and the class path; the loaded assemblies' types, after
  loading the assemblies a missed name could be in). Give one value per
  package, so identity holds. A class value that shows static members can
  still reach its reflection object's own (`Class.getName`,
  `Type.FullName`) after them, unlisted, as Python's `dir(cls)` leaves out
  `type`'s methods.
- **Rule 7: errors.** A native exception escaping becomes `ugly_raise_native`
  with the exception as payload; a non-exception failure (no such member)
  is `ugly_fail` with its status; a foreign value rethrown is
  `ugly_raise_handle`. A foreign error thrown into your language must come
  back out unchanged if nothing catches it, and if its payload is one of
  your exceptions coming home, throw that object itself. Take your own
  reference to it *before* releasing the payload handle or freeing the
  error: either can drop the last reference (QuickJS's valgrind run found
  this use-after-free).
- **No `longjmp` across the core.** A Lua error or a Perl `die` must be
  caught at your boundary (`lua_pcall`, `G_EVAL`), never unwind through a
  core frame. Where the jump isn't an error but the language's own way out
  (bash's `exit` and `set -e` jump to its top level), catch it all the
  same, at each call into the language (save its jump target, set your
  own, put it back), raise it as an error so the languages in between
  unwind as for an exception, refuse every call back in meanwhile, and make
  the jump again from the host's own frame (the bash builtin's
  `bash_rethrow`, `examples/bash/`). A jump can also leave the
  interpreter's state half-restored, as bash's `return` leaves its current
  command pointing at one it freed until the next starts: find what the
  interpreter itself never reads in that window, and don't read it either.
- **`release` can come at any time**: in the middle of a call (a finalizer
  ran), and, for `UGLY_CAP_ANY_THREAD`, from any thread. It must be safe to
  re-enter, or defer the work.
- **Errors aren't cleared by cleanup.** `ugly_release`, `ugly_val_release`
  and `ugly_error_payload` leave the ctx's error alone; every call that
  returns a status clears it first.
- **Signals belong to whoever installed them first.** Put back any handler
  your interpreter resets while starting (perl ignores SIGFPE, which the
  JVM needs). A VM that needs fault handlers (the JVM, the CLR) keeps them
  only if they pass faults outside its own code to the handler before it;
  its handlers for the host's signals (SIGINT, SIGTERM, SIGPIPE...) go back
  (the .NET plugin restores five after starting the CLR).
- **A VM's threads take the host's signals.** The kernel gives a process's
  signal to the main thread unless it has blocked it, and then to any
  thread that hasn't. bash blocks SIGCHLD around each fork: a JVM's thread
  got it, ran bash's handler, and reaped the shell's child (the builtin's
  subshells exited 0 at random). A host whose handlers are for its own
  thread starts each runtime with its signals blocked (threads inherit the
  mask), and deals with the threads made later, during calls; blocking for
  the length of a call isn't the way, as processes the language starts
  inherit the mask too (`examples/bash/ug_builtin.c`, `mask_threads`).
- **stdout belongs to the host.** Send the interpreter's own diagnostics to
  stderr (the JVM's `vfprintf` hook). Leave the language's buffering as it
  is, but flush what it holds when the runtime is deleted and at exit
  (Python's `flush_output`, Haskell's `ugly_hs_flush`): an interpreter that is never finalized loses
  it otherwise, on a pipe or a file. Each language buffers separately, so on
  a pipe lines from several languages come out of order. Lua's `print`
  flushes every line and C#'s `Console` writes through, while Python
  (block-buffered on a pipe), Perl (until `$|`) and Haskell (block-buffered)
  hold theirs. A host that interleaves them flushes each after each step
  (ugly-repl). A `flush` slot in the plugin table would do that for every
  language; it isn't worth adding until a host needs it.
- **Options** (`ugly_configure`) are read once, in `init` or `rt_new`;
  declare the keys you take in `options`, and read them with `ugly_option`
  ahead of the environment variables that do the same.
- **Entries are apart from members** (ABI 6, `UGLY_TRAIT_ENTRIES`:
  `get_entry`, `set_entry`, `delete_entry`, `entry_count`, `entry_keys`).
  A keyed collection's contents are its entries, with any value as a key;
  its members are what the language's dot reaches on it. The key and the
  value are borrowed, like arguments. A key the collection can't hold is
  `UGLY_ERR_NOT_FOUND` to get, nothing to delete, and `UGLY_ERR_TYPE` to
  set, and keys compare as your language compares them. `entry_keys`
  exports an iterator, which your `next` runs: if iterating changes the
  collection's own state (Perl's `each`), iterate a copy of the keys.
- **Call options: honour each one or refuse it by name** (ABI 4:
  `call_opts`, `invoke_opts`, `new_opts`; contract §11). They are only
  called with at least one option set. `opts->size` is the caller's struct
  size, and keyword values are borrowed. An option your language has no
  idiom for is `UGLY_ERR_NOT_SUPPORTED` naming it (`ugly_fail`), never
  dropped. Leave the slots NULL and the core refuses every option for you
  (Lua, JS).
- **`delete_member`** (ABI 2) of a member that isn't there is not an
  error; it is `UGLY_ERR_NOT_CAPABLE` where members can't be removed.
- **A STRING is valid UTF-8.** Text of yours that isn't crosses as BYTES,
  from `to_string` too.

## Iteration

The rule is above ("Iteration never runs ahead"). What each language
taught about it:

- Where the language's iterator isn't an object (Lua: a function, plus
  the control variable the `for` keeps), `iter` makes one holding that
  state, and everything that takes an iterator must recognize it when it
  comes home (rule 5): Lua's `ugly.iter` steps it natively.
- Hooking a proxy into the language's loop can replace a fallback the
  language had: Python's `iter()` used the sequence protocol on proxies
  until `tp_iter` existed, so `proxy_iter` falls back to it for a value
  with elements that its own language doesn't iterate. And loops probe
  more than `next`: `list(p)` asks for a length hint, which skips only a
  `TypeError`, so a proxy's "no length" must be the language's own error.
- In a lazy language the iterator's state is the rest of the list, and a
  step forces exactly one cell (Haskell: an MVar, so a step that throws
  leaves it as it was, and the next one throws again). Exporting a value
  forces it to weak head normal form (its identity), which is the first
  cell: count that when a test counts what was produced.
- "Release closes" can mean running the language's code from `release`
  (JS's `return()`, so a generator's `finally` runs). Only for an
  iterator actually stepped and not done, and never where the
  interpreter forbids it: the JS binding tears down inside a QuickJS
  finalizer, where no JS may run.
- "An iterator's iterator is itself" needs care where one object is both
  (C#'s `yield return` object: until its `GetEnumerator()`, `MoveNext()`
  gives nothing). The plugin remembers which enumerators it handed out,
  and only those are their own iterators, and only those are disposed of
  at their last release: closing every disposable the core lets go of
  would close files.
- Batching across a costly boundary (JNI) needs the count of values made
  before an exception to survive it: Java's `Bridge.next` fills an array
  and bumps a one-element counter as it goes, and the C side reads it
  after clearing the exception, converts those values, then rethrows.
- A language without an iteration protocol (Perl) takes its most common
  convention, and the binding's own iterators use the same one: in Perl
  an object with a `next` method that returns the empty list at the end
  is an iterator, `Ugly::iter` returns such objects, and an array's
  iterator is one too (`Ugly::Iterator`). Then a Perl loop is the same
  over every language's values, and other languages loop over Perl's
  hand-written iterators. The end must be a value no element can be:
  the empty list, not `undef`.

## Threads

- **One thread per runtime**, unless the language can serve every thread
  (`UGLY_CAP_ANY_THREAD`: Python through the GIL, the JVM, the CLR). Then
  every entry point may be called from any thread at once, `release`
  included, and the plugin serializes what needs it.
- **Never hold a lock of your own while calling out** through the core:
  another thread may be calling back in. Python releases the GIL around
  calls out (`OUT()`); C#'s caches use concurrent dictionaries, and its
  proxy cache releases outside its lock.
- Threads your language starts need a ctx of their own:
  `ugly_ctx_thread` makes one, deleted when the thread ends.
- **Release from a finalizer thread, not from inside the GC.** A release
  can run plugin code synchronously (on the value's home thread), which
  may call back into your runtime. GHC's C finalizers run inside the GC,
  so Haskell's foreign values use Haskell finalizers (`Foreign.Concurrent`),
  which run on a thread of their own; `ugly_release` takes a NULL ctx
  there. Haskell taught this.
- **"The current runtime" may be per OS thread.** A plugin whose code
  runs outside its entry points (Haskell's lazy thunks, forced later)
  can't keep the runtime in its own state: Haskell keeps it in a C
  thread-local, set and restored by every entry point, and only resolves
  handles when there is one.
- **Interruption is two halves** (`UGLY_CAP_INTERRUPT`, rule 10). The
  `interrupt` slot runs in a signal handler or on a foreign thread, in the
  middle of anything: it may only arrange for your interpreter to look
  (`lua_sethook`, an atomic flag, a byte on a pipe). The look happens on
  the thread running the call, in a hook or the interpreter's own loop,
  and asks `ugly_interrupted(ctx)`: true once, and only then do you stop
  the language's code, as its own interruption would. Never stop on your
  own flag alone: the core may have delivered the interrupt already (it
  refuses the next call out), or the call may be over. The mock's `poll`
  is the whole pattern in six lines. If your interpreter can only be told
  on its own thread (Lua's `lua_sethook` is for a signal handler there,
  and walks frames the running state may free), have the slot do nothing
  elsewhere (`ugly_ctx_on_thread`) and leave out
  `UGLY_CAP_INTERRUPT_ANY_THREAD`. Lua taught this. An interpreter that
  polls on its own (QuickJS's interrupt handler) needs only the flag, and
  any thread may set it; if it raises the interruption itself, remember
  that you asked (a flag the handler sets), so the boundary can tell it
  from an error of that name, and raise an interruption that comes back
  from a call out the same way (QuickJS: uncatchable). JS taught this.
  An interpreter that must be told with its lock held (CPython's
  `PyThreadState_SetAsyncExc` needs the GIL) gets a thread of the
  plugin's own, which the slot wakes through a pipe; that thread must
  know which thread runs the language for the ctx, and a thread still
  waiting for the lock isn't one yet, so each thread also asks
  `ugly_interrupted` itself when it gets into the language's code. Take
  back an interruption the thread didn't raise before it left that code,
  and give the interrupt back to the core (`ugly_interrupt`), or it
  fires in a later call. Python taught this.
  A language whose interruption is an asynchronous exception thrown by
  another thread (GHC's `throwTo`) has one more window: the throw is under
  way until the target takes it, and the target may by then be calling out
  or returning. Keep a record of each throw under way, wait for it before
  a call out, and at the end of the entry catch one that arrives late and
  give the interrupt back. Do the bookkeeping where the exception can't
  land: one that leaves a foreign export ends the process. Haskell taught
  this.
- **Test it under ThreadSanitizer** as well as helgrind: helgrind doesn't
  model atomics, TSan does. On recent kernels TSan needs address
  randomization off: `meson setup build-tsan -Db_sanitize=thread`, then
  `meson test -C build-tsan --wrapper "setarch x86_64 -R"`.

## Lifecycle

- `init` runs once per process. A one-way interpreter (CPython, perl's
  `PERL_SYS_INIT3`, the JVM, the CLR) has no `term`, and isn't
  `UGLY_CAP_RESTARTABLE`. Don't tear down what can't come back: after
  `PERL_SYS_TERM`, perl can't start again in the process.
- A runtime's deletion releases every value first, while the interpreter
  still runs, so your finalizers run then.
- **Paths are absolute.** The plugin directory passed to `init` may be
  relative (`UGLY_PLUGIN_PATH=build/...`); the CLR loads assemblies by
  absolute path only.
- **Fork.** The host may fork at any time, and the child has only the
  forking thread. If your interpreter must be told (CPython: `os.fork()`
  calls `PyOS_BeforeFork` and `PyOS_AfterFork_*`), register `pthread_atfork`
  handlers that do the same for a fork from C, and stay out of the way when
  the interpreter forks itself (an `os.register_at_fork` callback marks
  it). The core already holds its own locks across a fork. Test it with a
  second thread busy in your interpreter: the deadlock only shows then.
  And an `atexit` handler of yours runs in the child too, when it exits:
  one that enters the interpreter, or ends a thread, does it in a process
  that has neither the interpreter's threads nor yours. Remember the
  process you registered it in (`getpid()`), and do nothing in another.
  Haskell's flush hung there (the RTS's lock, held by a thread left in
  the parent), and Python's waker crashed the CLR.
- **Load your helper code where later code sees it.** The CLR's isolated
  load context (`load_assembly_and_get_function_pointer`) would have given
  fixture assemblies a second copy of the `Ugly` types; the default context
  (`hdt_load_assembly`) doesn't. Haskell's module libraries link the
  plugin's own package (`libugly_hs.so`) for the same reason.
- **Code loaded after the runtime starts may need declaring.** A compiled
  library dlopen'ed into a running garbage-collected runtime isn't one the
  runtime knows about. GHC registers foreign exports as roots only in
  `hs_init` and in its own linker, so a top-level value in a later library
  could be collected while its code still refers to it: start the RTS
  with `keep_cafs`. Never close such a library, as the runtime holds
  pointers into its code, and open it `RTLD_LOCAL`, so two of them can
  have symbols of the same name. Haskell taught this.
- **Let the toolchain that knows its runtime link it.** A Haskell library
  that Template Haskell loads into ghc must not bring an RTS of its own:
  ghc's may be another flavour. So the RTS is linked by a library of its
  own (`libugly_rts.so`), not by the package (`libugly_hs.so`).

## Bindings

- **Link no interpreter library.** The binding is your plugin's source
  compiled again (`-DUGLY_BINDING`) as the language's native module, using
  the host's interpreter symbols. Debian's `python3` and `lua5.4` are
  statically linked: a second interpreter in the process is fatal.
  (.NET's binding is `Ugly.dll` itself; it needs no native shim.)
- **Register, then attach**: `ugly_lang_register` with the plugin compiled
  in, then `ugly_rt_attach`, so code elsewhere asking for your language
  reaches the host's interpreter instead of starting another.
- **One runtime per interpreter, and a detach that leaves it usable.**
  Refuse a second attach to the same interpreter (`UGLY_ERR_IN_USE`; the
  core refuses it for a language without `MULTI_RUNTIME`). After
  `rt_delete` on an attached runtime the interpreter is still the host's
  and still holds your proxies and your module: their entry points must
  raise the language's error there, not reach for a runtime that's gone
  (one check where they take the ctx: `need_ctx`, `xs_ctx`), and their
  finalizers must still release.
- **`rt_attach` sets up all that `rt_new` does**, not what your binding's
  entry point happened to do before calling it: a C host with your
  language built in attaches with no binding (Perl's helper packages were
  defined by `boot_Ugly` only). Where the host owns how modules are found,
  define yours in its interpreter (JS). Test it from C: a
  `tests/<lang>/attach.h` puts your plugin through the conformance groups
  attached to an interpreter the test made.
- **Attach on first use, on that thread**, not at import: HAProxy loads Lua
  states on its main thread and runs them on workers.
- **A finalizer mustn't release on the spot** if the engine can't run its
  own code inside its collector (QuickJS). Releasing a foreign value can
  run anything, including a destructor that calls back into you. Queue the
  release and run the queue where your language's code may run (JS: at its
  next call out, and when the current call into it returns).
- **Drain at your entry points.** A host program runs its own code without
  entering its runtime through the core, where queued releases run. Call
  `ugly_rt_drain` wherever the host's code uses `ugly` (it is one atomic
  load when nothing is queued). For a `UGLY_CAP_ANY_THREAD` language this
  isn't optional: releases to it are *always* queued, so a program that
  only calls out kept every object it had ever passed (Python: 9 MB to
  147 MB over 300,000 calls) until the bindings drained (Python's
  `need_ctx`, Java's `native_ctx`, C#'s `Ops.Ctx`, Haskell's `currentCtx`).
- **Give each entry point its own scope for temporaries** if the language
  has one (Perl's `SAVETMPS`/`FREETMPS`, JNI local frames). A caller that
  isn't your language has no scope around you: Perl's mortals made outside
  one lived until the interpreter was destroyed.
- **Name things with the core's words.** `language(p)` is
  `ugly_handle_rt` then `ugly_lang_name(ugly_rt_lang(rt))`, and `traits(p)`
  spells each bit with `ugly_trait_name`, so `"entries"` reads the same in
  every binding; only the collection holding them is the language's own (a
  frozenset, a Lua set table, a JS array, a Perl list, a `Set<String>`).
- **Prune proxy caches when proxies die**, not only when they're looked
  up: Java's map kept an entry per foreign value ever seen.
- **Tear down on the thread that attached.** Lua uses a `__gc` sentinel,
  Python `atexit`, Perl an `END` block, Java JVMTI's VMDeath (shutdown
  hooks run on new threads). .NET's `ProcessExit` runs on another thread,
  so its teardown is an explicit `Interop.Shutdown()`.
- **A compiled language's binding is a library the program links.**
  Haskell's is the package `ugly` itself (`binding.c`, the plugin in
  binding mode, inside `libugly_hs.so`), and `Ugly.withUgly` brackets the
  program's use of it. The plugin's own library, which starts an RTS,
  must not come along: a second runtime system in one process is as fatal
  as a second interpreter.
- **The host's own code runs outside your entry points.** Whatever your
  plugin keeps as "the current runtime" for an entry (Haskell: a C
  thread-local) needs a fallback for the host's code: the attached
  runtime.

## Compiled languages

Every interpreter can find a module by name, list an object's members and
call a function with whatever arguments arrive. A compiled language has
none of that at run time. Haskell's plugin
([doc/languages/haskell.md](languages/haskell.md)) moved it to compile time, and
the shape should carry over to the next one:

- **A module is a library built for UGLY.** An export module, written by
  hand, lists what crosses; code generated at compile time (Template
  Haskell's `uglyModule`) writes the table: each export as a value with
  closures for what the protocol may ask (type name, text, members,
  elements, a call). Nothing is reflected at run time.
- **Polymorphism becomes overloads.** Each polymorphic export is expanded
  into one instantiation per instance in scope, and a call picks the
  cheapest by its arguments' conversions, like Java's overloads. Ties are
  refused, listing what would decide them; the hint call option is the
  language's own way to name types (type applications).
- **Conversions follow the language's literals**: an int goes wherever an
  integer literal could, at a cost, and is refused rather than wrapped.
- **The library joins the plugin's runtime.** Module libraries link the
  plugin's own package and no runtime system of their own; the plugin
  finds each by a symbol named after its module, longest prefix first on
  a path. Never close one: the runtime holds pointers into it.
- **The binding is the package.** A program in the language links the same
  package, which carries the plugin in binding mode; it attaches to the
  program's runtime instead of starting one.
- **Laziness or other deferred evaluation has to be forced inside the
  entry point's catch**, or an error escapes after it.
- **Look for the language's own REPL library before leaving out `eval`.**
  Java's is JShell (`jdk.jshell`), whose execution engine is a provider:
  the Java plugin gives it one that runs snippets in its own JVM, on the
  calling thread, and keeps the value and the exception themselves
  (JShell's engines give strings). The compiler isn't reentrant, so refuse
  an eval nested in one (`NOT_CAPABLE`), and serialize the rest. C# has
  Roslyn's scripting API and Haskell the GHC API, both outside what the
  plugins load today.

## Performance

Measure with `tests/bench.c` (`meson test -C build --benchmark --verbose`):
C calling your language, your language natively, every pair, and threads.
[doc/benchmarks.md](benchmarks.md) has the current numbers. The first run
found these, now fixed:

- **Cache what you resolve.** .NET and Java resolved every call by
  reflection: the methods of that name, their parameters, scoring each
  overload. Cache the candidates per (type, name), and the chosen overload
  per argument signature. The signature is what the scoring looks at:
  argument types, and value classes where scoring depends on values (which
  integer types a number fits, whether a string could be a char). This cut
  calls into .NET from 358 to 145 ns at the time (123 ns now).
- **Don't allocate per call.** Perl's `&{}` overload made a closure on
  every call of a foreign function (two thirds of the call's cost). Make
  such things once per proxy, without creating a cycle that keeps the
  proxy alive. Watch for APIs that copy: `GetMethods()`, `getMethods()`,
  `GetParameters()` return new arrays each time.
- **Cache traits.** Calling a class that can only be instantiated
  constructs it, which needs the callee's traits: ask once per proxy, not
  per call.
- **Don't add a lock on the call path.** The core's handle lookup takes no
  lock, so calls into separate runtimes scale with threads (it was one
  global lock, and adding threads made the total slower). A plugin-wide
  lock on every call would put that back.
- **Each crossing costs.** Every JNI call into Java costs 30 to 60 ns of VM
  transition; Java's call was about five of them (boxing the argument, the
  call, classifying the result, unboxing it, the argument array). Count them
  with perf (`linux-tools-generic`; JIT frames need
  `JAVA_TOOL_OPTIONS="-XX:+UnlockDiagnosticVMOptions -XX:+DumpPerfMapAtExit"`).
  Classify a value with one call into the language, not a check per type
  (Java's eleven `IsInstanceOf` were 11% of a call), and never look things
  up by name on the call path: JNI's `FindClass` walks the Java stack to
  find its caller's class loader (12% of a call, until it was cached).
- **Cross once per call.** Java's call now makes one JNI call into Java:
  both sides share a per-thread direct buffer, where C writes the
  primitive arguments (and ASCII strings: JNI's `NewString` and
  `GetStringChars` were most of a string's cost), and Java boxes them,
  calls, and writes back a primitive result's kind and bits. Read the
  buffer before calling anything, so a call that comes back in on the same
  thread can reuse it; and key it to what really owns it (Java's virtual
  threads have their own `ThreadLocal`, not their carrier's).
- **Measure honestly.** Let JITs warm up (the benchmark's growing runs do),
  and turn debug checks off: the JVM's `-Xcheck:jni`, which the tests turn
  on, made each call into Java about 40% slower.

## Testing tips

- **valgrind** runs the whole suite (`--setup valgrind`) and fails on any
  leak. A VM whose JIT and GC are beyond memcheck goes in its own suite
  (`jvm`, `clr`), left out of the valgrind and helgrind setups.
- **Don't rely on undefined behaviour to provoke a fault.** GCC 13 folds
  `1 / x` into a comparison even at `-O0`, so `1 / 0` returned 0 and the
  `dotnet-signals` test passed on GCC 11 but not on Ubuntu 24.04. Make both
  operands `volatile`.
- **Prove the test fails without the fix.** Disable the fix, run the test,
  put it back. The fork fix's HAProxy test passed without it (HAProxy's
  master has one thread); the C test with a busy Python thread failed 20
  out of 20.
- **A runtime that reserves a huge address range** defeats valgrind's
  `--track-origins`: GHC's RTS reserves 1 TB at startup, and even a plain
  Haskell `main = print 1` never finishes under it. Without origins it runs
  in seconds, so suite `ghc` has its own setup (`valgrindghc`) with the
  same checks minus origins. Bisect valgrind's flags before blaming the
  plugin. Haskell taught this.
- **Children under valgrind**: a forked child that exits is leak-checked on
  the heap it inherited, which says nothing. Have it report through a pipe
  and end with `SIGKILL`.
- **Fault tests in a child process.** Jumping out of a signal handler that
  another VM's handler called leaves that VM's state half done; let the
  child exit from the handler instead.
- **Another Ubuntu, locally**: a failure only CI's 24.04 shows can be
  reproduced in `docker run ubuntu:24.04`, building the core and your
  plugin there.
- **A test program Meson can't build** (a Haskell program, built by ghc
  in a `custom_target`): Meson 0.61's `test()` takes no custom target, so
  `env` runs it, and the memcheck setup has `--trace-children=yes` so that
  valgrind follows the exec into it. Check first that no other test
  execs anything under valgrind. Haskell's binding taught this.
- **Pairwise finds what the suite can't**: two VMs' signal handlers, two
  runtimes' errors crossing. The JVM's `-Xcheck:jni` found perl resetting
  SIGFPE in `pairwise-java-perl5`.
- **`finalized()` must be deterministic.** A runtime whose finalizers run
  later, on a thread of their own (GHC's), can't count them right after a
  collection. Count weak pointers the collection found dead instead
  (`deRefWeak` is `Nothing` as soon as the GC has run). Haskell's fixture
  does.
- **An explicit `--suite` overrides a setup's `exclude_suites`**: `meson
  test --setup valgrindghc --suite ghc` ran the Haskell–Java pairs under
  valgrind. Name the exclusions too (`--no-suite jvm --no-suite clr`).
- **Re-entry costs C stack, and the core's `UGLY_MAX_DEPTH` (1000) is
  only the core's limit.** A runtime that runs on its caller's C stack
  (GHC's scheduler, about 17 KB a level) overflows 8 MB first: the
  callbacks group's runaway recursion crashed. Measure what's left
  (`pthread_getattr_np`) and refuse a call with the language's own error
  before it's gone, as Lua, QuickJS and .NET do with their own limits.
  Haskell taught this.
