-- The Lua binding: a plain lua process uses Python through require "ugly" (TAP).

local count, failures = 0, 0
local function ok(cond, what)
	count = count + 1
	if not cond then failures = failures + 1 end
	print((cond and "ok " or "not ok ") .. count .. " - " .. what)
end

-- Finalized after the binding's own sentinel (marked before it), when the state closes: using ugly
-- then is refused, rather than attaching the state again with nothing left to tear it down.
local late_ugly, late_n
local late = setmetatable({}, { __gc = function()
	local used, err = pcall(late_ugly.eval, "lua", "1")
	print(((not used and tostring(err):find("torn down")) and "ok " or "not ok ") .. late_n
		.. " - ugly after the binding tore down is refused: " .. tostring(err))
	print("1.." .. late_n)     -- last: without the teardown, there is no plan
	io.stdout:flush()
end })

local ugly = require "ugly"
ok(type(ugly.module) == "function" and type(ugly.eval) == "function", 'require "ugly" in a plain lua process')

-- Options for Python, before anything starts it.
ugly.configure("python", { path = { os.getenv("UGLY_TEST_CONFIGURED") } })

local py = ugly.module("python", "conformance")
ok(ugly.is_proxy(py), "ugly.module('python', ...) gives a Python module, as a proxy")
ok(py.echo("h\u{e9}llo") == "h\u{e9}llo", "a string goes to Python and back")
ok(py.apply(function(x) return x * 2 end, 21) == 42, "Python calls a Lua function")

