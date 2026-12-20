import java.util.ArrayList;
import java.util.List;
import java.util.function.BinaryOperator;
import java.util.function.Function;

import ugly.Foreign;
import ugly.ForeignException;
import ugly.Ugly;

/**
 * The Java binding: a plain java program uses Lua, Python, JavaScript and
 * Perl through ugly.Ugly (TAP). The last test is printed by a Lua finalizer
 * when UGLY tears down at JVM exit.
 */
public class test_binding {
	static final int PLAN = 76;
	static int count = 0;

	static void ok(boolean cond, String what){
		count++;
		System.out.println((cond ? "ok " : "not ok ") + count + " - " + what);
	}

	interface Body { void run() throws Throwable; }

	/** Narrow fields and elements, for another language to store into. */
	public static final class Narrow {
		public int i;
		public short s;
		public byte b;
		public char c = 'c';
		public int[] a = new int[1];
	}

	/** A method with more arguments than the call frame holds. */
	public static final class Many {
		public long sum(long a, long b, long c, long d, long e, long f, long g, long h, long i, long j, long k, long l,
			long m, long n, long o, long p){
			return a + b + c + d + e + f + g + h + i + j + k + l + m + n + o + p;
		}
	}

	public static String over(int x){ return "int"; }
	public static String over(long x){ return "long"; }

	/** Passes a new object to Lua and keeps only a weak reference to it. */
	static java.lang.ref.WeakReference<Object> passOne(Foreign lua){
		Object o = new Object();
		lua.invoke("echo", o);
		return new java.lang.ref.WeakReference<>(o);
	}

	/** Entries in ugly.Foreign's cache (package-private: for tests). */
	static int cached() throws Exception {
		java.lang.reflect.Method m = Foreign.class.getDeclaredMethod("cached");
		m.setAccessible(true);
		return (Integer)m.invoke(null);
	}

	/** Runs a test body; an unexpected exception fails it. */
	static void check(String what, Body body){
		try {
			body.run();
		}
		catch (Throwable t){
			ok(false, what + ": " + t);
		}
	}

