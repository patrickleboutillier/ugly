/*
 * The Java plugin's own rules, from C (TAP): what the conformance suite
 * doesn't reach because only Java has it, or only C can send it.
 */
#include <pthread.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <time.h>

#include "ugly.h"

static ugly_ctx *ctx ;
static ugly_rt *rt ;
static int count = 0, failures = 0 ;

static void ok(int cond, const char *what){
	count++ ;
	if (! cond){
		failures++ ;
	}
	printf("%s %d - %s\n", (cond ? "ok" : "not ok"), count, what) ;
}

static void need(ugly_status st, const char *what){
	if (st != UGLY_OK){
		const ugly_error *e = ugly_last_error(ctx) ;
		printf("Bail out! %s: %s\n", what, e ? ugly_error_message(e) : "?") ;
		exit(1) ;
	}
}

static ugly_handle member(ugly_handle h, const char *name){
	ugly_val v ;
	need(ugly_get_member(ctx, h, name, UGLY_HANDLE, &v), name) ;
	return v.as.h ;
}

static int64_t java_threads(ugly_handle mx){
	ugly_val v ;
	need(ugly_invoke(ctx, mx, "getThreadCount", NULL, 0, UGLY_INT, &v), "getThreadCount") ;
	return v.as.i ;
}

static ugly_handle echo ;
static volatile int late_called = 0 ;

static ugly_status late_fn(ugly_ctx *c, void *data, const ugly_val *args, size_t nargs, ugly_kind want, ugly_val *out){
	(void)c ; (void)data ; (void)args ; (void)nargs ; (void)want ;
	late_called = 1 ;
	*out = ugly_null() ;
	return UGLY_OK ;
}

static void *call_java(void *arg){
	(void)arg ;
	ugly_ctx *mine ;
	ugly_val v, x = ugly_int(7) ;
	if (ugly_ctx_thread(&mine) == UGLY_OK){
		ugly_call(mine, echo, &x, 1, UGLY_INT, &v) ;
	}
	return NULL ;
}

