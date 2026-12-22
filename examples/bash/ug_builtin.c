/*
 * ug: a bash loadable builtin that calls into any UGLY language.
 *
 *     enable -f ./ug.so ug
 *     ug [-v VAR | -a ARRAY | -A ASSOC] [-m MODULE] [-lnL] LANG CODE [ARG...]
 *
 * CODE is evaluated in LANG (py, lua, js, pl, java, cs; or a plugin's own
 * name). With ARGs, or with -l (stdin's lines, after the ARGs), its value is
 * called with them, as strings; the value of an expression (a lambda) is
 * then kept, so a loop compiles it once, while a name (f, obj.method) is
 * looked up at each call, as it may be defined again. With -m, CODE is
 * instead a member of MODULE. With -n,
 * an argument that reads as a number crosses as one (INT, else DOUBLE; an
 * integer past 64 bits stays a string); with -L, the arguments cross as one
 * list, the language's own (own_list).
 *
 * The result is printed, or stored in VAR (as printf -v), in ARRAY (from a
 * sequence or an iterable) or in ASSOC (from a keyed collection). Without
 * -v/-a/-A, a boolean result is the exit status instead (0 for true), and
 * nothing is printed. A language's error is printed as
 * "[python] ValueError: ..." and the status is 2.
 *
 * Each language starts on its first use and lives as long as the shell.
 * A subshell ($(...), a pipeline's stage) is a fork: Python, Lua, JS and
 * Perl carry on in it, but a JVM, a CLR or GHC's RTS the shell started
 * before the fork has lost its threads, so it is refused there (one the
 * subshell starts itself is its own). Hence -v rather than $(...).
 *
 * The shell is a language too (bash_plugin.c): each language has `bash`,
 * the shell's globals, whose functions it calls and whose variables it reads
 * and sets, in this shell. Python's and Perl's output is unbuffered, as a
 * command's would be, so it comes in order with the shell's.
 *
 * Ctrl-C interrupts Python's and Perl's code (KeyboardInterrupt, a die),
 * then reaches the shell as it would have: each language's own SIGINT
 * handler is in place while the builtin is in its code, and the shell's the
 * rest of the time. A language with no handler of its own that can be
 * interrupted (UGLY_CAP_INTERRUPT: Lua, JS, Haskell) is told through
 * ugly_interrupt, which stops a loop but not a wait. For the others the
 * shell gets the signal as before, and acts on it once the call returns.
 *
 * Built when bash's headers for loadable builtins are installed
 * (bash-builtins), installed as <libdir>/bash/ug.so, and tested by test.sh;
 * doc/bash.md is its guide, and what is open is in TODO.md ("The bash
 * builtin"). Calling it in a loop costs microseconds, where
 * `python3 -c` costs milliseconds.
 */
#include <dirent.h>
#include <errno.h>
#include <stdarg.h>
#include <float.h>
#include <signal.h>
#include <math.h>
#include <pthread.h>
#include <semaphore.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <sys/syscall.h>
#include <time.h>
#include <ucontext.h>
#include <unistd.h>

#include "loadables.h"
#include "arrayfunc.h"

#include "ugly.h"
#include "bash_plugin.h"

extern int executing_line_number(void) ;    /* not in the headers bash-builtins installs */


static ugly_ctx *ctx ;
static ugly_rt *shell ;               /* this shell, attached (bash_plugin.c) */
static ugly_handle shell_globals ;    /* what each language calls `bash` */
static char **defined ;               /* the languages that have it */
static size_t ndefined ;
/* The VMs whose threads a fork loses, and the process each was started in (0: not started). */
static const char *const unforkables[] = { "java", "dotnet", "haskell", NULL } ;
static pid_t started_in[3] ;

/*
 * What CODE evaluated to, by language, module and code: what loops call.
 * The most recently used first, and no more than CACHE_MAX: a loop that
 * writes a shell variable into CODE makes a new one at each turn.
 */
#define CACHE_MAX 64
struct cached {
	char *key ;
	ugly_handle fn ;
	struct cached *next ;
} ;
static struct cached *cache ;

/*
 * SIGINT while in a language's code. A language whose handler interrupts
 * its code (Python's, Perl's) has it captured at its first use (sigint_of)
 * and put back for the shell's; around each use of the language, this
 * handler goes in, which notes the signal and passes it to the language's.
 * The shell's goes back in after, and gets the signal then (raise). Code
 * the language calls in the shell runs with the shell's (bash_sigint).
 *
 * The languages' own handlers stay, though ugly_interrupt would stop
 * Python's and Perl's loops too: a signal handler of Python's ends a
 * time.sleep, which an interrupt from outside doesn't. So ugly_interrupt
 * is for the languages that have no handler: the_core stands for them.
 */
static const struct sigaction the_core ;                 /* lang_sigint for those: on_sigint calls ugly_interrupt */
static struct { const char *lang ; const char *code ; int have ; struct sigaction act ; } interruptible[] = {
	{ .lang = "python", .code = "__import__('signal').signal(2, __import__('signal').default_int_handler) and None" },
	{ .lang = "perl5", .code = "$SIG{INT} = sub { die \"Interrupted\\n\" }; undef" },
	{ .lang = NULL }
} ;
static const struct sigaction *volatile lang_sigint ;    /* the language's whose code runs */
static volatile sig_atomic_t interrupted ;

/* One call of the builtin: what it changed, to put back. */
struct frame {
	int swapped ;
	struct sigaction shell_act ;
	const struct sigaction *outer_lang, *outer_shell ;
} ;


