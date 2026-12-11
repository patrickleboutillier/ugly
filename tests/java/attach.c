/*
 * Attach mode's own rules for Java, from C (TAP): the host's JVM before the
 * attach, after the detach, and attached twice. Java has no globals and no
 * code to run from a string without UGLY's own eval, so this isn't
 * tests/attach.c: the host's own code is JNI calls, and what it keeps of
 * UGLY is in the fixture class (conformance.keep, use_kept).
 */
#include "conformance.h"
#include "java/attach.h"


static ugly_status answer(ugly_ctx *ctx, void *data, const ugly_val *args, size_t n, ugly_kind want, ugly_val *out){
	(void)ctx ; (void)data ; (void)args ; (void)n ; (void)want ;
	*out = ugly_int(42) ;
	return UGLY_OK ;
}


/* The host's own Java, by JNI: System.setProperty(key, value). */
static int host_set(JNIEnv *env, const char *key, const char *value){
	jclass sys = (*env)->FindClass(env, "java/lang/System") ;
	jmethodID set = (*env)->GetStaticMethodID(env, sys, "setProperty", "(Ljava/lang/String;Ljava/lang/String;)Ljava/lang/String;") ;
	jstring k = (*env)->NewStringUTF(env, key), v = (*env)->NewStringUTF(env, value) ;
	jobject old = (*env)->CallStaticObjectMethod(env, sys, set, k, v) ;
	int ran = ! (*env)->ExceptionCheck(env) ;
	(*env)->ExceptionClear(env) ;
	(*env)->DeleteLocalRef(env, old) ;
	(*env)->DeleteLocalRef(env, k) ;
	(*env)->DeleteLocalRef(env, v) ;
	(*env)->DeleteLocalRef(env, sys) ;
	return ran ;
}


/*
 * The host's own Java, by JNI: conformance.use_kept(null), which calls the
 * foreign function the fixture kept. Its long result; -1 with the
 * exception's class name in msg if it threw.
 */
static long host_use_kept(JNIEnv *env, char *msg, size_t size){
	long result = -1 ;
	msg[0] = '\0' ;
	jclass cls = (*env)->FindClass(env, "conformance") ;
	jmethodID use = (cls != NULL ? (*env)->GetStaticMethodID(env, cls, "use_kept", "(Ljava/lang/Object;)Ljava/lang/Object;") : NULL) ;
	jobject r = (use != NULL ? (*env)->CallStaticObjectMethod(env, cls, use, NULL) : NULL) ;
	if ((*env)->ExceptionCheck(env)){
		jthrowable e = (*env)->ExceptionOccurred(env) ;
		(*env)->ExceptionClear(env) ;
		jclass object = (*env)->FindClass(env, "java/lang/Object") ;
		jmethodID to_string = (*env)->GetMethodID(env, object, "toString", "()Ljava/lang/String;") ;
		jstring s = (*env)->CallObjectMethod(env, e, to_string) ;
		if ((*env)->ExceptionCheck(env)){
			(*env)->ExceptionClear(env) ;
		}
		else if (s != NULL){
			const char *m = (*env)->GetStringUTFChars(env, s, NULL) ;
			snprintf(msg, size, "%s", m ? m : "?") ;
			(*env)->ReleaseStringUTFChars(env, s, m) ;
		}
		(*env)->DeleteLocalRef(env, s) ;
		(*env)->DeleteLocalRef(env, object) ;
		(*env)->DeleteLocalRef(env, e) ;
	}
	else if (r != NULL){
		jclass number = (*env)->FindClass(env, "java/lang/Number") ;
		jmethodID long_value = (*env)->GetMethodID(env, number, "longValue", "()J") ;
		result = (long)(*env)->CallLongMethod(env, r, long_value) ;
		(*env)->ExceptionClear(env) ;
		(*env)->DeleteLocalRef(env, number) ;
	}
	(*env)->DeleteLocalRef(env, r) ;
	(*env)->DeleteLocalRef(env, cls) ;
	return result ;
}


/* System.getProperty(key), through UGLY, as an integer. */
static int sees(ugly_ctx *ctx, ugly_rt *rt, const char *key, int64_t want){
	ugly_handle sys ;
	ugly_val k = ugly_str(key, strlen(key)), v = ugly_null() ;
	if (ugly_rt_import(ctx, rt, "java.lang.System", &sys) != UGLY_OK){
		return 0 ;
	}
	ugly_status st = ugly_invoke(ctx, sys, "getProperty", &k, 1, UGLY_STRING, &v) ;
	int same = (st == UGLY_OK)&&(v.kind == UGLY_STRING)&&(strtoll(v.as.str.ptr, NULL, 10) == want) ;
	ugly_val_release(ctx, &v) ;
	ugly_release(ctx, sys) ;
	return same ;
}


