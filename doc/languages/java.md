# Java

Java on the JVM, through JNI (JDK 21 or later), language `"java"`. How Java
maps onto the protocol is the Java column of [the contract's §10](../contract.md#10-the-languages);
this page is the practical side.

## From Java: the binding

A plain `java` program uses the classes in `ugly.jar`, and `ugly.Foreign`
loads the binding's native library, `libugly_jni.so` (no `libjvm`: the JVM
is yours), from `-Dugly.library=<path>`, else from beside `ugly.jar` (where
it's installed, in `<libdir>/ugly/plugins`), else from `java.library.path`:

```sh
java -cp <libdir>/ugly/plugins/ugly.jar:. Main
java -cp build/plugins/java/ugly.jar:. -Djava.library.path=build/plugins/java/binding Main   # a build tree
```

```java
import java.util.List;
import java.util.function.BinaryOperator;
import ugly.Foreign;
import ugly.Ugly;

Foreign math = (Foreign)Ugly.module("python", "math");
math.invoke("sqrt", 16.0);                                // 4.0

Foreign functools = (Foreign)Ugly.module("python", "functools");
BinaryOperator<Object> times = (a, b) -> (Long)a * (Long)b;
functools.invoke("reduce", times, List.of(1L, 2L, 3L));   // 6: Python calls a Java lambda
```

| `ugly.Ugly` | What it does |
|---|---|
| `module(lang, name)` | imports a module of `lang` in this thread's runtime of it |
| `eval(lang, code)` | evaluates code in a language that can (`UGLY_CAP_EVAL`), Java itself included ([eval](#eval-through-jshell)) |
| `globals(lang)` | a language's global namespace, its variables as members: `((Foreign)Ugly.globals("lua")).get("x")` is Lua's `x` |
| `configure(lang, key, values...)` | options for a language that hasn't started ([Configuring](#configuring)) |
| `kw("name", value, ...)`, `kw(map)` | keyword arguments, passed last |
| `opts().hint(...).context(...)` | other call options, passed last (beside a `kw`, in either order) |
| `isForeign(x)` | whether a value is foreign |
| `language(x)`, `traits(x)` | a foreign value's language (`"lua"`), and what it supports as a `Set<String>` (`[members, elements, entries]`); `IllegalArgumentException` for a Java value. On a `Foreign`: `language()`, `traitNames()` (`traits()` is the bits) |

The binding attaches on the thread that loads `ugly.Foreign`, and tears
down when the JVM ends (JVMTI's VMDeath, on `main`'s thread).

## Foreign values in Java

A foreign value is an `ugly.Foreign`, one per value (`equals` is identity).
Java has no operator overloading, so it's all methods:

| `Foreign` | |
|---|---|
| `call(args...)`, `invoke("m", args...)` | call it; invoke a method with the foreign language's receiver rules |
| `get("x")`, `set("x", v)` | members |
| `get(i)`, `set(i, v)`, `length()` | elements, 0-based |
| `names()`, `traits()`, `traitNames()`, `language()` | member names; `UGLY_TRAIT_*` bits; the traits by name; its language |
| `getEntry(key)`, `hasEntry(key)`, `setEntry(key, v)`, `deleteEntry(key)` | a keyed collection's entries, by any key; `getEntry` is null for one that isn't there |
| `entryCount()`, `entryKeys()`, `hasEntries()` | how many; an `Iterator<Object>` over the keys; whether it is a keyed collection |
| `asMap()` | the collection as a live `Map<Object, Object>` |
| `iterator()`, for-each | the value's own iteration (`Foreign` is an `Iterable<Object>`) |
| `toString()` | its own language's string for it |

Results are `Object`: cast them. A foreign value passed to a Java method
that expects an interface becomes a dynamic proxy for it: its single
abstract method calls the value, and its other methods invoke the value's
by name. So a Lua or Python function works as a `Function<Object, Object>`.

**Entries** (contract §2): a foreign keyed collection (a Python dict, a Lua
table, a Perl hash, a JS `Map`) keeps its entries apart from its members:
`d.getEntry("keys")` is a dict's entry, `d.get("keys")` its method.
`asMap()` gives a `java.util.Map` view for code that takes one; it is live,
so `put` and `remove` change the foreign collection, and keys compare by
its language's rules.

**Iteration** (contract §2): `Foreign` is an `Iterable<Object>`, so
for-each, `forEach` and anything taking an `Iterable` run the foreign
language's own iteration, one value per step: a Python generator runs only
as far as the loop goes, and `break` on an infinite one is fine. A Lua
iterator function works as is (`string.gmatch`). A value its language
doesn't iterate but that has elements (a Lua table) is walked by index.
`toString()` is the foreign language's string (Python's `str()`).

```java
Foreign itertools = (Foreign)Ugly.module("python", "itertools");
for (Object x : (Foreign)itertools.invoke("count", 1)){     // an infinite Python iterator
	if ((Long)x > 3) break;
	System.out.println(x);                                    // 1, 2, 3
}
```

## Java values elsewhere

| Java | goes out as | comes back as |
|---|---|---|
| `null` | NULL | `null` |
| `Boolean` | BOOL | `Boolean` |
| `Long`, `Integer`, `Short`, `Byte`, `BigInteger` (if it fits) | INT | `Long` |
| `Double`, `Float` | DOUBLE | `Double` |
| `String`, `Character` | STRING | `String` |
| `byte[]` | BYTES | `byte[]` |
| anything else | a handle | the original object |

- Members are public fields and methods, then bean getters (`getX()`,
  `isX()` for `x`). Elements are arrays and `List`s. A method of a class
  that isn't public, or whose module doesn't export its package (the
  object `ManagementFactory.getThreadMXBean()` returns), is called through
  the public interface or superclass that declares it.
- **A `Map` is a keyed collection** (`ENTRIES`): its keys are its entries,
  and its members are any object's (`size`, `get`, `isEmpty`), so a Python
  program reads `m["k"]` and `m.size()`. Keys are any object and compare by
  `equals()`. An integer arrives as a `Long`, which equals no `Integer`: it
  finds the `Long` key, then the `Integer` one, which is what
  `map.put(3, ...)` stored; a new integer key is stored as a `Long`. An
  unmodifiable map refuses to change (`NOT_CAPABLE`). Keys come in the
  map's order, from its own iterator, which fails fast if the map changes
  meanwhile.
- `invoke` calls an instance method on the object, or a static method of a
  class (then a method of its `Class` object, `getName`).
- **A function is CALLABLE**: a lambda, whatever its interface, or an object
  whose class implements a `@FunctionalInterface` (`Runnable`, `Function`,
  `Comparator`), and calling it calls that interface's method. An object
  whose only one-method interface is something else (`Closeable`,
  `Comparable`, `Iterable`) isn't a function: `System.out` is a
  `PrintStream` with members, and calling it is refused (`NOT_CAPABLE`).
- A class with a public constructor is a `class` (INSTANTIABLE); one without
  is a `module` of its static members. Public nested classes are members.
- Iterable is what for-each takes (`Iterable`, arrays), and what Java
  iterates besides: an `Iterator` (its own iterator), and streams
  (`BaseStream`). A `Map` isn't, as in Java. Each step is `hasNext()` and
  `next()`, only as many times as asked; a batch crosses JNI once per 256
  values. Releasing the iterator over a stream closes the stream
  (`onClose` handlers run), as try-with-resources would.
- `ugly_to_string` is `toString()`.

## Java as a guest

The plugin creates the JVM when it loads, with `-Xrs`, its class path being
`ugly.jar`, then the `classpath` option, `UGLY_JAVA_CLASSPATH` and
`CLASSPATH`. `ugly_rt_import` loads a class by its full name
(`java.util.ArrayList`), or gives a package (`java.util`) as a module whose
members are its classes and the packages below it. `ugly_rt_eval` runs
Java code through JShell ([below](#eval-through-jshell)). There are no
globals.

```python
java = ugly.module("java", "java")                 # <ugly.Proxy package>
java.util.UUID.randomUUID().toString()             # a class, reached through its packages
java.lang.String.getName()                         # 'java.lang.String': the Class object's own method
```

- **A package is found by loading its classes.** The JVM can't list a
  package, so a member is `<package>.<name>` loaded as a class, else a
  package the JVM knows: one the JDK's modules export, one on the class
  path (its directories and jars, read once, the first time a package is
  asked for), or one a class loaded since is in. What a package lists is
  its public classes and the packages below it, from the same places: a
  class only another class loader can find is reachable but not listed.
  A package is read-only, and one value per name.
- **A class's members are its static ones, then the `Class` object's.**
  `String.valueOf` is the static method; `String.getName()` and
  `System.getField("out")`, which no static member hides, are `Class`'s
  own methods. Only the static ones are listed.

## Calls and options

**Overloads** are chosen by scoring how well each argument converts: an
exact type is best, then an integer narrowed to a parameter it fits, then a
supertype, then a conversion to floating point (`double` before `float`, so
`Math.signum(2)` is `signum(double)`), with `Object` last. A tie
fails with `UGLY_ERR_TYPE` ("ambiguous call"). An overload hint names the
one to use, by the parameter types' `Class.getName()` names, comma-separated
(`"int,java.lang.String"`; `char[]` is `"[C"`). A callable that isn't
overloaded (a lambda, any functional interface) takes only the hint that
names its one method's parameters, `"java.lang.Object"` for a `Function`:
another is refused, never passed on to a call it makes.

```python
String = ugly.module("java", "java.lang.String")
String.valueOf(65)                                # '65': valueOf(long), the best fit
String.valueOf(65, ugly.opts(hint="double"))      # '65.0': valueOf(double)
```

Keyword arguments and call contexts are refused.

## eval through JShell

`ugly_rt_eval` is JShell's (`jdk.jshell`, in the JDK), in the plugin's own
JVM: snippets compile against the class path and run on the calling
thread, with the classes everything else uses, not copies.

```python
ugly.eval("java", "6 * 7")                                   # 42
ugly.eval("java", "int sq(int x) { return x * x; }")         # None: a declaration
ugly.eval("java", "sq(12)")                                  # 144: declarations stay
ugly.eval("java", "import java.util.stream.*; IntStream.rangeClosed(1, 5).sum()")   # 15
twice = ugly.eval("java", "(java.util.function.IntUnaryOperator) n -> n * 2")
twice(21)                                                    # 42: a lambda is callable
```

- **The last snippet's value, if it's an expression.** Code is split into
  snippets as JShell's own prompt splits it, and run in order; a
  declaration, a statement or an import gives null. Declarations stay for
  the next eval, from any thread: there's one JShell per JVM, made on the
  first eval (about half a second), and it outlives a deleted runtime, as
  static fields do.
- **Errors.** Code that doesn't compile raises `ugly.Eval.CompileError`,
  with the compiler's errors as its message; a snippet's exception is
  raised as itself (`NumberFormatException`, with the object as payload).
- **Not nested.** A snippet that calls another language, which evals Java
  again, gets `NOT_CAPABLE`: JShell is in the middle of its own eval.
  Evals from different threads wait for each other.
- From Java, `Ugly.eval("java", code)` is the same, without crossing the
  core: it throws what the snippet threw. `ugly.Eval.lastType()` is the
  static type JShell gave this thread's last value (`TreeSet<String>`), or
  null.
- A JDK without `jdk.jshell` (a `jlink` image that left it out) refuses
  eval with `NOT_CAPABLE`.

## Errors

An error from another language is thrown as `ugly.ForeignException`, with
`type()`, `language()`, `getMessage()` and `payload()`. If it escapes Java
unhandled, it goes on unchanged. `throw new ForeignException(payload)`
rethrows a foreign exception object you got as a payload.

A Java exception going out has its simple class name as its type, and is
itself the payload; it comes back to Java as the same `Throwable`.

## Interrupting Java

Java has no `UGLY_CAP_INTERRUPT`: a host's `ugly_interrupt(ctx)` doesn't
stop Java code. It runs on until its next call out through the core, which
fails with `UGLY_ERR_INTERRUPTED`. A Java loop that never calls out can't
be stopped from outside.

## Threads

The JVM serves every thread (`UGLY_CAP_ANY_THREAD`): there's one, shared by
every thread that uses it. Java threads that call other languages get a
context of their own automatically, deleted when the thread ends. Another
language's thread that calls Java is attached to the JVM (as a daemon),
and detached when it ends. A Java thread that uses a foreign value after
Java's runtime was deleted gets an `IllegalStateException`.

## Configuring

Keys: `classpath` and `options` (JVM options such as `-Xmx512m` or
`-Dkey=value`), ahead of `UGLY_JAVA_CLASSPATH` and `CLASSPATH`:

```python
ugly.configure("java", classpath=["lib/a.jar"], options=["-Xmx64m"])
```

## Pitfalls

- **No `new` from Java.** `call` constructs a class that is callable (a
  Python class), but the binding can't instantiate one that is only
  instantiable (a .NET type, a JS `class`): `call` on it fails.
- **One JVM per process, for good.** The JVM can't be created twice, or
  again after `DestroyJavaVM`. Its class path and options are fixed when it
  starts, so configure them first; configuring later raises an error.
- **Numbers arrive as `Long` and `Double`.** Cast, or use `Number`.
  Arguments narrow to `int`, `short`... parameters only when the value fits.
- **Releases follow the GC.** A `Foreign` releases its handle when it's
  collected (a `Cleaner`), so foreign objects live until the JVM's next
  collections. That goes for a foreign iterator a for-each left early too:
  a Python generator is closed when its `Foreign` is collected.
- **A stream is iterated once**, as in Java: a second `ugly_iter` on it is
  Java's `IllegalStateException`.
- **Overloads.** An INT argument is a `Long`, so `f(long)` beats `f(int)`,
  and both beat `f(double)` and `f(Object)`. When the choice matters, give
  a hint.
- **Arrays are fixed size.** Splicing a Java array fails with
  `UGLY_ERR_NOT_CAPABLE`; `List`s resize.
- **Diagnostics go to stderr.** The JVM's own output is sent to stderr. Under
  `-Xcheck:jni`, the JVM warns at exit ("handler modified") when another
  runtime installed signal handlers after it. The CLR does, and passes
  faults outside managed code on to the JVM's handlers, so Java's null and
  divide checks keep working.
- **Not under valgrind.** The JVM's JIT and GC confuse memcheck; tests with
  a JVM are suite `jvm`, left out of the valgrind setup.
