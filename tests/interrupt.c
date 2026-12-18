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
 * iteration group's, and bench(f, n) calls f n times.
 *
 * A language is interrupted from a signal handler on its own thread
 * (SIGALRM, every 20 ms), and from another thread too if it has
 * UGLY_CAP_INTERRUPT_ANY_THREAD.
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


/*
 * The handler stays in place once set, and does nothing unless 'armed': a
 * SIGALRM made just before the timer was stopped may be delivered after it
 * (under valgrind, long after), when the default action would end the test.
 */
static int armed ;                  /* (atomic) */

static void on_alarm(int sig){
	(void)sig ;
	if (__atomic_load_n(&armed, __ATOMIC_SEQ_CST)&&__atomic_load_n(&go, __ATOMIC_SEQ_CST)&&ugly_interrupt(the_ctx)){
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


/*
 * Runs module function 'name', interrupted from another thread, or by
 * SIGALRM on this one, again and again until it lands. 'start': at once,
 * or once a callback says so (go).
 */
static ugly_status interrupted_fn(fixture *f, ugly_handle fn, const ugly_val *args, size_t n, int start, int by_thread,
	ugly_val *result){

	pthread_t t ;
	ugly_val out = ugly_null() ;
	struct sigaction sa ;
	struct itimerval every = { { 0, 20000 }, { 0, 20000 } }, never = { { 0, 0 }, { 0, 0 } } ;
	__atomic_store_n(&go, start, __ATOMIC_SEQ_CST) ;
	__atomic_store_n(&asked, 0, __ATOMIC_SEQ_CST) ;
	if (by_thread){
		pthread_create(&t, NULL, interrupter, NULL) ;
	}
	else {
		memset(&sa, 0, sizeof(sa)) ;
		sa.sa_handler = on_alarm ;
		sigemptyset(&sa.sa_mask) ;
		sa.sa_flags = SA_RESTART ;
		sigaction(SIGALRM, &sa, NULL) ;
		__atomic_store_n(&armed, 1, __ATOMIC_SEQ_CST) ;
		setitimer(ITIMER_REAL, &every, NULL) ;
	}
	ugly_status st = ugly_call(f->ctx, fn, args, n, UGLY_ANY, &out) ;
	/* No ugly call from here on: the error stays for the caller to read. */
	if (by_thread){
		__atomic_store_n(&go, 1, __ATOMIC_SEQ_CST) ;
		pthread_join(t, NULL) ;
	}
	else {
		__atomic_store_n(&armed, 0, __ATOMIC_SEQ_CST) ;
		setitimer(ITIMER_REAL, &never, NULL) ;
	}
	if (result != NULL){
		*result = out ;
	}
	else if (st == UGLY_OK){
		ugly_val_release(f->ctx, &out) ;
	}
	return st ;
}


static ugly_status interrupted_call(fixture *f, const char *name, const ugly_val *args, size_t n, int start, int by_thread){
	ugly_val fn ;
	ugly_status st = ugly_get_member(f->ctx, f->mod, name, UGLY_HANDLE, &fn) ;
	if (st != UGLY_OK){
		return st ;
	}
	st = interrupted_fn(f, fn.as.h, args, n, start, by_thread, NULL) ;
	ugly_release(NULL, fn.as.h) ;     /* leaves the error alone */
	return st ;
}


/* Lua's own: its code may catch the interruption, which is then over, and reads it as an ugly.error. */
static void lua_catches(fixture *f){
	static const char code[] =
		"function() local ugly = require('ugly') local ok, e = pcall(function() while true do end end) "
		"return tostring(ok) .. ' ' .. tostring(ugly.is_error(e)) .. ' ' .. tostring(e.interrupted) .. ' ' "
		".. e.type .. ' ' .. e.language end" ;
	ugly_val fn, out ;
	if (! is_status(f->ctx, ugly_rt_eval(f->ctx, f->rt, code, sizeof(code) - 1, UGLY_HANDLE, &fn), UGLY_OK,
		"lua: a function that catches what stops its loop")){
		return ;
	}
	ugly_status st = interrupted_fn(f, fn.as.h, NULL, 0, 1, 0, &out) ;
	if (is_status(f->ctx, st, UGLY_OK, "  ... interrupted, it returns: a caught interruption is over")){
		is_str(sval(&out), "false true true Interrupted lua", "  ... and it caught an ugly.error with e.interrupted, of type Interrupted") ;
		ugly_val_release(f->ctx, &out) ;
	}
	ugly_val_release(f->ctx, &fn) ;
	still_works(f, "  ... and the runtime works afterwards") ;
}


/*
 * JS's own: QuickJS's interruption can't be caught (no catch and no finally
 * runs), in the loop's own code or in code whose call out was interrupted.
 */
static void js_cant_catch(fixture *f){
	static const char loop[] =
		"(() => { try { for (;;) {} } catch (e) { return 'caught' } finally { globalThis.ran_finally = true } })" ;
	static const char caller[] =
		"((f) => { try { f(1) ; return f(2) } catch (e) { return 'caught' } })" ;
	ugly_val fn, out ;
	if (is_status(f->ctx, ugly_rt_eval(f->ctx, f->rt, loop, sizeof(loop) - 1, UGLY_HANDLE, &fn), UGLY_OK,
		"js: a function that catches what its loop throws")){
		ugly_status st = interrupted_fn(f, fn.as.h, NULL, 0, 1, 1, NULL) ;
		was_interrupted(f, st, "  ... interrupted, it doesn't catch that: UGLY_ERR_INTERRUPTED") ;
		ugly_val_release(f->ctx, &fn) ;
		static const char ran[] = "globalThis.ran_finally === true" ;
		if (is_status(f->ctx, ugly_rt_eval(f->ctx, f->rt, ran, sizeof(ran) - 1, UGLY_BOOL, &out), UGLY_OK, "  ... its finally")){
			ok(! out.as.b, "  ... didn't run either: the interruption is QuickJS's own") ;
		}
		still_works(f, "  ... and the runtime works afterwards") ;
	}

	ugly_handle once ;
	if ((ugly_callable_new(f->ctx, cb_self_once, NULL, NULL, &once) != UGLY_OK)
		||(! is_status(f->ctx, ugly_rt_eval(f->ctx, f->rt, caller, sizeof(caller) - 1, UGLY_HANDLE, &fn), UGLY_OK,
			"js: a function that catches what its calls out throw"))){
		return ;
	}
	self_calls = self_found = 0 ;
	ugly_val arg = ugly_hval(once) ;
	ugly_status st = ugly_call(f->ctx, fn.as.h, &arg, 1, UGLY_ANY, &out) ;
	was_interrupted(f, st, "  ... f interrupting in its first call, the second is refused, which it doesn't catch") ;
	is_int(self_calls, 1, "  ... and the second call didn't run") ;
	ugly_val_release(f->ctx, &fn) ;
	ugly_release(f->ctx, once) ;
	still_works(f, "  ... and the runtime works afterwards") ;
}


/*
 * Python's own: the interruption is KeyboardInterrupt, which except
 * Exception doesn't catch and except KeyboardInterrupt does (it is then
 * over), with finally run; a call out that was interrupted raises it too.
 */
static void python_catches(fixture *f){
	static const char defs[] =
		"def _catch():\n"
		"    global _fin\n"
		"    try:\n"
		"        while True:\n"
		"            pass\n"
		"    except Exception:\n"
		"        return 'exception'\n"
		"    except KeyboardInterrupt:\n"
		"        return 'keyboard'\n"
		"    finally:\n"
		"        _fin = True\n"
		"def _caller(f):\n"
		"    try:\n"
		"        f(1)\n"
		"        return f(2)\n"
		"    except Exception:\n"
		"        return 'exception'\n"
		"    except KeyboardInterrupt:\n"
		"        return 'keyboard'\n" ;
	ugly_val fn, out ;
	if ((! is_status(f->ctx, ugly_rt_eval(f->ctx, f->rt, defs, sizeof(defs) - 1, UGLY_ANY, &out), UGLY_OK,
			"python: functions that catch what stops them"))
		||(! is_status(f->ctx, ugly_rt_eval(f->ctx, f->rt, "_catch", 6, UGLY_HANDLE, &fn), UGLY_OK, "  ... _catch"))){
		return ;
	}
	ugly_status st = interrupted_fn(f, fn.as.h, NULL, 0, 1, 1, &out) ;
	if (is_status(f->ctx, st, UGLY_OK, "  ... its loop interrupted, it returns: a caught interruption is over")){
		is_str(sval(&out), "keyboard", "  ... and it was KeyboardInterrupt, which except Exception doesn't catch") ;
		ugly_val_release(f->ctx, &out) ;
	}
	ugly_val_release(f->ctx, &fn) ;
	if (is_status(f->ctx, ugly_rt_eval(f->ctx, f->rt, "_fin", 4, UGLY_BOOL, &out), UGLY_OK, "  ... its finally")){
		ok(out.as.b, "  ... ran") ;
	}
	still_works(f, "  ... and the runtime works afterwards") ;

	ugly_handle once ;
	if ((ugly_callable_new(f->ctx, cb_self_once, NULL, NULL, &once) != UGLY_OK)
		||(! is_status(f->ctx, ugly_rt_eval(f->ctx, f->rt, "_caller", 7, UGLY_HANDLE, &fn), UGLY_OK, "  ... _caller"))){
		return ;
	}
	self_calls = self_found = 0 ;
	ugly_val arg = ugly_hval(once) ;
	st = ugly_call(f->ctx, fn.as.h, &arg, 1, UGLY_ANY, &out) ;
	if (is_status(f->ctx, st, UGLY_OK, "  ... f interrupting in its first call, the second is refused, which it catches")){
		is_str(sval(&out), "keyboard", "  ... as KeyboardInterrupt, not as an ugly.Error") ;
		ugly_val_release(f->ctx, &out) ;
	}
	is_int(self_calls, 1, "  ... and the second call didn't run") ;
	ugly_val_release(f->ctx, &fn) ;
	ugly_release(f->ctx, once) ;
	still_works(f, "  ... and the runtime works afterwards") ;
}


/*
 * Haskell's own: the interruption is UserInterrupt, an asynchronous
 * exception: finally runs, try catches it, and it is then over. A call out
 * the core refused is UserInterrupt too, not a ForeignError.
 */
static void haskell_catches(fixture *f){
	ugly_val fn, out ;
	if (! is_status(f->ctx, ugly_get_member(f->ctx, f->mod, "spin_caught", UGLY_HANDLE, &fn), UGLY_OK,
			"haskell: a function that catches what stops it")){
		return ;
	}
	ugly_status st = interrupted_fn(f, fn.as.h, NULL, 0, 1, 1, &out) ;
	if (is_status(f->ctx, st, UGLY_OK, "  ... its loop interrupted, it returns: a caught interruption is over")){
		is_str(sval(&out), "UserInterrupt, finally ran", "  ... and it was UserInterrupt, after its finally") ;
		ugly_val_release(f->ctx, &out) ;
	}
	ugly_val_release(f->ctx, &fn) ;
	still_works(f, "  ... and the runtime works afterwards") ;

	ugly_handle once ;
	if ((ugly_callable_new(f->ctx, cb_self_once, NULL, NULL, &once) != UGLY_OK)
		||(! is_status(f->ctx, ugly_get_member(f->ctx, f->mod, "call_caught", UGLY_HANDLE, &fn), UGLY_OK,
			"  ... call_caught"))){
		return ;
	}
	self_calls = self_found = 0 ;
	ugly_val arg = ugly_hval(once) ;
	st = ugly_call(f->ctx, fn.as.h, &arg, 1, UGLY_ANY, &out) ;
	if (is_status(f->ctx, st, UGLY_OK, "  ... f interrupting in its first call, the second is refused, which it catches")){
		is_str(sval(&out), "UserInterrupt", "  ... as UserInterrupt, not as a ForeignError") ;
		ugly_val_release(f->ctx, &out) ;
	}
	is_int(self_calls, 1, "  ... and the second call didn't run") ;
	ugly_val_release(f->ctx, &fn) ;
	ugly_release(f->ctx, once) ;
	still_works(f, "  ... and the runtime works afterwards") ;
}


/*
 * Perl's own: eval catches the interruption, which is then over, and reads
 * it as an Ugly::Error; one it dies with again is still an interruption.
 */
static void perl_catches(fixture *f){
	static const char catches[] =
		"sub { my $ok = eval { while (1) { } ; 1 } ; my $e = $@ ; "
		"join(' ', ($ok ? 'ok' : 'died'), (Ugly::is_error($e) ? 1 : 0), $e->interrupted, $e->type, $e->language) }" ;
	static const char again[] =
		"sub { eval { while (1) { } } ; my $e = $@ ; die $e }" ;
	ugly_val fn, out ;
	if (! is_status(f->ctx, ugly_rt_eval(f->ctx, f->rt, catches, sizeof(catches) - 1, UGLY_HANDLE, &fn), UGLY_OK,
		"perl5: a sub that catches what stops its loop")){
		return ;
	}
	ugly_status st = interrupted_fn(f, fn.as.h, NULL, 0, 1, 0, &out) ;
	if (is_status(f->ctx, st, UGLY_OK, "  ... interrupted, it returns: a caught interruption is over")){
		is_str(sval(&out), "died 1 1 Interrupted perl5", "  ... and it caught an Ugly::Error with ->interrupted, of type Interrupted") ;
		ugly_val_release(f->ctx, &out) ;
	}
	ugly_val_release(f->ctx, &fn) ;
	still_works(f, "  ... and the runtime works afterwards") ;

	if (! is_status(f->ctx, ugly_rt_eval(f->ctx, f->rt, again, sizeof(again) - 1, UGLY_HANDLE, &fn), UGLY_OK,
		"perl5: a sub that dies again with what it caught")){
		return ;
	}
	st = interrupted_fn(f, fn.as.h, NULL, 0, 1, 1, NULL) ;
	was_interrupted(f, st, "  ... interrupted from another thread: still UGLY_ERR_INTERRUPTED") ;
	ugly_val_release(f->ctx, &fn) ;
	still_works(f, "  ... and the runtime works afterwards") ;
}


/*
 * Two threads in one runtime (UGLY_CAP_ANY_THREAD), each in spin(): an
 * interrupt stops the thread whose ctx it names, and the other runs on.
 */
typedef struct {
	fixture *f ;
	ugly_ctx *ctx ;          /* the thread's own (atomic) */
	int started, done ;      /* in spin_after's f(); returned (atomic) */
	int release ;            /* the main thread has stopped interrupting it: it may delete its ctx (atomic) */
	ugly_status st, err_st ;
} other ;


static ugly_status cb_started(ugly_ctx *ctx, void *data, const ugly_val *args, size_t nargs, ugly_kind want, ugly_val *out){
	(void)ctx ; (void)args ; (void)nargs ; (void)want ;
	other *o = data ;
	__atomic_store_n(&o->started, 1, __ATOMIC_SEQ_CST) ;
	*out = ugly_null() ;
	return UGLY_OK ;
}


static void *other_spins(void *p){
	other *o = p ;
	ugly_ctx *ctx = NULL ;
	ugly_handle started ;
	ugly_val fn, arg, out ;
	o->st = ugly_ctx_new(&ctx) ;
	if (o->st == UGLY_OK){
		__atomic_store_n(&o->ctx, ctx, __ATOMIC_SEQ_CST) ;
		o->st = ugly_callable_new(ctx, cb_started, o, NULL, &started) ;
		if (o->st == UGLY_OK){
			o->st = ugly_get_member(ctx, o->f->mod, "spin_after", UGLY_HANDLE, &fn) ;
			if (o->st == UGLY_OK){
				arg = ugly_hval(started) ;
				o->st = ugly_call(ctx, fn.as.h, &arg, 1, UGLY_ANY, &out) ;
				const ugly_error *e = ugly_last_error(ctx) ;
				o->err_st = (e != NULL ? ugly_error_status(e) : UGLY_OK) ;
				ugly_release(NULL, fn.as.h) ;
			}
			ugly_release(NULL, started) ;
		}
	}
	__atomic_store_n(&o->done, 1, __ATOMIC_SEQ_CST) ;
	while (! __atomic_load_n(&o->release, __ATOMIC_SEQ_CST)){
		nap(1) ;
	}
	if (ctx != NULL){
		ugly_ctx_delete(ctx) ;
	}
	return NULL ;
}


static void two_threads(fixture *f){
	other o ;
	pthread_t t ;
	memset(&o, 0, sizeof(o)) ;
	o.f = f ;
	pthread_create(&t, NULL, other_spins, &o) ;
	int i ;
	for (i = 0 ; (i < 5000)&&(! __atomic_load_n(&o.started, __ATOMIC_SEQ_CST))&&(! __atomic_load_n(&o.done, __ATOMIC_SEQ_CST)) ; i++){
		nap(1) ;
	}
	if (! ok(__atomic_load_n(&o.started, __ATOMIC_SEQ_CST), "another thread, with its own ctx, is in spin() in the same runtime")){
		__atomic_store_n(&o.release, 1, __ATOMIC_SEQ_CST) ;
		pthread_join(t, NULL) ;
		return ;
	}
	ugly_status st = interrupted_call(f, "spin", NULL, 0, 1, 1) ;
	was_interrupted(f, st, "  ... this thread's spin(), interrupted: stopped") ;
	nap(50) ;
	ok(! __atomic_load_n(&o.done, __ATOMIC_SEQ_CST), "  ... and the other thread's runs on") ;
	still_works(f, "  ... this thread calls into the runtime meanwhile") ;
	int found = 0 ;
	for (i = 0 ; (i < 5000)&&(! __atomic_load_n(&o.done, __ATOMIC_SEQ_CST)) ; i++){
		found += ugly_interrupt(__atomic_load_n(&o.ctx, __ATOMIC_SEQ_CST)) ;
		nap(1) ;
	}
	__atomic_store_n(&o.release, 1, __ATOMIC_SEQ_CST) ;
	pthread_join(t, NULL) ;
	ok(found >= 1, "  ... until its own ctx is interrupted") ;
	ok((o.st == UGLY_ERR_INTERRUPTED)&&(o.err_st == UGLY_ERR_INTERRUPTED), "  ... which stops it: UGLY_ERR_INTERRUPTED there") ;
	still_works(f, "  ... and the runtime works afterwards") ;
}


/* Echoes its argument: what bench(f, n) calls. */
static ugly_status cb_echo(ugly_ctx *ctx, void *data, const ugly_val *args, size_t nargs, ugly_kind want, ugly_val *out){
	(void)ctx ; (void)data ; (void)want ;
	*out = (nargs > 0 ? args[0] : ugly_int(0)) ;
	return UGLY_OK ;
}


/* Any language, from another thread: a loop that calls out is stopped at a call out, if not sooner. */
static void calling_out(fixture *f){
	ugly_handle echo ;
	if (ugly_callable_new(f->ctx, cb_echo, NULL, NULL, &echo) != UGLY_OK){
		ok(0, "a C callable") ;
		return ;
	}
	ugly_val args[2] = { ugly_hval(echo), ugly_int((int64_t)1 << 40) } ;
	ugly_status st = interrupted_call(f, "bench", args, 2, 1, 1) ;
	was_interrupted(f, st, "bench(f, 2^40), interrupted from another thread: stopped, where it calls out at the latest") ;
	still_works(f, "  ... and the runtime works afterwards") ;
	ugly_release(f->ctx, echo) ;
}


/* What a language with UGLY_CAP_INTERRUPT does: its own code stops. */
static void language(fixture *f){
	ugly_ctx *ctx = f->ctx ;
	ugly_val v, args[2] ;
	ugly_status st ;

	int any = (ugly_lang_caps(f->lang) & UGLY_CAP_INTERRUPT_ANY_THREAD) != 0 ;

	/* From a signal handler on the thread that runs the call. */
	st = interrupted_call(f, "spin", NULL, 0, 1, 0) ;
	if (is_status(ctx, st, UGLY_ERR_INTERRUPTED, "spin(), interrupted from a signal handler on its own thread: UGLY_ERR_INTERRUPTED")){
		const ugly_error *e = ugly_last_error(ctx) ;
		ok((e != NULL)&&(ugly_error_status(e) == UGLY_ERR_INTERRUPTED), "  ... and so is the error's status") ;
		is_str(e != NULL ? ugly_error_language(e) : NULL, plugin_name(), "  ... the error is the language's own") ;
	}
	ok(__atomic_load_n(&asked, __ATOMIC_SEQ_CST) >= 1, "  ... ugly_interrupt found the call in progress") ;
	still_works(f, "  ... and the runtime works afterwards") ;

	/* From another thread. */
	if (! any){
		skip("spin(), interrupted from another thread: plugin lacks UGLY_CAP_INTERRUPT_ANY_THREAD") ;
	}
	else {
		st = interrupted_call(f, "spin", NULL, 0, 1, 1) ;
		was_interrupted(f, st, "spin(), interrupted from another thread") ;
		is_int(__atomic_load_n(&asked, __ATOMIC_SEQ_CST), 1, "  ... ugly_interrupt found the call in progress") ;
		still_works(f, "  ... and the runtime works afterwards") ;
	}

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
	st = interrupted_call(f, "apply", args, 2, 0, any) ;
	was_interrupted(f, st, "apply(f, 0), f calling spin(): the interrupt comes out through C and the language") ;
	still_works(f, "  ... and the runtime works afterwards") ;

	/* The language's own loop over its own endless iterator (ugly-repl's sum [1..]). */
	if (fcall(f, f->mod, "naturals", NULL, 0, UGLY_HANDLE, &v) != UGLY_OK){
		skip("sum_iter(naturals()): no naturals()") ;
	}
	else {
		args[0] = v ;
		st = interrupted_call(f, "sum_iter", args, 1, 1, any) ;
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
	calling_out(&f) ;
	if (ugly_lang_caps(f.lang) & UGLY_CAP_INTERRUPT){
		language(&f) ;
		if (strcmp(plugin_name(), "lua") == 0){
			lua_catches(&f) ;
		}
		if (strcmp(plugin_name(), "js") == 0){
			js_cant_catch(&f) ;
		}
		if (strcmp(plugin_name(), "perl5") == 0){
			perl_catches(&f) ;
		}
		if (strcmp(plugin_name(), "haskell") == 0){
			haskell_catches(&f) ;
		}
		if (strcmp(plugin_name(), "python") == 0){
			python_catches(&f) ;
		}
		uint32_t caps = ugly_lang_caps(f.lang) ;
		if ((caps & UGLY_CAP_ANY_THREAD)&&(caps & UGLY_CAP_INTERRUPT_ANY_THREAD)){
			two_threads(&f) ;
		}
		else {
			skip("two threads in one runtime, one interrupted: plugin lacks UGLY_CAP_ANY_THREAD or UGLY_CAP_INTERRUPT_ANY_THREAD") ;
		}
	}
	else {
		skip("a loop of the language's own, interrupted: plugin lacks UGLY_CAP_INTERRUPT") ;
	}

	fx_teardown(&f) ;
	return done_testing() ;
}