static const char *lang_name(const char *s){
	static const char *const aliases[][2] = {
		{ "py", "python" }, { "python3", "python" }, { "pl", "perl5" }, { "perl", "perl5" },
		{ "cs", "dotnet" }, { "csharp", "dotnet" }, { "hs", "haskell" }, { "javascript", "js" },
		{ NULL, NULL }
	} ;
	for (int i = 0 ; aliases[i][0] != NULL ; i++){
		if (strcmp(s, aliases[i][0]) == 0){
			return aliases[i][1] ;
		}
	}
	return s ;
}


/* Its slot in started_in, or -1 for a language that survives a fork. */
static int unforkable(const char *lang){
	for (int i = 0 ; unforkables[i] != NULL ; i++){
		if (strcmp(lang, unforkables[i]) == 0){
			return i ;
		}
	}
	return -1 ;
}


/* Whether a VM started before this process was forked from its shell: it can't be used, or shut down. */
static int inherited_vm(void){
	for (int i = 0 ; unforkables[i] != NULL ; i++){
		if ((started_in[i] != 0)&&(started_in[i] != getpid())){
			return 1 ;
		}
	}
	return 0 ;
}


/*
 * The shell's signals are for its own thread: its handlers reap its children, and touch its
 * jobs and its traps. The kernel gives a process's signal to the main thread unless that
 * thread has blocked it, which bash does with SIGCHLD around each fork and wait: then the
 * signal goes to any thread that hasn't, a VM's among them, bash's handler reaps the child
 * there, and the shell's own wait finds no child and takes its status for 0. So no other
 * thread may have them unblocked:
 * - a runtime starts with them blocked, which the threads it makes then inherit;
 * - a thread made later, from the shell's thread while it is in a language's code (a Java
 *   thread, JShell's own), has that thread's mask, which can't have them blocked for the
 *   length of a call: a process the language starts would inherit that too (dash, so
 *   Python's shell=True, waits forever with SIGCHLD blocked). Before each fork, then, such
 *   threads are found (/proc/self/task/TID/status, SigBlk) and sent mask_sig, whose handler
 *   blocks the shell's signals in the mask its return restores.
 * (Wrapping bash's SIGCHLD handler to pass the signal on doesn't hold: bash puts its own
 * back after each fork.)
 */
static const int shell_sigs[] = { SIGCHLD, SIGINT, SIGTERM, SIGHUP, SIGQUIT, SIGALRM, SIGWINCH,
	SIGTSTP, SIGTTIN, SIGTTOU, SIGCONT, SIGUSR1 } ;
#define NSHELL_SIGS (sizeof(shell_sigs) / sizeof(shell_sigs[0]))
static int mask_sig ;       /* 0: not in place */
static sem_t masked ;       /* posted by each thread that has done it */


static void shell_signals(sigset_t *set){
	sigemptyset(set) ;
	for (size_t i = 0 ; i < NSHELL_SIGS ; i++){
		sigaddset(set, shell_sigs[i]) ;
	}
}


static void on_mask_sig(int sig, siginfo_t *info, void *ucv){
	ucontext_t *uc = ucv ;
	int e = errno ;
	(void)sig ;
	(void)info ;
	for (size_t i = 0 ; i < NSHELL_SIGS ; i++){
		sigaddset(&uc->uc_sigmask, shell_sigs[i]) ;
	}
	sem_post(&masked) ;
	errno = e ;
}


/* Whether thread TID is to be sent mask_sig: SIGCHLD isn't blocked there, and mask_sig isn't either. */
static int unmasked(pid_t tid){
	char path[64], text[256] ;
	unsigned long long blocked = ~0ULL ;
	snprintf(path, sizeof(path), "/proc/self/task/%d/status", (int)tid) ;
	FILE *f = fopen(path, "r") ;
	if (f == NULL){
		return 0 ;     /* gone since it was listed */
	}
	while (fgets(text, sizeof(text), f) != NULL){
		if (sscanf(text, "SigBlk: %llx", &blocked) == 1){
			break ;
		}
	}
	fclose(f) ;
	return (!(blocked & (1ULL << (SIGCHLD - 1))))&&(!(blocked & (1ULL << (mask_sig - 1)))) ;
}


/* Before a fork, the shell's or a language's (pthread_atfork): on the forking thread. */
static void mask_threads(void){
	pid_t shell_tid = getpid(), self = (pid_t)syscall(SYS_gettid) ;
	if ((mask_sig == 0)||(ctx == NULL)){
		return ;
	}
	DIR *d = opendir("/proc/self/task") ;
	if (d == NULL){
		return ;
	}
	while (sem_trywait(&masked) == 0){     /* one that answered after the last wait gave up */
	}
	int sent = 0 ;
	struct dirent *e ;
	while ((e = readdir(d)) != NULL){
		pid_t tid = (pid_t)atoi(e->d_name) ;
		if ((tid <= 0)||(tid == shell_tid)||(tid == self)){
			continue ;
		}
		if (unmasked(tid)&&(syscall(SYS_tgkill, shell_tid, tid, mask_sig) == 0)){
			sent++ ;
		}
	}
	closedir(d) ;
	/* Each one answers, unless it ended first: not for long, then. */
	struct timespec until ;
	clock_gettime(CLOCK_REALTIME, &until) ;
	until.tv_nsec += 200 * 1000 * 1000 ;
	if (until.tv_nsec >= 1000 * 1000 * 1000){
		until.tv_sec++ ;
		until.tv_nsec -= 1000 * 1000 * 1000 ;
	}
	while (sent > 0){
		if (sem_timedwait(&masked, &until) == 0){
			sent-- ;
		}
		else if (errno != EINTR){
			break ;
		}
	}
}


