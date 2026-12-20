"""Runs scripts with `ugly`, the C host (test ugly-script): what they
print, their arguments, and where an error is said to be."""
import os
import subprocess
import sys
import tempfile

ugly, here = sys.argv[1:3]
failed = []


def run(script, *args):
    return subprocess.run([ugly, script, *args], capture_output=True, text=True)


def check(what, out, status, stdout=None, stderr=None):
    ok = out.returncode == status and (stdout is None or out.stdout == stdout) \
        and all(s in out.stderr for s in (stderr or []))
    print(f"{'ok' if ok else 'not ok'} - {what}")
    if not ok:
        failed.append(what)
        print(f"# status {out.returncode}\n# stdout {out.stdout!r}\n# stderr {out.stderr!r}")


check("words.ugly: Perl and JS, the count in Python and Lua, sharing by name; Java and .NET as libraries",
      run(os.path.join(here, "words.ugly")), 0, "[('Latin', 2), ('Greek', 2)]\nLatin=2, Greek=2\n36 4.0\n")
check("  ... with an argument",
      run(os.path.join(here, "words.ugly"), "3"), 0,
      "[('Latin', 2), ('Greek', 2), ('Cyrillic', 1)]\nLatin=2, Greek=2, Cyrillic=1\n36 4.0\n")

with tempfile.TemporaryDirectory() as d:
    def script(text):
        path = os.path.join(d, "t")         # no .ugly: run as `ugly`, any file is a script
        with open(path, "w") as f:
            f.write(text)
        return path

    p = script("#!/usr/bin/ugly\nlua> x = 1\npy>\ny = lua.x + 1\nraise ValueError(f'no {y}')\nprint('not reached')\n")
    check("a Python error: status 1, its own line, nothing after it runs",
          run(p), 1, "", [f"{p}:5: py> [python] ValueError: no 2"])
    p = script("py> print('before')\nlua>\n\nerror('bad')\n")
    check("a Lua error: the block's line, and Lua's own line in the message",
          run(p), 1, "before\n", [f"{p}:2: lua> [lua]", ":4: bad"])
    p = script("py>\nx = (\n")
    check("a Python syntax error: its line", run(p), 1, "", [f"{p}:2: py> "])
    p = script("py> x = 1\nhs>\nmain = print 1\npy> print('not reached')\n")
    check("a compiled language's block: refused at its marker, with the way to use it",
          run(p), 1, "", [f"{p}:2: hs> ", 'ugly.module("haskell"'])
    p = script("lua> t = {}\njs> var n = 2 ;\npl> our $s = 'x' ;\npy>\nprint(js.n, pl.s, args)\n"
               "lua> print(args[1], js.n)\njs> print(args[0], pl.s) ;\npl> print \"$args->[0] $js->{n}\\n\" ;\n")
    check("args and the others' globals in each of the four", run(p, "a"), 0, "2 x ['a']\na\t2\na x\na 2\n")
    p = script("py>\nhs = ugly.module('haskell', 'Primes')\nlua>\nfor p in ugly.iter(py.hs.primesFrom(100)) do print(p) break end\n"
               "js> print(py.hs.isPrime(101), py.hs.fibs[10]) ;\n")
    check("the Haskell library that comes with it, lazily, from Lua and JS", run(p), 0, "101\ntrue 55\n")
    p = script("py> print(args)\nlua> print(#args, args[2])\njs> print(args.length, args[1], [1.5, 'x'], null, 2) ;\n"
               "pl> print scalar(@$args), ' ', $args->[1], \"\\n\" ;\n")
    check("args is a list of the language's own, whatever is in an argument",
          run(p, "a b", "it's \\ \"q\" \t é"), 0,
          "['a b', 'it\\'s \\\\ \"q\" \\t é']\n2\tit's \\ \"q\" \t é\n2 it's \\ \"q\" \t é 1.5,x null 2\n2 it's \\ \"q\" \t é\n")
    p = script("py> print(lua.string.upper('a'), js.JSON.stringify([1]))\nlua> x = 1\njs> var y = 2 ;\n")
    check("a language's globals are there before its first block", run(p), 0, "A [1]\n")
    p = script("py> print('one')\njs>\n\nnope() ;\n")
    check("a JS error: after what was printed before it", run(p), 1, "one\n", [f"{p}:2: js> [js] ReferenceError"])
    p = script("pl>\nprint \"ok\\n\" ;\ndie \"bad\\n\" ;\n")
    check("a Perl error", run(p), 1, "ok\n", [f"{p}:1: pl> [perl5]", "bad"])
    p = script("py>\ndef f():\n    raise KeyError('k')\n\nlua> py.f()\n")
    check("a Python error raised through Lua: Python's own, at the line that raised it",
          run(p), 1, "", [f"{p}:3: lua> [python] KeyError"])
    p = script("#!" + ugly + "\nlua> print('by its first line', args[1])\r\n")
    os.chmod(p, 0o755)
    check("a script run by its first line; a CRLF line end",
          subprocess.run([p, "x"], capture_output=True, text=True), 0, "by its first line\tx\n")
    check("the script on standard input",
          subprocess.run([ugly], input="lua> print(#args)\n", capture_output=True, text=True), 0, "0\n")
    check("no such file", run(os.path.join(d, "none")), 2, "", ["No such file"])
    check("a directory", run(d), 2, "", ["Is a directory"])
    p = script("py>\ndef say(x): print(x)\n\njs>\nprint('1 js') ; py.say('2 py') ; lua.print('3 lua') ; print('4 js') ;\n\nlua> local unused\n")
    check("JS's print on a pipe: in order with what its block's calls print",
          run(p), 0, "1 js\n2 py\n3 lua\n4 js\n")
    p = script("py>\nprimes = ugly.module('haskell', 'Primes').primes\ntry:\n    primes.append(1)\nexcept ugly.Error as e:\n    print('refused')\n")
    check("append on an infinite Haskell list: refused, its length never asked", run(p), 0, "refused\n")
    p = script("# nothing but comments\n\n")
    check("no block: nothing happens", run(p), 0, "")

sys.exit(1 if failed else 0)
