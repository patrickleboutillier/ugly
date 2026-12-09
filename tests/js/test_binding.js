// The JS binding: a plain qjs program uses Python and Lua through ugly.so (TAP).
// UGLY_JS_BINDING is the path of the built ugly.so.

import * as std from "std";

let count = 0, failures = 0;
function ok(cond, what) {
  count++;
  if (!cond) failures++;
  console.log((cond ? "ok " : "not ok ") + count + " - " + what);
}

const ugly = await import(std.getenv("UGLY_JS_BINDING"));
ok(typeof ugly.module === "function" && typeof ugly.eval === "function", "import ugly.so in a plain qjs program");

// Options for Lua, before anything starts it.
ugly.configure("lua", { path: [std.getenv("UGLY_TEST_CONFIGURED") + "/?.lua"] });

const py = ugly.module("python", "conformance");
ok(ugly.isProxy(py), "ugly.module('python', ...) gives a Python module, as a proxy");
const pyList = ugly.eval("python", "[1, 2]");
ok(ugly.language(pyList) === "python" && ugly.traits(pyList).join(",") === "members,elements,iterable",
	"ugly.language and ugly.traits of a Python list: python, " + ugly.traits(pyList).join(","));
let notForeign = false;
try { ugly.language([1, 2]); } catch (e) { notForeign = e instanceof TypeError; }
ok(notForeign, "ugly.language of a JS array: TypeError, it isn't foreign");
// ugly.globals(lang): a language's global namespace, its variables its members.
ugly.eval("python", "shared_x = 42");
const pyg = ugly.globals("python");
pyg.shared_y = 7;
ok(pyg.shared_x === 42 && ugly.eval("python", "shared_y") === 7 && ugly.globals("lua").string.upper("a") === "A",
	"ugly.globals: Python's and Lua's globals as members, read and set");
let ownGlobals = false;
try { ugly.globals("js"); } catch (e) { ownGlobals = e instanceof TypeError; }
ok(ownGlobals, "ugly.globals('js'): a TypeError, JS has globalThis");
if ((std.getenv("UGLY_TEST_LANGS") || "").split(",").includes("perl5")) {
	ugly.eval("perl5", "our $jx = 'perl'; our %jh = (k => 'v')");
	const pl = ugly.globals("perl5");
	ok(pl.jx === "perl" && pl.$jx === "perl" && pl["%jh"].k === "v", "ugly.globals('perl5'): pl.jx, pl.$jx, pl['%jh']");
} else {
	console.log("ok " + (++count) + " - ugly.globals('perl5') # SKIP perl5 isn't built");
}
ok(py.echo("héllo") === "héllo", "a string goes to Python and back");
ok(py.apply(x => x * 2, 21) === 42, "Python calls a JS arrow function");

const c = py.make_counter();
c.inc();
ok(c.inc() === 2, "a method call on a Python object: c.inc()");
ok(c.count === 2, "a member of a Python object: c.count");
ok(c.items.length === 2 && c.items[0] === 1 && c.items[1] === 2, "a Python list: length and 0-based indexing");
ok(py.echo(c) === c, "a Python object round trip gives the same proxy (===)");
const obj = {};
ok(py.echo(obj) === obj, "a JS object round trip gives the original");

try {
  py.raise_error("boom");
  ok(false, "a Python error is thrown");
} catch (e) {
  ok(ugly.isError(e) && e instanceof Error && e.type === "ConformanceError" && e.message === "boom" && e.language === "python",
     "a Python error is an Error, with type, message and language");
}

const mine = new Error("mine");
try {
  py.apply(() => { throw mine; }, 1);
  ok(false, "a JS error crossing Python");
} catch (e) {
  ok(e === mine, "a JS error crossing Python comes back as the same object");
}

// A JS iterator whose done getter throws: Python sees that error, not the end of the loop.
{
  let step = 0;
  const bad = { [Symbol.iterator]() { return this; },
    next() { step++; return step < 3 ? { done: false, value: step } : { get done() { throw new RangeError("done broke"); } }; } };
  let err;
  try { ugly.eval("python", "list")(bad); } catch (e) { err = e; }
  ok(err instanceof RangeError && err.message === "done broke", "a throwing done getter is the iterator's error, not its end: " + err);
  const badValue = { [Symbol.iterator]() { return this; }, next() { return { done: false, get value() { throw new TypeError("no value"); } }; } };
  try { ugly.eval("python", "list")(badValue); err = undefined; } catch (e) { err = e; }
  ok(err instanceof TypeError && err.message === "no value", "  ... and so is a throwing value getter");
}