/* Once, at the builtin's first use. A real-time signal nobody has taken, or none: then only the start is covered. */
static void mask_setup(void){
	struct sigaction now, ours ;
	int sig = SIGRTMAX - 3 ;
	if ((sigaction(sig, NULL, &now) != 0)||(now.sa_flags & SA_SIGINFO)||(now.sa_handler != SIG_DFL)){
		return ;
	}
	sem_init(&masked, 0, 0) ;
	memset(&ours, 0, sizeof(ours)) ;
	ours.sa_sigaction = on_mask_sig ;
	ours.sa_flags = SA_SIGINFO | SA_RESTART ;
	sigfillset(&ours.sa_mask) ;
	if ((sigaction(sig, &ours, NULL) == 0)&&(pthread_atfork(mask_threads, NULL, NULL) == 0)){
		mask_sig = sig ;
	}
}


static void teardown(void){
	if (ctx == NULL){
		return ;
	}
	/* A subshell exiting: a VM that lost its threads can't be shut down. */
	if (inherited_vm()){
		return ;
	}
	while (cache != NULL){
		struct cached *c = cache ;
		cache = c->next ;
		ugly_release(ctx, c->fn) ;
		free(c->key) ;
		free(c) ;
	}
	ugly_release(ctx, shell_globals) ;
	for (size_t i = 0 ; i < ndefined ; i++){
		free(defined[i]) ;
	}
	free(defined) ;
	/* The shell first: what other languages keep of it is stale, and released as they go. */
	ugly_rt_delete(ctx, shell) ;
	ugly_ctx_delete(ctx) ;     /* deletes the runtimes ugly_rt_get made */
	ctx = NULL ;
}


static void on_sigint(int sig, siginfo_t *info, void *uc){
	const struct sigaction *a = lang_sigint ;
	interrupted = 1 ;
	if (a == NULL){
		return ;
	}
	if (a == &the_core){
		ugly_interrupt(ctx) ;     /* async-signal-safe; the innermost call fails with UGLY_ERR_INTERRUPTED */
		return ;
	}
	if (a->sa_flags & SA_SIGINFO){
		a->sa_sigaction(sig, info, uc) ;
	}
	else {
		a->sa_handler(sig) ;
	}
}


/* A language's first use: its handler, taken by running 'code' in it, and the shell's put back. */
static void sigint_of(const char *lang, ugly_rt *rt){
	for (int i = 0 ; interruptible[i].lang != NULL ; i++){
		if (strcmp(lang, interruptible[i].lang) != 0){
			continue ;
		}
		struct sigaction shell_act, theirs ;
		ugly_val v ;
		sigaction(SIGINT, NULL, &shell_act) ;
		if (ugly_rt_eval(ctx, rt, interruptible[i].code, strlen(interruptible[i].code), UGLY_ANY, &v) == UGLY_OK){
			ugly_val_release(ctx, &v) ;
			sigaction(SIGINT, NULL, &theirs) ;
			if ((theirs.sa_handler != SIG_DFL)&&(theirs.sa_handler != SIG_IGN)
					&&(theirs.sa_handler != shell_act.sa_handler)){
				interruptible[i].act = theirs ;
				interruptible[i].have = 1 ;
			}
		}
		sigaction(SIGINT, &shell_act, NULL) ;
	}
}


/*
 * Into lang's code (rt's): its SIGINT, or the core's interrupt for a
 * language that takes one, unless the shell ignores the signal or the
 * language has neither.
 */
static void enter_language(struct frame *f, const char *lang, ugly_rt *rt){
	const struct sigaction *theirs = NULL ;
	for (int i = 0 ; interruptible[i].lang != NULL ; i++){
		if ((strcmp(lang, interruptible[i].lang) == 0)&&interruptible[i].have){
			theirs = &interruptible[i].act ;
		}
	}
	if ((theirs == NULL)&&(ugly_lang_caps(ugly_rt_lang(rt)) & UGLY_CAP_INTERRUPT)){
		theirs = &the_core ;
	}
	if (theirs == NULL){
		return ;
	}
	sigaction(SIGINT, NULL, &f->shell_act) ;
	if (f->shell_act.sa_handler == SIG_IGN){
		return ;
	}
	struct sigaction ours ;
	memset(&ours, 0, sizeof(ours)) ;
	ours.sa_sigaction = on_sigint ;
	ours.sa_flags = SA_SIGINFO ;     /* no SA_RESTART: a sleep ends */
	sigemptyset(&ours.sa_mask) ;
	f->outer_lang = lang_sigint ;
	f->outer_shell = bash_sigint ;
	lang_sigint = theirs ;
	bash_sigint = &f->shell_act ;
	sigaction(SIGINT, &ours, NULL) ;
	f->swapped = 1 ;
}


/* Back in the shell: its SIGINT, and the signal that came meanwhile. Returns whether one did. */
static int leave_language(struct frame *f){
	if (! f->swapped){
		return 0 ;
	}
	sigaction(SIGINT, &f->shell_act, NULL) ;
	lang_sigint = f->outer_lang ;
	bash_sigint = f->outer_shell ;
	f->swapped = 0 ;
	if (! interrupted){
		return 0 ;
	}
	interrupted = 0 ;
	raise(SIGINT) ;     /* the shell's own handler, or the default: the shell dies of it, as it would have */
	return 1 ;
}


/*
 * builtin_error, with the line the builtin was called from. Not bash's own:
 * after a function that ended in `return', which longjmps out of bash's
 * execute_function, bash's current command is one it has freed until its
 * next command starts, and builtin_error reads it for the line number.
 * Nothing else reads it in between, in bash as here.
 */