local c = py.make_counter()
c:inc()
ok(c:inc() == 2, "a method call on a Python object: c:inc()")
ok(c.inc() == 3, "  ... and c.inc()")
ok(c.count == 3, "a member of a Python object: c.count")
ok(#c.items == 3 and c.items[1] == 1 and c.items[3] == 3, "a Python list: # and 1-based indexing")
ok(rawequal(py.echo(c), c), "a Python object round trip gives the same proxy")
local t = {}
ok(rawequal(py.echo(t), t), "a Lua table round trip gives the original")

local ok1, e = pcall(py.raise_error, "boom")
ok(not ok1 and ugly.is_error(e) and e.type == "ConformanceError" and e.message == "boom" and e.language == "python",
	"a Python error is an ugly error, with type, message and language")

local mine = setmetatable({}, { __name = "Mine" })
local ok2, e2 = pcall(py.apply, function() error(mine) end, 1)
ok(not ok2 and rawequal(e2, mine), "a Lua error crossing Python comes back as the same value")

-- An ugly.error gives its error back to the core when it escapes; the one Lua keeps still reads, and raises again.
local ok3, e3 = pcall(py.apply, function() error(e) end, 1)
ok(not ok3 and ugly.is_error(e3) and e3.type == "ConformanceError" and e3.message == "boom",
	"an ugly.error raised in a Lua callback crosses Python and comes back")
ok(e.type == "ConformanceError" and e.message == "boom" and e.language == "python" and ugly.is_proxy(e.payload)
	and tostring(e) == "[python] ConformanceError: boom", "  ... and the one Lua kept still reads: " .. tostring(e))
local ok4, e4 = pcall(py.apply, function() error(e) end, 1)
ok(not ok4 and ugly.is_error(e4) and e4.type == "ConformanceError" and e4.message == "boom", "  ... and raises again, the same")
local ok5, e5 = pcall(py.catch_and_return, function() error(e) end)
ok(ok5 and rawequal(e5, e.payload), "  ... with its payload, the Python exception")

local pymath = ugly.module("python", "math")
ok(math.abs(pymath.sqrt(2) - 1.4142135623731) < 1e-9, "Python's math.sqrt from Lua")
ok(ugly.eval("python", "6 * 7") == 42, "ugly.eval('python', code)")
local pd = ugly.eval("python", "{'a': 1}")
local pt = ugly.traits(pd)
ok(ugly.language(pd) == "python" and pt.entries and pt.members and not pt.elements,
	"ugly.language and ugly.traits of a Python dict: python, { entries, members, iterable }")
ok(not pcall(ugly.language, {}), "ugly.language of a Lua table: an error, it isn't foreign")
-- ugly.globals(lang): a language's global namespace, its variables its members.
ugly.eval("python", "shared_x = 42")
local pyg = ugly.globals("python")
pyg.shared_y = 7
ok(pyg.shared_x == 42 and ugly.eval("python", "shared_y") == 7 and rawequal(ugly.globals("lua"), _G),
	"ugly.globals: Python's globals as members, read and set; Lua's own is _G")

-- Python code using Lua through its own ugly module, reaching back into this very interpreter.
ok(ugly.eval("python", "__import__('ugly').module('lua', 'string').upper('abc')") == "ABC",
	"embedded Python uses import ugly to reach this process's Lua")
shared = { answer = 42 }
ok(ugly.eval("python", "__import__('ugly').module('lua', '_G').shared.answer") == 42,
	"  ... and sees this script's own globals")

ok(ugly.module("python", "ugly_configured").where == "configured",
	"ugly.configure('python', { path = ... }): Python finds the module")
ok(not pcall(ugly.configure, "python", { path = "/too/late" }), "  ... and configuring it again once started fails")

-- Python functions are Lua functions, so Lua's C library takes them.
local builtins = ugly.module("python", "builtins")
local len = ugly.eval("python", "len")
ok(type(len) == "function" and ugly.is_proxy(len) and len({ 1, 2 }) == 2, "a Python function is a Lua function (and a proxy)")
ok(string.gsub("hello world", "%w+", builtins.str.capitalize) == "Hello World", "string.gsub with a Python method")
local t = { 3, 1, 2 }
table.sort(t, ugly.eval("python", "lambda a, b: a > b"))
ok(table.concat(t, ",") == "3,2,1", "table.sort with a Python lambda")
ok(type(builtins.dict) == "userdata", "a Python class stays userdata")
ok(rawequal(py.echo(len), len), "a Python function round trip gives the same Lua function")
local datetime = ugly.module("python", "datetime")
ok(type(datetime.date) == "userdata" and datetime.date.today().year >= 2026,
	"a class reached as a member keeps its members: datetime.date.today()")
ok(datetime.date(2026, 11, 25):isoformat() == "2026-11-25", "  ... and calling it still instantiates")

-- Keyword arguments (contract §11): ugly.kw{...} last.
local json = ugly.module("python", "json")
local compact = json.dumps(json.loads("[1, 2]"), ugly.kw{ separators = ugly.eval("python", "(\",\", \":\")") })
ok(compact == "[1,2]", "json.dumps(..., separators=(\",\", \":\")) with ugly.kw")
ok(builtins.int("ff", ugly.kw{ base = 16 }) == 255, "int(\"ff\", base=16) with ugly.kw{ base = 16 }")
ok(py.kw(1, ugly.kw{ c = 3, b = 2 }) == "1 2 3", "keyword arguments reach Python: kw(1, ugly.kw{ c = 3, b = 2 })")
ok(py.KwBox(ugly.kw{ value = 5 }):add(ugly.kw{ n = 10 }) == 15, "  ... and a class with them: KwBox(ugly.kw{ value = 5 }):add(...)")

local refused, e = pcall(py.kw, 1, ugly.opts{ context = "scalar" })
ok(not refused and tostring(e.message):find("no call context") ~= nil, "ugly.opts{ context = ... } into Python: refused")
ok(py.kw(1, ugly.opts{}, ugly.kw{ b = 2 }) == "1 2 0", "  ... and ugly.opts and ugly.kw last, in either order")

-- Iteration (contract §2): Python's iterables in Lua's generic for, through ugly.iter.
local itertools = ugly.module("python", "itertools")
local seen = {}
for x in ugly.iter(builtins.range(3)) do seen[#seen + 1] = x end
ok(table.concat(seen, ",") == "0,1,2", "for x in ugly.iter(range(3)): a Python iterable in a Lua loop")
local total = 0
for x in ugly.iter(itertools.count(1)) do
	total = total + x
	if x == 4 then break end
end
ok(total == 10, "  ... an infinite one (itertools.count), left with break")
local fails = ugly.eval("python", "(lambda: (yield 1) or (yield 1 / 0))")()
local got = {}
ok(not pcall(function() for x in ugly.iter(fails) do got[#got + 1] = x end end) and #got == 1,
	"  ... a generator raising ends the loop with its error, after its values")
local mine = function() end
ok(rawequal(ugly.iter(mine), mine), "ugly.iter on a Lua function: the function itself")
ok(py.sum_iter(py.count_to(4)) == 6, "Python's for over a Python generator, from Lua")
local words = py.take_iter(string.gmatch("one two three", "%a+"), 2)
ok(#words == 2 and words[1] == "one" and words[2] == "two", "a Lua iterator (string.gmatch) in Python's for: take_iter(gmatch, 2)")
ok(tostring(c) == "counter(3)", "tostring(c) is Python's str(c): counter(3)")
ok(tostring(builtins.dict) == "<class 'dict'>", "  ... and str() of a class: <class 'dict'>")

-- A class that is callable too, got as a member, is the class and still knows its owner.
local datetime_mod = ugly.module("python", "datetime")
ok(datetime_mod.date(2026, 11, 27).year == 2026 and datetime_mod.date.today().year >= 2026,
	"a Python class held as a member: called, and its own members")
if (os.getenv("UGLY_TEST_LANGS") or ""):find("js", 1, true) then
	local obj = ugly.eval("js", "({ x: 2, add: function(a){ return this.x + a }, C: class C { constructor(v){ this.v = v } } })")
	ok(obj.add(3) == 5 and obj:add(4) == 6, "a JS function member (a constructor too) is called with its owner as this")
	ok(obj.C(9).v == 9, "  ... and calling a JS class constructs it")
else
	ok(true, "a JS function member # SKIP js isn't built")
	ok(true, "a JS class # SKIP js isn't built")
end

-- A float with an integer's value is that index, as in a Lua table.
local pylist = ugly.eval("python", "[10, 20, 30]")
pylist[2.0] = 21
ok(pylist[1.0] == 10 and pylist[4 / 2] == 21, "proxy[1.0] is proxy[1]")

-- ugly.tostring: a foreign function's own string (Lua's tostring of it is a Lua function's).
ok(ugly.tostring(ugly.eval("python", "len")) == "<built-in function len>" and ugly.tostring(42) == "42"
	and ugly.tostring(c) == tostring(c), "ugly.tostring(f) is Python's str(f): " .. ugly.tostring(ugly.eval("python", "len")))
local builtins = ugly.module("python", "builtins")
ok(ugly.tostring(builtins.len) == "<built-in function len>" and ugly.is_proxy(builtins.len) and builtins.len({ 1, 2 }) == 2,
	"a function read as a member (mod.f) is foreign too, with its own string: " .. ugly.tostring(builtins.len))

-- A long Python error message arrives whole.
local okl, long = pcall(ugly.eval, "python", "(_ for _ in ()).throw(ValueError('v' * 3000))")
ok(not okl and ugly.is_error(long) and #long.message == 3000, "a 3000-character Python message arrives whole")

-- Entries (contract §2): a foreign keyed collection through Lua's own syntax. The mock's table
-- holds { one = 1, two = 2, [3] = "three" } and has a method, count.
local mock = ugly.module("mock", "conformance")
local tab = mock.make_table()
ok(tab.one == 1 and tab["two"] == 2 and tab[3] == "three" and tab.missing == nil,
	"a foreign table's entries: t.one, t['two'], t[3], and nil for one that isn't there")
tab.four = 4
tab[true] = "yes"
local key = {}
tab[key] = "by a table"
ok(tab.four == 4 and tab[true] == "yes" and tab[key] == "by a table" and tab[{}] == nil,
	"entries stored by a name, a boolean and a Lua table (found by that table only)")
tab.two = nil
tab[key] = nil
ok(tab.two == nil and tab[key] == nil, "t.k = nil removes the entry")
local seen, n = {}, 0
for k, v in pairs(tab) do
	seen[k] = v
	n = n + 1
end
ok(n == 4 and seen.one == 1 and seen[3] == "three" and seen[true] == "yes" and seen.four == 4,
	"pairs(t) walks a foreign table's keys and values: " .. n)
local m2 = 0
for _ in ugly.entries(tab) do m2 = m2 + 1 end
ugly.set_entry(tab, "count", 99)
ok(m2 == 4 and ugly.entry(tab, "count") == 99 and ugly.entry(tab, "nope") == nil,
	"ugly.entries, ugly.set_entry and ugly.entry: an entry by name, whatever else has that name")
ok(not pcall(pairs, c), "pairs() of a foreign value without entries is an error")

-- A key that is neither an integer nor a string: an error, and the value isn't kept.
local weak = setmetatable({}, { __mode = "v" })
do
	local value = {}
	weak[1] = value
	local bad = pcall(function() c[true] = value end)
	ok(not bad, "proxy[true] = v is an error")
end
collectgarbage()
collectgarbage()
ok(weak[1] == nil, "  ... and the value it didn't store isn't kept alive")

late_ugly, late_n = ugly, count + 1     -- the last test and the plan, printed by late's finalizer
os.exit(failures == 0 and 0 or 1, true)      -- true: close the state, so the binding tears down
