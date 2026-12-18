"""Runs scripts with `ugly` (test repl-script): what they print, their
arguments, and where an error is said to be."""
import os
import subprocess
import sys
import tempfile

ugly, here = sys.argv[1:3]
failed = []


def run(script, *args):
    return subprocess.run([sys.executable, ugly, script, *args], capture_output=True, text=True)


def check(what, out, status, stdout=None, stderr=None):
    ok = out.returncode == status and (stdout is None or out.stdout == stdout) \
        and all(s in out.stderr for s in (stderr or []))
    print(f"{'ok' if ok else 'not ok'} - {what}")
    if not ok:
        failed.append(what)
        print(f"# status {out.returncode}\n# stdout {out.stdout!r}\n# stderr {out.stderr!r}")


check("words.ugly: Perl and JS, then the count in Python, Haskell, Lua, Java and C#, sharing by name",
      run(os.path.join(here, "words.ugly")), 0,
      "[('Latin', 2), ('Greek', 2)]\n[(\"Latin\",2),(\"Greek\",2)]\nLatin=2, Greek=2\n[Latin=2, Greek=2]\nLatin=2, Greek=2\n")
check("  ... with an argument",
      run(os.path.join(here, "words.ugly"), "3"), 0,
      "[('Latin', 2), ('Greek', 2), ('Cyrillic', 1)]\n[(\"Latin\",2),(\"Greek\",2),(\"Cyrillic\",1)]\n"
      "Latin=2, Greek=2, Cyrillic=1\n[Latin=2, Greek=2, Cyrillic=1]\nLatin=2, Greek=2, Cyrillic=1\n")
check("seven.ugly: all seven, blocks and one-line blocks, comments, args",
      run(os.path.join(here, "seven.ugly"), "one", "two"), 0,
      "hs 42\none\nlua one\njs 42 2\npl hello 42 one\njava hello one\ncs a-b\n")

with tempfile.TemporaryDirectory() as d:
    def script(text):
        path = os.path.join(d, "t")         # no .ugly: run as `ugly`, any file is a script
        with open(path, "w") as f:
            f.write(text)
        return path

    p = script("#!/usr/bin/ugly\nlua> x = 1\npy>\ny = lua.x + 1\nraise ValueError(f'no {y}')\nprint('not reached')\n")
    check("a Python error: status 1, its own line, nothing after it runs",
          run(p), 1, "", [f"{p}:5: py> ValueError: no 2"])
    p = script("py> print('before')\nlua>\n\nerror('bad')\n")
    check("a Lua error: the block's line, and Lua's own line in the message",
          run(p), 1, "before\n", [f"{p}:2: lua> [lua]", "lua:4: bad"])
    p = script("py>\nx = (\n")
    check("a Python syntax error: its line", run(p), 1, "", [f"{p}:2: py> "])
    p = script("hs> let three = 3 :: Int\nhs>\nimport Data.List (sortOn,\n                  nub)\n\n"
               "sign :: Int -> String\nsign x\n  | x > 0     = \"pos\"\n  | x == 0    = \"zero\"\n  | otherwise = \"neg\"\n\n"
               "main = putStrLn (unwords (map sign (sortOn negate (nub [three, 0, -2, 0]))))\n\n"
               "py> print('between')\nhs> fact 0 = 1; fact n = n * fact (n - 1)\nhs>\ntwice :: Int -> Int\ntwice = (* 2)\n\n"
               "main :: IO ()\nmain = do\n  putStrLn (sign (twice (-1)))\n  print (fact (twice three) :: Int)\nhs> print (twice 50)\n")
    check("Haskell blocks: a module's body each, two mains, earlier declarations and one-line ones in scope",
          run(p), 0, "pos zero neg\nbetween\nneg\n720\n100\n")
    p = script("py> x = 1\nhs>\nok :: Int\nok = 1\n\nbad :: Int\nbad = \"no\"\n")
    check("a Haskell block's compile error: ghc's own line", run(p), 1, "", [f"{p}:7: hs> "])
    p = script("# nothing but comments\n\n")
    check("no block: nothing happens", run(p), 0, "")

sys.exit(1 if failed else 0)