static int line ;

static void say(const char *fmt, ...){
	va_list ap ;
	fprintf(stderr, "%s: ", get_name_for_error()) ;
	if (! interactive_shell){
		fprintf(stderr, "line %d: ", line) ;
	}
	fprintf(stderr, "ug: ") ;
	va_start(ap, fmt) ;
	vfprintf(stderr, fmt, ap) ;
	va_end(ap) ;
	fprintf(stderr, "\n") ;
	fflush(stderr) ;
}


static int report(const char *what){
	const ugly_error *e = ugly_last_error(ctx) ;
	if (bash_exiting()||interrupted){
		return 2 ;     /* the shell exits as it was told to, or takes its SIGINT, quietly, once back in its frame */
	}
	if (e == NULL){
		say("%s failed", what) ;
	}
	else if (strcmp(ugly_error_language(e), "core") == 0){
		say("%s: %s", what, ugly_error_message(e)) ;
	}
	else if (*ugly_error_type(e) == '\0'){
		say("[%s] %s", ugly_error_language(e), ugly_error_message(e)) ;
	}
	else {
		say("[%s] %s: %s", ugly_error_language(e), ugly_error_type(e), ugly_error_message(e)) ;
	}
	return 2 ;
}


/* Appends to a growing buffer. */
struct buf {
	char *p ;
	size_t len, cap ;
} ;

static void put(struct buf *b, const char *s, size_t n){
	if (b->len + n + 1 > b->cap){
		b->cap = (b->len + n + 1) * 2 ;
		b->p = xrealloc(b->p, b->cap) ;
	}
	memcpy(b->p + b->len, s, n) ;
	b->len += n ;
	b->p[b->len] = '\0' ;
}


/* The shortest text that reads back as d. */
static void put_double(struct buf *b, double d){
	char s[64] ;
	if (isnan(d) || isinf(d)){
		snprintf(s, sizeof(s), "%s", isnan(d) ? "nan" : (d > 0 ? "inf" : "-inf")) ;
	}
	else {
		for (int prec = 1 ; prec <= DBL_DECIMAL_DIG ; prec++){
			snprintf(s, sizeof(s), "%.*g", prec, d) ;
			if (strtod(s, NULL) == d){
				break ;
			}
		}
	}
	put(b, s, strlen(s)) ;
}


/* A value as bash text: a handle is its language's stringification. A NUL ends it, as it would in bash. */
static ugly_status text_of(ugly_val *v, struct buf *b){
	char s[32] ;
	b->len = 0 ;
	put(b, "", 0) ;
	switch (v->kind){
	case UGLY_NULL:
		return UGLY_OK ;
	case UGLY_BOOL:
		put(b, v->as.b ? "1" : "0", 1) ;
		return UGLY_OK ;
	case UGLY_INT:
		snprintf(s, sizeof(s), "%lld", (long long)v->as.i) ;
		put(b, s, strlen(s)) ;
		return UGLY_OK ;
	case UGLY_DOUBLE:
		put_double(b, v->as.d) ;
		return UGLY_OK ;
	case UGLY_STRING:
		put(b, v->as.str.ptr, strnlen(v->as.str.ptr, v->as.str.len)) ;
		return UGLY_OK ;
	case UGLY_BYTES:
		put(b, (const char *)v->as.bytes.ptr, strnlen((const char *)v->as.bytes.ptr, v->as.bytes.len)) ;
		return UGLY_OK ;
	case UGLY_HANDLE: {
		ugly_val t ;
		ugly_status st = ugly_to_string(ctx, v->as.h, &t) ;
		if (st == UGLY_OK){
			st = text_of(&t, b) ;
			ugly_val_release(ctx, &t) ;
		}
		return st ;
	}
	default:
		return UGLY_ERR_TYPE ;
	}
}


/* Every value of a sequence (by index) or an iterable (its own loop), as text, into array var. */
static int store_array(SHELL_VAR *var, ugly_handle h, uint32_t traits){
	ugly_val item ;
	struct buf b = { 0 } ;
	ugly_status st ;
	int rc = EXECUTION_SUCCESS ;
	if (traits & UGLY_TRAIT_ELEMENTS){
		int64_t n ;
		st = ugly_length(ctx, h, &n) ;
		for (int64_t i = 0 ; (st == UGLY_OK)&&(i < n) ; i++){
			st = ugly_get_index(ctx, h, i, UGLY_ANY, &item) ;
			if (st == UGLY_OK){
				st = text_of(&item, &b) ;
				ugly_val_release(ctx, &item) ;
			}
			if (st == UGLY_OK){
				bind_array_element(var, i, b.p, 0) ;
			}
		}
	}
	else {
		ugly_handle it ;
		st = ugly_iter(ctx, h, &it) ;
		for (arrayind_t i = 0 ; st == UGLY_OK ; i++){
			size_t got ;
			st = ugly_next(ctx, it, UGLY_ANY, &item, 1, &got) ;
			if ((st != UGLY_OK)||(got == 0)){
				break ;
			}
			st = text_of(&item, &b) ;
			ugly_val_release(ctx, &item) ;
			if (st == UGLY_OK){
				bind_array_element(var, i, b.p, 0) ;
			}
		}
		if (st != UGLY_OK){
			rc = report("-a") ;
		}
		ugly_release(ctx, it) ;
		free(b.p) ;
		return rc ;
	}
	if (st != UGLY_OK){
		rc = report("-a") ;
	}
	free(b.p) ;
	return rc ;
}


