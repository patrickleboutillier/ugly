/*
 * ugly_interrupt from another thread, at every moment of the other's calls:
 * while it enters a runtime, leaves it, deletes it and makes another
 * (likely in the same memory). The plugin's 'interrupt' must only ever be
 * given a live runtime, with that runtime's own state; a call that makes no
 * call out is never failed by it (its language has nothing to poll); and
 * no deletion is refused because an interrupt was looking at the runtime.
 * A test plugin, registered here, checks what it is given.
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

typedef struct native {
	int alive ;          /* atomic */
	ugly_rt *rt ;
	struct native *self ;
} native ;

static native natives[ROUNDS] ;
static int nnatives ;           /* main thread only */
static int wrong ;              /* interrupts given a dead runtime, or another's state (atomic) */
static int told ;               /* interrupts the plugin was given (atomic) */
static ugly_ctx *main_ctx ;

static ugly_status t_rt_new(ugly_ctx *ctx, ugly_rt *rt, void **out){
	(void)ctx ;
	native *n = &natives[nnatives++] ;
	n->self = n ;
	n->rt = rt ;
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
	(void)rt ; (void)ref ;
	sched_yield() ;     /* some time inside, for the interrupt to land in */
	*traits = UGLY_TRAIT_MEMBERS ;
	return ugly_val_set_string(ctx, type_name, "v", 1) ;
}

static void t_release(ugly_rt *rt, void *ref){
	(void)rt ; (void)ref ;
}

static void t_interrupt(ugly_rt *rt, void *p, ugly_ctx *target){
	native *n = p ;
	if ((n == NULL)||(n->rt != rt)||(! __atomic_load_n(&n->alive, __ATOMIC_SEQ_CST))||(target != main_ctx)){
		__atomic_add_fetch(&wrong, 1, __ATOMIC_SEQ_CST) ;
	}
	__atomic_add_fetch(&told, 1, __ATOMIC_SEQ_CST) ;
}

static const ugly_plugin plugin = {
	.abi = UGLY_PLUGIN_ABI,
	.caps = UGLY_CAP_MULTI_RUNTIME | UGLY_CAP_INTERRUPT,
	.name = "racer",
	.rt_new = t_rt_new,
	.rt_delete = t_rt_delete,
	.import = t_import,
	.describe = t_describe,
	.release = t_release,
	.interrupt = t_interrupt,
} ;


static int done, found ;     /* atomic */
static int polite ;

static void *interrupter(void *p){
	(void)p ;
	while (! __atomic_load_n(&done, __ATOMIC_SEQ_CST)){
		if (ugly_interrupt(main_ctx)){
			__atomic_add_fetch(&found, 1, __ATOMIC_SEQ_CST) ;
		}
		if (polite){
			sched_yield() ;
		}
	}
	return NULL ;
}


int main(void){
	ugly_ctx *ctx = NULL ;
	ugly_lang *lang = NULL ;
	setvbuf(stdout, NULL, _IOLBF, 0) ;
	ugly_ctx_new(&ctx) ;
	main_ctx = ctx ;
	ok(ugly_lang_register(ctx, &plugin, &lang) == UGLY_OK, "a test language that is told of interrupts") ;

	int round, rounds = ROUNDS, failed = 0, undeleted = 0 ;
	const char *env = getenv("UGLY_TEST_RACE_ROUNDS") ;
	if ((env != NULL)&&(atoi(env) > 0)&&(atoi(env) < ROUNDS)){
		rounds = atoi(env) ;
		polite = 1 ;
	}
	pthread_t t ;
	pthread_create(&t, NULL, interrupter, NULL) ;
	for (round = 0 ; round < rounds ; round++){
		ugly_rt *rt = NULL ;
		ugly_handle h = UGLY_NO_HANDLE ;
		int i ;
		failed += (ugly_rt_new(ctx, lang, &rt) != UGLY_OK) ;
		failed += (ugly_rt_import(ctx, rt, "v", &h) != UGLY_OK) ;
		for (i = 0 ; i < 4 ; i++){
			uint32_t traits ;
			ugly_val tn ;
			ugly_status st = ugly_describe(ctx, h, &traits, &tn) ;
			failed += (st != UGLY_OK) ;
			ugly_val_release(ctx, &tn) ;
		}
		ugly_release(ctx, h) ;
		undeleted += (ugly_rt_delete(ctx, rt) != UGLY_OK) ;
		/* Until something was interrupted at all: on one core the other thread may not have run yet. */
		if ((round == rounds - 1)&&(__atomic_load_n(&told, __ATOMIC_SEQ_CST) == 0)&&(rounds < 50 * ROUNDS)&&(nnatives < ROUNDS - 1)){
			rounds++ ;
			sched_yield() ;
		}
	}
	__atomic_store_n(&done, 1, __ATOMIC_SEQ_CST) ;
	pthread_join(t, NULL) ;

	char what[128] ;
	snprintf(what, sizeof(what), "%d runtimes made, called and deleted while another thread interrupts: every call returned",
		round) ;
	ok(failed == 0, what) ;
	if (failed != 0){
		printf("# %d calls failed\n", failed) ;
	}
	ok(undeleted == 0, "  ... every runtime was deleted at the first asking") ;
	ok(told > 0, "  ... the plugin was told of interrupts") ;
	ok(wrong == 0, "  ... each with a live runtime and that runtime's own state") ;
	printf("# %d interrupts found a call, the plugin was told of %d\n", found, told) ;
	if (wrong != 0){
		printf("# %d wrong\n", wrong) ;
	}

	ugly_lang_unload(ctx, lang) ;
	ugly_ctx_delete(ctx) ;
	printf("1..%d\n", n_tests) ;
	return n_failed != 0 ;
}