// ugly.opts with a value that isn't a string: a TypeError, not an option dropped.
{
  let err;
  try { py.echo(1, ugly.opts({ context: 5 })); } catch (e) { err = e; }
  ok(err instanceof TypeError && /context must be a string/.test(err.message), "ugly.opts({ context: 5 }) is a TypeError: " + err);
}

const math = ugly.module("python", "math");
ok(Math.abs(math.sqrt(2) - 1.4142135623731) < 1e-9, "Python's math.sqrt from JS");
ok(ugly.module("lua", "string").upper("abc") === "ABC", "Lua's string.upper from JS");

// README's example: Python's standard library only.
const functools = ugly.module("python", "functools");
ok(functools.reduce((a, b) => a * b, [1, 2, 3, 4, 5]) === 120,
   "functools.reduce calls a JS arrow function over a JS array");
const date = ugly.module("python", "datetime").date(2026, 11, 25);
ok(date.isoformat() === "2026-11-25" && date.year === 2026, "a Python datetime.date: isoformat() and year");
ok(ugly.eval("python", "6 * 7") === 42, "ugly.eval('python', code)");

// Python code using JS through its own ugly module, reaching back into this very interpreter.
globalThis.shared = { answer: 42 };
ok(ugly.eval("python", "__import__('ugly').eval('js', 'shared.answer')") === 42,
   "embedded Python uses ugly.eval('js', ...) to reach this qjs program's globals");

// Python keeps a JS function past the end of the script: qjs must still exit cleanly
// (its JS_FreeRuntime asserts that nothing is referenced).
py.kept = () => 42;
ok(py.kept() === 42, "Python keeps a JS function (until exit)");

ok(ugly.module("lua", "ugly_configured").where === "configured", "ugly.configure('lua', { path: ... }): Lua finds the module");
let late = false;
try { ugly.configure("lua", { path: "/too/late" }); } catch (e) { late = ugly.isError(e); }
ok(late, "  ... and configuring it again once started throws");

// Keyword arguments (contract §11): ugly.kw({...}) last.
ok(py.kw(1, ugly.kw({ c: 3, b: 2 })) === "1 2 3", "keyword arguments reach Python: kw(1, ugly.kw({ c: 3, b: 2 }))");
ok(new py.KwBox(ugly.kw({ value: 5 })).add(ugly.kw({ n: 10 })) === 15, "  ... new py.KwBox(ugly.kw({ value: 5 })).add(...)");
ok(ugly.module("python", "builtins").int("ff", ugly.kw({ base: 16 })) === 255, "int('ff', base=16)");

let refused = false;
try { py.kw(1, ugly.opts({ context: "scalar" })); } catch (e) { refused = ugly.isError(e) && /no call context/.test(e.message); }
ok(refused, "ugly.opts({ context: ... }) into Python: refused");
ok(py.kw(1, ugly.kw({ c: 3 }), ugly.opts({})) === "1 0 3", "  ... and ugly.kw and ugly.opts last, in either order");

// Iteration (contract §2): for...of, spread and String() on foreign values.
const itertools = ugly.module("python", "itertools");
const firsts = [];
for (const x of itertools.count(1)) {
  if (x > 3) break;
  firsts.push(x);
}
ok(firsts.join(",") === "1,2,3", "for...of over an infinite Python iterator, left with break");
ok([...py.count_to(3)].join(",") === "0,1,2", "spread of a Python generator: [...py.count_to(3)]");
const words = [...ugly.module("lua", "string").gmatch("one two", "%a+")];
ok(words.join(",") === "one,two", "spread of a Lua iterator function: string.gmatch");
const squares = ugly.eval("lua", "local t = {} for i = 1, 3 do t[i] = i * i end return t");
ok([...squares].join(",") === "1,4,9", "a Lua table, which Lua doesn't iterate: its elements, as an array-like");
let threw = false;
try { for (const x of py.fail_after(1)) {} } catch (e) { threw = ugly.isError(e) && e.type === "ConformanceError"; }
ok(threw, "a Python generator's error ends the loop");
ok(py.sum_iter([1, 2, 3, 4]) === 10, "Python's for over a JS array");
ok(py.sum_iter((function* () { yield 5; yield 6; })()) === 11, "Python's for over a JS generator");
const c2 = py.make_counter();
c2.inc();
ok(String(c2) === "counter(1)" && `${c2}` === "counter(1)", "String(c) and a template: Python's str(c)");

