/*
 * Deleting a runtime that any thread may enter while other threads are
 * using its handles: a thread that looked a handle up just before the
 * deletion must get a stale handle, never enter the runtime's freed
 * struct, and never reach a runtime made since in its place (the struct's
 * memory, reused) with the old runtime's value. A test plugin, registered
 * here, checks that every value it is given belongs to the runtime it is
 * given with, and is alive.
 */
#include <pthread.h>
#include <sched.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

#include "ugly_plugin.h"

static int n_tests = 0, n_failed = 0 ;

static void ok(int good, const char *what){
	n_tests++ ;
	if (! good){
		n_failed++ ;
	}
	printf("%s %d - %s\n", good ? "ok" : "not ok", n_tests, what) ;
}


/* A runtime's native state, and its one value: never freed, so a wrong call is seen, not a crash. */
#define ROUNDS 20000       /* fewer with UGLY_TEST_RACE_ROUNDS (valgrind, which runs one thread at a time) */
#define NATIVES (2 * ROUNDS)

typedef struct native {
	int alive ;          /* atomic */
	struct native *self ;     /* the value: points back at its runtime */
} native ;

static native natives[NATIVES] ;
static int nnatives ;           /* main thread only */
static int wrong ;              /* calls with a value that isn't the runtime's, or is dead (atomic) */

static ugly_status t_rt_new(ugly_ctx *ctx, ugly_rt *rt, void **out){
	(void)ctx ; (void)rt ;
	native *n = &natives[nnatives++] ;
	n->self = n ;
	__atomic_store_n(&n->alive, 1, __ATOMIC_SEQ_CST) ;
	*out = n ;
	return UGLY_OK ;
}

static ugly_status t_rt_delete(ugly_ctx *ctx, ugly_rt *rt, void *n){
	(void)ctx ; (void)rt ;
	__atomic_store_n(&((native *)n)->alive, 0, __ATOMIC_SEQ_CST) ;
	return UGLY_OK ;
}

static ugly_status t_import(ugly_ctx *ctx, ugly_rt *rt, const char *name, ugly_val *out){
	(void)name ;
	native *n = ugly_rt_native(rt) ;
	ugly_handle h = UGLY_NO_HANDLE ;
	ugly_status st = ugly_export(ctx, rt, &n->self, (uintptr_t)n, &h) ;
	if (st == UGLY_OK){
		*out = ugly_hval(h) ;
	}
	return st ;
}

static ugly_status t_describe(ugly_ctx *ctx, ugly_rt *rt, void *ref, uint32_t *traits, ugly_val *type_name){
	native *n = *(native **)ref ;
	if ((n != ugly_rt_native(rt))||(! __atomic_load_n(&n->alive, __ATOMIC_SEQ_CST))){
		__atomic_add_fetch(&wrong, 1, __ATOMIC_SEQ_CST) ;
	}
	*traits = UGLY_TRAIT_MEMBERS ;
	return ugly_val_set_string(ctx, type_name, "v", 1) ;
}

static void t_release(ugly_rt *rt, void *ref){
	(void)rt ; (void)ref ;
}

static const ugly_plugin plugin = {
	.abi = UGLY_PLUGIN_ABI,
	.caps = UGLY_CAP_ANY_THREAD | UGLY_CAP_MULTI_RUNTIME,
	.name = "racer",
	.rt_new = t_rt_new,
	.rt_delete = t_rt_delete,
	.import = t_import,
	.describe = t_describe,
	.release = t_release,
} ;


#define READERS 4

static ugly_handle current ;     /* the handle the readers use (atomic) */
static int done, calls ;         /* atomic */
static int bad_status ;          /* a status other than OK or STALE_HANDLE (atomic) */
static int polite ;              /* yield after each call: valgrind's scheduler lets a spinning thread starve the others */

