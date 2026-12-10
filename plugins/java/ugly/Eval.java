package ugly;

import java.io.InputStream;
import java.io.OutputStream;
import java.io.PrintStream;
import java.lang.reflect.InvocationTargetException;
import java.lang.reflect.Method;
import java.util.List;
import java.util.Map;
import java.util.concurrent.locks.ReentrantLock;
import java.util.stream.Collectors;

import jdk.jshell.ExpressionSnippet;
import jdk.jshell.JShell;
import jdk.jshell.Snippet;
import jdk.jshell.SnippetEvent;
import jdk.jshell.SourceCodeAnalysis;
import jdk.jshell.VarSnippet;
import jdk.jshell.execution.DirectExecutionControl;
import jdk.jshell.spi.ExecutionControl;
import jdk.jshell.spi.ExecutionControlProvider;
import jdk.jshell.spi.ExecutionEnv;

/**
 * eval for Java, through JShell (jdk.jshell, in the JDK): its snippets run
 * in this JVM, on the calling thread, in a class loader below the system
 * one, so they see the class path's classes (ugly.Ugly among them) as they
 * are. JShell gives values as strings; the execution engine here keeps the
 * value itself, and the exception itself. One JShell, made on first use,
 * keeps its declarations from one eval to the next.
 */
public final class Eval {
	private Eval(){ }

	/** Code that doesn't compile: JShell's diagnostics. */
	public static final class CompileError extends RuntimeException {
		private static final long serialVersionUID = 1L;
		CompileError(String what){ super(what); }
	}

	/** Runs each snippet's code on the calling thread, and keeps what it returned or threw. */
	static final class Exec extends DirectExecutionControl {
		Object value;
		Throwable thrown;

		@Override
		protected String invoke(Method doit) throws Exception {
			try {
				value = doit.invoke(null);
			}
			catch (InvocationTargetException e){
				thrown = e.getCause();
				throw e;
			}
			return valueString(value);
		}
	}

	private static final ReentrantLock lock = new ReentrantLock();
	private static final ThreadLocal<String> lastType = new ThreadLocal<>();

	/**
	 * The static type JShell gave this thread's last eval's value
	 * (ArrayList<String>, int), or null if it had none: a REPL declares
	 * its last result with it, generics and all.
	 */
	public static String lastType(){
		return lastType.get();
	}
	private static final Exec exec = new Exec();
	private static JShell shell;

	private static JShell shell(){
		if (shell == null){
			PrintStream quiet = new PrintStream(OutputStream.nullOutputStream());
			shell = JShell.builder()
				.executionEngine(new ExecutionControlProvider(){
					@Override public String name(){ return "ugly"; }
					@Override public ExecutionControl generate(ExecutionEnv env, Map<String, String> params){ return exec; }
				}, Map.of())
				.in(InputStream.nullInputStream()).out(quiet).err(quiet)
				.build();
			String cp = System.getProperty("java.class.path", "");
			if (! cp.isEmpty()) shell.addToClasspath(cp);     // for the compiler; classes still load from the system loader first
		}
		return shell;
	}

	/**
	 * Runs code, snippet by snippet, and gives the last one's value if it's
	 * an expression, else null. A snippet that doesn't compile is a
	 * CompileError; one that throws throws the same exception here.
	 * Not nested: a snippet calling eval again (through another language)
	 * is refused, as JShell is in the middle of its own.
	 */
	static Object eval(String code) throws Throwable {
		if (lock.isHeldByCurrentThread()) throw new Bridge.NotCapable("Java's eval can't be nested");
		lock.lock();
		try {
			lastType.remove();
			JShell js = shell();
			SourceCodeAnalysis sca = js.sourceCodeAnalysis();
			Object result = null;
			String rest = code;
			while (! rest.isBlank()){
				SourceCodeAnalysis.CompletionInfo ci = sca.analyzeCompletion(rest);
				String src;
				switch (ci.completeness()){
					case COMPLETE:
					case COMPLETE_WITH_SEMI:
						src = ci.source();
						rest = ci.remaining();
						break;
					case EMPTY:
						return result;
					default:                     // incomplete: JShell says why
						src = rest;
						rest = "";
				}
				result = run(js, src);
			}
			return result;
		}
		finally {
			exec.value = null;
			exec.thrown = null;
			lock.unlock();
		}
	}

	private static Object run(JShell js, String src) throws Throwable {
		lastType.remove();
		exec.value = null;
		exec.thrown = null;
		List<SnippetEvent> events = js.eval(src);
		Object result = null;
		for (SnippetEvent e : events){
			if (e.causeSnippet() != null) continue;     // another snippet, updated by this one
			Snippet s = e.snippet();
			if (e.status() == Snippet.Status.REJECTED){
				String why = js.diagnostics(s).filter(d -> d.isError()).map(d -> d.getMessage(null))
					.collect(Collectors.joining("; "));
				throw new CompileError(why.isEmpty() ? "can't compile: " + src.strip() : why);
			}
			if (e.exception() != null) throw (exec.thrown != null ? exec.thrown : e.exception());
			if ((s.kind() == Snippet.Kind.EXPRESSION)
				||(s.subKind() == Snippet.SubKind.TEMP_VAR_EXPRESSION_SUBKIND)){
				result = exec.value;
				lastType.set(s instanceof VarSnippet v ? v.typeName() : ((ExpressionSnippet)s).typeName());
			}
		}
		return result;
	}
}
