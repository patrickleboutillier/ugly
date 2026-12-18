#!/usr/bin/env python3
"""ugly-repl: one prompt, four languages, and the last result shared by all.

    js> [3, 1, 2].map(x => x * 10)
    pl> [sort { $a <=> $b } @$_]      # the JS array, sorted in Perl
    lua> #_                           -- the Perl array, measured in Lua
    py> _ * 14                        # and Lua's count, multiplied in Python

Each line runs in the current language (:js switches to JS), or in the one
it names (js> ..., or :js ...), and its value becomes the last result, which
every language sees under its own name: _ in Python, Lua and JS, $_ in
Perl. It's the same value everywhere, not a copy: a Python list stays a
Python list, a proxy in each language it visits.

Variables cross by name too: each language's globals (ugly.globals) are
py, lua, js and pl in the others ($py, $lua, $js in Perl), so pl.clean is
Perl's $clean, js.words a JS global (let and const too), py.counts a
Python variable. ugly is defined in Lua and JS as well.

The prompt's languages are the interpreted ones, which run code at run
time: Lua, JS and Perl through ugly.eval, with _ (or $_) set first, Python
in the session's __main__ (the REPL is the host). The compiled languages
aren't written here but used, as libraries, from any line:

    py> ugly.module("java", "java.util.UUID").randomUUID()
    lua> ugly.module("dotnet", "System.Math").Sqrt(2)
    py> ugly.module("haskell", "Primes").primes     # an export module: this one comes with the REPL

Run build/examples/repl/ugly-repl: Meson writes it from this script with the
build tree's paths in it (the plugins, the Python binding, Primes.so's
directory). This script itself takes them from the environment
(UGLY_PLUGIN_PATH, PYTHONPATH, UGLY_REPL_HS_MODULES).
A file of lines (or a pipe) is run as a session, a line naming its own
language as js> ... does. Each line is shown before its result, as on
screen; --quiet shows only the results (and errors), and --strict stops at
the first error, with status 1. tour.txt is one.

A call into another language can't be interrupted: Ctrl-C reaches Python
when the call returns, so lua> while true do end runs until the process is
killed.

A script (a file named *.ugly, or any file when this program is run as
`ugly`: #!/usr/bin/ugly) is run without a word from the REPL: nothing is
shown but what its code prints, and there is no last result. A line that is
only a language's marker (pl>) opens a block of that language's code, which
goes on to the next marker; code after the marker on its line (py> x = 1)
is the block's first line. Each language keeps its state from one block to
its next, and sees the others' globals by name (pl.str, js.words). `args`
is the list of the script's arguments, in every language. A
line that is # or starts with '# ' is a comment in any block, as are the
lines before the first marker. The first error ends the script, with
status 1 and the line it came from. Ctrl-C ends the process. words.ugly
is one.
"""
import ast
import codeop
import ctypes
import itertools
import os
import re
import sys
import traceback

# Set by Meson in the build tree's copy; the environment otherwise.
PLUGIN_PATH = "@PLUGIN_PATH@"
PYTHON_BINDING = "@PYTHON_BINDING@"
HS_MODULES = "@HS_MODULES@"     # where Primes.so is, the Haskell library that comes with this
if not PLUGIN_PATH.startswith("@"):
    os.environ["UGLY_PLUGIN_PATH"] = ":".join(filter(None, [PLUGIN_PATH, os.environ.get("UGLY_PLUGIN_PATH")]))
    sys.path.insert(0, PYTHON_BINDING)

# Python lines run in a module of their own, made the process's __main__
# before the binding attaches, so it is what ugly.globals("python") gives
# the other languages (py.counts); this script keeps its own globals.
import types  # noqa: E402
_script = sys.modules["__main__"]
_session = types.ModuleType("__main__")
sys.modules["__main__"] = _session

import ugly  # noqa: E402 (after the paths and __main__)

libc = ctypes.CDLL(None)

if HS_MODULES.startswith("@"):
    HS_MODULES = os.environ.get("UGLY_REPL_HS_MODULES", "")
if HS_MODULES:
    try:
        ugly.configure("haskell", path=[HS_MODULES])      # UGLY_HASKELL_PATH's come after
    except ugly.Error:
        pass            # no Haskell plugin

