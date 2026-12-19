# JavaScript (QuickJS)

JavaScript on [QuickJS](https://bellard.org/quickjs/), built from a pinned,
checksummed release (`subprojects/quickjs.wrap`), language `"js"`. How JS
maps onto the protocol is the QuickJS column of [the contract's §10](../contract.md#10-the-languages);
this page is the practical side.

QuickJS is a small, complete ES2023 engine, not Node.js: there's no npm,
`fs`, `http` or CommonJS. Node is in [TODO.md](../../TODO.md).

## From JS: the binding

The binding is the native module `build/plugins/js/binding/ugly.so` (installed
as `<libdir>/ugly/js/ugly.so`), which the `qjs` built beside it imports
(`qjs` loads native modules by path). QuickJS's C API changes between
releases, so it must be that `qjs`, which `meson install` installs too
([doc/install.md](../install.md)):

```js
import * as ugly from "/path/to/ugly.so";

const functools = ugly.module("python", "functools");     // a module of another language
functools.reduce((a, b) => a * b, [1, 2, 3, 4, 5]);       // 120: Python calls a JS function
const date = ugly.module("python", "datetime").date(2026, 11, 25);
date.isoformat(); date.year;                              // "2026-11-25", 2026
```

| Function | What it does |
|---|---|
| `ugly.module(lang, name)` | imports a module of `lang` in this thread's runtime of it |
| `ugly.eval(lang, code)` | evaluates code in a language that can (`UGLY_CAP_EVAL`) |
| `ugly.globals(lang)` | another language's global namespace, its variables as members: `ugly.globals("perl5").x` (or `.$x`) is Perl's `$x`, `ugly.globals("python").n` a Python global; JS's own is `globalThis` |
| `ugly.configure(lang, { key: value or [ ... ] })` | options for a language that hasn't started ([Configuring](#configuring)) |
| `ugly.kw({ name: value })` | keyword arguments, passed last |
| `ugly.opts({ hint: ..., context: ... })` | other call options (strings), passed last (beside a `kw`, in either order) |
| `ugly.entry(p, key)`, `ugly.setEntry(p, key, value)`, `ugly.deleteEntry(p, key)`, `ugly.entries(p)` | a keyed collection's entry by any key, whatever member has that name ([Foreign values](#foreign-values-in-js)) |
| `ugly.isProxy(v)`, `ugly.isError(e)` | whether a value is foreign, or an error from another language |
| `ugly.language(p)`, `ugly.traits(p)` | a foreign value's language (`"python"`), and what it supports as an array (`["members", "elements", "iterable"]`); a `TypeError` for a JS value |
| `ugly.gc()` | runs QuickJS's collector, then its finalization callbacks |

The path is absolute, or relative to the importing script.
`await import(path)` works too, in a module (`qjs -m`, a `.mjs` file, or a
file with a static `import`). From a build tree, `UGLY_PLUGIN_PATH` lists
the directories of the other languages' plugins:

```sh
UGLY_PLUGIN_PATH=build/plugins/python build/subprojects/quickjs-2026-06-04/qjs script.js
```

The binding is for other languages: `ugly.module`, `ugly.eval` and
`ugly.globals` with `"js"` throw a `TypeError` (use `import` and `eval`).

Embedded runtimes (JS called from another language) have the same API as
the built-in module `"ugly"`: `import * as ugly from "ugly"`.

## Foreign values in JS

A foreign value is a proxy object, one per value (`===` is identity).

- `p.x`, `p.x = v`: members. `p[0]`, `p[i] = v`, `p.length`: elements,
  0-based (`length` only for values with elements).
- `p.m(x)` invokes `m` with the foreign language's receiver rules. A member
  that is a class stays the class.
- A foreign function or class is a function proxy: `f(x)` calls it, and
  `new Cls(x)` constructs. A class that can only be instantiated (a Java
  or Perl class) needs `new`: calling it without is that language's
  error.
- **Iteration is the foreign language's own** (contract §2): `for...of`,
  spread and `Array.from` run what that language's loop runs, one value per
  step, so a Python generator runs only as far as the loop goes, and
  `break` on an infinite one is fine. A Lua iterator function works as is:
  `[...string.gmatch(s, "%a+")]`. A value its language doesn't iterate but
  that has elements (a Lua table) iterates as any array-like does, through
  `Array.prototype.values`.
- `String(p)`, `` `${p}` `` and `p.toString()` give the foreign language's
  stringification (Python's `str()`, Lua's `tostring`); a value it has none
  for is `[object ugly.Proxy]`.
- `JSON.stringify(p)` gives what the value holds, through the proxy's
  `toJSON`: a foreign sequence is an array (a Python list, a Perl array),
  a keyed collection an object of its entries (a dict, a Perl hash), by
  key, so a member doesn't hide one (a dict's `"items"`), and a key that
  isn't a string or a number is left out. A Lua table is an array when its
  entries are its elements (`{10, 20}`), an object by key otherwise
  (`{10, n = 1}` is `{"1":10,"n":1}`). Any other value is its members,
  methods left out as JSON leaves out functions; one whose members lead
  back to its own kind (a Python `date`, through `min`) is JSON's
  circular-reference `TypeError`.
- A proxy's prototype holds only those three (`[Symbol.iterator]`,
  `toString`, `toJSON`); its own members come first, so a Java object's
  `toString` is Java's. A foreign sequence's prototype then inherits
  `Array.prototype` (below).