/* Every entry of a keyed collection, as text, into associative array var. */
static int store_assoc(SHELL_VAR *var, ugly_handle h){
	ugly_handle keys ;
	ugly_val k, v ;
	struct buf kb = { 0 }, vb = { 0 } ;
	ugly_status st = ugly_entry_keys(ctx, h, &keys) ;
	if (st != UGLY_OK){
		return report("-A") ;
	}
	for (;;){
		size_t got ;
		st = ugly_next(ctx, keys, UGLY_ANY, &k, 1, &got) ;
		if ((st != UGLY_OK)||(got == 0)){
			break ;
		}
		st = ugly_get_entry(ctx, h, k, UGLY_ANY, &v) ;
		if (st == UGLY_OK){
			st = text_of(&k, &kb) ;
			if (st == UGLY_OK){
				st = text_of(&v, &vb) ;
			}
			ugly_val_release(ctx, &v) ;
		}
		ugly_val_release(ctx, &k) ;
		if (st != UGLY_OK){
			break ;
		}
		bind_assoc_variable(var, var->name, savestring(kb.p), vb.p, 0) ;
	}
	ugly_release(ctx, keys) ;
	free(kb.p) ;
	free(vb.p) ;
	return (st == UGLY_OK) ? EXECUTION_SUCCESS : report("-A") ;
}


/*
 * Whether a variable can take the result: checked before the code runs, so
 * that nothing after it prints through bash (say). 'mode' is v, a or A.
 */
static int can_store(char *name, int mode){
	char *base = savestring(name), *bracket = strchr(base, '[') ;
	if ((mode == 'v')&&(bracket != NULL)&&valid_array_reference(name, 0)){
		*bracket = '\0' ;    /* arr[i]: the array's name */
	}
	int ok = legal_identifier(base) ;
	SHELL_VAR *var = ok ? find_variable(base) : NULL ;
	if (! ok){
		say("`%s': not a valid identifier", name) ;
	}
	else if ((var != NULL)&&(readonly_p(var)||noassign_p(var))){
		say("%s: readonly variable", base) ;
		ok = 0 ;
	}
	else if ((var != NULL)&&(((mode == 'a')&& assoc_p(var))||((mode == 'A')&& array_p(var)))){
		say("%s: not an %s array", base, (mode == 'A') ? "associative" : "indexed") ;
		ok = 0 ;
	}
	free(base) ;
	return ok ;
}


/* An array variable, emptied: kind 1 indexed, 3 associative (find_or_make_array_variable's flags). */
static SHELL_VAR *array_var(char *name, int kind){
	SHELL_VAR *var = find_or_make_array_variable(name, kind) ;
	if ((var == NULL)||((kind & 2) ? ! assoc_p(var) : ! array_p(var))){
		say("%s: can't make it an array", name) ;
		return NULL ;
	}
	VUNSETATTR(var, att_invisible) ;
	if (kind & 2){
		assoc_flush(assoc_cell(var)) ;
	}
	else {
		array_flush(array_cell(var)) ;
	}
	return var ;
}


/* Stdin, all of it, as lines (without their newlines). */
static int read_lines(char ***lines, size_t *n){
	struct buf b = { 0 } ;
	char chunk[65536] ;
	for (;;){
		ssize_t got = read(0, chunk, sizeof(chunk)) ;
		if (got < 0){
			if (errno == EINTR){
				QUIT ;
				continue ;
			}
			say("stdin: %s", strerror(errno)) ;
			free(b.p) ;
			return 0 ;
		}
		if (got == 0){
			break ;
		}
		put(&b, chunk, (size_t)got) ;
	}
	*lines = NULL ;
	*n = 0 ;
	size_t cap = 0 ;
	for (size_t at = 0 ; at < b.len ; ){
		char *nl = memchr(b.p + at, '\n', b.len - at) ;
		size_t end = (nl != NULL) ? (size_t)(nl - b.p) : b.len ;
		if (*n == cap){
			cap = cap ? cap * 2 : 64 ;
			*lines = xrealloc(*lines, cap * sizeof(char *)) ;
		}
		(*lines)[(*n)++] = substring(b.p, at, end) ;
		at = end + 1 ;
	}
	free(b.p) ;
	return 1 ;
}


/*
 * Whether code is a name (f, obj.method, $f, \&f, Pkg::f) rather than an
 * expression: what it names can be defined again, so it is looked up at each
 * call, which costs little. An expression's value (a lambda) is kept.
 */
static int is_name(const char *code){
	for (const char *p = code ; *p != '\0' ; p++){
		if (! (((*p >= 'a')&&(*p <= 'z'))||((*p >= 'A')&&(*p <= 'Z'))||((*p >= '0')&&(*p <= '9'))
				||(strchr("_.:$\\&@->", *p) != NULL))){
			return 0 ;
		}
	}
	return 1 ;
}


/*
 * The value of CODE in rt (or MODULE's member CODE). When 'keep' (it is to
 * be called), an expression's value or a module's member is kept for the
 * next call.
 */
