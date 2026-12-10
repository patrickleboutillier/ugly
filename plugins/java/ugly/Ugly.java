package ugly;

/**
 * Other languages from Java: from code UGLY runs in its JVM, or from a plain
 * java program (ugly.jar on the class path, libugly_jni.so on
 * java.library.path or named by -Dugly.library). In a plain program, the
 * thread that first uses UGLY owns it; other threads get
 * IllegalStateException.
 *
 *   Foreign math = (Foreign)Ugly.module("python", "math");
 *   Object r = math.invoke("sqrt", 16.0);     // 4.0
 *   Object n = Ugly.eval("lua", "return 6 * 7");
 *
 * Values from other languages are Foreign objects; when a method parameter
 * is an interface (Function, Runnable...), a foreign value passed to it is
 * wrapped to implement that interface. Errors from other languages are
 * ForeignException.
 */
public final class Ugly {
	private Ugly(){ }

	/** A module of another language. */
	public static Object module(String lang, String name){
		return Foreign.module(lang, name);
	}

	/** Another language's global namespace (Lua's _G, Python's __main__, JS's globalThis, Perl's main::): its variables are members. */
	public static Object globals(String lang){
		return Foreign.globals(lang);
	}

	/**
	 * The value of code in another language, or in Java itself through
	 * JShell: Ugly.eval("java", "6 * 7"). A Java snippet's exception is
	 * thrown as itself, and its compile errors as Eval.CompileError.
	 */
	public static Object eval(String lang, String code){
		if ("java".equals(lang)) return Bridge.evalHere(code);
		return Foreign.eval(lang, code);
	}

	/**
	 * Options for a language that hasn't started yet: Ugly.configure("python",
	 * "path", "lib/py") or Ugly.configure("lua", "path", "lua/?.lua"). Each
	 * value is appended; see ugly_configure in ugly.h for the options.
	 */
	public static void configure(String lang, String key, String... values){
		for (String v : values) Foreign.configure(lang, key, v);
	}

	/**
	 * Keyword arguments, for the last argument of a foreign call:
	 * {@code json.invoke("dumps", data, Ugly.kw("indent", 2, "sort_keys", true))}.
	 */
	public static Kw kw(Object... pairs){
		return Kw.of(pairs);
	}

	/**
	 * Call options, for the last argument of a foreign call:
	 * {@code Ugly.opts().hint("int")}, {@code Ugly.opts().context("scalar")}.
	 */
	public static Opts opts(){
		return new Opts();
	}

	/** Keyword arguments from a map, in its order. */
	public static Kw kw(java.util.Map<String, ?> map){
		return Kw.of(map);
	}

	/** Whether x is a value from another language (or a Java interface wrapping one). */
	public static boolean isForeign(Object x){
		return (x instanceof Foreign)||(Bridge.foreignOf(x) != null);
	}

	/** The language a foreign value lives in ("python", "lua"...). */
	public static String language(Object x){
		return foreign(x, "language").language();
	}

	/** What a foreign value supports, by name ("elements", "entries", "callable"...). */
	public static java.util.Set<String> traits(Object x){
		return foreign(x, "traits").traitNames();
	}

	private static Foreign foreign(Object x, String what){
		Foreign f = (x instanceof Foreign ? (Foreign)x : Bridge.foreignOf(x));
		if (f == null) throw new IllegalArgumentException("Ugly." + what + ": not a foreign value");
		return f;
	}
}
