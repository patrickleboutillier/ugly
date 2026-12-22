## State (2026-12-22)

- **`master`**: the v2 core (libugly 2.10.0, plugin ABI 7, with `ugly_interrupt` in the core, the mock, Lua, JS, Python, Perl and Haskell; 2.14.0 is the last release); plugins for the mock, Lua (5.4 or 5.3), CPython, JS (QuickJS), Perl 5, Java and C# (.NET), and Haskell (GHC); bindings for Lua (both versions), Python, JS (qjs), Perl, Java, .NET and Haskell (the package `ugly`, `Ugly.withUgly`).
- **Tests**: 259 pass here, and CI runs all of them.
  - The conformance suite: 96 runs (12 groups × 8 plugins).
  - Pairwise: 56 ordered pairs.
  - The core alone: `fixed-size` (with a test language it registers), `symbols` (a host exporting the names of the core's internals), `rt-get` (threads asking together for an any-thread language's first runtime), `rt-race` (threads calling into a runtime while it's deleted), `interrupt-race` (a thread interrupting another's calls while it makes and deletes runtimes), `core-rules`.
  - Attach mode: the 12 groups again for Lua, Perl, JS, Python and Java (an interpreter the test makes and attaches to), with `attach-<lang>` (the host's side of an attach).
  - The plugins' own: Haskell's 6, `java-plugin`, `dotnet-plugin`, `perl5-modules`, `dotnet-signals`, `python-fork`.
  - The bindings: 9, plus `configure-java` and `python-output-lua5.x` for each Lua.
  - The tools and examples: `ugly-script` (the script interpreter running `tools/words.ugly`); the examples (7, the relay through all seven languages and the REPL's two runs among them), plus `bash-builtin` when bash's loadable-builtin headers are installed and 4 HAProxy runs when `haproxy` is installed.
  - Under valgrind: the 150 without a JVM, a CLR, GHC, HAProxy or the bash builtin are clean, and the 31 with GHC (but no JVM or CLR) under `valgrindghc`. Helgrind finds no races (`tests/helgrind.supp` names the one place the core reads without the lock on purpose, `h_drain`'s look at the queue, from the reader's side and the writer's).
- **The Docker image**: (`Dockerfile`, 2026-11-29) builds every language on Ubuntu 24.04, runs the 257 tests that don't need Lua 5.3, installs UGLY in `/usr/local` (`meson install`, 2026-12-10: `doc/install.md`), then runs a hello program per language, the REPL, an `ugly` script and a C program against the install, and the relay (`docker/check.sh`); it's built on every change CI runs on, as the test of the install.

- **Done, beyond the original plan:** Java and its binding; Perl's namespace import and ties; `ugly_configure`; threads (any-thread runtimes, runtimes the host serializes); Lua 5.3; foreign functions as Lua functions; call options (keyword arguments, Perl's context, Java's hints); CI; source releases; the HAProxy proof of concept, in both of HAProxy's Lua modes on several threads, and with Python started before HAProxy forks (fork handlers in the core and the Python plugin); the C# plugin (the CLR through `hostfxr`) and its binding; Haskell (GHC: compiled export tables, module libraries, the conformance suite, music-diatonic, the binding).
- **The REPL went from seven languages to four** (2026-12-18, the author's direction): `ugly-repl` and the script interpreter `ugly` take Python, Lua, JS and Perl, the languages that run code at run time and share their globals by name. Java, C# and Haskell had been written at the prompt too, each by a contrivance (JShell with a typed `it`, Python syntax over .NET reflection, a ghc run per line or block); those were removed, so that what to expect is plain: a compiled language is used from a script as a library (`ugly.module`; `Primes`, a lazy Haskell library, comes with the REPL to show it), or written as a program of its own with its binding, mostly one language to one other. The contract is unchanged: its Scope says these tools aren't part of it.
- **Decision 6** (Latin-1 decoding) was **revised** so that bytes round-trip; it's flagged to the author in the contract.
- **What Haskell made explicit** (2026-11-26, at the author's request): the contract and the headers' comments now state four assumptions Haskell broke without needing a core change: `want` may choose what runs (§1); a module may need building, and `eval`/`globals` may be absent (§2); a sequence may be infinite, so `length` may not return (§2); identity is best effort where the language has none (§3, plugin rule 6). Writing these down found a hang: `ugly_splice` called `length` for its range check before the plugin could refuse, so splicing `[0..]` never returned. Fixed (libugly 2.6.0, released in v2.6.0; 2026-11-27): `UGLY_TRAIT_FIXED_SIZE` (bit 4), which the core checks with `describe` before the range check (`fixed_size` in `protocol.c`); a plugin must report it for a sequence that may be unbounded (Haskell does for every immutable one, `elemsSplice` = `Nothing`), and may for others (the rest don't yet; their `splice` still refuses).

- **Tags:** `v0.01` is the original 2013–2014 code, including Java and JNA. `v0.02` is the v1 reference: the original contract with a Perl 5 plugin and XS binding, a Meson build and a TAP suite. v1 was removed from the tree on 2026-11-24 at the author's request.

- **The contract** was approved on 2026-11-24 (PR #1).
- **Haskell** is done (2026-11-26); the author decided against a cap on `length` of lazy lists (as in Haskell).

## Releases

Each is a source tarball (`.github/workflows/release.yml`) and, from 2.8.0, a Docker image (`.github/workflows/docker.yml`). Newest first: 2.14.0 is the last.

- **v2.14.0** (2026-12-22): the bash builtin `ug` (`enable -f ug.so ug`), installed as `<libdir>/bash/ug.so`, in the Docker image, with its guide `doc/bash.md`: Python, Lua, JS, Perl and Java code, and C# and Haskell modules, called from the shell at about 9 µs a call, with the shell a language of its own to call back; every binding constructs a foreign class (`$cls->new` in Perl, `Foreign.newInstance` in Java, `Ugly.new` in Haskell); fixes from the 2026-12-18 docs review (Python's `ugly.rethrow` and `append` on an infinite list, Lua's `ugly.tostring` and `ugly.is_proxy` on `mod.f`, `ugly`'s JS `print`); plugins ship with the core (decision 35); libugly unchanged, 2.10.0, plugin ABI 7.
- **v2.13.0** (2026-12-18): a call can be interrupted, `ugly_interrupt` from another thread or a signal handler: the innermost call fails with `UGLY_ERR_INTERRUPTED`, Lua, JS, Python, Perl and Haskell stop their own code, loops included, and raise what each uses for an interruption, Java and C# stop at their next call out; `ugly`, a script interpreter in `tools/`, a C host running blocks of Python, Lua, JS and Perl that share their globals by name (`doc/scripts.md`), installed in `bin`; ugly-repl is for those four languages, Java, C# and Haskell being used from it as libraries, with `Primes`, a lazy Haskell library, installed with both; a bash builtin, a prototype in `examples/bash/` (not installed): `ugly lang code` calls into any language from the shell, the languages call back into shell functions, and Ctrl-C stops a Python, Perl, Lua, JS or Haskell loop; fixes: a fork's child no longer hangs at exit with the Haskell plugin loaded, the bash builtin keeps the shell's signals on the shell's thread; libugly 2.10.0 with the new API, plugin ABI 7.
- **v2.12.0** (2026-12-11): Perl's remaining sugar: what a class package's `new` makes is blessed into that package, an `Ugly::Proxy` (`ref($obj)` is the class; called with an instance first, a sub of a class package is that instance's method), a proxy used as a number is the number it prints as or dies, and the `modules` option requires modules when a Perl runtime starts; the Java attach tests' JVM prints to stderr; libugly unchanged, 2.9.3.
- **v2.11.1** (2026-12-11): attach mode tested from C in Lua, Perl, JS, Python and Java, and what that fixed: a C host attaching its own perl or QuickJS context works without the binding, a second attach to an attached interpreter is refused, and what a host kept of UGLY after a detach raises its language's error; libugly 2.9.3, no API change but `ugly_rt_attach` refuses a second runtime of a one-runtime language, plugin ABI 6.
- **v2.11.0** (2026-12-11): `eval` for Java, through JShell, so ugly-repl's Java lines are Java; `meson install` puts every part under the prefix where its language looks (`doc/install.md`), and the Docker image's build tests that install; fix: a call that loses the race with its runtime's deletion on another thread gets `UGLY_ERR_STALE_HANDLE`; libugly 2.9.2, no API change, plugin ABI 6.
- **v2.10.0** (2026-12-10): `globals(lang)` in every binding, with a global namespace's variables as its members (JS's `let` and `const`, Perl's by sigil), so ugly-repl's languages see each other's variables (`py`, `lua`, `js`, `pl`); Java packages and .NET namespaces as modules; Python's `ugly.Method`, JS's `JSON.stringify` of a foreign value, ugly-repl's `--quiet`; Java's calls in one JNI call into Java, Haskell's `withUgly` on several threads at once; fixes: Haskell's output on a pipe kept at exit, a Java object CALLABLE only when it's a function (calling `System.out` closed it), the 2026-11-27 review's leftovers; libugly 2.9.1, no API change, plugin ABI 6.
- **v2.9.0** (2026-12-08): ugly-repl, one prompt for all seven languages, and what it found: JS `Array` methods on foreign sequences, Lua `eval` giving an expression's value, decision 26, and a handle's language and traits by name in the core and all seven bindings; libugly 2.9.0, plugin ABI 6.
- **v2.8.2** (2026-11-29): the review's last crashes: Haskell checks the C stack on every entry, Perl frees what an entry holds when perl dies and stores and splices tied arrays through their ties, a JS release after the teardown is safe; libugly unchanged.
- **v2.8.1** (2026-11-29): the Docker image finds modules beside your program, and its guide, `doc/docker.md`; libugly unchanged.
- **v2.8.0** (2026-11-29): the 2026-11-27 review's fixes, the members/entries split with `ENTRIES` in all eight languages, resizing and deleting from Python and JS, the Docker image; libugly 2.8.0, plugin ABI 6.
- **v2.7.0** (2026-11-27): iteration and `ugly_to_string` in the core and all eight languages; libugly 2.7.0, plugin ABI 5.
- **v2.6.0** (2026-11-27): Haskell: the plugin, its binding and music-diatonic; `UGLY_TRAIT_FIXED_SIZE`.
- **v2.5.2** (2026-11-26): Java's JNI calls cut, forking after Python started.
- **v2.5.1** (2026-11-26): the benchmarks and what they fixed: a lock-free handle lookup, cached reflection.
- **v2.5.0** (2026-11-26): the C# plugin and binding, the language guides.
- **v2.4.0** (2026-11-25).
- **v2.3.0** (2026-11-25).
- **v2.2.0** (2026-11-25): the first.

## Making a release

Releasing is outward-facing: only when the author asks.

1. Set the version in `meson.build`, and where the docs quote it: `doc/docker.md` (twice: under "Tags" and in the `FROM` line), the release list above, and a new entry at the top of `TODO.md`'s "Done" section.
2. If the core changed, set `src/meson.build`'s library version too, with `CLAUDE.md` and `src/CLAUDE.md`, which quote it beside the plugin ABI.
3. Merge, tag `vX.Y.Z` on master, and push the tag. CI checks the tag against `meson.build`'s version, runs `meson dist` (build and test from the tarball) and publishes. `gh workflow run release.yml` is a dry run.
4. The same tag builds the Docker image and pushes it to `ghcr.io/patrickleboutillier/ugly` (`.github/workflows/docker.yml`, whose own dry run is `gh workflow run docker.yml`). 2.8.0 was the first, and a package's first push is private until it's made public in its settings.

## Landscape (2026)

| Approach | What covers it today |
|---|---|
| In-process polyglot runtime | GraalVM Polyglot/Truffle (requires their VM and their language implementations) |
| Language-neutral interfaces + ABI | Wasm Component Model / WIT, WASI 0.2+ (requires compiling to Wasm, which shuts out native CPython/Perl/JVM ecosystems) |
| Plugin hosts | Extism, Wasmtime embeddings |
| Java ↔ native | Panama FFM API (final since Java 22) replaces JNI and JNA |
| Pairwise bridges | Inline::*, PyO3, JPype, napi-rs |
| Out-of-process | gRPC, Cap'n Proto, JSON-RPC |

**UGLY's niche** is embedding the *real* interpreters in one process and letting them call each other through a neutral C core. That niche is still largely unfilled.

## Docs

- `doc/design-essay.md` is in the author's first-person voice; the author verified its Inline::Java claims on 2026-11-24. It describes the 2013 design historically.