// A symbol names no foreign member: storing under one is refused, not stored under its description.
const symDict = ugly.eval("python", "{}");
let symRefused = false;
try { symDict[Symbol("tag")] = 1; } catch (e) { symRefused = e instanceof TypeError; }
symDict.plain = 2;
ok(symRefused && ugly.eval("python", "lambda d: ','.join(sorted(d))")(symDict) === "plain",
	"proxy[Symbol()] = v is a TypeError, and stores nothing");

// A foreign sequence as an array: push, pop, shift, unshift and splice, over ugly_splice.
const fseq = ugly.eval("python", "[10, 20, 30]");
ok(fseq.push(40, 50) === 5 && fseq.unshift(5) === 6 && [...fseq].join(",") === "5,10,20,30,40,50",
	"push and unshift on a Python list give the new length: " + [...fseq].join(","));
ok(fseq.pop() === 50 && fseq.shift() === 5 && [...fseq].join(",") === "10,20,30,40", "pop and shift: " + [...fseq].join(","));
const cut = fseq.splice(1, 2, "a", "b", "c");
ok(Array.isArray(cut) && cut.join(",") === "20,30" && [...fseq].join(",") === "10,a,b,c,40",
	"splice(1, 2, ...) gives what it removed, as an array: " + [...fseq].join(","));
ok(fseq.splice(-1).join(",") === "40" && fseq.splice(0).length === 4 && fseq.length === 0, "splice(-1) and splice(0)");
// A Python list has a pop of its own, which comes first; a Lua table has none, so it gets an array's.
const ltab = ugly.eval("lua", "return { 7 }");
ok(ltab.pop() === 7 && ltab.pop() === undefined && ltab.shift() === undefined && ltab.length === 0,
	"pop and shift on a Lua table, and undefined once it's empty");
ok(ugly.eval("python", "{'a': 1}").push === undefined, "a foreign value that isn't a sequence has no push");

// A foreign sequence has Array's other methods too: its prototype inherits Array.prototype.
const pl = ugly.eval("python", "[3, 1, 2]");
ok(pl.map(x => x * 2).join(",") === "6,2,4" && Array.isArray(pl.map(x => x)), "map on a Python list gives a JS array");
ok(pl.filter(x => x > 1).length === 2 && pl.reduce((a, x) => a + x, 0) === 6 && pl.indexOf(2) === 2
	&& pl.includes(1) && pl.slice(1).join(",") === "1,2", "filter, reduce, indexOf, includes, slice");
ok([0].concat(pl).length === 4 && pl.concat([4]).join(",") === "3,1,2,4", "concat spreads it, either side");
ok(pl instanceof Array && !Array.isArray(pl) && String(pl) === "[3, 1, 2]",
	"instanceof Array, but not an array; toString is still Python's");
pl.sort();
ok(ugly.eval("python", "lambda l: l == [1, 2, 3]")(pl), "sort writes back through the proxy: the Python list is sorted");
ok(typeof pl.count === "function" && pl.count(1) === 1, "its own members come first: a Python list's count is Python's");
const lt = ugly.eval("lua", "return { 10, 20, n = 1 }");
ok(lt.n === 1 && lt.map(x => x + 1).join(",") === "11,21", "a Lua table: its entries first, then Array's map");
ok(lt[0] === 10 && ugly.entry(lt, 1) === 10, "decision 26: lt[0] is a Lua table's first element, ugly.entry(lt, 1) its key 1");
ok(ugly.eval("python", "{'a': 1}").map === undefined, "a foreign value that isn't a sequence has no map");

// JSON.stringify: toJSON gives a sequence as an array and a keyed collection's entries as an object.
ok(JSON.stringify(ugly.eval("python", "[1, (2, 'x'), None]")) === '[1,[2,"x"],null]', "JSON: a Python list and tuple are arrays");
ok(JSON.stringify(ugly.eval("python", "{'items': 1, 'b': [2, {'c': 3}], 4: 'four', (5,): 'left out'}"))
	=== '{"4":"four","items":1,"b":[2,{"c":3}]}', "JSON: a dict is its entries, a member doesn't hide one (items), a tuple key is left out");
ok(JSON.stringify(ugly.eval("lua", "return { 10, 20 }")) === "[10,20]" && JSON.stringify(ugly.eval("lua", "return { 10, n = 1 }")) === '{"1":10,"n":1}',
	"JSON: a Lua table is an array when its entries are its elements, an object by key otherwise");
