/*
 * Interruption (contract §6, libugly 2.10): ugly_interrupt asks the call a
 * ctx has in progress to stop, from another thread or from a signal
 * handler, and the innermost call fails with UGLY_ERR_INTERRUPTED, once.
 *
 * The core's part runs against every plugin: C code isn't stopped, a result
 * is never thrown away, an interrupt nobody took is refused at the next
 * call out, and is dropped when the outermost call returns.
 *
 * Fixtures, for a plugin with UGLY_CAP_INTERRUPT (the others get a SKIP):
 * spin() loops in the language's own code and never returns;
 * spin_after(f) calls f() first. naturals() and sum_iter(xs) are the
 * iteration group's.
 */
#include <pthread.h>
#include <signal.h>
#include <sys/time.h>
#include <time.h>

#include "conformance.h"


static ugly_ctx *the_ctx ;          /* the test's own ctx, for the signal handler and the other thread */
static int go ;                     /* the other thread waits for it (atomic) */
static int asked ;                  /* interrupts that found a call in progress (atomic) */


static void nap(long ms){
	struct timespec ts = { ms / 1000, (ms % 1000) * 1000000L } ;
	nanosleep(&ts, NULL) ;
}


/* Another thread: once told to, interrupts the test's ctx as soon as it has a call in progress. */
static void *interrupter(void *p){
	(void)p ;
	while (! __atomic_load_n(&go, __ATOMIC_SEQ_CST)){
		nap(1) ;
	}
	nap(5) ;
	int i ;
	for (i = 0 ; i < 20000 ; i++){
		if (ugly_interrupt(the_ctx)){
			__atomic_add_fetch(&asked, 1, __ATOMIC_SEQ_CST) ;
			break ;
		}
		nap(1) ;
	}
	return NULL ;
}


static void on_alarm(int sig){
	(void)sig ;
	if (ugly_interrupt(the_ctx)){
		__atomic_add_fetch(&asked, 1, __ATOMIC_SEQ_CST) ;
	}
}


/* The runtime after an interrupt: echo(42) is 42. */
static void still_works(fixture *f, const char *what){
	ugly_val in = ugly_int(42), out ;
	ugly_status st = fcall(f, f->mod, "echo", &in, 1, UGLY_INT, &out) ;
	if (is_status(f->ctx, st, UGLY_OK, what)){
		ugly_val_release(f->ctx, &out) ;
	}
}


/* A call that was interrupted: its status, and the error's. */
static void was_interrupted(fixture *f, ugly_status st, const char *what){
	if (is_status(f->ctx, st, UGLY_ERR_INTERRUPTED, what)){
		const ugly_error *e = ugly_last_error(f->ctx) ;
		ok((e != NULL)&&(ugly_error_status(e) == UGLY_ERR_INTERRUPTED), "  ... and so is the error's status") ;
	}
}


/* C callables. */
static int self_calls, self_found ;

/* Interrupts its own ctx (as a signal landing in C code would), then returns 7. */
static ugly_status cb_self(ugly_ctx *ctx, void *data, const ugly_val *args, size_t nargs, ugly_kind want, ugly_val *out){
	(void)data ; (void)args ; (void)nargs ; (void)want ;
	self_calls++ ;
	self_found = ugly_interrupt(ctx) ;
	*out = ugly_int(7) ;
	return UGLY_OK ;
}


/* The same on its first call only; echoes its argument. */
static ugly_status cb_self_once(ugly_ctx *ctx, void *data, const ugly_val *args, size_t nargs, ugly_kind want, ugly_val *out){
	(void)data ; (void)want ;
	if (self_calls++ == 0){
		self_found = ugly_interrupt(ctx) ;
	}
	*out = (nargs > 0 ? args[0] : ugly_int(0)) ;
	return UGLY_OK ;
}


/* Calls the fixture's spin(), telling the other thread first: C between two frames of the language. */
static ugly_status cb_spin(ugly_ctx *ctx, void *data, const ugly_val *args, size_t nargs, ugly_kind want, ugly_val *out){
	(void)args ; (void)nargs ; (void)want ;
	fixture *f = data ;
	__atomic_store_n(&go, 1, __ATOMIC_SEQ_CST) ;
	(void)ctx ;
	return fcall(f, f->mod, "spin", NULL, 0, UGLY_ANY, out) ;
}


