/*
 * Attach mode's own rules, from C (TAP), for the language whose host this
 * is built with (UGLY_TEST_ATTACH, <lang>/attach.h): what the conformance
 * groups in attach mode don't reach, because it's about the host's
 * interpreter before the attach, after the detach, and attached twice.
 * The host's code is its header's (A_*), run by attach_run outside UGLY.
 */
#include "conformance.h"


static ugly_status answer(ugly_ctx *ctx, void *data, const ugly_val *args, size_t n, ugly_kind want, ugly_val *out){
	(void)ctx ; (void)data ; (void)args ; (void)n ; (void)want ;
	*out = ugly_int(42) ;
	return UGLY_OK ;
}


/* Host code that runs. */
static void runs(void *native, const char *code, const char *what){
	char msg[512] = "" ;
	if (! ok(attach_run(native, code, msg, sizeof(msg)), "%s", what)){
		diag("  %s", msg) ;
	}
}


/* Host code that must raise the language's error (not crash) while its interpreter is detached. */
static void refused(void *native, const char *code){
	char msg[512] = "" ;
	int ran = attach_run(native, code, msg, sizeof(msg)) ;
	ok(! ran, "after the detach, the host's %s raises", code) ;
	diag("  %s", ran ? "it ran" : msg) ;
}


static int eval_int(ugly_ctx *ctx, ugly_rt *rt, const char *code, int64_t want){
	ugly_val v = ugly_null() ;
	ugly_status st = ugly_rt_eval(ctx, rt, code, strlen(code), UGLY_INT, &v) ;
	return (st == UGLY_OK)&&(v.kind == UGLY_INT)&&(v.as.i == want) ;
}


/* A global of the host's, by name: a member of its globals, or an entry where they are a keyed collection (Python's dict). */
static ugly_status global_get(ugly_ctx *ctx, ugly_handle g, const char *name, ugly_val *out){
	ugly_status st = ugly_get_member(ctx, g, name, UGLY_HANDLE, out) ;
	if (st != UGLY_OK){
		st = ugly_get_entry(ctx, g, ugly_str(name, strlen(name)), UGLY_HANDLE, out) ;
	}
	return st ;
}


static ugly_status global_set(ugly_ctx *ctx, ugly_handle g, const char *name, ugly_val v){
	ugly_status st = ugly_set_member(ctx, g, name, v) ;
	if (st != UGLY_OK){
		st = ugly_set_entry(ctx, g, ugly_str(name, strlen(name)), v) ;
	}
	return st ;
}


int main(void){
	ugly_ctx *ctx ;
	ugly_lang *lang ;
	ugly_rt *rt, *rt2 ;
	ugly_val v ;
	ugly_status st ;
	static const char *const kept[] = { A_REFUSED } ;
	size_t i ;

	attach_start() ;
	if ((ugly_ctx_new(&ctx) != UGLY_OK)||(ugly_lang_load(ctx, plugin_name(), &lang) != UGLY_OK)){
		printf("Bail out! can't load %s\n", plugin_name()) ;
		return 1 ;
	}

	/* The host's interpreter, with something in it before UGLY arrives. */
	void *native = attach_new() ;
	runs(native, A_BEFORE, "the host runs its own code first") ;

	st = ugly_rt_attach(ctx, lang, native, &rt) ;
	is_status(ctx, st, UGLY_OK, "attach to the host's interpreter") ;
	ok(attach_settled(native), "  ... which leaves it as the host had it") ;
	ok(eval_int(ctx, rt, A_SEES, 42), "the attached runtime sees what the host defined") ;
	ugly_handle g ;
	st = ugly_rt_globals(ctx, rt, &g) ;
	is_status(ctx, st, UGLY_OK, "its globals are the host's") ;
	ugly_val a = ugly_int(21), fn ;
	st = global_get(ctx, g, "double", &fn) ;
	is_status(ctx, st, UGLY_OK, "  ... a host function among them") ;
	st = ugly_call(ctx, fn.as.h, &a, 1, UGLY_INT, &v) ;
	ok((st == UGLY_OK)&&(v.as.i == 42), "  ... called through UGLY") ;

	/* The host's own code uses the ugly module and a foreign value, with no binding loaded. */
	ugly_handle cb ;
	ugly_callable_new(ctx, answer, NULL, NULL, &cb) ;
	st = global_set(ctx, g, "answer", ugly_hval(cb)) ;
	is_status(ctx, st, UGLY_OK, "a C callable stored in a host global") ;
	runs(native, A_USE, "host code, run by the host, calls it and loads ugly") ;
	ok(eval_int(ctx, rt, A_AFTER, 42), "  ... and got 42") ;

	/* One runtime per interpreter. */
	st = ugly_rt_attach(ctx, lang, native, &rt2) ;
	is_status(ctx, st, A_TWICE, "attaching to an interpreter that's attached is refused") ;
	if (st == UGLY_OK){
		ugly_rt_delete(ctx, rt2) ;
	}
	ok(eval_int(ctx, rt, A_SEES, 42), "  ... and the first runtime still works") ;
	attach_more(ctx, lang, native) ;

	/* Detach: the interpreter is the host's, and goes on. */
	st = ugly_rt_delete(ctx, rt) ;
	is_status(ctx, st, UGLY_OK, "detach") ;
	ok(attach_settled(native), "  ... which leaves the interpreter as the host had it") ;
	st = ugly_call(ctx, fn.as.h, &a, 1, UGLY_INT, &v) ;
	is_status(ctx, st, UGLY_ERR_STALE_HANDLE, "  ... the handles to its values are stale") ;
	ugly_release(ctx, fn.as.h) ;
	ugly_release(ctx, g) ;
	runs(native, A_CHECK, "the host's interpreter still runs its own code") ;

	/* What the host kept from UGLY is an error to use, not a crash. */
	for (i = 0 ; i < sizeof(kept) / sizeof(kept[0]) ; i++){
		refused(native, kept[i]) ;
	}
	runs(native, A_STILL, "what needs no runtime still answers") ;

	/* Attached again: the same interpreter, a new runtime. */
	st = ugly_rt_attach(ctx, lang, native, &rt) ;
	is_status(ctx, st, UGLY_OK, "attach again to the same interpreter") ;
	ok(eval_int(ctx, rt, A_AFTER_DOUBLED, 84), "  ... and it works") ;
	runs(native, A_AGAIN, "  ... as does the foreign function the host kept") ;
	st = ugly_rt_delete(ctx, rt) ;
	is_status(ctx, st, UGLY_OK, "detach again") ;

	/* The host frees its interpreter: what it kept is released then. */
	ugly_release(ctx, cb) ;
	attach_free(native) ;
	ok(1, "the host frees its interpreter after the detach") ;

	st = ugly_lang_unload(ctx, lang) ;
	is_status(ctx, st, UGLY_OK, "unload") ;
	ugly_ctx_delete(ctx) ;
	attach_stop() ;
	return done_testing() ;
}
