#!/usr/bin/env python3
"""ugly-repl: one prompt, seven languages, and the last result shared by all.

    js> [3, 1, 2].map(x => x * 10)
    pl> [sort { $a <=> $b } @$_]      # the JS array, sorted in Perl
    hs> sum it                        -- the Perl array, summed in Haskell
    py> _ / 4                         # and Haskell's sum, divided in Python

Each line runs in the current language (:js switches to JS), or in the one
it names (js> ..., or :js ...), and its value becomes the last result, which
every language sees under its own name: _ in Python, Lua, JS and C#,
$_ in Perl, it in Java and Haskell. It's the same value everywhere, not a copy: a
Python list stays a Python list, a proxy in each language it visits.

Variables cross by name too: each language's globals (ugly.globals) are
py, lua, js and pl in the others ($py, $lua, $js in Perl), so pl.clean is
Perl's $clean, js.words a JS global (let and const too), py.counts a
Python variable. ugly is defined in Lua and JS as well.

How a line runs depends on what the language can do at run time:

  Lua, JS, Perl   ugly.eval, with _ (or $_) set first
  Java            ugly.eval too (JShell), with it declared first, typed
                  by its value's class
  Python          the session's __main__ (the REPL is the host)
  C#              no eval: Python syntax, with names resolved by reflection
                  (System.Math.Sqrt(2), IO.Path.Combine("a", "b"))
  Haskell         no eval and no reflection: each line is compiled by ghc
                  into a module library and loaded, as GHCi would if it
                  could; `it` gets a Haskell type from the value it holds

Run build/examples/repl/ugly-repl: Meson writes it from this script with the
build tree's paths in it (the plugins, the Python binding, ghc and the
package 'ugly'). This script itself takes them from the environment
(UGLY_PLUGIN_PATH, PYTHONPATH, UGLY_REPL_GHC, UGLY_REPL_HS_PACKAGE_DB).
A file of lines (or a pipe) is run as a session, a line naming its own
language as js> ... does. Each line is shown before its result, as on
screen; --quiet shows only the results (and errors), and --strict stops at
the first error, with status 1. tour.txt is one.

A call into another language can't be interrupted: Ctrl-C reaches Python
when the call returns, so hs> sum [1..] runs until the process is killed.

A script (a file named *.ugly, or any file when this program is run as
`ugly`: #!/usr/bin/ugly) is run without a word from the REPL: nothing is
shown but what its code prints, and there is no last result. A line that is
only a language's marker (pl>) opens a block of that language's code, which
goes on to the next marker; code after the marker on its line (py> x = 1)
is the block's first line. A Haskell block is a module's body (imports,
then declarations, as in a .hs file), compiled whole: its declarations
stay for later blocks, and its main, if it has one, is run; hs> expr on
one line is a line of the REPL's. Each language keeps its state from one block to
its next, and sees the others' globals by name (pl.str, js.words). `args`
is the list of the script's arguments, in every language but Haskell. A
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
import shutil
import subprocess
import sys
import tempfile
import traceback

# Set by Meson in the build tree's copy; the environment otherwise.
PLUGIN_PATH = "@PLUGIN_PATH@"
PYTHON_BINDING = "@PYTHON_BINDING@"
GHC = "@GHC@"
HS_PACKAGE_DB = "@HS_PACKAGE_DB@"
if not PLUGIN_PATH.startswith("@"):
    os.environ["UGLY_PLUGIN_PATH"] = ":".join(filter(None, [PLUGIN_PATH, os.environ.get("UGLY_PLUGIN_PATH")]))
    sys.path.insert(0, PYTHON_BINDING)
if GHC.startswith("@"):
    GHC = os.environ.get("UGLY_REPL_GHC", "ghc")
    HS_PACKAGE_DB = os.environ.get("UGLY_REPL_HS_PACKAGE_DB", "")

# Python lines run in a module of their own, made the process's __main__
# before the binding attaches, so it is what ugly.globals("python") gives
# the other languages (py.counts); this script keeps its own globals.
import types  # noqa: E402
_script = sys.modules["__main__"]
_session = types.ModuleType("__main__")
sys.modules["__main__"] = _session

import ugly  # noqa: E402 (after the paths and __main__)

libc = ctypes.CDLL(None)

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


class Names(dict):
    """The globals of a Java or C# line: what Python lacks is a class (or
    type) in one of the default packages (namespaces), else a package or a
    class by that name: java.util.UUID is java's util's UUID."""

    def __init__(self, lang, defaults, **kw):
        super().__init__(**kw)
        self.lang, self.defaults = lang, defaults

    def __missing__(self, name):
        for full in [f"{p}.{name}" for p in self.defaults] + [name]:
            try:
                return ugly.module(self.lang, full)
            except ugly.Error:
                pass
        raise NameError(f"name {name!r} is not defined in Python or {self.lang}")


class Reflective(Lang):
    """C#: no eval, so the line is Python, and names are types."""
    defaults = ()
    filename = None

    def __init__(self):
        self.ns = Names(self.ugly, self.defaults, ugly=ugly)
        self.shared = False

    def run(self, line, last):
        if not self.shared:
            self.ns.update(shared_names(self.ugly))
            self.shared = True
        self.ns["_"] = last
        return run_python(line, self.ns, self.filename or f"<{self.name}>")