/* What the core does alone, whatever the language can do. */
static void core_rules(fixture *f){
	ugly_ctx *ctx = f->ctx ;
	ugly_handle self, once ;
	ugly_val out, args[2] ;

	ok(! ugly_interrupt(NULL), "ugly_interrupt(NULL) finds nothing") ;
	ok(! ugly_interrupt(ctx), "ugly_interrupt with no call in progress finds nothing") ;
	still_works(f, "  ... and the next call isn't interrupted") ;

	if ((ugly_callable_new(ctx, cb_self, NULL, NULL, &self) != UGLY_OK)
		||(ugly_callable_new(ctx, cb_self_once, NULL, NULL, &once) != UGLY_OK)){
		ok(0, "C callables") ;
		return ;
	}

	/* C code isn't stopped, and its result isn't thrown away. */
	self_calls = self_found = 0 ;
	ugly_status st = ugly_call(ctx, self, NULL, 0, UGLY_INT, &out) ;
	ok(self_found, "a C function interrupting its own ctx: a call was in progress") ;
	ok((st == UGLY_OK)&&(out.as.i == 7), "  ... it runs on, and its result comes back: a call that completes isn't interrupted") ;
	still_works(f, "  ... the interrupt went with the outermost call: the next one works") ;

	/* The interrupt passes to the caller, which returns here before or after it sees it. */
	self_calls = self_found = 0 ;
	args[0] = ugly_hval(self) ;
	args[1] = ugly_int(1) ;
	st = fcall(f, f->mod, "apply", args, 2, UGLY_ANY, &out) ;
	ok((self_calls == 1)&&((st == UGLY_OK)||(st == UGLY_ERR_INTERRUPTED)),
		"apply(f, 1), f interrupting: the language around it returns, or is interrupted") ;
	ugly_val_release(ctx, &out) ;
	still_works(f, "  ... and the next call works either way") ;

	/* An interrupt nobody took yet is delivered where the language calls out again. */
	self_calls = self_found = 0 ;
	args[0] = ugly_hval(once) ;
	args[1] = ugly_int(1) ;
	st = fcall(f, f->mod, "call_twice", args, 2, UGLY_ANY, &out) ;
	was_interrupted(f, st, "call_twice(f, 1), f interrupting in its first call: interrupted") ;
	is_int(self_calls, 1, "  ... before the second call ran") ;
	still_works(f, "  ... once: the next call works") ;

	ugly_release(ctx, self) ;
	ugly_release(ctx, once) ;
}


/* Runs module function 'name' with the other thread interrupting it. */
static ugly_status with_thread(fixture *f, const char *name, const ugly_val *args, size_t n, int start){
	pthread_t t ;
	ugly_val out ;
	__atomic_store_n(&go, start, __ATOMIC_SEQ_CST) ;
	__atomic_store_n(&asked, 0, __ATOMIC_SEQ_CST) ;
	pthread_create(&t, NULL, interrupter, NULL) ;
	ugly_status st = fcall(f, f->mod, name, args, n, UGLY_ANY, &out) ;
	__atomic_store_n(&go, 1, __ATOMIC_SEQ_CST) ;
	pthread_join(t, NULL) ;     /* no ugly call here: the error stays for the caller to read */
	if (st == UGLY_OK){
		ugly_val_release(f->ctx, &out) ;
	}
	return st ;
}