PREVIEW = 20            # elements shown of a collection
DEPTH = 3               # levels shown of nested collections
BUDGET = 100            # elements shown of a value, in all


class ReplError(Exception):
    """An error the REPL reports itself (a compile error, a bad command)."""


# --- The values: who owns them, and how they look ------------------------

def owner(v):
    """The language a value lives in: a proxy's own, or Python's."""
    return ugly.language(v) if isinstance(v, ugly.Proxy) else "python"


def type_name(v):
    if isinstance(v, ugly.Proxy):
        m = re.match(r"<ugly\.Proxy (.*)>$", repr(v))
        return m.group(1) if m else "?"
    return type(v).__name__


def kind(v):
    """'seq', 'map', 'lazy' or None: how to show a proxy, from its traits. A
    Haskell list has no length (it may be infinite): it's iterated instead,
    which doesn't consume it. A Lua table has elements and entries: it's a
    sequence when its keys are 1..n."""
    if owner(v) == "haskell" and type_name(v).startswith("["):
        return "lazy"
    traits = ugly.traits(v)
    if "entries" in traits and "elements" in traits:
        return "seq" if v.keys() == list(range(1, len(v) + 1)) else "map"
    if "entries" in traits:
        return "map"
    return "seq" if "elements" in traits else None


USELESS = re.compile(r"^(ARRAY|HASH|CODE|SCALAR|GLOB)\(0x|^table: 0x|^function: |^\[object Object\]$")


class Budget:
    left = BUDGET


def show(v, depth=0):
    if depth == 0:
        Budget.left = BUDGET
    if isinstance(v, str):
        return repr(v)
    if isinstance(v, (list, tuple)):
        return show_seq(v, len(v), "()" if isinstance(v, tuple) else "[]", depth)
    if isinstance(v, dict):
        return show_map(list(v.items()), depth)
    if not isinstance(v, ugly.Proxy):
        return repr(v)
    k = kind(v)
    if depth >= DEPTH and k:
        return "…"
    try:
        if k == "seq":
            return show_seq(v, len(v), "[]", depth)
        if k == "lazy":
            head = list(itertools.islice(iter(v), PREVIEW + 1))
            return show_seq(head, len(head), "[]", depth)
        if k == "map":
            items = entries(v)
            return show_map(items, depth, len(items))
    except Exception:
        pass
    try:
        s = str(v)
    except Exception:
        return repr(v)
    if USELESS.match(s) and owner(v) == "js":
        s = langs["js"].json(v) or s
    return s


def shown(n):
    """How many of n elements to show, from what's left of the budget."""
    k = max(0, min(n, PREVIEW, Budget.left))
    Budget.left -= k
    return k


def entries(v):
    """A keyed collection's entries. items(), not p[key]: on a Lua table
    that has elements too, p[1] is an element (0-based), not the entry 1."""
    items = v.items()
    return items if isinstance(items, list) else [(key, v[key]) for key in v.keys()]


def show_seq(v, n, brackets, depth):
    k = shown(n)
    parts = [show(v[i], depth + 1) for i in range(k)]
    if n > k:
        parts.append("…")
    return brackets[0] + ", ".join(parts) + brackets[1]


def show_map(items, depth, n=None):
    k = shown(len(items))
    parts = [f"{show(key, depth + 1)}: {show(x, depth + 1)}" for key, x in items[:k]]
    if (n or len(items)) > k:
        parts.append("…")
    return "{" + ", ".join(parts) + "}"


# --- The languages --------------------------------------------------------

# Each language's globals under a short name in the others: pl.clean,
# js.words, py.counts, lua.x ($py, $js, $lua in Perl).
SHARED = {"py": "python", "lua": "lua", "js": "js", "pl": "perl5"}


ARGS = None             # a script's arguments (run_script): `args` everywhere


def shared_names(own):
    """The other languages' global namespaces, by their short names."""
    names = {} if ARGS is None else {"args": ARGS}
    for name, lang in SHARED.items():
        if lang != own:
            try:
                names[name] = ugly.globals(lang)
            except ugly.Error:
                pass        # not built
    return names