class Java(Lang):
    """Java's eval is JShell's: a line is Java, and its declarations stay.
    The last result is it (_ is a keyword), declared before each line: as
    JShell typed it if a Java line gave it (ArrayList<String>, generics and
    all), else with its value's class if that's public (Long, ugly.Foreign
    for another language's value), else its public supertype with the most
    methods (List for List.of's, the interface of a lambda), so it.size()
    compiles; Object if those declarations fail."""
    name, ugly, it, aliases = "java", "java", "it", ()
    SETTER = """(java.util.function.Function<Object, String>) v -> {
  uglyLast[0] = v;
  if (v == null) return "Object";
  Class<?> c = v.getClass();
  if (! c.isHidden() && c.getName().startsWith("REPL.")) return c.getSimpleName();
  java.util.function.Predicate<Class<?>> open = k -> java.lang.reflect.Modifier.isPublic(k.getModifiers())
    && (k.getCanonicalName() != null) && k.getModule().isExported(k.getPackageName());
  if (open.test(c) && ! c.isHidden()) return c.getCanonicalName();
  Class<?> best = null;
  java.util.ArrayDeque<Class<?>> todo = new java.util.ArrayDeque<>(java.util.List.of(c));
  while (! todo.isEmpty()) {
    Class<?> k = todo.poll();
    if ((k != Object.class) && open.test(k) && ! k.isHidden()
        && ((best == null) || (k.getMethods().length > best.getMethods().length))) best = k;
    if (k.getSuperclass() != null) todo.add(k.getSuperclass());
    todo.addAll(java.util.List.of(k.getInterfaces()));
  }
  return (best == null ? "Object" : best.getCanonicalName());
}"""

    PRIMITIVES = {"boolean", "byte", "char", "short", "int", "long", "float", "double"}

    def __init__(self):
        self.setter = None
        self.mine = self.typed = None      # Java's last value, and its static type

    def run(self, line, last):
        if self.setter is None:
            ugly.eval("java", "Object[] uglyLast = new Object[1];")
            self.setter = ugly.eval("java", self.SETTER)
            self.eval_class = ugly.module("java", "ugly.Eval")
            for name, lang in SHARED.items():
                try:
                    ugly.eval("java", f'ugly.Foreign {name} = (ugly.Foreign) ugly.Ugly.globals("{lang}");')
                except ugly.Error:
                    pass        # not built
            if ARGS is not None:
                ugly.eval("java", "(java.util.function.Consumer<Object>) v -> { uglyLast[0] = v; }")(ARGS)
                ugly.eval("java", "ugly.Foreign args = (ugly.Foreign) uglyLast[0];")
        kinds = [self.setter(last), "Object"]
        if (last is self.mine) and self.typed and (self.typed not in self.PRIMITIVES):
            kinds.insert(0, self.typed)
        for kind in kinds:
            try:
                ugly.eval("java", f"{kind} it = ({kind}) uglyLast[0];")
                break
            except ugly.Error:
                pass
        self.mine = self.typed = None
        self.mine = ugly.eval("java", line)
        self.typed = self.eval_class.lastType()
        return self.mine


