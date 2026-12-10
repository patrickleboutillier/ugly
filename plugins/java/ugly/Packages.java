package ugly;

import java.io.File;
import java.io.IOException;
import java.io.UncheckedIOException;
import java.lang.module.ModuleDescriptor;
import java.lang.module.ModuleReader;
import java.lang.module.ResolvedModule;
import java.lang.reflect.Modifier;
import java.nio.file.Files;
import java.nio.file.Path;
import java.util.HashMap;
import java.util.HashSet;
import java.util.Map;
import java.util.Set;
import java.util.TreeSet;
import java.util.concurrent.ConcurrentHashMap;
import java.util.jar.JarFile;
import java.util.stream.Stream;

/**
 * Packages as modules. The JVM can't list a package's classes, so the
 * packages are those it can name: what the boot layer's modules export to
 * everyone (the JDK's), what is on the class path (its directories and
 * jars, read once, when a package is first asked for), and what the
 * system class loader has defined since. A package's member is found by
 * loading {@code <package>.<name>}, so a class the index missed is still
 * found; what a package lists is the public classes and the packages
 * below it that the index has.
 */
final class Packages {
	private Packages(){ }

	private static Map<String, String> exported;               // a JDK package -> its module
	private static Map<String, Set<String>> classes;           // a package -> its top-level classes' simple names
	private static Set<String> listed;                          // the modules whose classes are in classes
	private static Set<String> prefixes;                        // every package in the index, and each one's prefixes
	private static final ConcurrentHashMap<String, Bridge.PackageRef> refs = new ConcurrentHashMap<>();

	private static ClassLoader loader(){ return ClassLoader.getSystemClassLoader(); }

	/** The package {@code name}, one value per name, or null if the JVM doesn't know it. */
	static Bridge.PackageRef ref(String name){
		if (! known(name)) return null;
		return refs.computeIfAbsent(name, Bridge.PackageRef::new);
	}

	static boolean known(String name){
		index();
		return prefixes.contains(name)||(loader().getDefinedPackage(name) != null);
	}

	/** A class in the package, else a package below it. */
	static Object member(Bridge.PackageRef p, String name) throws Throwable {
		if (name.isEmpty()||(name.indexOf('.') >= 0)) throw new Bridge.NotFound(name);
		String full = p.name + "." + name;
		try {
			return Class.forName(full, true, loader());
		}
		catch (ClassNotFoundException e){
			Bridge.PackageRef sub = ref(full);
			if (sub == null) throw new Bridge.NotFound(name);
			return sub;
		}
	}

	/** Its public classes, then the packages below it. */
	static String[] names(Bridge.PackageRef p){
		Set<String> out = new TreeSet<>();
		String module = exported().get(p.name);
		if (module != null) list(module);
		Set<String> cs;
		synchronized (Packages.class){ cs = new HashSet<>(classes.getOrDefault(p.name, Set.of())); }
		for (String c : cs){
			try {
				if (Modifier.isPublic(Class.forName(p.name + "." + c, false, loader()).getModifiers())) out.add(c);
			}
			catch (ClassNotFoundException|LinkageError e){ }      // listed but not loadable: not a member
		}
		Set<String> subs = new TreeSet<>();
		String below = p.name + ".";
		for (String q : prefixes){
			if (q.startsWith(below)){
				String rest = q.substring(below.length());
				int dot = rest.indexOf('.');
				subs.add(dot < 0 ? rest : rest.substring(0, dot));
			}
		}
		subs.removeAll(out);
		out.addAll(subs);
		return out.toArray(new String[0]);
	}

	private static synchronized Map<String, String> exported(){
		index();
		return exported;
	}

	private static synchronized void index(){
		if (prefixes != null) return;
		exported = new HashMap<>();
		for (Module m : ModuleLayer.boot().modules()){
			for (ModuleDescriptor.Exports e : m.getDescriptor().exports()){
				if (! e.isQualified()) exported.put(e.source(), m.getName());
			}
		}
		classes = new HashMap<>();
		listed = new HashSet<>();
		for (String entry : System.getProperty("java.class.path", "").split(File.pathSeparator)){
			if (entry.isEmpty()) continue;
			File f = new File(entry);
			try {
				if (f.isDirectory()){
					Path root = f.toPath();
					try (Stream<Path> s = Files.walk(root)){
						s.forEach(q -> add(root.relativize(q).toString().replace(File.separatorChar, '/')));
					}
				}
				else if (f.isFile()){
					try (JarFile j = new JarFile(f)){
						j.stream().forEach(e -> add(e.getName()));
					}
				}
			}
			catch (IOException|UncheckedIOException|SecurityException e){ }     // an entry that can't be read adds nothing
		}
		Set<String> ps = new HashSet<>();
		for (String q : exported.keySet()) addPrefixes(ps, q);
		for (String q : classes.keySet()) addPrefixes(ps, q);
		prefixes = ps;
	}

	private static void addPrefixes(Set<String> ps, String q){
		for (int dot = q.length() ; dot > 0 ; dot = q.lastIndexOf('.', dot - 1)) ps.add(q.substring(0, dot));
	}

	/** A class file's path in a jar, a directory or a module: its package, and its name if it's a top-level class. */
	private static void add(String path){
		if ((! path.endsWith(".class"))||path.startsWith("META-INF/")) return;
		int slash = path.lastIndexOf('/');
		if (slash < 0) return;                                 // the unnamed package
		String pkg = path.substring(0, slash).replace('/', '.');
		String name = path.substring(slash + 1, path.length() - ".class".length());
		Set<String> cs = classes.computeIfAbsent(pkg, k -> new HashSet<>());
		if ((name.indexOf('$') < 0)&&(! name.equals("package-info"))&&(! name.equals("module-info"))) cs.add(name);
	}

	/** A JDK module's classes, read once, when one of its packages is first listed. */
	private static synchronized void list(String module){
		if (! listed.add(module)) return;
		ResolvedModule m = ModuleLayer.boot().configuration().findModule(module).orElse(null);
		if (m == null) return;
		try (ModuleReader r = m.reference().open(); Stream<String> s = r.list()){
			s.forEach(path -> {
				int slash = path.lastIndexOf('/');
				if ((slash > 0)&&exported.containsKey(path.substring(0, slash).replace('/', '.'))) add(path);
			});
		}
		catch (IOException|UncheckedIOException e){ }
	}
}