ok(JSON.stringify(ugly.eval("python", "type('P', (), {'a': 1, 'm': lambda s: 0})()")) === '{"a":1}', "JSON: an object is its members, its methods left out");
ok(JSON.stringify({ k: ugly.eval("python", "[1, 2]") }, null, 1) === '{\n "k": [\n  1,\n  2\n ]\n}', "JSON: nested in a JS object, indented");

// delete p.k removes the foreign member; an element isn't deleted (a foreign sequence has no holes).
const fdict = ugly.eval("lua", "return { a = 1, b = 2 }");
const deleted = delete fdict.a;
ok(deleted && fdict.a === undefined && fdict.b === 2, "delete proxy.a removes the member");
let kept = false;
try { delete ugly.eval("python", "[1, 2]")[0]; } catch (e) { kept = e instanceof TypeError; }
ok(kept, "delete proxy[0] is refused (a TypeError in a module)");

// Entries (contract §2): a Python dict's keys are its entries, apart from its methods.
const pd = ugly.eval("python", "{'name': 'ugly', 3: 'three', 'keys': 'an entry'}");
ok(pd.name === "ugly" && pd[3] === "three" && pd.missing === undefined, "a Python dict's entries as properties: d.name, d[3]");
ok(typeof pd.keys === "function" && ugly.entry(pd, "keys") === "an entry",
	"a member hides an entry of its name (d.keys is the method); ugly.entry(d, 'keys') is the entry");
pd.added = 1;
ugly.setEntry(pd, 2.5, "a float key");
delete pd.name;
ok(pd.added === 1 && ugly.entry(pd, 2.5) === "a float key" && pd.name === undefined && ugly.entry(pd, "nope") === undefined,
	"d.k = v and delete d.k change entries; ugly.setEntry takes any key");
ok(Object.keys(pd).sort().join(",") === "3,added,keys" && new Map(ugly.entries(pd)).get(2.5) === "a float key",
	"Object.keys(d) lists the keys a property can spell, ugly.entries(d) all of them: " + Object.keys(pd).sort().join(","));
ugly.deleteEntry(pd, 2.5);
ok(ugly.entries(pd).length === 3, "ugly.deleteEntry");

// Perl's member names, when iterating a tied object dies: nothing kept (valgrind checks).
if ((std.getenv("UGLY_TEST_LANGS") || "").split(",").includes("perl5")) {
  const tiedObj = ugly.eval("perl5", `package DiesOnNext ; sub TIEHASH { bless {}, shift } sub FIRSTKEY { "a" }
    sub NEXTKEY { die "nextkey dies\\n" } sub FETCH { 1 } sub EXISTS { 1 }
    package main ; my %h ; tie %h, 'DiesOnNext' ; bless \\%h, 'TiedObj'`);
  // JS's ownKeys has no way to fail: names it can't list are none.
  ok(Object.keys(tiedObj).length === 0, "the keys of a Perl object whose tied NEXTKEY dies: none, and nothing kept");
} else {
  count++;
  console.log("ok " + count + " - the keys of a Perl object whose tied NEXTKEY dies # SKIP perl5 isn't built");
}

// Left for qjs's exit: Python and Perl objects whose destructors call back into JS, still
// held by JS. They're released while qjs frees its context, inside QuickJS's GC, after
// the teardown: JS is gone by then, so their calls fail, and nothing crashes (valgrind).
{
  const back = (x) => x + 1;
  const langs = (std.getenv("UGLY_TEST_LANGS") || "").split(",");
  globalThis.heldAtExit = [];
  const pyCalls = ugly.eval("python", `(lambda g: (exec("""
class CallsBack:
    def __init__(self, f): self.f = f
    def __del__(self):
        try: self.f(1)
        except Exception: pass
""", g), g["CallsBack"])[1])({})`);
  for (let i = 0; i < 50; i++) heldAtExit.push(pyCalls(back));
  if (langs.includes("perl5")) {
    const plCalls = ugly.eval("perl5", "package CallsBack ; sub new { bless { f => $_[1] }, $_[0] } sub DESTROY { eval { $_[0]{f}->(1) } } sub { CallsBack->new($_[0]) }");
    for (let i = 0; i < 50; i++) heldAtExit.push(plCalls(back), { inner: plCalls(back) });
  }
  const it = ugly.eval("python", "[1, 2, 3]")[Symbol.iterator]();
  it.next();
  heldAtExit.push(it);
  ok(heldAtExit.length >= 51, "foreign objects whose destructors call JS, left held for qjs's exit");
}

console.log("1.." + count);
if (failures > 0) throw new Error(failures + " test(s) failed");