static ugly_status value_of(ugly_rt *rt, const char *lang, const char *module, const char *code, int keep,
		ugly_val *out){
	size_t klen = strlen(lang) + (module ? strlen(module) : 0) + strlen(code) + 3 ;
	char *key = xmalloc(klen) ;
	snprintf(key, klen, "%s%c%s%c%s", lang, 1, module ? module : "", 1, code) ;
	keep = keep && ((module != NULL)|| ! is_name(code)) ;
	if (keep){
		for (struct cached **at = &cache ; *at != NULL ; at = &(*at)->next){
			struct cached *c = *at ;
			if (strcmp(c->key, key) == 0){
				free(key) ;
				*at = c->next ;      /* to the front */
				c->next = cache ;
				cache = c ;
				*out = ugly_hval(c->fn) ;
				return ugly_dup(ctx, c->fn, &out->as.h) ;
			}
		}
	}
	ugly_status st ;
	if (module != NULL){
		ugly_handle m ;
		st = ugly_rt_import(ctx, rt, module, &m) ;
		if (st == UGLY_OK){
			st = ugly_get_member(ctx, m, code, UGLY_ANY, out) ;
			ugly_release(ctx, m) ;
		}
	}
	else {
		st = ugly_rt_eval(ctx, rt, code, strlen(code), UGLY_ANY, out) ;
	}
	if ((st == UGLY_OK)&&(keep)&&(out->kind == UGLY_HANDLE)){
		struct cached *c = xmalloc(sizeof(*c)) ;
		c->key = key ;
		if (ugly_dup(ctx, out->as.h, &c->fn) == UGLY_OK){
			c->next = cache ;
			cache = c ;
			/* Over the limit: the one used longest ago goes. */
			size_t n = 1 ;
			for (struct cached **at = &cache->next ; *at != NULL ; at = &(*at)->next){
				if (++n > CACHE_MAX){
					struct cached *last = *at ;
					*at = NULL ;
					ugly_release(ctx, last->fn) ;
					free(last->key) ;
					free(last) ;
					break ;
				}
			}
			return UGLY_OK ;
		}
		free(c) ;
	}
	free(key) ;
	return st ;
}


/*
 * A language's first use: `bash` in its globals, an entry where they are a
 * keyed collection (Python's dict, Lua's table), else a member.
 */
static void define_shell(const char *lang, ugly_rt *rt){
	for (size_t i = 0 ; i < ndefined ; i++){
		if (strcmp(defined[i], lang) == 0){
			return ;
		}
	}
	defined = xrealloc(defined, (ndefined + 1) * sizeof(char *)) ;
	defined[ndefined++] = savestring(lang) ;
	sigint_of(lang, rt) ;
	/* Output in order with the shell's, as a command's is: Python's is unbuffered by PYTHONUNBUFFERED. */
	if (strcmp(lang, "perl5") == 0){
		ugly_val v ;
		if (ugly_rt_eval(ctx, rt, "$| = 1", 6, UGLY_ANY, &v) == UGLY_OK){
			ugly_val_release(ctx, &v) ;
		}
	}
	ugly_handle g ;
	uint32_t traits ;
	ugly_val tname ;
	if (strcmp(lang, "java") == 0){
		/* No globals, but JShell keeps declarations: bash.invoke("f", ...), bash.get("VAR"). */
		static const char decl[] = "ugly.Foreign bash = (ugly.Foreign) ugly.Ugly.globals(\"bash\")" ;
		ugly_val v ;
		if (ugly_rt_eval(ctx, rt, decl, sizeof(decl) - 1, UGLY_ANY, &v) == UGLY_OK){
			ugly_val_release(ctx, &v) ;
		}
		return ;
	}
	if (ugly_rt_globals(ctx, rt, &g) != UGLY_OK){
		return ;      /* C# and Haskell: no globals, and no eval to declare one */
	}
	if (ugly_describe(ctx, g, &traits, &tname) == UGLY_OK){
		ugly_val_release(ctx, &tname) ;
		if (traits & UGLY_TRAIT_ENTRIES){
			ugly_set_entry(ctx, g, ugly_str("bash", 4), ugly_hval(shell_globals)) ;
		}
		else {
			ugly_set_member(ctx, g, "bash", ugly_hval(shell_globals)) ;
		}
	}
	ugly_release(ctx, g) ;
}


/* Whether v can be called; if not, what it is ("a string", "a dict"), into what. */
static int callable(ugly_val *v, char *what, size_t n){
	static const char *const kinds[] = {
		[UGLY_NULL] = "null", [UGLY_BOOL] = "a boolean", [UGLY_INT] = "an integer",
		[UGLY_DOUBLE] = "a number", [UGLY_STRING] = "a string", [UGLY_BYTES] = "bytes",
	} ;
	if (v->kind != UGLY_HANDLE){
		snprintf(what, n, "%s", ((size_t)v->kind < sizeof(kinds) / sizeof(kinds[0])) && kinds[v->kind]
			? kinds[v->kind] : "a value") ;
		return 0 ;
	}
	uint32_t traits ;
	ugly_val tname ;
	if (ugly_describe(ctx, v->as.h, &traits, &tname) != UGLY_OK){
		return 1 ;     /* let the call say what's wrong */
	}
	int ok = (traits & (UGLY_TRAIT_CALLABLE | UGLY_TRAIT_INSTANTIABLE)) != 0 ;
	if ((tname.kind == UGLY_STRING)&&(tname.as.str.len > 0)){
		snprintf(what, n, "%s %.*s", (strchr("aeiouAEIOU", tname.as.str.ptr[0]) != NULL) ? "an" : "a",
			(int)tname.as.str.len, tname.as.str.ptr) ;
	}
	else {
		snprintf(what, n, "a value") ;
	}
	ugly_val_release(ctx, &tname) ;
	return ok ;
}


/*
 * -L's list: the language's own (a Python list prints, sorts in place and
 * is what its functions expect), made empty by its code and filled by a
 * splice. A core list where the language has no eval (C#, Haskell).
 */
