# Scripts: `ugly`

`ugly` runs a script made of blocks, each in its own language. The
languages are the interpreted ones, Python, Lua, JS and Perl, and each one
sees the others' variables by name.

```
#!/usr/bin/ugly
# Sales by region: Perl parses, JS groups, Python averages, Lua prints.

pl>
our @rows = map { [split /,/] } ("north,120", "south,95", "north,80", "east,143") ;

js>
var byRegion = {} ;
for (const [region, amount] of pl["@rows"]) {
  (byRegion[region] ??= []).push(Number(amount)) ;
}

py>
import statistics
means = {r: statistics.mean(js.byRegion[r]) for r in js.Object.keys(js.byRegion)}
top = max(means, key=means.get)

lua>
for region, mean in pairs(py.means) do
  print(string.format("%-6s %6.1f", region, mean))
end
print("top: " .. py.top, args[1] or "(no argument)")
```

```
$ ugly sales.ugly q1
north   100.0
south    95.0
east    143.0
top: east	q1
```

It is one process, and nothing is copied on the way: `pl["@rows"]` in the
JS block is Perl's array, `js.byRegion` in Python is the JS object, and
`py.means` in Lua is the Python dict.

The examples here were run when this was written.
[tools/words.ugly](../tools/words.ugly) is a script the test suite runs.

## Running a script

```sh
ugly script.ugly [argument...]     # or: ugly < script.ugly
ugly - [argument...] < script.ugly # standard input, with arguments
./script.ugly [argument...]        # with ugly on its first line, and chmod +x
```

- **Installed** (`meson install`, [install.md](install.md)), `ugly` is in
  `<prefix>/bin`. A script's first line names it: `#!/usr/local/bin/ugly`
  with the default prefix, `#!/usr/bin/ugly` with `--prefix=/usr`, or
  `#!/usr/bin/env ugly` for either.
- **From the build tree** it is `build/tools/ugly`, and it finds the
  build's plugins itself. There is nothing to set in the environment in
  either case.
- **In the [Docker image](docker.md)**: `docker run --rm -v "$PWD":/work
  -w /work ghcr.io/patrickleboutillier/ugly ugly script.ugly`.

`ugly` is a small C program ([tools/ugly.c](../tools/ugly.c)) that links
libugly alone. It loads a language only if the script has a block of it:
a script in Lua and Perl starts no Python, and a Lua-only script runs in
about a millisecond.

## What a script is

- **A block** starts at a line that is only a language's marker and goes
  on to the next marker. The markers are `py>`, `lua>`, `js>` and `pl>`
  (`python>`, `javascript>`, `perl>` and `perl5>` too).
- **One line** is a block as well: `py> total = 0` has its code after the
  marker.
- **A language may have several blocks.** It keeps its state from one to
  the next: there is one Python, one Lua, one JS and one Perl per script.
- **A comment** is a line that is `#` or starts with `# `, in any block,
  whatever the language. The lines before the first marker are comments
  too, so a script can open with `#!` and a description.
- **Nothing is shown** but what the code prints. A block has no result
  that goes on to the next: blocks share by name.
- **Blocks run in order,** top to bottom, once.

## Sharing by name

In each language, the other three are `py`, `lua`, `js` and `pl`: each is
that language's globals. In Perl they are `$py`, `$lua` and `$js`.

| Written in | Seen from the others as | What is shared |
|---|---|---|
| Python | `py.name` | every name of the script's top level: variables, functions, imports |
| Lua | `lua.name` | globals; a `local` is the block's own |
| JS | `js.name` | `var`, `let`, `const` and functions of the top level, and `globalThis`'s own (`js.JSON`, `js.Math`) |
| Perl | `pl.name` | `our` variables and subs; a `my` is the block's own. `pl.x` is `$x`; `pl["@x"]` and `pl["%x"]` are the array and the hash |

A value seen this way is the value itself, not a copy: a list changed in
one language has changed in the others, and a function is called where it
lives. How each kind of value looks from another language is in that
language's guide ([languages/](languages/)).

Every language a script has blocks in is started before the first block
runs, so `lua.string.format` or `js.JSON.stringify` works in a block that
comes before Lua's or JS's own first block. A variable exists once the
block that sets it has run.

## Arguments

`args` is the script's arguments, as a list of the language's own in each
one: a Python list, a Lua table (from 1), a JS array, and in Perl an array
reference, `$args`. They are strings.

## The module `ugly`, and the compiled languages

