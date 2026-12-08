/*
 * The binding: a Haskell program as the host. This is haskell.c again, in
 * binding mode, compiled by ghc into libugly_hs.so (the package 'ugly'), so
 * a program built with -package ugly has it: Ugly.withUgly registers this
 * plugin as "haskell" (ugly_lang_register: no ugly_haskell.so, whose
 * libugly_rts.so would start a second RTS) and attaches to the program's
 * own RTS. Values the program passes to other languages are then boxes in
 * that runtime, and they can call back into the program.
 */
#define UGLY_BINDING
#include "haskell.c"

extern void ugly_hs_set_attached(ugly_rt *rt) ;        /* glue.c */

#include <pthread.h>

/*
 * withUgly may run on several threads at once. The thread that attached
 * owns the attachment (its ctx); b_depth counts every thread's withUgly,
 * t_depth this thread's. The attaching thread's outermost withUgly waits
 * for the others to end (b_left), then detaches. All under b_lock.
 */
static pthread_mutex_t b_lock = PTHREAD_MUTEX_INITIALIZER ;
static pthread_cond_t b_left = PTHREAD_COND_INITIALIZER ;
static pthread_t b_thread ;
static ugly_ctx *b_ctx ;
static ugly_lang *b_lang ;
static ugly_rt *b_rt ;
static int b_owns_ctx, b_depth ;
static _Thread_local int t_depth ;
static _Thread_local char b_error[512] ;

/* Undoes what attach did, on the attaching thread. */
static void binding_teardown(void){
	ugly_hs_set_attached(NULL) ;
	if (b_rt != NULL){
		ugly_rt_delete(b_ctx, b_rt) ;
		b_rt = NULL ;
	}
	if (b_lang != NULL){
		ugly_lang_unload(b_ctx, b_lang) ;
		b_lang = NULL ;
	}
	if (b_owns_ctx){
		ugly_ctx_delete(b_ctx) ;      /* also deletes the runtimes ugly_rt_get made for it */
		b_owns_ctx = 0 ;
	}
	b_ctx = NULL ;
}

/*
 * Ugly.withUgly, on entry: attaches once (nested uses count). Returns
 * UGLY_OK, or a status with ugly_hs_binding_error() saying why.
 */
static ugly_status attach_here(void){
	b_ctx = ugly_current_ctx() ;
	if (b_ctx == NULL){
		ugly_status st = ugly_ctx_new(&b_ctx) ;
		if (st != UGLY_OK){
			snprintf(b_error, sizeof b_error, "can't create a ctx on this thread") ;
			return st ;
		}
		b_owns_ctx = 1 ;
	}
	ugly_status st = ugly_lang_register(b_ctx, &plugin, &b_lang) ;
	if (st == UGLY_OK){
		st = ugly_rt_attach(b_ctx, b_lang, NULL, &b_rt) ;
	}
	if (st != UGLY_OK){
		const ugly_error *e = ugly_last_error(b_ctx) ;
		snprintf(b_error, sizeof b_error, "%s", e != NULL ? ugly_error_message(e) : "can't attach") ;
		binding_teardown() ;
		return st ;
	}
	b_thread = pthread_self() ;
	ugly_hs_set_attached(b_rt) ;
	return UGLY_OK ;
}

ugly_status ugly_hs_binding_attach(void){
	ugly_status st = UGLY_OK ;
	pthread_mutex_lock(&b_lock) ;
	if (b_depth == 0){
		st = attach_here() ;
	}
	if (st == UGLY_OK){
		b_depth++ ;
		t_depth++ ;
	}
	pthread_mutex_unlock(&b_lock) ;
	return st ;
}

const char *ugly_hs_binding_error(void){
	return b_error ;
}

/*
 * Ugly.withUgly, on exit. The attaching thread's outermost one waits until
 * no other thread is inside withUgly, then detaches; the others only leave.
 */
void ugly_hs_binding_detach(void){
	pthread_mutex_lock(&b_lock) ;
	if (t_depth > 0){
		t_depth-- ;
		b_depth-- ;
		if ((t_depth == 0)&&(pthread_equal(b_thread, pthread_self()))){
			while (b_depth > 0){
				pthread_cond_wait(&b_left, &b_lock) ;
			}
			binding_teardown() ;
		}
		else {
			pthread_cond_broadcast(&b_left) ;     /* the attaching thread may be waiting for us */
		}
	}
	pthread_mutex_unlock(&b_lock) ;
}