static ugly_status own_list(ugly_rt *rt, const char *lang, const ugly_val *items, size_t n, ugly_handle *out){
	static const struct { const char *lang ; const char *code ; } empty[] = {
		{ "python", "[]" }, { "js", "[]" }, { "perl5", "[]" }, { "lua", "{}" },
		{ "java", "new java.util.ArrayList<Object>()" },
	} ;
	for (size_t i = 0 ; i < sizeof(empty) / sizeof(empty[0]) ; i++){
		if (strcmp(lang, empty[i].lang) == 0){
			ugly_val v = ugly_null() ;
			ugly_status st = ugly_rt_eval(ctx, rt, empty[i].code, strlen(empty[i].code), UGLY_HANDLE, &v) ;
			if (st == UGLY_OK){
				st = ugly_splice(ctx, v.as.h, 0, 0, items, n) ;
				if (st == UGLY_OK){
					*out = v.as.h ;
					return UGLY_OK ;
				}
				ugly_release(ctx, v.as.h) ;     /* which leaves the error as it is */
				return st ;
			}
			return st ;
		}
	}
	return ugly_list_new(ctx, items, n, out) ;
}


/* s as a number, if all of it reads as one (-n); else a string. */
static ugly_val arg_of(const char *s, int numbers){
	if (numbers && (*s != '\0')){
		char *end ;
		errno = 0 ;
		long long i = strtoll(s, &end, 10) ;
		if ((*end == '\0')&&(errno == 0)){
			return ugly_int(i) ;
		}
		if ((*end == '\0')&&(end != s)){
			return ugly_str(s, strlen(s)) ;     /* an integer past 64 bits: its digits, not a double that lost some */
		}
		double d = strtod(s, &end) ;
		if ((*end == '\0')&&(end != s)){
			return ugly_double(d) ;
		}
	}
	return ugly_str(s, strlen(s)) ;
}


static int run_builtin(WORD_LIST *list, struct frame *frame){
	char *var = NULL, *module = NULL ;
	int mode = 0, from_stdin = 0, numbers = 0, as_list = 0, opt ;

	reset_internal_getopt() ;
	while ((opt = internal_getopt(list, "v:a:A:m:lnL")) != -1){
		switch (opt){
		case 'v':
		case 'a':
		case 'A':
			mode = opt ;
			var = list_optarg ;
			break ;
		case 'm':
			module = list_optarg ;
			break ;
		case 'l':
			from_stdin = 1 ;
			break ;
		case 'n':
			numbers = 1 ;
			break ;
		case 'L':
			as_list = 1 ;
			break ;
		CASE_HELPOPT ;
		default:
			builtin_usage() ;
			return EX_USAGE ;
		}
	}
	list = loptend ;
	if ((list == NULL)||(list->next == NULL)){
		builtin_usage() ;
		return EX_USAGE ;
	}
	if ((mode != 0)&& ! can_store(var, mode)){
		return EXECUTION_FAILURE ;
	}
	const char *lang = lang_name(list->word->word) ;
	const char *code = list->next->word->word ;
	WORD_LIST *rest = list->next->next ;

	if (ctx == NULL){
		setenv("PYTHONUNBUFFERED", "1", 0) ;
		if (ugly_ctx_new(&ctx) != UGLY_OK){
			say("can't start UGLY") ;
			return 2 ;
		}
		atexit(teardown) ;
		mask_setup() ;
		if ((bash_attach(ctx, &shell) != UGLY_OK)||(ugly_rt_globals(ctx, shell, &shell_globals) != UGLY_OK)){
			return report("attaching the shell") ;
		}
	}
	/* One started in this subshell is its own; one the shell started before forking it is lost. */
	int vm = unforkable(lang) ;
	if ((vm >= 0)&&(started_in[vm] != 0)&&(started_in[vm] != getpid())){
		say("%s: not in a subshell (the shell forked it; use -v in the shell itself)", lang) ;
		return 2 ;
	}

	ugly_rt *rt ;
	sigset_t shells, before ;
	shell_signals(&shells) ;
	pthread_sigmask(SIG_BLOCK, &shells, &before) ;
	ugly_status started = ugly_rt_get(ctx, lang, &rt) ;
	pthread_sigmask(SIG_SETMASK, &before, NULL) ;
	if (started != UGLY_OK){
		return report(lang) ;
	}
	if ((vm >= 0)&&(started_in[vm] == 0)){
		started_in[vm] = getpid() ;
	}
	if (rt != shell){
		define_shell(lang, rt) ;
	}

	/* The arguments: the words after CODE, then stdin's lines. */
	char **lines = NULL ;
	size_t nlines = 0, nargs = 0 ;
	if (from_stdin && ! read_lines(&lines, &nlines)){
		return 2 ;
	}
	int call = (rest != NULL)||from_stdin||as_list ;
	for (WORD_LIST *w = rest ; w != NULL ; w = w->next){
		nargs++ ;
	}
	ugly_val *args = xmalloc((nargs + nlines + 1) * sizeof(ugly_val)) ;
	size_t i = 0 ;
	for (WORD_LIST *w = rest ; w != NULL ; w = w->next){
		args[i++] = arg_of(w->word->word, numbers) ;
	}
	for (size_t j = 0 ; j < nlines ; j++){
		args[i++] = arg_of(lines[j], numbers) ;
	}
	ugly_handle list_arg = UGLY_NO_HANDLE ;
	if (as_list){
		if (own_list(rt, lang, args, i, &list_arg) != UGLY_OK){
			free(args) ;
			return report("-L") ;
		}
		args[0] = ugly_hval(list_arg) ;
		i = 1 ;
	}

	ugly_val out = ugly_null() ;
	int rc = EXECUTION_SUCCESS ;
	enter_language(frame, lang, rt) ;     /* until the builtin returns: storing a result runs its code too */
	ugly_status st = value_of(rt, lang, module, code, call, &out) ;
	if (st != UGLY_OK){
		rc = report(code) ;
	}
	else if (call){
		ugly_val fn = out ;
		char what[64] ;
		if (! callable(&fn, what, sizeof(what))){
			/* What made it a call, since the code alone may look fine: `ug py 'bash.a'` is a value. */
			const char *parts[3] ;
			int np = 0 ;
			if (rest != NULL){
				parts[np++] = "arguments" ;
			}
			if (from_stdin){
				parts[np++] = "-l" ;
			}
			if (as_list){
				parts[np++] = "-L" ;
			}
			char why[64] = "" ;
			for (int j = 0 ; j < np ; j++){
				snprintf(why + strlen(why), sizeof(why) - strlen(why), "%s%s",
					(j == 0) ? "" : (j == np - 1) ? " and " : ", ", parts[j]) ;
			}
			say("%s is %s, not something to call: with %s, ug calls CODE's value; "
				"leave %s out to get the value itself", code, what, why,
				((np > 1)||(rest != NULL)) ? "them" : "it") ;
			out = ugly_null() ;
			rc = 2 ;
		}
		else if (ugly_call(ctx, fn.as.h, args, i, UGLY_ANY, &out) != UGLY_OK){
			rc = report(code) ;
		}
		ugly_val_release(ctx, &fn) ;
	}
	ugly_release(ctx, list_arg) ;
	for (size_t j = 0 ; j < nlines ; j++){
		free(lines[j]) ;
	}
	free(lines) ;
	free(args) ;
	if (rc != EXECUTION_SUCCESS){
		return rc ;
	}

	struct buf b = { 0 } ;
	if ((mode == 'a')||(mode == 'A')){
		/* What the result is, before the variable is emptied for it. */
		uint32_t traits = 0 ;
		ugly_val tname ;
		SHELL_VAR *v ;
		if (out.kind != UGLY_HANDLE){
			say("-%c: the result is not a collection", mode) ;
			rc = 2 ;
		}
		else if (ugly_describe(ctx, out.as.h, &traits, &tname) != UGLY_OK){
			rc = report((mode == 'a') ? "-a" : "-A") ;
		}
		else {
			ugly_val_release(ctx, &tname) ;
			if ((mode == 'a')&& ! (traits & (UGLY_TRAIT_ELEMENTS | UGLY_TRAIT_ITERABLE))){
				say("-a: the result is not a sequence") ;
				rc = 2 ;
			}
			else if ((mode == 'A')&& ! (traits & UGLY_TRAIT_ENTRIES)){
				say("-A: the result is not a keyed collection") ;
				rc = 2 ;
			}
			else if ((v = array_var(var, (mode == 'a') ? 1 : 3)) == NULL){
				rc = EXECUTION_FAILURE ;
			}
			else {
				rc = (mode == 'a') ? store_array(v, out.as.h, traits) : store_assoc(v, out.as.h) ;
			}
		}
	}
	else if ((mode == 0)&&(out.kind == UGLY_BOOL)){
		rc = out.as.b ? EXECUTION_SUCCESS : EXECUTION_FAILURE ;
	}
	else if (text_of(&out, &b) != UGLY_OK){
		rc = report("the result") ;
	}
	else if (mode == 'v'){
		if (builtin_bind_variable(var, b.p, 0) == NULL){
			rc = EXECUTION_FAILURE ;
		}
	}
	else if (out.kind != UGLY_NULL){
		printf("%s\n", b.p) ;
		fflush(stdout) ;
	}
	free(b.p) ;
	ugly_val_release(ctx, &out) ;
	return rc ;
}


