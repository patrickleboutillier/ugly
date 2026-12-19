# Benchmarks

What a call through UGLY costs, measured by
[tests/bench.c](../tests/bench.c). It loads every language built into one
process, with their `conformance` fixtures, and measures:

- **C calling each language:** `ugly_call` on the language's `echo`, with an
  int, a 16-byte string, and a handle (the language's own object, which
  goes home and comes back). Beside it, the same call made natively: the
  fixture's `bench_self(n)`, a loop in the language calling its own `echo`.
- **Each language calling each other one:** `A.bench(B.echo, n)`, a loop in
  A calling B's `echo` through a proxy, for every ordered pair. On the
  diagonal, a language calls its own function passed to it as a value.
- **Threads:** total calls per second from 1 to N threads at once, each
  calling a C callable (only the core is involved), its own Lua runtime, or
  the one Python.

Each measurement doubles its count until a run takes 0.3 s
(`BENCH_SECONDS`), so the first rounds also warm up the JITs. Java runs
without `-Xcheck:jni`, which the tests use and which slows every JNI call.
`BENCH_SECONDS=0.05` makes a quick run.

```sh
meson test -C build --benchmark --verbose
```

## Results

2026-12-08 (after the fixes below, with Java's calls cut to one
crossing): Intel Core i7-1365U, 6 CPUs under WSL2 (Linux 6.6), GCC 11.4,
a `debugoptimized` build (`-O2 -g`); Lua 5.4.4, CPython 3.10.12, QuickJS
2026-06-04, Perl 5.34.0, OpenJDK 21.0.13, .NET 10.0.15, GHC 8.8.4.
Python's row and column were measured again on 2026-12-18, with
interruption in: about 30 ns more per call (each entry records which
thread runs Python for the ctx, and asks the core whether it was
interrupted). It was 130 ns more until the entry stopped calling
`getpid()` to notice a fork: a system call, on every call. Haskell's
too: about 30 ns more per call in and 90 ns per call out (each entry and
each call out is recorded for the thread that throws the interruption).

### C calling each language (ns per call to `echo`)

| Language | int | 16-byte string | its own object | natively, in the language |
|---|---|---|---|---|
| mock | 98.8 ns | 142 ns | 173 ns | 13.1 ns |
| lua | 59.0 ns | 123 ns | 162 ns | 8.5 ns |
| python | 143 ns | 182 ns | 225 ns | 47.0 ns |
| js | 84.3 ns | 119 ns | 179 ns | 19.2 ns |
| perl5 | 178 ns | 282 ns | 290 ns | 28.0 ns |
| java | 225 ns | 248 ns | 434 ns | 0.0 ns |
| dotnet | 117 ns | 284 ns | 252 ns | 0.1 ns |
| haskell | 582 ns | 831 ns | 1082 ns | 0.2 ns |

The JITs inline a native `echo` away entirely, hence the zeros; so does
GHC, whose `echo` is `id`.

### Each language calling each other one (ns per call: row's loop calling column's `echo`)

| Caller \ callee | mock | lua | python | js | perl5 | java | dotnet | haskell |
|---|---|---|---|---|---|---|---|---|
| mock | 20.1 ns | 137 ns | 227 ns | 165 ns | 268 ns | 308 ns | 230 ns | 553 ns |
| lua | 218 ns | 10.3 ns | 290 ns | 452 ns | 325 ns | 366 ns | 252 ns | 569 ns |
| python | 294 ns | 280 ns | 45.7 ns | 274 ns | 439 ns | 443 ns | 358 ns | 659 ns |
| js | 171 ns | 140 ns | 261 ns | 20.6 ns | 294 ns | 342 ns | 238 ns | 567 ns |
| perl5 | 387 ns | 426 ns | 517 ns | 399 ns | 31.7 ns | 589 ns | 486 ns | 831 ns |
| java | 131 ns | 99.3 ns | 215 ns | 131 ns | 239 ns | 70.1 ns | 188 ns | 533 ns |
| dotnet | 308 ns | 281 ns | 420 ns | 310 ns | 473 ns | 493 ns | 77.8 ns | 707 ns |
| haskell | 317 ns | 305 ns | 431 ns | 323 ns | 451 ns | 507 ns | 389 ns | 60.5 ns |

### Threads (total calls per second)

| Each thread calls | 1 thread | 2 threads | 4 threads | 6 threads |
|---|---|---|---|---|
| a C callable (the core alone) | 23.98 M/s | 45.51 M/s | 56.42 M/s | 74.66 M/s |
| its own Lua runtime | 13.74 M/s | 26.55 M/s | 34.83 M/s | 41.91 M/s |
| the one Python (the GIL) | 5.00 M/s | 1.94 M/s | 0.27 M/s | 0.13 M/s |

