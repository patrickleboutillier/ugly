package ugly;

import java.lang.ref.Cleaner;
import java.lang.ref.WeakReference;
import java.util.AbstractMap;
import java.util.AbstractSet;
import java.util.HashMap;
import java.util.Iterator;
import java.util.Map;
import java.util.NoSuchElementException;
import java.util.Set;

/**
 * A value from another language: one owned UGLY handle, released when this
 * object is collected. There is one Foreign per foreign value (== holds).
 * Its methods go through the core with that language's own rules.
 */
public final class Foreign implements Iterable<Object> {
	private static final Cleaner cleaner = Cleaner.create();
	private static final Map<Long, WeakReference<Foreign>> cache = new HashMap<>();

	/*
	 * Under a plain java program (the binding), our natives come from the
	 * library libugly_jni.so, whose JNI_OnLoad attaches UGLY to this JVM, on
	 * this thread: -Dugly.library=<path>, else the one beside ugly.jar (where
	 * it's installed), else java.library.path. When UGLY started the JVM
	 * (the plugin), it registered them already and said so.
	 */
	static {
		if (! Boolean.getBoolean("ugly.embedded")){
			String lib = System.getProperty("ugly.library");
			if (lib == null) lib = besideJar();
			if (lib != null) System.load(lib);
			else System.loadLibrary("ugly_jni");
		}
	}

	private static String besideJar(){
		try {
			java.security.CodeSource src = Foreign.class.getProtectionDomain().getCodeSource();
			if (src == null) return null;
			java.nio.file.Path jar = java.nio.file.Path.of(src.getLocation().toURI());
			java.nio.file.Path lib = jar.resolveSibling("libugly_jni.so");
			return (java.nio.file.Files.isRegularFile(jar) && java.nio.file.Files.exists(lib)) ? lib.toString() : null;
		}
		catch (Exception e){
			return null;
		}
	}

	final long handle;
	private int traits = -1;     // the value's traits, once call() asked: they don't change
	private static final int CALLABLE = 4, INSTANTIABLE = 8;     // UGLY_TRAIT_*

	private Foreign(long handle){
		this.handle = handle;
		cleaner.register(this, () -> { release(handle); forget(handle); });
	}

	/** Drops a collected Foreign's cache entry, unless a new Foreign took the handle's place meanwhile. */
	private static synchronized void forget(long handle){
		WeakReference<Foreign> ref = cache.get(handle);
		if ((ref != null)&&(ref.get() == null)) cache.remove(handle);
	}

	/** Live cache entries, for the tests. */
	static synchronized int cached(){
		return cache.size();
	}

	/** The Foreign for an owned handle: the cached one (releasing the extra reference), or a new one. */
	static synchronized Foreign of(long handle){
		WeakReference<Foreign> ref = cache.get(handle);
		Foreign f = (ref != null ? ref.get() : null);
		if (f != null){
			release(handle);
			return f;
		}
		f = new Foreign(handle);
		cache.put(handle, new WeakReference<>(f));
		return f;
	}

	/**
	 * Calls it; an {@link Ugly#kw} last gives keyword arguments. A class that
	 * can only be instantiated (a .NET type, a JS class) is constructed, as
	 * {@link #newInstance} does.
	 */
	public Object call(Object... args){
		if (traits < 0) traits = traits(handle);     // -1 again if it couldn't be asked: asked again next time
		if ((traits & (CALLABLE | INSTANTIABLE)) == INSTANTIABLE) return newInstance(args);
		Kw.Split s = new Kw.Split(args);
		return s.plain() ? Bridge.out(Bridge.OP_CALL, handle, null, args) : callOpts(handle, s.args, s.names(), s.values(), s.hint(), s.context());
	}

	/** Constructs an instance of a class (ugly_new); an {@link Ugly#kw} last gives keyword arguments. */
	public Object newInstance(Object... args){
		Kw.Split s = new Kw.Split(args);
		return newOpts(handle, s.args == null ? new Object[0] : s.args, s.names(), s.values(), s.hint(), s.context());
	}

	/** Invokes a method, with the foreign language's receiver rules; an {@link Ugly#kw} last gives keyword arguments. */
	public Object invoke(String method, Object... args){
		Kw.Split s = new Kw.Split(args);
		return s.plain() ? Bridge.out(Bridge.OP_INVOKE, handle, method, args)
			: invokeOpts(handle, method, s.args, s.names(), s.values(), s.hint(), s.context());
	}
	public Object get(String member){ return get(handle, member); }
	public void set(String member, Object value){ set(handle, member, value); }
	public Object get(int index){ return getIndex(handle, index); }
	public void set(int index, Object value){ setIndex(handle, index, value); }
	public int length(){ return length(handle); }
	public String[] names(){ return names(handle); }
	public int traits(){ return Math.max(0, traits(handle)); }
	/** The language it lives in ("python", "lua"...). */
	public String language(){ return language(handle); }
	/** What it supports, by name ("elements", "entries"...), in the core's order. */
	public Set<String> traitNames(){
		return java.util.Collections.unmodifiableSet(new java.util.LinkedHashSet<>(java.util.Arrays.asList(traitNames(handle))));
	}

	@Override
	public boolean equals(Object o){
		return (o instanceof Foreign) && same(handle, ((Foreign)o).handle);
	}

	@Override
	public int hashCode(){
		return Long.hashCode(handle);
	}

	/** Its own language's string for it (Python's str(), Lua's tostring); ugly.Foreign(n) for a value it has none for. */
	@Override
	public String toString(){
		String s = toStr(handle);
		return (s != null ? s : "ugly.Foreign(" + handle + ")");
	}

