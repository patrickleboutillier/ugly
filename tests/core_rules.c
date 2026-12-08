/*
 * The core's own rules, with no plugin: the "c" language's conversions, and
 * ugly_ctx_thread's ctx against a ctx made later at the same address.
 */
#include <pthread.h>
#include <stdio.h>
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


/* A core list's element, wanted as a DOUBLE: converted only if that's lossless. */
static void as_double(ugly_ctx *ctx, int64_t i, int lossless, const char *what){
	ugly_val item = ugly_int(i), out ;
	ugly_handle l ;
	ugly_list_new(ctx, &item, 1, &l) ;
	ugly_status st = ugly_get_index(ctx, l, 0, UGLY_DOUBLE, &out) ;
	ok(lossless ? ((st == UGLY_OK)&&(out.kind == UGLY_DOUBLE)&&(out.as.d == (double)i)) : (st == UGLY_ERR_TYPE), what) ;
	ugly_release(ctx, l) ;
}


/*
 * A thread whose ugly_ctx_thread ctx it deleted, then made another with
 * ugly_ctx_new (malloc usually gives it the same address). That one is the
 * thread's own: the key's destructor must not delete it at the thread's
 * exit. This program's own key, made after libugly's, checks at exit that
 * it's still there; glibc runs destructors in the order keys were made.
 */
static pthread_key_t mine ;
static ugly_ctx *made ;
static int reused, still_there = -1 ;

static void at_exit_mine(void *p){
	still_there = (ugly_current_ctx() == p) ;
	ugly_ctx_delete(p) ;
}

static void *thread_ctx(void *arg){
	(void)arg ;
	ugly_ctx *a, *b ;
	if (ugly_ctx_thread(&a) != UGLY_OK){
		return NULL ;
	}
	ugly_ctx_delete(a) ;
	if (ugly_ctx_new(&b) != UGLY_OK){
		return NULL ;
	}
	reused = (a == b) ;
	made = b ;
	pthread_setspecific(mine, b) ;
	return NULL ;
}


int main(void){
	ugly_ctx *ctx ;
	if (ugly_ctx_thread(&ctx) != UGLY_OK){     /* makes libugly's key first */
		printf("Bail out! no ctx\n") ;
		return 1 ;
	}

	as_double(ctx, 7, 1, "the \"c\" language's INT 7 as a DOUBLE: 7.0") ;
	as_double(ctx, (1LL << 53), 1, "  ... 2^53: converted") ;
	as_double(ctx, (1LL << 53) + 1, 0, "  ... 2^53 + 1: TYPE (a double can't hold it)") ;
	as_double(ctx, -(1LL << 53) - 1, 0, "  ... -2^53 - 1: TYPE") ;
	as_double(ctx, (1LL << 60), 1, "  ... 2^60: converted (it's exact)") ;
	as_double(ctx, INT64_MAX, 0, "  ... INT64_MAX: TYPE (it would round to 2^63)") ;
	as_double(ctx, INT64_MIN, 1, "  ... INT64_MIN: converted (-2^63 is exact)") ;

	pthread_key_create(&mine, at_exit_mine) ;
	pthread_t t ;
	pthread_create(&t, NULL, thread_ctx, NULL) ;
	pthread_join(t, NULL) ;
	if (reused){
		ok(still_there == 1, "a ctx made where ugly_ctx_thread's was deleted isn't deleted at the thread's exit") ;
	}
	else {
		ok(still_there == 1, "a ctx made after ugly_ctx_thread's was deleted (at another address) is left to its thread") ;
	}
	(void)made ;

	ugly_ctx_delete(ctx) ;
	printf("1..%d\n", n_tests) ;
	return (n_failed ? 1 : 0) ;
}