- **A foreign keyed collection** (a dict, a table, a hash) reads as an
  object does: `p.k` and `p["k"]` are the member of that name, then the
  entry; `p[3]` the entry 3, else `"3"`, unless the value has elements
  too (a Lua table), where `p[3]` is the element, 0-based, as on every
  sequence (`ugly.entry(t, 1)` is Lua's key 1). `p.k = v` and
  `delete p.k` change entries, and `Object.keys(p)` lists the keys a
  property can spell (strings and integers). JS has one syntax for both,
  so a member hides an entry of its name, and a property key is a string:
  `ugly.entry(p, key)`,
  `ugly.setEntry(p, key, value)` and `ugly.deleteEntry(p, key)` take any
  key and mean the entry, and `ugly.entries(p)` is an array of
  `[key, value]` (`new Map(ugly.entries(p))`).
- **A `Map` is a keyed collection** to the other languages (`ENTRIES`), and
  so is an instance of a class that extends it: a Python program reads
  `m[3]`, a Perl one `$m->{k}`. Its keys are any value and compare as a
  `Map` compares them (3 and 3.0 are one key, 3 and `"3"` two, an object
  only itself); `entry_keys` gives them in insertion order. Its methods
  and `size` stay its members: the key `"get"` is an entry, `get` the
  method. A plain object has members only: `{a: 1}` is a record, not a
  dictionary.
- A symbol names no foreign member: `p[Symbol()] = v` is a `TypeError`.
- `delete p.k` removes the foreign member (false, so a `TypeError` in
  strict code, where its members are fixed). `delete p[0]` is refused: it
  would leave a hole, which a foreign sequence can't have.
- A foreign sequence has an array's resizing methods, `push`, `pop`,
  `shift`, `unshift` and `splice`, unless the value has a member of that
  name itself, which comes first (a Python list's own `pop`, which throws
  on an empty list where JS's gives `undefined`).
- **A foreign sequence has `Array`'s other methods too**: its prototype
  inherits `Array.prototype`, so `xs.map(f)`, `filter`, `reduce`,
  `indexOf`, `includes`, `slice` and `join` work on a Python list, a
  Haskell list or a Lua table as on any array-like, through `length` and
  indexes. Those that return an array (`map`, `filter`, `slice`) return a
  JS array. `concat` spreads it, on either side. One that writes (`sort`,
  `reverse`, `fill`) writes through to the foreign value: `sort` sorts the
  Python list in place, and on a Haskell list it's Haskell's error. The
  value's own members and entries still come first (a Python list's
  `count`, a Lua table's key `map`). So `xs instanceof Array` is true,
  but `Array.isArray(xs)` is false: it's a proxy, not an array, and it
  goes out as the foreign value. These methods read `length` first, which
  never returns on an infinite Haskell list: take a slice first.

```js
const xs = ugly.eval("python", "[3, 1, 2]");
xs.map(x => x * 10);                         // [30, 10, 20], a JS array
xs.sort();                                   // the Python list is now [1, 2, 3]

const itertools = ugly.module("python", "itertools");
for (const x of itertools.count(1)) {      // an infinite Python iterator
  if (x > 3) break;
  console.log(x);                            // 1, 2, 3
}
```

## JS values elsewhere

| JS | goes out as | comes back as |
|---|---|---|
| `null`, `undefined` | NULL | `null` |
| boolean | BOOL | boolean |
| number | INT if integral and within ±2^53, else DOUBLE | number (INT beyond 2^53: `BigInt`) |
| `BigInt` | INT if it fits in int64 | number or `BigInt` |
| string | STRING (no lone surrogates) | string |
| `ArrayBuffer` | BYTES | `ArrayBuffer` |
| any other object, function | a handle | the original value |

- Members are properties, own or inherited. Elements are arrays.
- The type name is the constructor's name (`Object`, `Array`, a class's
  name), and `module` for a module namespace.
- A function is CALLABLE and, when `new` works on it, INSTANTIABLE. A class
  is INSTANTIABLE only, since JS refuses to call one: so calling it from a
  language with no `new` constructs it (`Point(3, 4)` in Python or Lua). A
  class is known by its source text; one compiled without it (`qjsc`
  stripping sources) counts as a function, and can't be constructed that
  way. A native constructor that JS won't call (`Map`, `Set`, `Promise`) is
  constructed when called from another language; one it will call
  (`String(5)`, `Date()`) is called.
- `invoke` calls with `this` bound to the object.
- Iterable is what `for...of` takes: anything with a `Symbol.iterator`
  method (arrays, `Map`, `Set`, generators, iterators). `ugly_iter` calls
  it (an iterator's returns itself); each step is `next()` until `done`, so
  a generator runs only as far as asked, and a `Map` yields `[k, v]`
  arrays. Releasing an iterator stepped and not done calls its `return()`,
  as a `break` would, so a generator's `finally` runs.
- `ugly_to_string` is `String(v)`.

## JS as a guest

`ugly_rt_import` loads an ES module: `<name>.js` from the module path
(`UGLY_JS_PATH`, or the `path` option); `"ugly"` is built in.
`ugly_rt_globals` is `globalThis`, and `eval` evaluates a script. Its
members are the global variables, top-level `let` and `const` included,
though they aren't properties of `globalThis`: a name that isn't a property
is looked up as a global binding. So `ugly.globals("js").words` reads
`const words = ...` from Python, setting a `let` assigns it, and setting a
`const` is a `TypeError`.

## Calls and options

JS has no keyword arguments, hints or call contexts: a call into JS with
any option is refused (`UGLY_ERR_NOT_SUPPORTED`). From JS, options go to
the languages that take them:

```js
ugly.module("python", "builtins").int("ff", ugly.kw({ base: 16 }));                   // 255
ugly.module("java", "java.lang.String").valueOf(65, ugly.opts({ hint: "double" }));   // "65.0"
```

`ugly.kw` sends names in the object's own order, which Perl receives as
pairs.

## Errors

An error from another language is thrown as an object inheriting `Error`,
with `type`, `message`, `language` and `payload`. If it escapes JS
unhandled, it goes on unchanged. A JS exception going out has its `name`
as the type (an `Error`'s), and the thrown value is the payload; it comes
back to JS as the same object.

```js
try { json.loads("{oops"); }
catch (e) { if (ugly.isError(e)) print(e.language, e.type); }   // python JSONDecodeError
```

## Interrupting JS

JS has `UGLY_CAP_INTERRUPT` and `UGLY_CAP_INTERRUPT_ANY_THREAD`: a host's
`ugly_interrupt(ctx)`, from any thread or from a signal handler, stops JS
code that is running, a `for (;;) {}` included, and the caller gets
`UGLY_ERR_INTERRUPTED`. QuickJS looks every few thousand branches and
calls, and stops the code its own way, as `qjs`'s Ctrl-C does: with an
error JS can't catch. No `catch` sees it, and no `finally` runs:

```js
try { for (;;) {} }
catch (e) { /* not reached */ }
finally { /* not run */ }
```

An interruption that reaches JS from another language's code (a Python
loop JS called, stopped) is thrown the same way, so a loop that catches
what its calls throw is stopped too.

A QuickJS runtime has one interrupt handler, and no way to read it: in a
context the plugin is attached to (the binding in `qjs`), ours takes the
place of the host's, and is removed when the plugin detaches.

## Threads

A QuickJS runtime belongs to the thread that created it: calls from another
thread fail with `UGLY_ERR_WRONG_THREAD`.

## Configuring

Key: `path` (module directories), ahead of `UGLY_JS_PATH`:
`ugly.configure("js", path=["./js"])` from Python.

## Pitfalls

- **Not Node.** No npm packages, no `require`, no I/O modules beyond
  QuickJS's own `std` and `os` (in `qjs`).
- **Numbers.** An integral double such as `2.0` goes out as INT, because JS
  can't tell it from `2`; integers beyond 2^53 come in as `BigInt`, so
  `typeof` differs and mixing them with numbers throws.
- **Promises and finalizers run late.** Pending jobs run when the outermost
  call into the runtime returns, not during it, and when JS is the host
  (`qjs`), the host's event loop runs them. Finalizers on proxies run only
  when QuickJS collects: call `ugly.gc()` to release foreign values
  promptly. What a finalizer releases is released just after the
  collection, at JS's next call out or when the current call into JS
  returns: another language's destructor never runs inside QuickJS's
  collector.
- **Stack depth.** QuickJS has its own stack limit (about 340 nested levels
  of alternating calls here); deep cross-language recursion fails there
  with QuickJS's "stack overflow" error, cleanly.
- **`JS_FreeRuntime` checks for leaks.** QuickJS asserts that nothing is
  still referenced when a runtime is freed; that's UGLY's bug to fix if you
  see it, not yours.