	/**
	 * for-each, and anything taking an Iterable: the value's own iteration
	 * (contract §2), one value per step, so a Python generator runs only as
	 * far as the loop goes. A value its language doesn't iterate but that
	 * has elements (a Lua table) is walked by index.
	 */
	@Override
	@SuppressWarnings("unchecked")
	public Iterator<Object> iterator(){
		Object it = iter(handle);
		if (it == null){
			if ((traits() & Bridge.ELEMENTS) == 0) throw new UnsupportedOperationException("ugly: the foreign value is not iterable");
			return new Iterator<Object>(){
				int i = 0;
				final int n = length();
				@Override public boolean hasNext(){ return i < n; }
				@Override public Object next(){
					if (i >= n) throw new NoSuchElementException();
					return get(i++);
				}
			};
		}
		return stepper(it);
	}

	/** A foreign iterator as a Java one, a value per step; a Java Iterator come home is itself. */
	@SuppressWarnings("unchecked")
	private static Iterator<Object> stepper(Object it){
		if (it instanceof Iterator) return (Iterator<Object>)it;
		final Foreign f = (Foreign)it;
		return new Iterator<Object>(){
			final Object[] slot = new Object[1];
			int state = 0;     // 0: not asked yet, 1: a value in slot, 2: the end
			@Override public boolean hasNext(){
				if (state == 0) state = (Foreign.next(f.handle, slot) ? 1 : 2);
				return state == 1;
			}
			@Override public Object next(){
				if (! hasNext()) throw new NoSuchElementException();
				Object v = slot[0];
				slot[0] = null;
				state = 0;
				return v;
			}
		};
	}

	/*
	 * Entries (contract §2): a keyed collection's (a Python dict, a Lua
	 * table, a Perl hash, a JS Map), by any key, apart from its members.
	 */
	private static final Object MISSING = new Object();

	/** Whether it is a keyed collection. */
	public boolean hasEntries(){ return (traits() & Bridge.ENTRIES) != 0; }
	/** The entry under key, or null if it isn't there (as Map.get has it: hasEntry tells a null entry from none). */
	public Object getEntry(Object key){
		Object v = getEntry(handle, key, MISSING);
		return (v == MISSING ? null : v);
	}
	public boolean hasEntry(Object key){ return getEntry(handle, key, MISSING) != MISSING; }
	public void setEntry(Object key, Object value){ setEntry(handle, key, value); }
	/** Removes the entry under key; one that isn't there is not an error. */
	public void deleteEntry(Object key){ deleteEntry(handle, key); }
	public int entryCount(){ return entryCount(handle); }
	/** Its keys, in its own order, one per step. */
	public Iterator<Object> entryKeys(){ return stepper(entryKeys(handle)); }

	/**
	 * The collection as a java.util.Map: a live view, not a copy. Every
	 * operation goes to the foreign collection, with its language's rules
	 * for comparing keys.
	 */
	public Map<Object, Object> asMap(){
		if (! hasEntries()) throw new UnsupportedOperationException("ugly: the foreign value is not a keyed collection");
		return new AbstractMap<Object, Object>(){
			@Override public int size(){ return entryCount(); }
			@Override public boolean containsKey(Object key){ return hasEntry(key); }
			@Override public Object get(Object key){ return getEntry(key); }
			@Override public Object put(Object key, Object value){
				Object old = getEntry(key);
				setEntry(key, value);
				return old;
			}
			@Override public Object remove(Object key){
				Object old = getEntry(key);
				deleteEntry(key);
				return old;
			}
			@Override public Set<Map.Entry<Object, Object>> entrySet(){
				return new AbstractSet<Map.Entry<Object, Object>>(){
					@Override public int size(){ return entryCount(); }
					@Override public Iterator<Map.Entry<Object, Object>> iterator(){
						final Iterator<Object> keys = entryKeys();
						return new Iterator<Map.Entry<Object, Object>>(){
							@Override public boolean hasNext(){ return keys.hasNext(); }
							@Override public Map.Entry<Object, Object> next(){
								final Object k = keys.next();
								return new AbstractMap.SimpleEntry<Object, Object>(k, getEntry(k)){
									private static final long serialVersionUID = 1L;
									@Override public Object setValue(Object value){
										setEntry(k, value);
										return super.setValue(value);
									}
								};
							}
						};
					}
				};
			}
		};
	}

	/* Natives, registered by the plugin (RegisterNatives). */
	static native Object fast(int op, long h, String method, Object[] objs);     // Bridge.out
	static native Object call(long h, Object[] args);
	static native Object invoke(long h, String method, Object[] args);
	static native Object newOpts(long h, Object[] args, String[] names, Object[] values, String hint, String context);
	static native Object callOpts(long h, Object[] args, String[] names, Object[] values, String hint, String context);
	static native Object invokeOpts(long h, String method, Object[] args, String[] names, Object[] values,
		String hint, String context);
	static native Object get(long h, String member);
	static native void set(long h, String member, Object value);
	static native Object getIndex(long h, int index);
	static native void setIndex(long h, int index, Object value);
	static native int length(long h);
	static native String[] names(long h);
	static native int traits(long h);
	static native String language(long h);
	static native String[] traitNames(long h);
	static native boolean same(long a, long b);
	static native void release(long h);
	static native void freeError(long err);
	static native Object module(String lang, String name);
	static native Object globals(String lang);
	static native Object eval(String lang, String code);
	static native void configure(String lang, String key, String value);
	static native Object iter(long h);
	static native boolean next(long h, Object[] slot);
	static native String toStr(long h);
	static native Object getEntry(long h, Object key, Object missing);
	static native void setEntry(long h, Object key, Object value);
	static native void deleteEntry(long h, Object key);
	static native int entryCount(long h);
	static native Object entryKeys(long h);
}