/* What a language with UGLY_CAP_INTERRUPT does: its own code stops. */
static void language(fixture *f){
	ugly_ctx *ctx = f->ctx ;
	ugly_val v, args[2] ;
	ugly_status st ;

	/* From another thread. */
	st = with_thread(f, "spin", NULL, 0, 1) ;
	if (is_status(ctx, st, UGLY_ERR_INTERRUPTED, "spin(), interrupted from another thread: UGLY_ERR_INTERRUPTED")){
		const ugly_error *e = ugly_last_error(ctx) ;
		ok((e != NULL)&&(ugly_error_status(e) == UGLY_ERR_INTERRUPTED), "  ... and so is the error's status") ;
		is_str(e != NULL ? ugly_error_language(e) : NULL, plugin_name(), "  ... the error is the language's own") ;
	}
	is_int(__atomic_load_n(&asked, __ATOMIC_SEQ_CST), 1, "  ... ugly_interrupt found the call in progress") ;
	still_works(f, "  ... and the runtime works afterwards") ;

	/* From a signal handler on the thread that runs the call, again and again until it lands. */
	struct sigaction sa, old ;
	memset(&sa, 0, sizeof(sa)) ;
	sa.sa_handler = on_alarm ;
	sigemptyset(&sa.sa_mask) ;
	sa.sa_flags = SA_RESTART ;
	sigaction(SIGALRM, &sa, &old) ;
	struct itimerval every = { { 0, 20000 }, { 0, 20000 } }, never = { { 0, 0 }, { 0, 0 } } ;
	__atomic_store_n(&asked, 0, __ATOMIC_SEQ_CST) ;
	setitimer(ITIMER_REAL, &every, NULL) ;
	st = fcall(f, f->mod, "spin", NULL, 0, UGLY_ANY, &v) ;
	setitimer(ITIMER_REAL, &never, NULL) ;
	sigaction(SIGALRM, &old, NULL) ;
	is_status(ctx, st, UGLY_ERR_INTERRUPTED, "spin(), interrupted from a signal handler on its own thread") ;
	ok(__atomic_load_n(&asked, __ATOMIC_SEQ_CST) >= 1, "  ... which found the call in progress") ;
	still_works(f, "  ... and the runtime works afterwards") ;

	/* An interrupt that lands in C code passes to the language that called it. */
	ugly_handle self, spinner ;
	if ((ugly_callable_new(ctx, cb_self, NULL, NULL, &self) != UGLY_OK)
		||(ugly_callable_new(ctx, cb_spin, f, NULL, &spinner) != UGLY_OK)){
		ok(0, "C callables") ;
		return ;
	}
	self_calls = self_found = 0 ;
	args[0] = ugly_hval(self) ;
	st = fcall(f, f->mod, "spin_after", args, 1, UGLY_ANY, &v) ;
	was_interrupted(f, st, "spin_after(f), f interrupting from C: the language is told when f returns, and stops") ;
	is_int(self_calls, 1, "  ... after f ran") ;
	still_works(f, "  ... and the runtime works afterwards") ;

	/* L -> C -> L: the innermost stops, and the error crosses the frames between as any error does. */
	args[0] = ugly_hval(spinner) ;
	args[1] = ugly_int(0) ;
	st = with_thread(f, "apply", args, 2, 0) ;
	was_interrupted(f, st, "apply(f, 0), f calling spin(): the interrupt comes out through C and the language") ;
	still_works(f, "  ... and the runtime works afterwards") ;

	/* The language's own loop over its own endless iterator (ugly-repl's sum [1..]). */
	if (fcall(f, f->mod, "naturals", NULL, 0, UGLY_HANDLE, &v) != UGLY_OK){
		skip("sum_iter(naturals()): no naturals()") ;
	}
	else {
		args[0] = v ;
		st = with_thread(f, "sum_iter", args, 1, 1) ;
		was_interrupted(f, st, "sum_iter(naturals()): a loop without end, interrupted") ;
		ugly_val_release(ctx, &v) ;
		still_works(f, "  ... and the runtime works afterwards") ;
	}

	ugly_release(ctx, self) ;
	ugly_release(ctx, spinner) ;
}


int main(void){
	fixture f ;
	fx_setup(&f) ;
	the_ctx = f.ctx ;

	core_rules(&f) ;
	if (ugly_lang_caps(f.lang) & UGLY_CAP_INTERRUPT){
		language(&f) ;
	}
	else {
		skip("a loop of the language's own, interrupted: plugin lacks UGLY_CAP_INTERRUPT") ;
	}

	fx_teardown(&f) ;
	return done_testing() ;
}