class CSharp(Reflective):
    name, ugly, aliases = "cs", "dotnet", ("c#", "csharp", "dotnet")
    defaults = ("System", "System.Text", "System.IO")


class Haskell(Lang):
    """Each line, a module library: compiled by ghc, loaded, run on it."""
    name, ugly, it, aliases = "hs", "haskell", "it", ("haskell",)
    IMPORTS = ["Data.List", "Data.Char", "Data.Maybe", "Data.Ratio",
               "qualified Data.Map as Map", "Data.Map (Map)",
               "Ugly (Foreign, Value)", "qualified Ugly"]

    def __init__(self):
        self.dir = tempfile.mkdtemp(prefix="ugly-repl-hs-")
        self.count = 0
        self.imports = []       # the user's, kept for later lines
        # What later lines see, in order, each a module importing those
        # before it: ("defs", [declarations]) for let ... and f x = ...
        # (consecutive ones share a module), and ("block", text, file,
        # line, has main) for a script's block.
        self.units = []
        try:
            ugly.configure("haskell", path=[self.dir])
        except ugly.Error:
            pass                # no Haskell plugin: the first line will say so

    def close(self):
        shutil.rmtree(self.dir, ignore_errors=True)

    # Looks like a binding (f x = ..., not ==): its error is the one shown.
    BINDING = re.compile(r"^[a-z_][\w']*[^=]*=(?![=>])")

    def run(self, line, last):
        stripped = line.strip()
        if stripped.startswith("import "):
            self.compile("()", "()", imports=[stripped[7:].strip()])
            self.imports.append(stripped[7:].strip())
            return None
        if stripped.startswith("let ") and not re.search(r"\bin\b", stripped):
            return self.define(stripped[4:])
        try:
            mod = self.compile(hs_type(last), stripped)
        except ReplError:
            if "=" not in stripped and "::" not in stripped:
                raise
            try:
                return self.define(stripped)
            except ReplError:
                if self.BINDING.match(stripped):
                    raise
            raise
        try:
            v = mod.run(last)
            if isinstance(v, ugly.Proxy) and type_name(v).startswith("IO "):
                v = v()         # an action is run, as GHCi does
            return v
        finally:
            mod.flush()         # its stdout is a pipe's: block-buffered

    def define(self, text):
        """Declarations (f x = ..., f :: ...; several with ;), kept."""
        new = [d.strip() for d in text.split(";")]
        units = list(self.units)
        if units and units[-1][0] == "defs":
            units[-1] = ("defs", units[-1][1] + new)
        else:
            units.append(("defs", new))
        self.compile("()", "()", units=units)
        self.units = units

    MAIN = re.compile(r"^main\b", re.M)
    IMPORT = re.compile(r"^import[ \t]+(.*(?:\n[ \t]+\S.*)*)", re.M)

    def block(self, text, filename, line):
        """A script's block: a module's body (imports, then declarations,
        as in a .hs file), kept for later blocks and lines; its main, if it
        has one, is run. text's first line is the file's line `line`."""
        imports = [" ".join(m.group(1).split()) for m in self.IMPORT.finditer(text)]
        body = self.IMPORT.sub(lambda m: "\n" * m.group(0).count("\n"), text)     # the lines keep their numbers
        has_main = bool(self.MAIN.search(body))
        units = [*self.units, ("block", body, filename, line, has_main)]
        mod = self.compile("()", "{main}" if has_main else "()", imports=imports, units=units)
        self.imports.extend(imports)
        self.units = units
        if has_main:
            try:
                v = mod.run(None)
                if isinstance(v, ugly.Proxy):
                    v()
            finally:
                mod.flush()

    def compile(self, it_type, expr, imports=(), units=None):
        self.count += 1
        mod = f"Repl{self.count}"
        imports = [*self.IMPORTS, *self.imports, *imports]
        units = self.units if units is None else units
        names = [f"{mod}U{k}" for k in range(len(units))]
        sources = []
        for k, unit in enumerate(units):
            if unit[0] == "defs":
                body = unit[1]
            else:
                body = [f'{{-# LINE {unit[3]} "{unit[2]}" #-}}', unit[1]]
            sources.append((names[k], "\n".join([
                "{-# OPTIONS_GHC -Wno-missing-signatures -Wno-type-defaults -Wno-dodgy-imports #-}",
                f"module {names[k]} where",
                *(f"import {i}" for i in imports),
                *(f"import {n} hiding (main)" for n in names[:k]),
                *body,
                ""])))
        if "{main}" in expr:        # the last unit's, a block's
            expr = expr.replace("{main}", f"{names[-1]}.main")
            imports = [*imports, f"qualified {names[-1]}"]
        line = "\n".join([
            "{-# LANGUAGE ScopedTypeVariables #-}",
            "{-# OPTIONS_GHC -Wno-missing-signatures -Wno-type-defaults -Wno-dodgy-imports #-}",
            f"module {mod}Line (run, flush) where",
            "import qualified System.IO",
            *(f"import {i}" for i in imports),
            *(f"import {n} hiding (main)" for n in names),
            "flush :: IO ()",
            "flush = System.IO.hFlush System.IO.stdout",
            f"run = \\(it :: {it_type}) -> (",
            f"  {expr}",
            "  )",
            ""])
        export = "\n".join([
            "{-# LANGUAGE TemplateHaskell #-}",
            f"module {mod} (run, flush) where",
            "import Ugly.Export (uglyModule)",
            f"import {mod}Line (run, flush)",
            f"uglyModule \"{mod}\" ['run, 'flush]",
            ""])
        src = os.path.join(self.dir, "src")
        os.makedirs(src, exist_ok=True)
        for name, text in ((f"{mod}Line.hs", line), (f"{mod}.hs", export), *((n + ".hs", t) for n, t in sources)):
            with open(os.path.join(src, name), "w") as f:
                f.write(text)
        cmd = [GHC, "-v0", "-dynamic", "-shared", "-fPIC", "-fno-diagnostics-show-caret",
               "-i" + src, "-outputdir", os.path.join(self.dir, "obj"),
               "-package", "ugly", "-package", "containers",
               "-this-unit-id", mod.lower(), "-o", os.path.join(self.dir, mod + ".so"),
               os.path.join(src, mod + ".hs"), os.path.join(src, mod + "Line.hs"),
               *(os.path.join(src, n + ".hs") for n, _ in sources)]
        if HS_PACKAGE_DB:
            cmd[1:1] = ["-package-db", HS_PACKAGE_DB]
        try:
            r = subprocess.run(cmd, capture_output=True, text=True)
        except FileNotFoundError:
            raise ReplError(f"no ghc ({GHC}): Haskell lines are compiled")
        if r.returncode != 0:
            raise ReplError(tidy_ghc(r.stderr + r.stdout, src))
        return ugly.module("haskell", mod)


