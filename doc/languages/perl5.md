# Perl 5

Perl 5 built with MULTIPLICITY (5.34 and 5.38 are tested), language
`"perl5"`. How Perl maps onto the protocol is the Perl 5 column of
[the contract's §10](../contract.md#10-the-languages); this page is the
practical side.

## From Perl: the binding

The binding is the module `Ugly` (`lib/Ugly.pm` in
`plugins/perl5/binding/`, and `auto/Ugly/Ugly.so`, built), installed into
perl's site arch directory inside the prefix, in `@INC` under
`/usr/local`. From a build tree, put `plugins/perl5/binding/lib` and
`build/plugins/perl5/binding` (which holds `auto/`) on `PERL5LIB`, and the
other languages' plugin directories on `UGLY_PLUGIN_PATH`:

```sh
UGLY_PLUGIN_PATH=build/plugins/python PERL5LIB=plugins/perl5/binding/lib:build/plugins/perl5/binding perl script.pl
```

`use Ugly LANG => MODULES` binds modules of other languages to Perl
packages: their functions become subs, their classes nested packages with
`new`:

```perl
use Ugly python => [ 'math', 'json' ], java => 'java.util.ArrayList' ;

math::sqrt(16) ;                                  # 4
my $l = json::loads('[1, 2, 3]') ;                # a Python list, as an array ref
push @$l, 4 ;                                     # Python sees [1, 2, 3, 4]
my $al = java::util::ArrayList->new ;             # classes are packages with new()
use Ugly java => { 'java.util.HashMap' => 'HashMap' } ;   # or name the package yourself
```

An object made with a class package's `new` is blessed into that package,
which is an `Ugly::Proxy`: `ref($al)` is `java::util::ArrayList`, and
`$al->isa('java::util::ArrayList')` and `Ugly::is_proxy($al)` are both
true. The value keeps its class wherever it comes back from; an instance
Perl got some other way (a function's result, a class method's) is a plain
`Ugly::Proxy`.

Perl can't tell `$obj->f(...)` from `Class::f($obj, ...)`, so in a class
package a sub called with one of its instances first is that instance's
method. A class's own member (a static) taking an instance is called on
the class: `Class->f($obj, ...)`.

| Function | What it does |
|---|---|
| `Ugly::module($lang, $name)` | a module of `$lang`, as a proxy (no package) |
| `Ugly::eval($lang, $code)` | evaluates code in a language that can (`UGLY_CAP_EVAL`) |
| `Ugly::globals($lang)` | another language's global namespace, its variables as members: `Ugly::globals('python')->{n}`, `Ugly::globals('js')->{words}`; Perl's own is `main::` |
| `Ugly::configure($lang => { key => value or [ ... ] }, ...)` | options for a language that hasn't started: in a `BEGIN` block, before `use Ugly LANG => ...` starts it |
| `Ugly::invoke($p, $name, @args)` | invokes a method by name, whatever the name (`isa`, `DOES` and `VERSION` are Perl's own on a proxy) |
| `Ugly::kw(name => value, ...)` | keyword arguments, passed last |
| `Ugly::opts(hint => ..., context => ...)` | other call options, passed last (beside a `kw`, in either order) |
| `Ugly::iter($x)` | an iterator over a foreign iterable, a Perl array, or an iterator (itself): `next` returns the next value, or the empty list at the end |
| `Ugly::entry($p, $key)`, `Ugly::has_entry`, `Ugly::set_entry`, `Ugly::delete_entry`, `Ugly::entry_keys($p)` | a keyed collection's entry by any key ([Foreign values](#foreign-values-in-perl)) |
| `Ugly::is_proxy($v)`, `Ugly::is_error($e)` | whether a value is foreign, or an error from another language |
| `Ugly::language($p)`, `Ugly::traits($p)` | a foreign value's language (`'python'`), and what it supports as a list (`'members', 'elements', 'iterable'`); dies for a Perl value |

The binding attaches to the running perl at `use`, and tears down in an
`END` block. It is for other languages: `Ugly::module`, `Ugly::eval` and
`Ugly::globals` with `'perl5'` die (use `require` and `eval`).

## Foreign values in Perl

A foreign value is an `Ugly::Proxy` object, one per value (`==`, `eq`, `!=`
and `ne` compare identity). `%$p` is a foreign keyed collection's entries
(a dict's keys, a table's): `$p->{k}`, `exists`, `delete`, `keys`. A hash
key is a string, and one that reads as an integer also finds the entry
under that integer; for any other key there are `Ugly::entry($p, $key)`,
`Ugly::has_entry`, `Ugly::set_entry`, `Ugly::delete_entry` and
`Ugly::entry_keys($p)`. For a value that isn't a collection, `%$p` is its
members. Every method called on it is the foreign
value's, whatever its name; only `isa`, `DOES` and `VERSION` are Perl's
own, since Perl code calls them on any object (`can` gives a sub for a
foreign member that exists). `Ugly::invoke($p, $name, @args)` invokes a
method of any name, those included.

- `$p->{k}`, `keys %$p`, `exists`, `delete`: entries of a keyed
  collection, members of anything else, as a tied hash.
- `$p->[0]`, `@$p`, `push`, `pop`, `shift`, `unshift`, `splice`: elements,
  0-based, as a tied array (resizing goes through the protocol's `splice`).
- `$p->m(@args)` invokes `m` with the foreign language's receiver rules;
  `$p->(@args)` calls it.
- `"$p"` is the foreign language's string for it (Python's `str()`, Java's
  `toString()`...), or `Ugly::Proxy(<handle>)` if it has none.
- `Ugly::iter($p)` iterates it (see [Iteration](#iteration)).
- A class bound by `use Ugly` is a package with `new`, and that is how
  Perl constructs one. A class proxy you hold (from `Ugly::module`, or a
  member) is called with `$cls->(@args)`, which constructs only where the
  class's language lets a class be called (Python); a Java or JS class
  must be bound to a package. `$cls->new` would invoke a method named
  `new`.

## Perl values elsewhere

| Perl | goes out as | comes back as |
|---|---|---|
| `undef` | NULL | `undef` |
| a boolean (`!!1`) | BOOL | `!!1` / `!!0` |
| IOK / NOK scalar | INT / DOUBLE | IV / NV |
| string with the UTF-8 flag | STRING | a flagged string |
| string without it | STRING if valid UTF-8, else BYTES | BYTES: a byte string |
| reference (hash, array, code, object) | a handle | the original reference |

- **A string used as a number** (`$s == 42`) has a number too. On Perl
  5.36 and later it still goes out as a string, as
  `builtin::created_as_string` says. Before 5.36, Perl can't tell it from a
  number that was printed, so it goes out as a number: pass `"$s"` to send
  the string.

- **A hash is a keyed collection** (`ENTRIES`): its keys are its entries,
  not its members, so a Python program reads `h["k"]` and a Lua or JS one
  `h.k`. A key is a string: an integer key isn't there to read (`h["3"]`,
  not `h[3]`), and is an error to store. Keys come in Perl's own order.
- **An object that is a hash has both**: its keys are its entries and also
  its members, before its methods, so `obj.count` in Python is
  `$obj->{count}`, and `obj["count"]` too.
- An array has elements. A code ref is callable.
- Modules and classes are packages (`Ugly::Package` objects): their members
  are subs and nested packages, and `new` instantiates.
- A package's variables are members too, by their sigils: `$x` is the
  scalar's value, `@x` and `%x` references to the array and the hash. A
  bare name is the scalar when no sub or nested package has it. So from
  Python, `ugly.globals("perl5").clean` (or `["$clean"]` in JS) is
  `$main::clean`. A scalar can be set (it's made if it's new); an array
  or a hash changes through its elements or entries, not as a whole. Use
  `our` or no declaration for a variable meant to be read this way: a
  `my` variable isn't the package's.
- `invoke` passes the invocant for an object, and none for a package's
  function.
- Arrays are iterable, and so are objects with a `next` method, which are
  iterators (see [Iteration](#iteration)).
- Stringification is `"$x"`, overloads included; a package's is its name.

## Iteration

Perl has no iteration protocol, so UGLY takes its most common convention:
an **iterator is an object with a `next` method**, which returns the next
value, or the empty list at the end (and again after). Returning the empty
list rather than `undef` lets `undef` be a value. `Ugly::iter` gives such
an object for anything iterable, so a loop is the same over every
language's values:

```perl
use Ugly python => 'itertools' ;

my $it = Ugly::iter(itertools::count(10)) ;      # Python's infinite counter
while (my ($n) = $it->next){
    last if $n > 12 ;
    print "$n\n" ;                               # 10, 11, 12
}
my $squares = Ugly::eval("python", "(x * x for x in range(4))") ;
my $sq = Ugly::iter($squares) ;
my @all ;
while (my ($x) = $sq->next){ push @all, $x }      # 0, 1, 4, 9: one step per next
```

A foreign value its language doesn't iterate but that has elements (a Lua
table) is walked by index; a Perl array gives an `Ugly::Iterator` over its
indices; an iterator is returned as it is.

Other languages iterate Perl arrays and Perl iterators. A closure makes a
generator:

```perl
package Countdown ;
sub new { my ($class, $n) = @_ ; bless { n => $n }, $class }
sub next { my $s = shift ; return if $s->{n} <= 0 ; $s->{n}-- }

package main ;
Ugly::eval("python", "sum")->(Countdown->new(3)) ;   # 6: Python's sum() loops over it
```

Each `next` runs when the other language asks for a value, never ahead.
When the last reference goes, the iterator is freed (its `DESTROY` runs),
which is how an infinite one ends.

## Perl as a guest

`ugly_rt_import` does `require Module` and gives the package.
`ugly_rt_globals` is `main::`, and `eval` evaluates a string of Perl.
Calls into Perl run in **list context** and collapse: nothing gives null,
one value gives that value, several give an array.

## Calls and options

Perl honours two call options: keyword arguments, appended as
`name => value` pairs in the order given (so `kw(1, c => 3)` sees
`@_ = (1, 'c', 3)`), and a context, `list` (the default), `scalar` or
`void`:

```python
localtime = ugly.eval("perl5", "sub { localtime($_[0]) }")
localtime(0, ugly.opts(context="scalar"))         # a date string, not a 9-element list
```

Hints are refused.

## Errors

An error from another language is an `Ugly::Error` object with `type`,
`message`, `language` and `payload` methods, and `interrupted` (true for
an interruption, below), which stringifies as
`[language] type: message`. Catch it with `eval {}`; one that escapes Perl
goes on unchanged, and `die $e->payload` rethrows the original exception.

A Perl `die` going out has the object's class as its type (and its
`message` field, if it's a hash), or `die` and the string. The message is
text: a byte string that isn't UTF-8 already is read as Latin-1. An error perl
itself raises while another language uses a Perl value (a store into a
restricted hash, a tied `FETCH` that dies) is that operation's error, in
the same way, and what the operation held is released. An exception object
whose `""` overload dies has its class's name for a message.

Tied hashes and arrays behave as Perl's own code sees them: another
language's store runs `STORE`, a splice of a tied array calls `FETCH`,
`STORESIZE` and `PUSH`, and its keys come from `FIRSTKEY` and `NEXTKEY`.

## Interrupting Perl

Perl has `UGLY_CAP_INTERRUPT` and `UGLY_CAP_INTERRUPT_ANY_THREAD`: a
host's `ugly_interrupt(ctx)`, from any thread or from a signal handler,
stops Perl code that is running, a `while (1) { }` included. The plugin
uses Perl's own deferred signals: Perl looks between ops, and the code is
stopped by a `die` with an `Ugly::Error` whose `interrupted` is true (type
`Interrupted`), as a `%SIG` handler that dies would stop it. The caller
gets `UGLY_ERR_INTERRUPTED`. `eval` catches it like any error, and it is
then over; dying with it again is still an interruption. One that reaches
Perl from another language's code is the same kind of error:

```perl
my $r = eval { slow::compute($data) } ;
return if Ugly::is_error($@) && $@->interrupted ;
```

Code blocked in C (`sleep 60`, a read) is stopped when that call returns:
at once if the host's signal landed on Perl's thread, which cuts the call
short, and at its end otherwise.

Perl's own signal hook (`PL_signalhook`) is kept and called: `%SIG`
handlers work as before, in the plugin's perl and in an attached one.

## Threads

Each Perl interpreter belongs to the thread that created it: calls from
another thread fail with `UGLY_ERR_WRONG_THREAD`. A process can have several
(`UGLY_CAP_MULTI_RUNTIME`).

With ithreads, a new thread gets no copy of the proxies and errors its
parent holds (`CLONE_SKIP`): they are undefined there. Foreign values stay
with the thread that got them.

## Configuring

Keys: `path` (`@INC`), ahead of `PERL5LIB`, and `modules`, required when
a Perl runtime starts (as `-M` does, without the import), in the order
given; a module that fails to load stops the runtime, with its error:
`ugly.configure("perl5", path=["./lib"], modules=["My::Setup"])` from
Python. A Perl program's perl is its own, and has started: neither
applies.

## Pitfalls

- **Hash keys are text.** A member name from another language finds the
  character key, or else the key that is its UTF-8 bytes (text read from a
  file and never decoded); a new key is stored as characters. Keys are
  listed as text the same way, a Latin-1 key's characters included.
- **List context.** A sub that returns a list gives other languages an
  array; one that returns one value gives that value. `wantarray` is true
  unless the caller asked for another context.
- **Strings are bytes until decoded.** An unflagged string that isn't valid
  UTF-8 goes out as BYTES (decision 6 in the contract). Text read from a
  file without a decoding layer is unflagged UTF-8, which goes out right.
  Asking for `want = STRING` decodes an unflagged non-UTF-8 string as
  Latin-1.
- **Booleans before 5.36** are recognised by `PL_sv_yes`/`PL_sv_no`'s
  signature, a heuristic; 5.36 and later have `SvIsBOOL`.
- **Proxies stringify as their language does.** `"$p"` asks the foreign
  language (`Ugly::Proxy(…)` if it can't). As a number (`$p + 1`,
  `$p <=> $q`, `sprintf '%d'`), a proxy is the number that text spells: a
  Python `Decimal` or a Java `BigInteger` works, with Perl's precision.
  Any other value dies (`a foreign value that is not a number used as
  one`). `==` stays identity, and `cmp` compares the texts.
- **An iterator's `next` must return the empty list at the end**, not
  `undef` (a value): `return ;`, not `return undef`. And `can` must find
  `next` without `AUTOLOAD`.
- **`AUTOLOAD`.** `use Ugly` defines subs on first use through `AUTOLOAD`;
  a closure that `AUTOLOAD` compiles sees `$Ugly::AUTOLOAD`, not the
  target package's.
- **Package names.** `os.path` and `java.util.List` map to `os::path` and
  `java::util::List`; a name that doesn't make a package name needs one
  given (`use Ugly lang => { 'name' => 'Pkg' }`).
- **SIGFPE.** perl ignores SIGFPE when it starts; the plugin puts back
  whatever was there (the JVM needs it).