static void *reader(void *p){
	(void)p ;
	ugly_ctx *ctx = NULL ;
	ugly_ctx_new(&ctx) ;
	while (! __atomic_load_n(&done, __ATOMIC_SEQ_CST)){
		uint32_t traits ;
		ugly_val tn ;
		ugly_status st = ugly_describe(ctx, __atomic_load_n(&current, __ATOMIC_SEQ_CST), &traits, &tn) ;
		if (st == UGLY_OK){
			ugly_val_release(ctx, &tn) ;
		}
		else if (st != UGLY_ERR_STALE_HANDLE){
			__atomic_add_fetch(&bad_status, 1, __ATOMIC_SEQ_CST) ;
		}
		__atomic_add_fetch(&calls, 1, __ATOMIC_SEQ_CST) ;
		if (polite){
			sched_yield() ;
		}
	}
	ugly_ctx_delete(ctx) ;
	return NULL ;
}


/* Deletes rt, waiting out the readers inside it (IN_USE). */
static int delete_rt(ugly_ctx *ctx, ugly_rt *rt){
	int tries ;
	for (tries = 0 ; tries < 1000000 ; tries++){
		ugly_status st = ugly_rt_delete(ctx, rt) ;
		if (st == UGLY_OK){
			return 1 ;
		}
		if (st != UGLY_ERR_IN_USE){
			return 0 ;
		}
		sched_yield() ;
	}
	return 0 ;
}


int main(void){
	ugly_ctx *ctx = NULL ;
	ugly_lang *lang = NULL ;
	setvbuf(stdout, NULL, _IOLBF, 0) ;
	ugly_ctx_new(&ctx) ;
	ok(ugly_lang_register(ctx, &plugin, &lang) == UGLY_OK, "a test language: any thread, several runtimes") ;

	int round, deleted = 1, rounds = ROUNDS ;
	const char *env = getenv("UGLY_TEST_RACE_ROUNDS") ;
	if ((env != NULL)&&(atoi(env) > 0)&&(atoi(env) < ROUNDS)){
		rounds = atoi(env) ;
		polite = 1 ;
	}
	pthread_t t[READERS] ;
	long i ;
	for (i = 0 ; i < READERS ; i++){
		pthread_create(&t[i], NULL, reader, NULL) ;
	}
	for (round = 0 ; (round < rounds)&&deleted ; round++){
		ugly_rt *rt = NULL, *next = NULL ;
		ugly_handle h = UGLY_NO_HANDLE, h2 = UGLY_NO_HANDLE ;
		ugly_rt_new(ctx, lang, &rt) ;
		ugly_rt_import(ctx, rt, "v", &h) ;
		__atomic_store_n(&current, h, __ATOMIC_SEQ_CST) ;
		int seen = __atomic_load_n(&calls, __ATOMIC_SEQ_CST) ;
		while (__atomic_load_n(&calls, __ATOMIC_SEQ_CST) < seen + READERS){
			sched_yield() ;
		}
		/* Deleted while the readers use h, then a new runtime at once, likely in the same memory. */
		deleted = delete_rt(ctx, rt) ;
		ugly_rt_new(ctx, lang, &next) ;
		ugly_rt_import(ctx, next, "v", &h2) ;
		seen = __atomic_load_n(&calls, __ATOMIC_SEQ_CST) ;
		while (__atomic_load_n(&calls, __ATOMIC_SEQ_CST) < seen + READERS){
			sched_yield() ;
		}
		deleted &= delete_rt(ctx, next) ;
	}
	__atomic_store_n(&done, 1, __ATOMIC_SEQ_CST) ;
	for (i = 0 ; i < READERS ; i++){
		pthread_join(t[i], NULL) ;
	}

	char what[96] ;
	snprintf(what, sizeof(what), "%d times: a runtime deleted while %d threads call into it, once they're out",
		rounds, READERS) ;
	ok(deleted, what) ;
	ok(wrong == 0, "  ... and no call reached a runtime with a value that isn't its own, or a dead one") ;
	if (wrong != 0){
		printf("# %d such calls, in %d\n", wrong, calls) ;
	}
	ok(bad_status == 0, "  ... and a call that came too late got a stale handle") ;

	ugly_lang_unload(ctx, lang) ;
	ugly_ctx_delete(ctx) ;
	printf("1..%d\n", n_tests) ;
	return n_failed != 0 ;
}