def tidy_ghc(text, src):
    """ghc's messages without the generated files' names and positions."""
    text = re.sub(re.escape(src) + r"/\w+\.hs:\d+:\d+(?:-\d+)?: ", "", text)
    text = re.sub(r"\s*\(bound at [^)]*\)", "", text)
    return "\n".join(l for l in text.strip().splitlines() if l.strip())


def hs_type(v, depth=0):
    """A Haskell type for the last result, from what it holds. A Haskell
    value keeps its own; one Haskell can't take as a type it names (an
    object of another language, a mixed list) is a Value."""
    if v is None:
        return "()"
    if isinstance(v, bool):
        return "Bool"
    if isinstance(v, int):
        return "Integer"
    if isinstance(v, float):
        return "Double"
    if isinstance(v, str):
        return "String"
    if isinstance(v, ugly.Proxy) and owner(v) == "haskell":
        return type_name(v).replace("[Char]", "String")
    if depth > 3:
        return "Value"
    if isinstance(v, (list, tuple)):
        return f"[{unify([hs_type(x, depth + 1) for x in v[:200]])}]"
    if isinstance(v, dict):
        return hs_map(list(v.items()), depth)
    if isinstance(v, ugly.Proxy):
        k = kind(v)
        if k == "seq" and len(v) <= 10000:
            return f"[{unify([hs_type(v[i], depth + 1) for i in range(min(len(v), 200))])}]"
        if k == "map":
            return hs_map(entries(v)[:200], depth)
    return "Value"