/*
 * A jump that bash code called from another language made (exit, set -e) was
 * caught where it was made, and is made again here, in bash's own frame,
 * once the builtin has let go of everything.
 */
static int ug_builtin(WORD_LIST *list){
	int outer = line ;     /* a builtin called back from another language's code: this one's line, then its caller's */
	line = executing_line_number() ;
	struct frame frame = { 0 } ;
	int rc = run_builtin(list, &frame) ;
	line = outer ;
	if (leave_language(&frame)){
		rc = 128 + SIGINT ;
	}
	bash_rethrow() ;
	return rc ;
}


static char *ug_doc[] = {
	"Call into another language (UGLY).",
	"",
	"Evaluates CODE in LANG (py, lua, js, pl, java, cs, or a plugin's name).",
	"With ARGs, or -l or -L, CODE's value is called with them, as strings",
	"(an expression's value is kept for the next call; a name is looked up",
	"each time). The result is printed, or:",
	"",
	"Options:",
	"  -v VAR     stored in VAR",
	"  -a ARRAY   stored in indexed ARRAY, from a sequence or an iterable",
	"  -A ASSOC   stored in associative ASSOC, from a keyed collection",
	"  -m MODULE  CODE is a member of MODULE, not code",
	"  -l         stdin's lines are more arguments",
	"  -n         an argument that reads as a number is one",
	"  -L         the arguments are passed as one list",
	"",
	"Each language has `bash`, this shell: its variables, and its functions,",
	"which run in this shell and return what they print.",
	"",
	"Exit Status:",
	"0 on success, 2 on an error (printed as [lang] Type: message), and",
	"without -v/-a/-A, a boolean result's truth: 0 for true, 1 for false.",
	NULL
} ;

struct builtin ug_struct = {
	"ug",
	ug_builtin,
	BUILTIN_ENABLED,
	ug_doc,
	"ug [-v var | -a array | -A assoc] [-m module] [-lnL] lang code [arg ...]",
	0
} ;