## Reading them

- **A call across languages costs 150 to 500 ns** between the
  interpreters (Lua, Python, JS, Perl, .NET): 6 to 9 times a native call
  in Python, 30 to 50 times in Lua. It suits calls that do some
  work, not a tight inner loop.
- **Java is the fastest caller, at 100 to 240 ns**, and a callee at 300
  to 600 ns, after the frame below: each call is one JNI call into Java,
  30 to 60 ns of VM transition, plus Java's reflection. An object result
  costs more (its identity, a global ref, and a release when the core
  already had a handle for it). Panama's upcalls (JDK 22+) would be
  cheaper still.
- **Haskell is the slowest callee, at 600 to 1100 ns**, and a fair
  caller (300 to 450 ns to the interpreters). Each call in from C is an
  in-call to the RTS (a bound Haskell thread, run by the scheduler on the
  caller's OS thread), then the arguments are matched against the
  callee's type (`FromUgly`, the overload costs) and the result boxed; a
  handle result also takes a `StableName` and a `StablePtr`. Calls out
  are a `safe` foreign call each. Not profiled yet.
- **Python doesn't scale with threads, and slows down.** Every call into
  Python takes the GIL, and with several threads calling at once the GIL
  changes hands on every call: about 4 µs per call with 4 threads and 8 µs
  with 6.
  That's CPython's design (a free-threaded CPython would change it). Keep
  calls into Python on few threads, or make each one do more.
- **The core scales with threads**: calls into separate runtimes don't wait
  for each other.

## Java's one crossing (2026-12-08)

Profiled with perf, a call into Java spent two thirds of its time in the
JVM's JNI machinery and a fifth in Java: about five JNI calls into Java
per call (boxing each argument, the call, classifying the result,
unboxing it), plus building the argument array. Now each side of the call
shares a per-thread direct buffer: C writes the primitive arguments and
ASCII strings into it, one call to `Bridge.fast` boxes them, calls,
classifies the result and writes a primitive or ASCII result back. Java
calling out (`Foreign.call`) is the mirror image. Strings that aren't
ASCII, and objects, still cross as objects.

| | before | after |
|---|---|---|
| C → Java, int | 419 ns | 225 ns |
| C → Java, 16-byte string | 437 ns | 248 ns |
| C → Java, its own object | 614 ns | 434 ns |
| Lua → Java | 563 ns | 366 ns |
| Java → Lua | 331 ns | 99 ns |
| Java → Python | 415 ns | 184 ns |

## What the first run found (2026-11-26)

The first run, before these fixes, measured:

| | before | after |
|---|---|---|
| C callables, 1 → 6 threads | 13.7 → **3.6** M/s | 20.3 → **63.1** M/s |
| Lua (a runtime per thread), 1 → 6 threads | 11.1 → **3.3** M/s | 12.2 → **34.9** M/s |
| C → .NET, int | 358 ns | 123 ns |
| C → Java, int (without `-Xcheck:jni`) | 1027 ns | 437 ns |
| Perl calling Lua, Python or JS | 730 to 1750 ns | 390 to 500 ns |
| C → Lua, int | 84 ns | 61 ns |

- **The core's lock.** Every call took the handle table's one lock twice:
  to look up the callee, and to check the runtime's queue of deferred
  releases. With several threads, total throughput fell as threads were
  added. The queue is now checked without the lock (an atomic count), and
  a lookup reads the table without it: slots live in chunks that never
  move, and each slot has a sequence number that writers bump around a
  change, so a lookup retries if one happened (a seqlock). ThreadSanitizer
  finds no race, in the threads tests or under the benchmark.
- **.NET and Java resolved every call from scratch**, by reflection: the
  methods of that name, their parameters, and scoring each overload. They
  now cache the candidates per (type, name) and the overload chosen per
  argument signature.
- **Java, profiled with perf**: besides the reflection, every call looked up
  `java.lang.Object` with `FindClass`, which walks the Java stack to find
  its caller's class loader (12% of the call), and classified the result
  with up to eleven `IsInstanceOf` calls (11%). The class is now looked up
  once, and one call to `Bridge.kind` classifies a result. 610 to 437 ns.
- **Perl made a closure for every call** of a foreign function
  (`$f->(...)`, through the `&{}` overload). The code ref is now made once
  per proxy, over a second proxy that holds its own reference, so it
  neither keeps the first alive nor dies with it.