int main(void){
	ugly_lang *lang ;
	ugly_handle mod ;
	need(ugly_ctx_new(&ctx), "ctx") ;
	need(ugly_lang_load(ctx, "java", &lang), "load java") ;
	need(ugly_rt_new(ctx, lang, &rt), "runtime") ;
	need(ugly_rt_import(ctx, rt, "conformance", &mod), "import conformance") ;
	echo = member(mod, "echo") ;
	ugly_val v ;

	/* Strings: strict UTF-8 going in. */
	static const struct { const char *s ; size_t len ; const char *what ; } bad[] = {
		{ "\xc0\xaf", 2, "an overlong form" },
		{ "\xed\xa0\x80", 3, "an encoded surrogate" },
		{ "\xf4\x90\x80\x80", 4, "a code point past U+10FFFF" },
	} ;
	for (size_t i = 0 ; i < sizeof(bad) / sizeof(bad[0]) ; i++){
		ugly_val s = ugly_str(bad[i].s, bad[i].len) ;
		char what[96] ;
		snprintf(what, sizeof(what), "a string with %s is refused (TYPE)", bad[i].what) ;
		ok(ugly_call(ctx, echo, &s, 1, UGLY_ANY, &v) == UGLY_ERR_TYPE, what) ;
	}
	ugly_val emoji = ugly_str("\xf0\x9f\x98\x80 \xf4\x8f\xbf\xbf", 9) ;
	ok((ugly_call(ctx, echo, &emoji, 1, UGLY_STRING, &v) == UGLY_OK)&&(v.as.str.len == 9)
		&&(memcmp(v.as.str.ptr, emoji.as.str.ptr, 9) == 0), "U+1F600 and U+10FFFF go to Java and back") ;
	ugly_val_release(ctx, &v) ;

	/* An empty member name isn't found (the bean getter's capitalizing raised). */
	ugly_val c ;
	need(ugly_call(ctx, member(mod, "make_counter"), NULL, 0, UGLY_HANDLE, &c), "make_counter") ;
	ok(ugly_get_member(ctx, c.as.h, "", UGLY_ANY, &v) == UGLY_ERR_NOT_FOUND, "an empty member name is NOT_FOUND") ;

	/*
	 * CALLABLE is a function: a lambda (whatever its interface), or a class
	 * implementing a @FunctionalInterface. Not any one-method interface:
	 * System.out is Closeable, a File Comparable.
	 */
	uint32_t traits ;
	ugly_val tn ;
	ugly_handle sys, sysout, file, fn ;
	need(ugly_rt_import(ctx, rt, "java.lang.System", &sys), "System") ;
	sysout = member(sys, "out") ;
	need(ugly_describe(ctx, sysout, &traits, &tn), "describe System.out") ;
	ugly_val_release(ctx, &tn) ;
	ok((traits & UGLY_TRAIT_MEMBERS)&&(! (traits & UGLY_TRAIT_CALLABLE)), "System.out (Closeable) isn't callable") ;
	ok(ugly_call(ctx, sysout, NULL, 0, UGLY_ANY, &v) == UGLY_ERR_NOT_CAPABLE, "  ... and calling it is refused, not close()") ;
	need(ugly_rt_import(ctx, rt, "java.io.File", &v.as.h), "File") ;
	ugly_val name = ugly_str("x", 1) ;
	need(ugly_new(ctx, v.as.h, &name, 1, &file), "new File") ;
	ugly_release(ctx, v.as.h) ;
	need(ugly_describe(ctx, file, &traits, &tn), "describe a File") ;
	ugly_val_release(ctx, &tn) ;
	ok(! (traits & UGLY_TRAIT_CALLABLE), "a File (Comparable) isn't callable") ;
	need(ugly_call(ctx, member(mod, "stepper"), NULL, 0, UGLY_HANDLE, &v), "stepper") ;
	fn = v.as.h ;
	ugly_val n41 = ugly_int(41) ;
	ok((ugly_call(ctx, fn, &n41, 1, UGLY_INT, &v) == UGLY_OK)&&(v.as.i == 42),
		"a lambda for an interface without @FunctionalInterface is callable") ;
	ugly_release(ctx, fn) ;
	ugly_release(ctx, file) ;
	ugly_release(ctx, sysout) ;
	ugly_release(ctx, sys) ;

	/* A batch whose conversion fails: the values after it, then the iterator's error, are the next batch's. */
	ugly_handle list, it ;
	ugly_val l ;
	need(ugly_rt_import(ctx, rt, "java.util.ArrayList", &list), "ArrayList") ;
	need(ugly_new(ctx, list, NULL, 0, &l.as.h), "new ArrayList") ;
	ugly_val items[] = { ugly_int(1), ugly_str("two", 3), ugly_int(3) } ;
	for (int i = 0 ; i < 3 ; i++){
		need(ugly_invoke(ctx, l.as.h, "add", &items[i], 1, UGLY_ANY, &v), "add") ;
	}
	need(ugly_iter(ctx, l.as.h, &it), "iter") ;
	ugly_val out[4] ;
	size_t got = 0 ;
	ok((ugly_next(ctx, it, UGLY_INT, out, 4, &got) == UGLY_ERR_TYPE)&&(got == 1)&&(out[0].as.i == 1),
		"a batch of ints from [1, \"two\", 3]: 1, then TYPE") ;
	ok((ugly_next(ctx, it, UGLY_INT, out, 4, &got) == UGLY_OK)&&(got == 1)&&(out[0].as.i == 3),
		"  ... then 3, which the first batch had taken") ;
	ok((ugly_next(ctx, it, UGLY_INT, out, 4, &got) == UGLY_OK)&&(got == 0), "  ... then the end") ;
	ugly_release(ctx, it) ;

	ugly_val two = ugly_int(2) ;
	need(ugly_call(ctx, member(mod, "fail_after"), &two, 1, UGLY_HANDLE, &v), "fail_after") ;
	it = v.as.h ;
	ok((ugly_next(ctx, it, UGLY_STRING, out, 4, &got) == UGLY_ERR_TYPE)&&(got == 0),
		"fail_after(2) as strings: TYPE at 0") ;
	ugly_status st = ugly_next(ctx, it, UGLY_INT, out, 4, &got) ;
	const ugly_error *e = ugly_last_error(ctx) ;
	ok((st == UGLY_ERR_RAISED)&&(got == 1)&&(out[0].as.i == 1)&&(e != NULL)
		&&(strcmp(ugly_error_type(e), "ConformanceError") == 0),
		"  ... then 1 and the iterator's own error, as one at a time") ;
	ugly_release(ctx, it) ;

	/* A thread the plugin attached to the JVM is detached when it ends. */
	ugly_handle mf ;
	need(ugly_rt_import(ctx, rt, "java.lang.management.ManagementFactory", &mf), "ManagementFactory") ;
	need(ugly_invoke(ctx, mf, "getThreadMXBean", NULL, 0, UGLY_HANDLE, &v), "getThreadMXBean") ;
	ugly_handle mx = v.as.h ;
	int64_t before = java_threads(mx) ;
	for (int i = 0 ; i < 3 ; i++){
		pthread_t t ;
		pthread_create(&t, NULL, call_java, NULL) ;
		pthread_join(t, NULL) ;
	}
	int64_t after = java_threads(mx) ;
	char what[96] ;
	snprintf(what, sizeof(what), "three threads that called Java and ended are detached: %lld then %lld",
		(long long)before, (long long)after) ;
	ok(after == before, what) ;

	/*
	 * Last, since it deletes the runtime: a Java thread that calls a foreign
	 * callable after that is refused (IllegalStateException, in that thread),
	 * even with an argument that fails to convert (which needs a runtime to
	 * fail in).
	 */
	ugly_handle late ;
	need(ugly_callable_new(ctx, late_fn, NULL, NULL, &late), "callable") ;
	ugly_val later[] = { ugly_hval(late), ugly_int(200) } ;
	need(ugly_call(ctx, member(mod, "call_later"), later, 2, UGLY_ANY, &v), "call_later") ;
	ugly_release(ctx, late) ;
	need(ugly_rt_delete(ctx, rt), "delete the runtime") ;
	struct timespec wait = { 0, 600 * 1000 * 1000 } ;
	nanosleep(&wait, NULL) ;
	ok(late_called == 0, "a Java thread using a foreign value after the runtime was deleted is refused") ;

	printf("1..%d\n", count) ;
	return (failures ? 1 : 0) ;
}
