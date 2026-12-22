# UGLY from bash: the `ug` builtin

`ug` is a loadable builtin: it calls into Python, Lua, JavaScript, Perl,
Java, C# or Haskell from inside the shell's own process. Each language
starts on its first use and lives as long as the shell, so a call in a loop
costs microseconds where `python3 -c` costs milliseconds (10,000 calls of a
Python lambda took 31 ms here; 100 runs of `python3 -c` took 1.2 s).

```bash
enable -f ug.so ug
ug [-v VAR | -a ARRAY | -A ASSOC] [-m MODULE] [-lnL] LANG CODE [ARG...]
```

`LANG` is `py`, `lua`, `js`, `pl`, `java`, `cs` or `hs`, or a plugin's own
name (`python`, `perl5`, `dotnet`, `haskell`). `help ug` has the summary.

## Loading it

`meson install` puts it in `<libdir>/bash/ug.so`, when bash's headers for
loadable builtins are there at build time (Debian and Ubuntu:
`apt install bash-builtins`). bash looks for the file along
`BASH_LOADABLES_PATH`, which holds `/usr/local/lib/bash` and
`/usr/lib/bash` by default; anywhere else (a multiarch `libdir`, the build
tree), give the path: `enable -f /path/to/ug.so ug`. A line in `~/.bashrc`
makes it part of every shell.

It isn't the script interpreter, which is the program `ugly`
([scripts.md](scripts.md)).

## Calling

`CODE` alone is evaluated, and its value printed:

```bash
$ ug py '6 * 7'
42
```

With arguments, `CODE`'s value is called with them, as strings:

```bash
$ ug py 'lambda s: s.title()' "hello world"
Hello World
$ ug js '(a, b) => a + b' 2 3
23
```

- **`-n`** makes an argument that reads as a number a number:
  `ug -n js '(a, b) => a + b' 2 3` prints `5`. An integer past 64 bits
  stays a string, with all its digits.
- **`-l`** adds stdin's lines as more arguments.
- **`-L`** passes the arguments as one list, the language's own (a Python
  `list`, a Lua table, a JS or Perl array, a Java `ArrayList`):

```bash
$ seq 1 10 | ug -lnL py sum
55
$ printf '%s\n' pear apple fig | ug -lL py sorted
['apple', 'fig', 'pear']
```

A pipeline's last stage runs in the shell itself only with
`shopt -s lastpipe` (and no job control, so in a script); see Subshells.

The value of an expression (a lambda) is kept for the next call with the
same `CODE`, so a loop compiles it once. A name is looked up at each call,
as it may be defined again:

```bash
$ ug py 'def greet(n): return f"hello, {n}"'
$ ug py greet world
hello, world
```

## Results

The result is printed, or stored:

```bash
$ ug -v up py 'str.upper' hello; echo "$up"
HELLO
$ ug -a parts py 'lambda s: s.split(",")' a,b,c; declare -p parts
declare -a parts=([0]="a" [1]="b" [2]="c")
$ ug -A conf py '__import__("json").loads' '{"host": "example.org", "port": 8080}'
$ echo "${conf[host]}:${conf[port]}"
example.org:8080
```

`-a` takes a sequence or anything iterable, `-A` a keyed collection.
Without `-v`, `-a` or `-A`, a boolean result is the exit status and nothing
is printed:

```bash
$ if ug py 'lambda s: s.isdigit()' 123; then echo digits; fi
digits
```

## Modules

`-m MODULE` makes `CODE` a member of a module, not code. It is the only way
into C# and Haskell, which have no eval:

```bash
$ ug -n -m math py gcd 12 18
6
$ ug -m List::Util pl max 3 9 4
9
$ ug -n -m java.lang.Math java max 3 9
9
$ ug -n -m System.Math cs Sqrt 2
1.4142135623730951
```

## The shell, from the other languages

Each language has `bash`, this shell. Its functions are called, and run
here; what they print is their result (null if nothing), without the
trailing newlines, as `$(...)` would give it:

```bash
$ double(){ echo $(($1 * 2)); }
$ ug py 'bash.double(21)'
42
$ ug lua 'bash.double(5)'; ug js 'bash.double(7)'; ug pl '$bash->double(8)'
10
14
16
$ ug java 'bash.invoke("double", 9)'
18
```

Its variables are members, and arrays are live:

```bash
$ DEST=/srv/www; files=(a.txt "b c.txt")
$ ug py 'bash.DEST, list(bash.files)'
('/srv/www', ['a.txt', 'b c.txt'])
$ ug py 'bash.files.append("d.txt")'; ug py 'bash.COUNT = len(bash.files)'
$ echo "${#files[@]} $COUNT"
3 3
```

Assigning a list makes an indexed array, and a dict an associative one. A
sparse array is as long as its highest index says, and its unset elements
are null: `sparse=([0]=a [5]=f)` is `['a', None, None, None, None, 'f']`
in Python.

C# and Haskell have no code of their own here, so they call a bash
function only when another language hands them one as an argument.

## Errors

A language's error is printed on stderr and the status is 2:

```bash
$ ug py '1/0'; echo "status $?"
bash: ug: [python] ZeroDivisionError: division by zero
status 2
```

A bash function that returns a status other than 0 raises in the language
that called it, where it can be caught; what it printed first goes to the
shell's output, as if it had run there:

```bash
$ fail(){ echo partial; return 3; }
$ ug py 'bash.fail()'; echo "status $?"
partial
bash: ug: [bash] status: fail: status 3
status 2
```

`exit` and `set -e` in a function called from another language end the
shell as they would have: the languages in between see an error, and the
exit is made once the builtin is back in bash.

## Subshells

`$(...)`, `(...)` and a pipeline's stages are forks. Python, Lua, JS and
Perl carry on in one, with a copy of what they had. A JVM, a CLR or GHC's
runtime that the shell started before the fork has lost its threads, so it
is refused there:

```bash
$ ug -n -m java.lang.Math java max 3 9
9
$ y=$(ug -n -m java.lang.Math java max 3 9)
bash: ug: java: not in a subshell (the shell forked it; use -v in the shell itself)
```

Use `-v` in place of `$(...)`. One that a subshell starts itself is its
own, and ends with it.

## Ctrl-C

Ctrl-C stops Python's and Perl's code (a `KeyboardInterrupt`, a `die`),
and a loop in Lua, JS or Haskell, then reaches the shell as it would have.
A wait inside a language isn't stopped, and Java and C# can't be
interrupted: a loop of theirs runs to its end before the shell acts.

## Pitfalls

- **Arguments are strings** unless `-n` says otherwise: `ug js '(a, b) =>
  a + b' 2 3` is `23`.
- **Results cross by UGLY's rules**: a Python integer past 64 bits is an
  error (`ug py '2 ** 100'`), so make it a string in the code.
- **A foreign value has no way back**: an object printed is its text, and
  passing that text to the next `ug` call passes a string. Keep it in the
  language (`ug py 'obj = make()'`, then `ug py 'obj.method()'`).
- **`bash.f(...)` raises on any status but 0**, so a predicate function
  (`grep -q`'s kind) needs a `try`, or an `echo` of its answer.
- **`$1`, `$@` and `$?`** aren't members of `bash`: pass them as arguments
  (or `ugly.eval("bash", ...)`, which runs code in the shell).
- **Python's output is unbuffered** while the builtin is loaded
  (`PYTHONUNBUFFERED`), so it comes in order with the shell's.
