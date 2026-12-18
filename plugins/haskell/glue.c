/*
 * C helpers for the Haskell side, compiled by ghc into libugly_hs.so: they
 * read and write ugly_val, so the Haskell code never depends on its layout,
 * and keep the Haskell runtime of the current entry. The status and kind
 * values Haskell mirrors (Ugly.Native) are pinned here.
 */
#include <errno.h>
#include <fcntl.h>
#include <stdlib.h>
#include <unistd.h>

#include "ugly_plugin.h"

_Static_assert(UGLY_OK == 0 && UGLY_ERR_RAISED == 1 && UGLY_ERR_TYPE == 2 && UGLY_ERR_NOT_FOUND == 3
	&& UGLY_ERR_NOT_CAPABLE == 4 && UGLY_ERR_STALE_HANDLE == 5 && UGLY_ERR_NOT_SUPPORTED == 9 && UGLY_ERR_NOT_IMPLEMENTED == 10
	&& UGLY_ERR_NOMEM == 12 && UGLY_ERR_INTERNAL == 13 && UGLY_ERR_INTERRUPTED == 14, "Ugly.Native's statuses") ;
_Static_assert(UGLY_ANY == 0 && UGLY_NULL == 1 && UGLY_BOOL == 2 && UGLY_INT == 3 && UGLY_DOUBLE == 4
	&& UGLY_STRING == 5 && UGLY_BYTES == 6 && UGLY_HANDLE == 7, "Ugly.Native's kinds") ;
_Static_assert(UGLY_TRAIT_MEMBERS == 1 && UGLY_TRAIT_ELEMENTS == 2 && UGLY_TRAIT_CALLABLE == 4
	&& UGLY_TRAIT_INSTANTIABLE == 8 && UGLY_TRAIT_FIXED_SIZE == 16 && UGLY_TRAIT_ITERABLE == 32
	&& UGLY_TRAIT_ENTRIES == 64, "Ugly.Native's traits") ;


void ugly_hs_set_null(ugly_val *v){
	*v = ugly_null() ;
}

void ugly_hs_set_bool(ugly_val *v, int b){
	*v = ugly_bool(b != 0) ;
}

void ugly_hs_set_int(ugly_val *v, int64_t i){
	*v = ugly_int(i) ;
}

void ugly_hs_set_double(ugly_val *v, double d){
	*v = ugly_double(d) ;
}

void ugly_hs_set_handle(ugly_val *v, ugly_handle h){
	*v = ugly_hval(h) ;
}


/* member_names: the names, as a core list of strings. */
ugly_status ugly_hs_names(ugly_ctx *ctx, const char *const *names, const size_t *lens, size_t n,
	ugly_handle *out){
	ugly_val *items = malloc((n > 0 ? n : 1) * sizeof *items) ;
	if (items == NULL){
		return UGLY_ERR_NOMEM ;
	}
	for (size_t i = 0 ; i < n ; i++){
		items[i] = ugly_str(names[i], lens[i]) ;
	}
	ugly_status st = ugly_list_new(ctx, items, n, out) ;
	free(items) ;
	return st ;
}


/* Reading arguments: argument i, and its parts. */
const ugly_val *ugly_hs_arg(const ugly_val *args, size_t i){
	return &args[i] ;
}

int ugly_hs_kind(const ugly_val *v){
	return (int)v->kind ;
}

int ugly_hs_bool(const ugly_val *v){
	return v->as.b ? 1 : 0 ;
}

int64_t ugly_hs_int(const ugly_val *v){
	return v->as.i ;
}

double ugly_hs_double(const ugly_val *v){
	return v->as.d ;
}

/* A string's or bytes' pointer and length. */
const char *ugly_hs_ptr(const ugly_val *v){
	return v->kind == UGLY_BYTES ? (const char *)v->as.bytes.ptr : v->as.str.ptr ;
}

size_t ugly_hs_len(const ugly_val *v){
	return v->kind == UGLY_BYTES ? v->as.bytes.len : v->as.str.len ;
}

ugly_handle ugly_hs_handle(const ugly_val *v){
	return v->as.h ;
}


/*
 * Haskell calling out (Ugly.Marshal). Each entry point from the core runs as
 * a bound thread on the caller's OS thread, so the Haskell runtime it runs
 * for is a per-thread value: entries set it, nested ones restore it. Code
 * running outside any entry (a thread of Haskell's own) has none, and can't
 * turn a handle into a box of a runtime.
 */
static _Thread_local ugly_rt *current_rt ;