class Lang:
    name = ""           # the prompt's
    ugly = ""           # the plugin's
    it = "_"            # what the last result is called there
    aliases = ()

    def run(self, line, last):
        raise NotImplementedError

    def complete(self, text):
        """True if text is a whole line (Python asks for more after a ':')."""
        return True


class EvalLang(Lang):
    """Lua, JS and Perl: ugly.eval, with the last result set first."""
    setter_code = ""
    _setter = None

    define_code = ""    # a function(name, value) that sets a global

    def setter(self):
        if self._setter is None:
            self._setter = ugly.eval(self.ugly, self.setter_code)
            self.start()
            define = ugly.eval(self.ugly, self.define_code)
            for name, value in shared_names(self.ugly).items():
                define(name, value)
        return self._setter

    def start(self):
        pass

    def code(self, line):
        return line

    def run(self, line, last):
        self.setter()(last)
        return ugly.eval(self.ugly, self.code(line))


class Lua(EvalLang):
    name, ugly, aliases = "lua", "lua", ()
    # An expression is given back as Lua's own REPL does: tried with a
    # 'return' first. Several values come back as a table.
    setter_code = """return function(v, src)
  _G._ = v
  if src == nil then return end
  local f = load("return " .. src, "=lua")
  if not f then
    local err
    f, err = load(src, "=lua")
    if not f then error(err, 0) end
  end
  local r = table.pack(f())
  if r.n > 1 then r.n = nil return r end
  return r[1]
end"""

    define_code = "return function(k, v) _G[k] = v end"

    def start(self):
        ugly.eval("lua", "ugly = require 'ugly'")

    def run(self, line, last):
        return self.setter()(last, line)


class JS(EvalLang):
    name, ugly, aliases = "js", "js", ("javascript",)
    setter_code = "(v) => { globalThis._ = v; }"
    define_code = "(k, v) => { globalThis[k] = v; }"

    def start(self):
        # The module "ugly" as a global: import() settles when the call returns.
        ugly.eval("js", 'import("ugly").then(u => { globalThis.ugly = u; })')
        # QuickJS embedded has no console: Python's print is lent to it.
        def log(*args):
            print(*(a if isinstance(a, str) else show(a) for a in args))
        ugly.eval("js", "(log) => { globalThis.print = log; globalThis.console = { log: log }; }")(log)
        self.json = ugly.eval("js", """(v) => {
  try { return JSON.stringify(v); } catch (e) { return null; }
}""")


class Perl(EvalLang):
    name, ugly, it, aliases = "pl", "perl5", "$_", ("perl", "perl5")
    setter_code = "$| = 1; sub { $_ = shift; return }"
    define_code = 'sub { no strict "refs"; ${"main::$_[0]"} = $_[1]; return }'


class Python(Lang):
    name, ugly, aliases = "py", "python", ("python",)

    filename = "<py>"   # a script's own name, for its tracebacks

    def __init__(self):
        self.ns = _session.__dict__
        self.ns["ugly"] = ugly
        self.shared = False

    def complete(self, text):
        try:
            return text.endswith("\n") or codeop.compile_command(text, "<py>", "single") is not None
        except SyntaxError:
            return True

    def run(self, line, last):
        if not self.shared:
            self.ns.update(shared_names(self.ugly))
            self.shared = True
        self.ns["_"] = last
        return run_python(line, self.ns, self.filename)


def run_python(line, ns, filename):
    """Runs a Python line as the REPL does: its statements, and gives the
    value of the last one if it's an expression (import x; x.f())."""
    tree = ast.parse(line, filename)
    last = tree.body.pop() if tree.body and isinstance(tree.body[-1], ast.Expr) else None
    if tree.body:
        exec(compile(tree, filename, "exec"), ns)
    if last is not None:
        return eval(compile(ast.Expression(last.value), filename, "eval"), ns)
    return None


class Compiled(Lang):
    """Java, C# and Haskell: not written here, line by line or in blocks,
    but used as libraries, from any line (ugly.module)."""

    def __init__(self, name, lang, example, aliases=()):
        self.name, self.ugly, self.example, self.aliases = name, lang, example, aliases

    def run(self, line, last):
        raise ReplError(f"{self.name}> isn't a language of the prompt or of a script (Python, Lua, JS and Perl are): "
                        f"use it as a library, ugly.module(\"{self.ugly}\", \"{self.example}\")")