def hs_map(items, depth):
    k = unify([hs_type(key, depth + 1) for key, _ in items])
    if k == "Value":
        return "Value"
    return f"(Map {k} {unify([hs_type(x, depth + 1) for _, x in items])})"


def unify(types):
    ts = set(types)
    if not ts:
        return "Integer"
    if ts == {"Integer", "Double"}:
        return "Double"
    if len(ts) == 1:
        return ts.pop()
    return "Value"


langs = {}
for cls in (Python, Lua, JS, Perl, Java, CSharp, Haskell):
    lang = cls()
    for n in (lang.name, *lang.aliases):
        langs[n] = lang


# --- The prompt ------------------------------------------------------------

BANNER = """ugly-repl: Python, Lua, JS, Perl, Java, C# and Haskell, one process.
:js (and :py :lua :pl :java :cs :hs) switches language; js> line, or :js line,
runs one line in it. The last result is _ ($_ in Perl, it in Haskell), the same
value in every language; py.x, lua.x, js.x and pl.x are each one's variables.
:help for more, :quit (or Ctrl-D) to leave."""

HELP = """Languages: py, lua, js, pl, java, cs, hs.
  :LANG            switch to it                 LANG> line   run one line in it
  :LANG line       the same                     :help :quit
The last result:   _ in py lua js java cs,  $_ in pl,  it in hs
Variables by name: py.x, lua.x, js.x, pl.x ($py->{x}... in Perl; pl.x is $x,
                   pl["@x"] @x); in Java and C# lines too
Lua, JS, Perl      a line is eval'd (Lua tries 'return line' first)
Python             the session's __main__; a block continues until a blank line
Java, C#           Python syntax; names are classes by reflection: java.util.UUID,
                   System.Math, and the short names of java.lang, java.util, System
Haskell            a line is compiled with ghc (a second or so); `f x = ...`,
                   `let ...` and `import M` are kept for later lines; an IO action runs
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
            elif not line.strip():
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
    langs["py"].filename = langs["cs"].filename = name
    try:
        for lang, n, code in script_blocks(lines):
            if not code.strip():
                continue
            where, msg = n, None
            try:
                if isinstance(lang, Haskell):
                    # hs> expr, all on the marker's line, is a line of the REPL's;
                    # anything longer is a module's body, compiled whole.
                    rows = code.split("\n")
                    if not any(r.strip() for r in rows[n:]):
                        lang.run(rows[n - 1], None)
                    else:
                        first = next(i for i, r in enumerate(rows) if r.strip())
                        lang.block("\n".join(rows[first:]), name, first + 1)
                else:
                    lang.run(code, None)
            except ugly.Error as e:
                msg = f"[{e.language}] {e.type}: {str(e.message).rstrip()}"
            except ReplError as e:
                msg = str(e)
                m = re.match(re.escape(name) + r":(\d+):\d+(?:-\d+)?: (?:error:\s*)?", msg)
                if m:               # ghc's own position in a block
                    where, msg = int(m.group(1)), msg[m.end():]
            except Exception as e:
                where = script_line(e, name) or where
                msg = "".join(traceback.format_exception_only(type(e), e)).rstrip()
            finally:
                sys.stdout.flush()
                libc.fflush(None)
            if msg is not None:
                print(f"{name}:{where}: {lang.name}> {msg}", file=sys.stderr)
                return 1
    finally:
        langs["hs"].close()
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
        langs["hs"].close()
        if interactive:
            print()
    return 0


if __name__ == "__main__":
    sys.exit(main(sys.argv[1:]))