`ugly` is defined in every block (`Ugly::` in Perl): the same module each
language's binding has, with `ugly.module(lang, name)`, `ugly.eval(lang,
code)` and `ugly.globals(lang)`.

Java, C# and Haskell aren't written in a script: they are used, as
libraries, from any block. Any Java class or .NET type is a module by its
name, and so is a Haskell library that has an export module.

```
py>
uuid = ugly.module("java", "java.util.UUID")
print(len(str(uuid.randomUUID())))

lua> print(ugly.module("dotnet", "System.Math").Sqrt(2))

js>
const hs = ugly.module("haskell", "Primes") ;
for (const p of hs.primesFrom(1000)) { print(p) ; break }
```

```
36
1.4142135623731
1009
```

`Primes` is a small Haskell library that comes with `ugly`
([tools/Primes.hs](../tools/Primes.hs)): `primes`, `primesFrom(n)`,
`twins` and `fibs` are lists with no end, taken from as far as the caller
goes, and `isPrime(n)` is a function. A library of your own is found on
`UGLY_HASKELL_PATH` ([languages/haskell.md](languages/haskell.md)), Java
classes on `UGLY_JAVA_CLASSPATH` or the class path
([languages/java.md](languages/java.md)).

A block marked `java>`, `cs>` or `hs>` (or `c#>`, `csharp>`, `dotnet>`,
`haskell>`) is refused when the script gets to it, with the way to use
the language:

```
script.ugly:2: hs> isn't a language of a script (Python, Lua, JS and Perl are): use it as a library, ugly.module("haskell", "Primes")
```

## Errors

The first error ends the script. What was printed before it has come out,
the error goes to standard error, and the status is 1 (2 when the script
itself can't be read).

```
py>
def check(n):
    if n > 2:
        raise ValueError(f"{n} is too many")

lua> py.check(#args)
```

```
$ ugly err.ugly a b c
err.ugly:4: lua> [python] ValueError: 3 is too many
```

The line reads `file:line: marker> [language] Type: message`: the block
that was running (`lua>`), and the language the error is from, with its
own type and message. Here Lua called a Python function, which raised: the
error is Python's.

- For a Python exception, the line is the one that raised it, wherever
  the call came from.
- For the others, the line is the block's marker, and the language's own
  line number is in its message when it gives one (Lua's `:4:`, Perl's
  `line 4`). Those numbers are the script's: `ugly` keeps each block at
  its place in the file.

Ctrl-C ends the process, as it does any program.

## What each language is given

- **Python**: `ugly` is imported, and output isn't buffered, so what the
  languages print comes out in the script's order (but see JS's `print`).
- **Lua**: `ugly` is `require "ugly"`.
- **JS**: `ugly` is the module, and `print(...)` and `console.log(...)`
  exist: QuickJS embedded has neither. A block is a script, not a module:
  no top-level `import` statement (`import()` works) or `await`. On a pipe
  or a file, what `print` writes comes out at the end of its block: after
  what another language printed when called from that block.
- **Perl**: `$|` is set, so output isn't buffered. Nothing else: no
  `strict`, no `utf8`, as `perl -e` starts.

## Things to know

- **A line starting with `# ` is a comment everywhere,** inside a string
  that spans lines too: such a line is left empty. Write the string
  another way if it needs one.
- **A line that is only a marker starts a block,** so a line of code can't
  be just `js>`. A marker is at the start of its line, in lower case, with
  a space before any code: `lua>print(1)` and an indented `lua>` are code
  of the block they are in.
- **Perl and text.** A literal `"é"` in a Perl block reaches the other
  languages as text, with or without `use utf8`. A string made of
  characters from 128 to 255 that Perl holds as bytes (`chr 233`) isn't
  UTF-8, and reaches them as bytes: Perl itself doesn't know which it
  is. `utf8::upgrade($s)` makes it text. `$args` holds the arguments as
  the shell gave them, as `@ARGV` does.
- **A JS `undefined`** is `null` when `print` shows it, and the other
  language's own null when seen from there (`None`, `nil`, `undef`):
  `undefined` and `null` cross as one value.
- **One at a time.** A call into another language returns when that
  language returns.

## Scripts and the REPL

[`ugly-repl`](../README.md#one-prompt-for-the-scripting-languages-the-repl)
is the prompt for the same four languages. It reads a line at a time,
shows each line's value, and passes the last one on as `_` (`$_` in
Perl); it can run a file of such lines, a session. A script is the other
kind of file: blocks, nothing shown, shared by name only. `ugly` runs
scripts, `ugly-repl` sessions.