COMPILED = (Compiled("java", "java", "java.util.UUID"),
            Compiled("cs", "dotnet", "System.Guid", ("c#", "csharp", "dotnet")),
            Compiled("hs", "haskell", "Primes", ("haskell",)))


langs = {}
for lang in (Python(), Lua(), JS(), Perl(), *COMPILED):
    for n in (lang.name, *lang.aliases):
        langs[n] = lang


# --- The prompt ------------------------------------------------------------

BANNER = """ugly-repl: Python, Lua, JS and Perl, one process.
:js (and :py :lua :pl) switches language; js> line, or :js line, runs one
line in it. The last result is _ ($_ in Perl), the same value in every
language; py.x, lua.x, js.x and pl.x are each one's variables.
:help for more, :quit (or Ctrl-D) to leave."""

HELP = """Languages: py, lua, js, pl.
  :LANG            switch to it                 LANG> line   run one line in it
  :LANG line       the same                     :help :quit
The last result:   _ in py lua js,  $_ in pl
Variables by name: py.x, lua.x, js.x, pl.x ($py->{x}... in Perl; pl.x is $x,
                   pl["@x"] @x)
Lua, JS, Perl      a line is eval'd (Lua tries 'return line' first)
Python             the session's __main__; a block continues until a blank line
Java, C#, Haskell  used as libraries, from any line: ugly.module("java", "java.util.UUID"),
                   ugly.module("dotnet", "System.Math"), a Haskell export module
A line ending in \\ goes on to the next. Collections print by their elements,
anything else as its language prints it, with ‹language type› after it.
A call into another language can't be interrupted (Ctrl-C waits for it)."""


class Session:
    def __init__(self, color):
        self.lang = langs["py"]
        self.last = None
        self.color = color
        self.failed = False

    def dim(self, s):
        return f"\x1b[2m{s}\x1b[0m" if self.color else s

    def red(self, s):
        return f"\x1b[31m{s}\x1b[0m" if self.color else s

    def prompt(self, cont=False):
        return f"{'.' * len(self.lang.name)}> " if cont else f"{self.lang.name}> "

    def read(self, input_fn):
        """One whole line: several, for a Python block or a trailing \\."""
        text = input_fn(self.prompt())
        while text.endswith("\\") or not self.complete(text):
            text = (text[:-1] if text.endswith("\\") else text) + "\n" + input_fn(self.prompt(cont=True))
        return text

    def complete(self, text):
        lang, line = self.target(text)
        return lang is None or lang.complete(line)

    def target(self, text):
        """The language a line is for (:js ... or js> ...), and the line
        without its prefix; None for a command that isn't a language."""
        m = re.match(r":(\S+)\s?(.*)$", text, re.S) or re.match(r"([\w#]+)>(?:\s(.*))?$", text, re.S)
        if m and (text[0] == ":" or m.group(1) in langs):
            return langs.get(m.group(1)), m.group(2) or ""
        return self.lang, text

    def handle(self, text):
        """Runs a line; False to leave."""
        cmd = text.strip()
        if cmd in (":q", ":quit", ":exit"):
            return False
        if cmd in (":h", ":help", ":?"):
            print(HELP)
        elif cmd:
            lang, line = self.target(text)
            if lang is None:
                self.error(f"unknown command {cmd.split()[0]} (:help)")
            elif not line.strip() and not isinstance(lang, Compiled):
                self.lang = lang        # :js, or js>, alone: switch
            else:
                self.eval(lang, line)
        return True

    def eval(self, lang, line):
        sys.stdout.flush()
        try:
            v = lang.run(line, self.last)
        except ugly.Error as e:
            return self.error(f"[{e.language}] {e.type}: {str(e.message).rstrip()}")
        except ReplError as e:
            return self.error(str(e))
        except KeyboardInterrupt:
            return self.error("interrupted")
        except Exception as e:
            return self.error("".join(traceback.format_exception_only(type(e), e)).rstrip())
        finally:
            libc.fflush(None)
        if v is None:
            return
        self.last = v
        text = show(v)
        if not isinstance(v, ugly.Proxy):
            print(text)
        elif text == repr(v):           # no text of its own: a function, say
            print(f"‹{owner(v)} {type_name(v)}›")
        else:
            print(f"{text}  {self.dim(f'‹{owner(v)} {type_name(v)}›')}")

    def error(self, msg):
        print(self.red(msg))
        self.failed = True