	public static void main(String[] args){
		System.out.println("1.." + PLAN);
		Ugly.configure("python", "path", System.getenv("UGLY_TEST_CONFIGURED"));     // before Python starts

		Foreign lua = (Foreign)Ugly.module("lua", "conformance");
		ok(lua != null, "Ugly.module(\"lua\", ...) in a plain java program gives a Foreign");

		check("strings", () -> {
			String s = "héllo 😀";
			ok(s.equals(lua.invoke("echo", s)), "a string with a non-BMP character goes to Lua and back");
		});

		check("language and traits", () -> {
			Foreign t = (Foreign)Ugly.eval("lua", "{ 1, 2, n = 3 }");
			ok("lua".equals(Ugly.language(t)) && Ugly.traits(t).equals(java.util.Set.of("members", "elements", "entries")),
				"Ugly.language and Ugly.traits of a Lua table: " + Ugly.language(t) + " " + Ugly.traits(t));
			boolean refused = false;
			try { Ugly.language("not foreign"); } catch (IllegalArgumentException e){ refused = true; }
			ok(refused && "lua".equals(t.language()), "Ugly.language of a Java value: IllegalArgumentException");
		});

		check("globals", () -> {
			Ugly.eval("lua", "shared_x = 42");
			Foreign g = (Foreign)Ugly.globals("lua");
			g.set("shared_y", 7);
			ok(Long.valueOf(42).equals(g.get("shared_x")) && Long.valueOf(7).equals(Ugly.eval("lua", "shared_y")),
				"Ugly.globals(\"lua\"): Lua's globals as members, read and set");
		});

		check("callbacks", () -> {
			Function<Object, Object> twice = x -> (Long)x * 2;
			ok(Long.valueOf(42).equals(lua.invoke("apply", twice, 21)), "Lua calls a Java lambda");
		});

		check("the call frame", () -> {
			// Primitives and ASCII strings cross in a per-thread frame (Bridge.out, Bridge.fast); the rest as objects.
			Foreign join = (Foreign)Ugly.eval("lua", "return function(...) local t = {} "
				+ "for i = 1, select('#', ...) do t[i] = tostring((select(i, ...))) end "
				+ "return select('#', ...) .. ':' .. table.concat(t, ',') end");
			ok("15:1,2,3,4,5,6,7,8,9,10,11,12,13,14,15".equals(join.call(1, 2, 3, 4, 5, 6, 7, 8, 9, 10, 11, 12, 13, 14, 15))
				&& "16:1,2,3,4,5,6,7,8,9,10,11,12,13,14,15,16".equals(join.call(1, 2, 3, 4, 5, 6, 7, 8, 9, 10, 11, 12, 13, 14, 15, 16)),
				"15 arguments (the frame's most) and 16 (boxed)");
			ok("5:nil,true,1.5,x,é".equals(join.call(null, true, 1.5f, 'x', "é")), "null, a boolean, a float, a char and a non-ASCII string");
			String big = "a".repeat(600);
			ok(("2:" + big + "," + big).equals(join.call(big, big)), "two ASCII strings that don't both fit the frame's text");
			String huge = "b".repeat(5000);
			ok(huge.equals(lua.invoke("echo", huge)), "an ASCII string longer than the frame's text, to Lua and back");
			ok(Long.valueOf(7).equals(lua.invoke("echo", java.math.BigInteger.valueOf(7))), "a BigInteger argument is an int");
			Object raw = Ugly.eval("lua", "return '\\255\\1'");
			ok((raw instanceof byte[]) && java.util.Arrays.equals(new byte[] { -1, 1 }, (byte[])raw), "bytes from Lua (not UTF-8) are a byte[]");
			// Lua calls Java: results the frame carries, and those it doesn't.
			Function<Object, Object> letter = x -> 'q';
			Function<Object, Object> bigint = x -> java.math.BigInteger.valueOf(2).pow(40);
			Function<Object, Object> flt = x -> 2.5f;
			Function<Object, Object> nothing = x -> null;
			ok("q".equals(lua.invoke("apply", letter, 0)) && Long.valueOf(1L << 40).equals(lua.invoke("apply", bigint, 0))
				&& Double.valueOf(2.5).equals(lua.invoke("apply", flt, 0)) && lua.invoke("apply", nothing, 0) == null,
				"Java results: a char, a BigInteger, a float, null");
			Function<Object, Object> toobig = x -> java.math.BigInteger.valueOf(2).pow(70);
			boolean refused = false;
			try { lua.invoke("apply", toobig, 0); } catch (ForeignException e){ refused = true; } catch (RuntimeException e){ refused = true; }
			ok(refused, "a BigInteger beyond int64 is refused");
			Function<Object, Object> wide = x -> "ü" + huge;
			ok(("ü" + huge).equals(lua.invoke("apply", wide, 0)), "a long non-ASCII string from Java");
			// A call that comes back in on this thread reuses the frame: each side reads it before calling.
			Function<Object, Object> inner = x -> lua.invoke("echo", x + "!") + "?";
			ok("abc!?".equals(lua.invoke("apply", inner, "abc")) && "3:abc!?,7,x".equals(join.call(lua.invoke("apply", inner, "abc"), 7, "x")),
				"a nested call on the same thread");
			Foreign many = (Foreign)Ugly.eval("lua", "return function(o) return o:sum(1, 2, 3, 4, 5, 6, 7, 8, 9, 10, 11, 12, 13, 14, 15, 16) end");
			ok(Long.valueOf(136).equals(many.call(new Many())), "Lua calls a Java method with 16 arguments (boxed)");
			Object[] got = new Object[1];
			// Python can be called from any thread (Lua only from its own).
			Foreign py = (Foreign)Ugly.module("python", "conformance");
			Function<Object, Object> pyInner = x -> py.invoke("echo", x + "!") + "?";
			Thread v = Thread.ofVirtual().start(() -> {
				try { got[0] = py.invoke("apply", pyInner, "v"); } catch (Throwable t){ got[0] = t; }
			});
			v.join();
			ok("v!?".equals(got[0]), "a virtual thread's calls, nested (boxed: its ThreadLocal isn't its carrier's)");
		});

		check("NUL", () -> {
			ok("a\0b".equals(Ugly.eval("lua", "return 'a\0b'")), "Ugly.eval passes code whole, NUL bytes and all");
			boolean refused = false;
			try { lua.get("echo\0more"); }
			catch (RuntimeException e){ refused = String.valueOf(e.getMessage()).contains("NUL"); }
			ok(refused, "a member name with a NUL in it is refused, not cut short");
		});

		check("objects", () -> {
			Foreign c = (Foreign)lua.invoke("make_counter");
			c.invoke("inc");
			ok(Long.valueOf(2).equals(c.invoke("inc")), "a method call on a Lua object");
			ok(Long.valueOf(2).equals(c.get("count")), "a member of a Lua object");
			ok(((Foreign)c.get("items")).length() == 2, "a Lua list's length");
			ok(lua.invoke("echo", c) == c, "a Lua object round trip gives the same Foreign");
			Object mine = new Object();
			ok(lua.invoke("echo", mine) == mine, "a Java object round trip gives the original");
		});

		check("errors", () -> {
			try {
				lua.invoke("raise_error", "boom");
				ok(false, "a Lua error throws ForeignException");
			}
			catch (ForeignException e){
				ok("ConformanceError".equals(e.type()) && "boom".equals(e.getMessage()) && "lua".equals(e.language()),
					"a Lua error throws ForeignException, with type, message and language");
			}
			RuntimeException mine = new IllegalStateException("mine");
			Function<Object, Object> thrower = x -> { throw mine; };
			try {
				lua.invoke("apply", thrower, 1);
				ok(false, "a Java exception crossing Lua");
			}
			catch (IllegalStateException e){
				ok(e == mine, "a Java exception crossing Lua comes back as the same object");
			}
		});

		check("lua eval", () -> {
			ok(Long.valueOf(42).equals(Ugly.eval("lua", "return 6 * 7")), "Ugly.eval(\"lua\", code)");
			Foreign add = (Foreign)Ugly.eval("lua", "return function(a, b) return a + b end");
			ok(Long.valueOf(5).equals(add.call(2, 3)), "a Lua function called from Java");
		});

		check("java eval", () -> {
			// The host's own language: JShell, in this JVM, so a snippet sees this class and gives its objects.
			ok(Long.valueOf(42).equals(Ugly.eval("java", "6L * 7")), "Ugly.eval(\"java\", code), JShell in the host's JVM");
			Object mine = Ugly.eval("java", "ugly.Ugly.class");
			ok(mine == Ugly.class, "  ... the same classes, not copies");
			try {
				Ugly.eval("java", "Integer.parseInt(\"x\")");
				ok(false, "  ... a snippet's exception is thrown as itself");
			}
			catch (NumberFormatException e){
				ok(true, "  ... a snippet's exception is thrown as itself");
			}
			try {
				Ugly.eval("java", "int x = ;");
				ok(false, "  ... and code that doesn't compile is a CompileError");
			}
			catch (ugly.Eval.CompileError e){
				ok(true, "  ... and code that doesn't compile is a CompileError");
			}
		});

		check("interfaces", () -> {
			Foreign f = (Foreign)Ugly.eval("lua",
				"return function(list) list:replaceAll(function(x) return x * 10 end) return list end");
			List<Object> list = new ArrayList<>(List.of(1L, 2L, 3L));
			Object back = f.call(list);
			ok(back == list && list.equals(List.of(10L, 20L, 30L)),
				"a Lua function passed for a Java interface (List.replaceAll's UnaryOperator)");
		});

		check("python", () -> {
			Foreign math = (Foreign)Ugly.module("python", "math");
			ok(Double.valueOf(4.0).equals(math.invoke("sqrt", 16.0)), "Python's math.sqrt");
			try {
				Ugly.eval("python", "1 // 0");
				ok(false, "a Python error throws ForeignException");
			}
			catch (ForeignException e){
				ok("ZeroDivisionError".equals(e.type()) && "python".equals(e.language()),
					"a Python error throws ForeignException (ZeroDivisionError)");
			}
			Foreign json = (Foreign)Ugly.module("python", "json");
			ok("[1, 2, 3]".equals(json.invoke("dumps", Ugly.eval("python", "[1, 2, 3]"))), "Python's json.dumps");
		});

		check("readme", () -> {
			// README's example: standard libraries only.
			Foreign functools = (Foreign)Ugly.module("python", "functools");
			BinaryOperator<Object> times = (a, b) -> (Long)a * (Long)b;
			ok(Long.valueOf(120).equals(functools.invoke("reduce", times, List.of(1L, 2L, 3L, 4L, 5L))),
				"functools.reduce calls a Java lambda over a Java list");
			Foreign string = (Foreign)Ugly.module("lua", "string");
			ok("3 items at 9.50".equals(string.invoke("format", "%d items at %.2f", 3, 9.5)),
				"Lua's string.format");
			Foreign date = (Foreign)((Foreign)Ugly.module("python", "datetime")).invoke("date", 2026, 11, 25);
			ok("2026-11-25".equals(date.invoke("isoformat")) && Long.valueOf(2026).equals(date.get("year")),
				"a Python datetime.date: isoformat() and year");
		});

		check("configure", () -> {
			Foreign m = (Foreign)Ugly.module("python", "ugly_configured");
			ok("configured".equals(m.get("where")), "Ugly.configure(\"python\", \"path\", ...): Python finds the module");
		});

		check("keyword arguments", () -> {
			Foreign py = (Foreign)Ugly.module("python", "conformance");
			ok("1 2 3".equals(py.invoke("kw", 1, Ugly.kw("c", 3, "b", 2))), "keyword arguments reach Python: Ugly.kw(\"c\", 3, \"b\", 2)");
			java.util.Map<String, Object> m = new java.util.LinkedHashMap<>();
			m.put("base", 16);
			ok(Long.valueOf(255).equals(((Foreign)Ugly.module("python", "builtins")).invoke("int", "ff", Ugly.kw(m))), "  ... and from a Map: int(\"ff\", base=16)");
			try {
				((Foreign)Ugly.module("lua", "string")).invoke("upper", "x", Ugly.kw("a", 1));
				ok(false, "keyword arguments to Lua are refused");
			}
			catch (ForeignException e){
				ok(e.getMessage().contains("takes no call options"), "keyword arguments to Lua are refused");
			}
		});

		check("iteration", () -> {
			Foreign itertools = (Foreign)Ugly.module("python", "itertools");
			List<Long> firsts = new java.util.ArrayList<>();
			for (Object x : (Foreign)itertools.invoke("count", 1)){
				if ((Long)x > 3) break;
				firsts.add((Long)x);
			}
			ok(firsts.equals(List.of(1L, 2L, 3L)), "for-each over an infinite Python iterator, left with break");
			Foreign words = (Foreign)((Foreign)Ugly.module("lua", "string")).invoke("gmatch", "one two", "%a+");
			List<Object> ws = new java.util.ArrayList<>();
			words.forEach(ws::add);
			ok(ws.equals(List.of("one", "two")), "forEach over a Lua iterator function (string.gmatch)");
			Foreign squares = (Foreign)Ugly.eval("lua", "local t = {} for i = 1, 3 do t[i] = i * i end return t");
			List<Object> sq = new java.util.ArrayList<>();
			for (Object x : squares) sq.add(x);
			ok(sq.equals(List.of(1L, 4L, 9L)), "a Lua table, which Lua doesn't iterate: walked by index");
			Foreign py = (Foreign)Ugly.module("python", "conformance");
			ok(Long.valueOf(10).equals(py.invoke("sum_iter", List.of(1L, 2L, 3L, 4L))), "Python's for over a Java List");
			ok(Long.valueOf(3).equals(py.invoke("sum_iter", java.util.stream.Stream.of(1L, 2L))), "  ... and over a Java Stream");
			ok("{'a': 1}".equals(Ugly.eval("python", "{'a': 1}").toString()), "toString() of a Foreign: Python's str()");
		});

		check("js", () -> {
			Foreign a = (Foreign)Ugly.eval("js", "[1, 2, 3].map(x => x * 2)");
			ok(a.length() == 3 && Long.valueOf(4).equals(a.get(1)), "a JavaScript array: length and elements");
			// A class that can only be instantiated: newInstance, and call constructs it too.
			Foreign P = (Foreign)Ugly.eval("js", "(class P { constructor(x) { this.x = x } })");
			ok(Long.valueOf(4).equals(((Foreign)P.newInstance(4L)).get("x")), "newInstance constructs a JS class");
			ok(Long.valueOf(5).equals(((Foreign)P.call(5L)).get("x")), "  ... and so does call, as it isn't callable");
			Foreign Fraction = (Foreign)((Foreign)Ugly.module("python", "fractions")).get("Fraction");
			ok("1/2".equals(Fraction.newInstance(1L, 2L).toString()) && "1/4".equals(Fraction.call(1L, 4L).toString()),
				"a Python class: newInstance, and call as in Python");
		});

		// Entries (contract §2): a foreign keyed collection by key, and as a java.util.Map.
		check("entries", () -> {
			Foreign d = (Foreign)Ugly.eval("python", "{'name': 'ugly', 3: 'three', 'keys': 'an entry'}");
			ok(d.hasEntries() && "ugly".equals(d.getEntry("name")) && "three".equals(d.getEntry(3)) && d.entryCount() == 3
				&& d.getEntry("missing") == null && ! d.hasEntry("missing"),
				"a Python dict's entries: getEntry(\"name\"), getEntry(3), and null for one that isn't there");
			ok("an entry".equals(d.getEntry("keys")) && d.get("keys") instanceof Foreign,
				"getEntry(\"keys\") is the entry, get(\"keys\") the dict's method");
			d.setEntry(2.5, "a float key");
			d.deleteEntry("name");
			d.deleteEntry("name");
			java.util.Map<Object, Object> m = d.asMap();
			ok(m.size() == 3 && "a float key".equals(m.get(2.5)) && ! m.containsKey("name") && m.containsKey(3L),
				"setEntry, deleteEntry (twice), and asMap(): size, get, containsKey");
			m.put("added", 1L);
			Object old = m.remove(3L);
			java.util.List<String> keys = new java.util.ArrayList<>();
			for (java.util.Map.Entry<Object, Object> e : m.entrySet()) keys.add(String.valueOf(e.getKey()));
			ok("three".equals(old) && Long.valueOf(1).equals(d.getEntry("added")) && keys.equals(java.util.List.of("keys", "2.5", "added")),
				"asMap() is a live view: put, remove, and entrySet in the dict's order: " + keys);
			Foreign plain = (Foreign)Ugly.eval("python", "[1, 2]");
			boolean refused = false;
			try { plain.asMap(); } catch (UnsupportedOperationException e){ refused = true; }
			ok(! plain.hasEntries() && refused, "a value that isn't a keyed collection has no asMap()");
		});

		// A Java Map in Python: its keys are entries, by equals(); its methods are its members.
		check("maps", () -> {
			java.util.Map<Object, Object> table = new java.util.LinkedHashMap<>();
			table.put("one", 1);
			table.put("two", 2);
			table.put(3, "three");
			Foreign use = (Foreign)Ugly.eval("python", "lambda t: (t.__setitem__('four', 4), t.__delitem__('one'), "
				+ "[t[3], t['four'], 'one' in t, len(t), t.size(), list(t.keys()), 'size' in t])[2]");
			Foreign seen = (Foreign)use.call(table);
			ok("three".equals(seen.get(0)) && Long.valueOf(4).equals(seen.get(1)) && Boolean.FALSE.equals(seen.get(2))
				&& Long.valueOf(3).equals(seen.get(3)) && Long.valueOf(3).equals(seen.get(4))
				&& "['two', 3, 'four']".equals(String.valueOf(seen.get(5))) && Boolean.FALSE.equals(seen.get(6)),
				"a Java Map as a Python dict: p[3], p[k] = v, del p[k], len(p), keys() in the map's order; p.size() is its method: " + seen);
			ok(table.size() == 3 && ! table.containsKey("one") && Long.valueOf(4).equals(table.get("four")) && "three".equals(table.get(3)),
				"  ... and the Map itself changed: an integer key found the Integer, a new value is a Long");
		});

		check("perl", () -> {
			Foreign join = (Foreign)Ugly.eval("perl5", "sub { join '-', @_ }");
			ok("a-b-c".equals(join.call("a", "b", "c")), "a Perl sub called from Java");
			Foreign want = (Foreign)Ugly.eval("perl5", "sub { wantarray ? 'list' : 'scalar' }");
			ok("scalar".equals(want.call(Ugly.opts().context("scalar"))), "Ugly.opts().context(\"scalar\") last: Perl's scalar context");
		});

		check("threads", () -> {
			Object[] got = new Object[3];
			Thread t = new Thread(() -> {
				try { got[0] = ((Foreign)Ugly.module("python", "math")).invoke("sqrt", 9.0); }
				catch (Throwable e){ got[0] = e; }
				try { got[1] = ((Foreign)Ugly.module("lua", "string")).invoke("upper", "abc"); }
				catch (Throwable e){ got[1] = e; }
				try { got[2] = lua.invoke("echo", 1); }
				catch (Throwable e){ got[2] = e; }
			});
			t.start();
			t.join();
			ok(Double.valueOf(3.0).equals(got[0]), "another Java thread gets its own ctx, and shares Python (UGLY_CAP_ANY_THREAD): " + got[0]);
			ok("ABC".equals(got[1]), "  ... and gets its own Lua: " + got[1]);
			ok(got[2] instanceof RuntimeException && String.valueOf(((Throwable)got[2]).getMessage()).contains("another thread"),
				"  ... but the main thread's Lua values stay the main thread's: " + got[2]);
		});

		check("narrowing", () -> {
			// A value that doesn't fit a narrow field or element is refused, not truncated.
			Narrow n = new Narrow();
			Foreign store = (Foreign)Ugly.eval("python", "lambda o, name, v: setattr(o, name, v)");
			Foreign put = (Foreign)Ugly.eval("python", "lambda a, v: a.__setitem__(0, v)");
			store.call(n, "i", 7);
			put.call(n.a, 8);
			int refused = 0;
			Object[][] bad = { { "i", (1L << 40) + 7 }, { "s", 70000 }, { "b", 300 }, { "c", "xyz" } };
			for (Object[] b : bad){
				try { store.call(n, b[0], b[1]); }
				catch (ForeignException e){ refused++; }
			}
			try { put.call(n.a, (1L << 33) + 5); }
			catch (ForeignException e){ refused++; }
			ok(refused == 5 && n.i == 7 && n.s == 0 && n.b == 0 && n.c == 'c' && n.a[0] == 8,
				"Java fields and elements refuse values that don't fit: " + refused + " of 5 refused");
			store.call(n, "s", 70);
			store.call(n, "c", "x");
			ok(n.s == 70 && n.c == 'x', "  ... and take those that do");
		});

		check("hints", () -> {
			// A hint for a callable that isn't overloaded is refused, and never reaches the next resolution.
			Foreign which = (Foreign)Ugly.eval("python",
				"lambda x: __import__('ugly').module('java', 'test_binding').over(x)");
			Function<Object, Object> through = f -> ((Foreign)f).call(5L);
			Foreign plain = (Foreign)Ugly.eval("python", "lambda f, g: f(g)");
			Foreign hinted = (Foreign)Ugly.eval("python", "lambda f, g, h: f(g, __import__('ugly').opts(hint=h))");
			ok("long".equals(plain.call(through, which)), "a Java lambda calling back, and Python calling an overload: over(long)");
			String got;
			try { got = String.valueOf(hinted.call(through, which, "int")); }
			catch (ForeignException e){ got = "refused: " + e.getMessage(); }
			ok(got.startsWith("refused") && got.contains("no overload"), "a hint a Java lambda doesn't have is refused: " + got);
			ok("long".equals(hinted.call(through, which, "java.lang.Object")),
				"  ... and the one it has is taken, without reaching the overload called inside");
		});

		check("numbers", () -> {
			// An integer for a method that takes float or double: the double one, not a tie.
			Foreign signum = (Foreign)Ugly.eval("python", "lambda: __import__('ugly').module('java', 'java.lang.Math').signum(-2)");
			ok(Double.valueOf(-1.0).equals(signum.call()), "Math.signum(-2) from Python is signum(double): " + signum.call());
		});

		check("leaks", () -> {
			// A program that only calls out: what it passed is released at its next use of UGLY.
			java.lang.ref.WeakReference<Object> w = passOne(lua);
			for (int i = 0 ; (i < 100)&&(w.get() != null) ; i++){
				Ugly.eval("lua", "collectgarbage() collectgarbage()");     // Lua drops its proxy of it
				lua.invoke("echo", 1);
				System.gc();
				Thread.sleep(10);
			}
			ok(w.get() == null, "a Java object passed to Lua is collectable after the next use of UGLY");

			// A collected Foreign leaves the cache.
			for (int i = 0 ; i < 2000 ; i++){
				Ugly.eval("lua", "return {}");
			}
			for (int i = 0 ; (i < 100)&&(cached() > 500) ; i++){
				System.gc();
				Thread.sleep(10);
			}
			ok(cached() <= 500, "collected Foreigns leave the cache: " + cached() + " entries after 2000 values");
		});

		check("teardown", () -> {
			Ugly.eval("lua", "_G.at_exit = setmetatable({}, { __gc = function() "
				+ "io.write('ok " + PLAN + " - UGLY tears down at JVM exit (a Lua finalizer ran)\\n') io.stdout:flush() end })");
			ok(count == PLAN - 2, "every test before teardown ran");
		});
		System.out.flush();
	}
}