int main(void){
	ugly_ctx *ctx ;
	ugly_lang *lang ;
	ugly_rt *rt, *rt2 ;
	ugly_handle mod, cb ;
	ugly_val v ;
	ugly_status st ;
	char msg[512] ;

	/* The host's JVM, with something in it before UGLY arrives. */
	attach_start() ;
	JNIEnv *env = attach_new() ;
	ok(host_set(env, "ugly.test.before", "41"), "the host runs its own Java first") ;

	if ((ugly_ctx_new(&ctx) != UGLY_OK)||(ugly_lang_load(ctx, "java", &lang) != UGLY_OK)){
		const ugly_error *e = ugly_last_error(ctx) ;
		printf("Bail out! can't load java: %s\n", e ? ugly_error_message(e) : "?") ;
		return 1 ;
	}
	st = ugly_rt_attach(ctx, lang, NULL, &rt) ;
	is_status(ctx, st, UGLY_ERR_USAGE, "attaching to no JNIEnv: UGLY_ERR_USAGE") ;
	st = ugly_rt_attach(ctx, lang, env, &rt) ;
	is_status(ctx, st, UGLY_OK, "attach to the host's JVM") ;
	ok(sees(ctx, rt, "ugly.test.before", 41), "the attached runtime sees what the host defined") ;

	/* The host's own Java keeps a foreign function, and calls it with no call from UGLY. */
	st = ugly_rt_import(ctx, rt, "conformance", &mod) ;
	is_status(ctx, st, UGLY_OK, "the fixture class, from the host's class path") ;
	ugly_callable_new(ctx, answer, NULL, NULL, &cb) ;
	ugly_val arg = ugly_hval(cb) ;
	st = ugly_invoke(ctx, mod, "keep", &arg, 1, UGLY_ANY, &v) ;
	is_status(ctx, st, UGLY_OK, "a C callable kept by the host's Java") ;
	ok(host_use_kept(env, msg, sizeof(msg)) == 42, "host code, run by the host, calls it") ;

	/* One runtime per JVM. */
	st = ugly_rt_attach(ctx, lang, env, &rt2) ;
	is_status(ctx, st, UGLY_ERR_NOT_SUPPORTED, "attaching to a JVM that's attached is refused") ;
	if (st == UGLY_OK){
		ugly_rt_delete(ctx, rt2) ;
	}
	ok(sees(ctx, rt, "ugly.test.before", 41), "  ... and the first runtime still works") ;

	/* Detach: the JVM is the host's, and goes on. */
	st = ugly_rt_delete(ctx, rt) ;
	is_status(ctx, st, UGLY_OK, "detach") ;
	st = ugly_get_member(ctx, mod, "keep", UGLY_HANDLE, &v) ;
	is_status(ctx, st, UGLY_ERR_STALE_HANDLE, "  ... the handles to its values are stale") ;
	ugly_release(ctx, mod) ;
	ok(host_set(env, "ugly.test.after", "42"), "the host's JVM still runs its own code") ;

	/* What the host kept from UGLY is an exception to use, not a crash. */
	long r = host_use_kept(env, msg, sizeof(msg)) ;
	ok((r == -1)&&(msg[0] != '\0'), "after the detach, the foreign function the host kept throws") ;
	diag("  %s", msg[0] != '\0' ? msg : "it ran") ;

	/* Attached again: the same JVM, a new runtime. */
	st = ugly_rt_attach(ctx, lang, env, &rt) ;
	is_status(ctx, st, UGLY_OK, "attach again to the same JVM") ;
	ok(sees(ctx, rt, "ugly.test.after", 42), "  ... and it works") ;
	ok(host_use_kept(env, msg, sizeof(msg)) == 42, "  ... as does the foreign function the host kept") ;
	st = ugly_rt_delete(ctx, rt) ;
	is_status(ctx, st, UGLY_OK, "detach again") ;

	ugly_release(ctx, cb) ;
	st = ugly_lang_unload(ctx, lang) ;
	is_status(ctx, st, UGLY_OK, "unload") ;
	ugly_ctx_delete(ctx) ;
	attach_stop() ;
	return done_testing() ;
}