def is_comment(line):
    """A session file's blank lines and '# ' comments are shown, not run
    (with the space: #_ is Lua's length of _)."""
    return not line.strip() or line.startswith("# ") or line == "#"


# --- Scripts ---------------------------------------------------------------

MARKER = re.compile(r"([\w#]+)>(?:\s(.*))?$", re.S)


def script_blocks(lines):
    """A script's blocks: (language, the marker's line number, code). The
    code is the whole file up to the block's end with every line that isn't
    the block's left empty, so a language's own line numbers are the
    file's."""
    blocks, cur = [], None
    for n, line in enumerate(lines, 1):
        m = MARKER.match(line)
        if m and m.group(1) in langs:
            cur = [langs[m.group(1)], n, [""] * (n - 1) + [m.group(2) or ""]]
            blocks.append(cur)
        elif cur is not None:
            cur[2].extend([""] * (n - 1 - len(cur[2])) + ["" if is_comment(line) else line])
    return [(lang, n, "\n".join(code).rstrip()) for lang, n, code in blocks]


def script_line(e, path):
    """The line of the script a Python exception came from, if it says."""
    if isinstance(e, SyntaxError) and e.filename == path:
        return e.lineno
    found = None
    for frame in traceback.extract_tb(e.__traceback__):
        if frame.filename == path:
            found = frame.lineno
    return found


def run_script(path, args):
    """Runs a script; the process's status."""
    global ARGS
    import signal
    signal.signal(signal.SIGINT, signal.SIG_DFL)        # Ctrl-C ends the process, whatever language is running
    ARGS = list(args)
    _session.args = ARGS
    name = path or "<stdin>"
    with (open(path) if path else sys.stdin) as src:
        lines = src.read().splitlines()
    langs["py"].filename = name
    for lang, n, code in script_blocks(lines):
        if not code.strip():
            continue
        where, msg = n, None
        try:
            lang.run(code, None)
        except ugly.Error as e:
            msg = f"[{e.language}] {e.type}: {str(e.message).rstrip()}"
        except ReplError as e:
            msg = str(e)
        except Exception as e:
            where = script_line(e, name) or where
            msg = "".join(traceback.format_exception_only(type(e), e)).rstrip()
        finally:
            sys.stdout.flush()
            libc.fflush(None)
        if msg is not None:
            print(f"{name}:{where}: {lang.name}> {msg}", file=sys.stderr)
            return 1
    return 0


def main(argv):
    if os.path.basename(sys.argv[0]) == "ugly" or (argv and argv[0].endswith(".ugly")):
        return run_script(argv[0] if argv else None, argv[1:])
    strict = "--strict" in argv
    quiet = "--quiet" in argv
    files = [a for a in argv if not a.startswith("--")]
    src = open(files[0]) if files else sys.stdin
    interactive = src.isatty()
    session = Session(interactive and sys.stdout.isatty())
    if interactive:
        try:
            import readline
            hist = os.path.expanduser("~/.ugly_repl_history")
            try:
                readline.read_history_file(hist)
            except OSError:
                pass
            import atexit
            atexit.register(readline.write_history_file, hist)
        except ImportError:
            pass
        input_fn = input
        print(BANNER)
    else:
        lines = iter(src.read().splitlines())

        def input_fn(prompt):
            line = next(lines)          # StopIteration ends the session
            cont = (prompt == session.prompt(cont=True))
            while is_comment(line) and not (cont and not line.strip()):     # a blank line ends a Python block
                if not quiet:
                    print(line)
                line = next(lines)
            if not quiet:
                named = not line.startswith(":") and session.target(line)[1] != line
                print(line if named else prompt + line)
            return line
    try:
        while True:
            try:
                text = session.read(input_fn)
            except KeyboardInterrupt:
                print()
                continue
            except (EOFError, StopIteration):
                break
            if not session.handle(text):
                break
            if strict and session.failed:
                return 1
    finally:
        if interactive:
            print()
    return 0


if __name__ == "__main__":
    sys.exit(main(sys.argv[1:]))