/*
 * The binding's runtime (binding.c): the program's own, for its code outside
 * any entry (its main, its threads). It's any-thread, like every Haskell
 * runtime.
 */
static ugly_rt *_Atomic attached_rt ;

void ugly_hs_set_attached(ugly_rt *rt){
	attached_rt = rt ;
}

ugly_rt *ugly_hs_enter(ugly_rt *rt){
	ugly_rt *before = current_rt ;
	current_rt = rt ;
	return before ;
}

void ugly_hs_leave(ugly_rt *before){
	current_rt = before ;
}

ugly_rt *ugly_hs_current_rt(void){
	return current_rt != NULL ? current_rt : attached_rt ;
}

/*
 * The binding's own code (outside any entry) is about to call out: whether
 * to run the releases queued for its runtime first (ugly_hs_drain). They are
 * always queued (any-thread), and a program that only calls out never enters
 * its runtime through the core, where they would otherwise run. Inside an
 * entry, the core has just run them. Two calls, since a release re-enters
 * Haskell (a safe import), and this check is on every call out (unsafe).
 */
int ugly_hs_outside(void){
	return (current_rt == NULL)&&(attached_rt != NULL) ;
}

void ugly_hs_drain(void){
	ugly_rt_drain(attached_rt) ;
}

/*
 * Interruption. The plugin's 'interrupt' (ugly_hs_wake: from any thread or a
 * signal handler) writes the ctx to a pipe that a Haskell thread reads
 * (Ugly.Marshal's waker), which throws to the thread running that ctx's
 * call. Both ends don't block: a full pipe drops a wake, with thousands
 * waiting to be read.
 */
static int wake_r = -1 ;
static int wake_w = -1 ;

/* The end to read, made at the first call (by one thread: startWaker). */
int ugly_hs_wake_fd(void){
	if (wake_r < 0){
		int p[2] ;
		if (pipe(p) != 0){
			return -1 ;
		}
		int i ;
		for (i = 0 ; i < 2 ; i++){
			fcntl(p[i], F_SETFD, FD_CLOEXEC) ;
			fcntl(p[i], F_SETFL, fcntl(p[i], F_GETFL) | O_NONBLOCK) ;
		}
		wake_r = p[0] ;
		__atomic_store_n(&wake_w, p[1], __ATOMIC_SEQ_CST) ;
	}
	return wake_r ;
}

void ugly_hs_wake(ugly_ctx *ctx){
	int fd = __atomic_load_n(&wake_w, __ATOMIC_SEQ_CST) ;
	if (fd >= 0){
		int e = errno ;
		ssize_t n = write(fd, &ctx, sizeof(ctx)) ;
		(void)n ;
		errno = e ;
	}
}

/* The next ctx to look at, or NULL when there is none yet. */
ugly_ctx *ugly_hs_wake_next(void){
	ugly_ctx *ctx ;
	return read(wake_r, &ctx, sizeof(ctx)) == (ssize_t)sizeof(ctx) ? ctx : NULL ;
}

/* This thread's ctx: the caller's, inside an entry; otherwise one of the thread's own. */
ugly_ctx *ugly_hs_ctx(void){
	ugly_ctx *ctx = ugly_current_ctx() ;
	if ((ctx == NULL)&&(ugly_ctx_thread(&ctx) != UGLY_OK)){
		return NULL ;
	}
	return ctx ;
}

size_t ugly_hs_val_size(void){
	return sizeof(ugly_val) ;
}

ugly_val *ugly_hs_val_at(ugly_val *vals, size_t i){
	return &vals[i] ;
}

/* Entries: the core takes a key and a value by value, Haskell passes pointers. */
ugly_status ugly_hs_out_get_entry(ugly_ctx *ctx, ugly_handle h, const ugly_val *key, ugly_kind want, ugly_val *out){
	return ugly_get_entry(ctx, h, *key, want, out) ;
}

ugly_status ugly_hs_out_set_entry(ugly_ctx *ctx, ugly_handle h, const ugly_val *key, const ugly_val *v){
	return ugly_set_entry(ctx, h, *key, *v) ;
}

ugly_status ugly_hs_out_delete_entry(ugly_ctx *ctx, ugly_handle h, const ugly_val *key){
	return ugly_delete_entry(ctx, h, *key) ;
}

/* Borrowed: for arguments, valid during the call. */
void ugly_hs_set_string(ugly_val *v, const char *p, size_t len){
	*v = ugly_str(p, len) ;
}

void ugly_hs_set_bytes(ugly_val *v, const uint8_t *p, size_t len){
	*v = ugly_bytes(p, len) ;
}
