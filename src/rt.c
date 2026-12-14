/* Runtimes, and the frame discipline around every call into a plugin. */
#include <sched.h>
#include <stdlib.h>
#include <string.h>

#include "internal.h"


static const char *kind_name(ugly_kind k){
	switch (k){
		case UGLY_ANY: return "ANY" ;
		case UGLY_NULL: return "NULL" ;
		case UGLY_BOOL: return "BOOL" ;
		case UGLY_INT: return "INT" ;
		case UGLY_DOUBLE: return "DOUBLE" ;
		case UGLY_STRING: return "STRING" ;
		case UGLY_BYTES: return "BYTES" ;
		case UGLY_HANDLE: return "HANDLE" ;
	}
	return "?" ;
}


/* ---------------------------------------------------------------- */
/* Frames                                                           */
/* ---------------------------------------------------------------- */

#define LOAD(field) __atomic_load_n(&(field), __ATOMIC_SEQ_CST)
#define STORE(field, v) __atomic_store_n(&(field), (v), __ATOMIC_SEQ_CST)

int rt_any_thread(const ugly_rt *rt){
	return LOAD(rt->any_thread)||LOAD(rt->host_serialized) ;
}


void ugly_rt_set_host_serialized(ugly_rt *rt){
	if (rt != NULL){
		STORE(rt->host_serialized, 1) ;
	}
}


void ugly_rt_drain(ugly_rt *rt){
	if ((rt != NULL)&&(rt_any_thread(rt)||on_thread(LOAD(rt->thread)))
		&&(! LOAD(rt->dying))){
		h_drain(rt) ;
	}
}


static ugly_status stale(ugly_ctx *ctx){
	return ctx_fail(ctx, UGLY_ERR_STALE_HANDLE, "core", "", "stale or invalid handle") ;
}


/*
 * 'incarnation' is the runtime's when the caller's handle was made: the
 * runtime may have been deleted since, and its struct recycled for another
 * (internal.h), so nothing here reads more than the atomic fields until
 * the entry is counted and the runtime known to be that one.
 */
ugly_status rt_enter(ugly_ctx *ctx, ugly_rt *rt, uint32_t incarnation, frame *f){
	if ((! rt_any_thread(rt))&&(! on_thread(LOAD(rt->thread)))){
		if (LOAD(rt->incarnation) != incarnation){
			return stale(ctx) ;
		}
		return ctx_fail(ctx, UGLY_ERR_WRONG_THREAD, "core", "", "runtime of %s used from another thread",
			LOAD(rt->lang_name)) ;
	}
	if (ctx->depth >= UGLY_MAX_DEPTH){
		return ctx_fail(ctx, UGLY_ERR_TOO_DEEP, "core", "RecursionError", "calls nested more than %d deep",
			UGLY_MAX_DEPTH) ;
	}
	/*
	 * An interrupt its language didn't deliver is delivered here, to the
	 * code calling out. With no call in progress there is nothing it could
	 * be for: one that came as the last call ended is dropped.
	 */
	if (LOAD(ctx->interrupt)){
		if (ctx->top == NULL){
			STORE(ctx->interrupt, 0) ;
		}
		else if (rt_interrupted(ctx) != UGLY_OK){
			return UGLY_ERR_INTERRUPTED ;
		}
	}
	if (LOAD(rt->incarnation) != incarnation){
		return stale(ctx) ;     /* before counting in: a runtime made since in this struct isn't disturbed */
	}
	/*
	 * Count ourselves in, then look for a deletion: rt_destroy marks the
	 * runtime closing, then looks for entries. One of the two sees the other
	 * (sequentially consistent), so no thread is inside once it proceeds.
	 * The deleting thread itself may still enter (finalizers). Then the
	 * incarnation again, after 'closing': a struct recycled since was
	 * marked closing, then given a new incarnation, then reopened, so a
	 * thread that sees it open sees the new incarnation too.
	 */
	__atomic_add_fetch(&rt->depth, 1, __ATOMIC_SEQ_CST) ;
	int dying = LOAD(rt->dying) ;
	int closed = LOAD(rt->closing)&&(! pthread_equal(LOAD(rt->closer), pthread_self())) ;
	if (dying||closed||(LOAD(rt->incarnation) != incarnation)){
		__atomic_sub_fetch(&rt->depth, 1, __ATOMIC_SEQ_CST) ;
		if (LOAD(rt->incarnation) != incarnation){
			return stale(ctx) ;
		}
		return ctx_fail(ctx, UGLY_ERR_STALE_HANDLE, "core", "", "runtime of %s is being deleted",
			LOAD(rt->lang_name)) ;
	}
	memset(f, 0, sizeof(frame)) ;
	f->borrows = f->inline_borrows ;
	f->cap = sizeof(f->inline_borrows) / sizeof(f->inline_borrows[0]) ;
	f->up = ctx->top ;
	f->rt = rt ;
	ctx->top = f ;
	ctx->depth++ ;
	STORE(ctx->running, rt) ;
	h_drain(rt) ;
	return UGLY_OK ;
}


void rt_leave(ugly_ctx *ctx, ugly_rt *rt, frame *f){
	/*
	 * Back in the caller: an interrupt this call didn't take is the
	 * caller's now (its language is told, as it would have been had it
	 * arrived a moment later), and nobody's once the outermost call ends.
	 * 'running' first: an interrupt arriving after that tells the caller
	 * itself, and one arriving before is seen here.
	 */
	ugly_rt *up = (f->up != NULL ? f->up->rt : NULL) ;
	STORE(ctx->running, up) ;
	if (LOAD(ctx->interrupt)){
		if (up == NULL){
			STORE(ctx->interrupt, 0) ;
		}
		else if (up->lang->plugin->interrupt != NULL){
			up->lang->plugin->interrupt(up, up->native, ctx) ;
		}
	}
	__atomic_sub_fetch(&rt->depth, 1, __ATOMIC_SEQ_CST) ;
	size_t i ;
	for (i = 0 ; i < f->nborrows ; i++){
		h_revoke(f->borrows[i]) ;
	}
	if (f->borrows != f->inline_borrows){
		free(f->borrows) ;
	}
	ctx->top = f->up ;
	ctx->depth-- ;
}


/* ---------------------------------------------------------------- */
/* Interruption (contract §6)                                       */
/* ---------------------------------------------------------------- */

ugly_status rt_interrupted(ugly_ctx *ctx){
	if (! ugly_interrupted(ctx)){
		return UGLY_OK ;
	}
	return ctx_fail(ctx, UGLY_ERR_INTERRUPTED, "core", "Interrupted", "interrupted") ;
}


bool ugly_ctx_on_thread(const ugly_ctx *ctx){
	return (ctx != NULL)&&(pthread_equal(ctx->thread, pthread_self()) != 0) ;
}


bool ugly_interrupted(ugly_ctx *ctx){
	return (ctx != NULL)&&(__atomic_exchange_n(&ctx->interrupt, 0, __ATOMIC_SEQ_CST) != 0) ;
}


/*
 * From any thread, or from a signal handler on any thread (ctx's own
 * included, at any instruction of rt_enter or rt_leave): atomics only.
 *
 * Telling the plugin needs the runtime kept alive, and known to be the one
 * ctx is in. So this counts itself in ('peeking'), then looks again:
 * - if ctx still runs rt, the runtime in this struct is that one, whatever
 *   the struct held before;
 * - a deletion marks the runtime closing, then waits for 'peeking' to
 *   drop (rt_destroy), and we look for 'closing' after counting in: one of
 *   the two sees the other, so either we leave the runtime alone or it
 *   stays, with its language, until the plugin has been told. (The
 *   deleting thread may be inside, running finalizers: those aren't
 *   interrupted.) Deleting is never refused on our account.
 * If ctx has moved on, the runtime it runs now is tried instead.
 */
bool ugly_interrupt(ugly_ctx *ctx){
	if ((ctx == NULL)||(LOAD(ctx->running) == NULL)){
		return false ;
	}
	STORE(ctx->interrupt, 1) ;
	int tries ;
	for (tries = 0 ; tries < 16 ; tries++){
		ugly_rt *rt = LOAD(ctx->running) ;
		if (rt == NULL){
			break ;      /* the calls have ended: the next one drops what we set (rt_enter) */
		}
		__atomic_add_fetch(&rt->peeking, 1, __ATOMIC_SEQ_CST) ;
		int same = (LOAD(ctx->running) == rt) ;
		if (same&&(! LOAD(rt->closing))&&(! LOAD(rt->dying))&&(rt->lang->plugin->interrupt != NULL)){
			rt->lang->plugin->interrupt(rt, rt->native, ctx) ;
		}
		__atomic_sub_fetch(&rt->peeking, 1, __ATOMIC_SEQ_CST) ;
		if (same){
			break ;
		}
	}
	return true ;
}


/* Copies args into out, replacing each handle with a borrow that ends with this frame. */
ugly_status frame_borrow_args(ugly_ctx *ctx, frame *f, const ugly_val *in, size_t n, ugly_val *out){
	size_t i ;
	for (i = 0 ; i < n ; i++){
		out[i] = in[i] ;
		if (in[i].kind != UGLY_HANDLE){
			continue ;
		}
		if (f->nborrows == f->cap){
			size_t ncap = f->cap * 2 ;
			ugly_handle *nb = malloc(ncap * sizeof(ugly_handle)) ;
			if (nb == NULL){
				return ctx_fail(ctx, UGLY_ERR_NOMEM, "core", "", "out of memory") ;
			}
			memcpy(nb, f->borrows, f->nborrows * sizeof(ugly_handle)) ;
			if (f->borrows != f->inline_borrows){
				free(f->borrows) ;
			}
			f->borrows = nb ;
			f->cap = ncap ;
		}
		ugly_handle b ;
		ugly_status st = h_borrow(in[i].as.h, &b) ;
		if (st != UGLY_OK){
			return ctx_fail(ctx, st, "core", "", "argument %zu: %s", i + 1,
				st == UGLY_ERR_STALE_HANDLE ? "stale handle" : "out of memory") ;
		}
		f->borrows[f->nborrows++] = b ;
		out[i].as.h = b ;
	}
	return UGLY_OK ;
}


/*
 * Normalizes a plugin's result: a failure always carries an error, a success
 * never does, and a success honours 'want' (the plugin's job; the core only
 * checks it).
 */
ugly_status after_call(ugly_ctx *ctx, ugly_rt *rt, ugly_status st, const char *op, ugly_kind want, ugly_val *out){
	if (st != UGLY_OK){
		if (out != NULL){
			ugly_val_release(ctx, out) ;
		}
		if (ctx->error == NULL){
			ctx_fail(ctx, st, rt->lang->name, "", "%s failed", op) ;
		}
		return st ;
	}
	if (ctx->error != NULL){
		/* An inner error the plugin handled but didn't take. */
		ugly_error_free(ctx->error) ;
		ctx->error = NULL ;
	}
	if ((out != NULL)&&(want != UGLY_ANY)&&(out->kind != want)){
		ugly_kind got = out->kind ;
		ugly_val_release(ctx, out) ;
		return ctx_fail(ctx, UGLY_ERR_INTERNAL, "core", "", "plugin %s: %s returned %s when %s was wanted",
			rt->lang->name, op, kind_name(got), kind_name(want)) ;
	}
	return UGLY_OK ;
}


/* ---------------------------------------------------------------- */
/* Creating and destroying                                          */
/* ---------------------------------------------------------------- */

/* Runtime structs, recycled and never freed (internal.h). */
static pthread_mutex_t free_lock = PTHREAD_MUTEX_INITIALIZER ;
static ugly_rt *free_rts ;

/*
 * A struct for a new runtime: a recycled one keeps its incarnation and its
 * depth (late readers' counts, which they take back), the rest is reset.
 * Opened last, after the fields a late reader looks at are the new ones.
 */
static ugly_rt *rt_alloc(ugly_lang *lang){
	pthread_mutex_lock(&free_lock) ;
	ugly_rt *rt = free_rts ;
	if (rt != NULL){
		free_rts = rt->free_next ;
	}
	pthread_mutex_unlock(&free_lock) ;
	if (rt == NULL){
		rt = calloc(1, sizeof(ugly_rt)) ;
		if (rt == NULL){
			return NULL ;
		}
		STORE(rt->closing, 1) ;
	}
	rt->lang = lang ;
	rt->lang_next = NULL ;
	rt->free_next = NULL ;
	rt->native = NULL ;
	rt->shares = 0 ;
	rt->auto_created = 0 ;
	rt->destroyed = 0 ;
	rt->pending = NULL ;
	rt->pending_cap = 0 ;
	__atomic_store_n(&rt->npending, 0, __ATOMIC_SEQ_CST) ;
	STORE(rt->lang_name, lang->name) ;
	STORE(rt->any_thread, (lang->plugin->caps & UGLY_CAP_ANY_THREAD) != 0) ;
	STORE(rt->host_serialized, 0) ;
	STORE(rt->thread, pthread_self()) ;
	STORE(rt->closer, (pthread_t)0) ;
	STORE(rt->dying, 0) ;
	STORE(rt->closing, 0) ;
	return rt ;
}


ugly_status rt_create(ugly_ctx *ctx, ugly_lang *lang, void *existing, int attach, ugly_rt **out){
	ugly_rt *rt = rt_alloc(lang) ;
	if (rt == NULL){
		return ctx_fail(ctx, UGLY_ERR_NOMEM, "core", "", "out of memory") ;
	}

	const ugly_plugin *p = lang->plugin ;
	ugly_status st = (attach ? p->rt_attach(ctx, rt, existing, &rt->native) : p->rt_new(ctx, rt, &rt->native)) ;
	if (st != UGLY_OK){
		if (ctx->error == NULL){
			ctx_fail(ctx, st, lang->name, "", "can't create a runtime") ;
		}
		rt_free(rt) ;
		return st ;
	}
	__atomic_add_fetch(&lang->runtimes, 1, __ATOMIC_SEQ_CST) ;
	lang_add_rt(lang, rt) ;
	*out = rt ;
	return UGLY_OK ;
}


/*
 * Recycles a deleted runtime's struct. Closed first, then a new
 * incarnation: a late reader that still finds it open (rt_alloc opens it
 * last) finds the new incarnation, and leaves.
 */
void rt_free(ugly_rt *rt){
	free(rt->pending) ;
	rt->pending = NULL ;
	STORE(rt->closing, 1) ;
	__atomic_add_fetch(&rt->incarnation, 1, __ATOMIC_SEQ_CST) ;
	pthread_mutex_lock(&free_lock) ;
	rt->free_next = free_rts ;
	free_rts = rt ;
	pthread_mutex_unlock(&free_lock) ;
}


/* Drops one share (a ctx's auto entry): the last one destroys or frees the runtime. */
void rt_unshare(ugly_ctx *ctx, ugly_rt *rt){
	switch (lang_rt_unshare(rt)){
		case RT_DESTROY:
			if (rt_destroy(ctx, rt) != UGLY_OK){
				lang_rt_shares(rt, 1, 0) ;     /* another thread is inside: it lives on, held by nobody */
			}
			break ;
		case RT_FREE:
			rt_free(rt) ;
			break ;
	}
}


ugly_status rt_destroy(ugly_ctx *ctx, ugly_rt *rt){
	STORE(rt->closer, pthread_self()) ;
	__atomic_store_n(&rt->closing, 1, __ATOMIC_SEQ_CST) ;
	if (__atomic_load_n(&rt->depth, __ATOMIC_SEQ_CST) > 0){
		__atomic_store_n(&rt->closing, 0, __ATOMIC_SEQ_CST) ;
		return ctx_fail(ctx, UGLY_ERR_IN_USE, "core", "", "can't delete a runtime of %s during a call into it",
			rt->lang->name) ;
	}
	/* An ugly_interrupt that didn't see 'closing' may be telling the plugin: a few instructions. */
	while (LOAD(rt->peeking) > 0){
		sched_yield() ;
	}

	/*
	 * Release every live value while the interpreter still runs, so
	 * finalizers see a working runtime. Finalizers can create values too, so
	 * repeat until nothing is left; only then mark the runtime as dying.
	 */
	h_drain(rt) ;
	int round ;
	for (round = 0 ; round < 100 ; round++){
		void **refs ;
		size_t n, i ;
		h_invalidate(rt, &refs, &n) ;
		for (i = 0 ; i < n ; i++){
			rt->lang->plugin->release(rt, refs[i]) ;
		}
		free(refs) ;
		h_drain(rt) ;
		if (n == 0){
			break ;
		}
	}
	__atomic_store_n(&rt->dying, 1, __ATOMIC_SEQ_CST) ;

	ugly_status st = rt->lang->plugin->rt_delete(ctx, rt, rt->native) ;
	lang_remove_rt(rt->lang, rt) ;
	__atomic_sub_fetch(&rt->lang->runtimes, 1, __ATOMIC_SEQ_CST) ;
	size_t i ;
	for (i = 0 ; i < ctx->nautos ; i++){
		if (ctx->autos[i].rt == rt){
			/* Deleted by hand: the ctx no longer holds it (its language load stays counted). */
			ctx->autos[i].rt = NULL ;
			lang_rt_shares(rt, -1, 0) ;
		}
	}
	if (lang_rt_mark_destroyed(rt)){
		rt_free(rt) ;
	}
	return st ;
}


/* ---------------------------------------------------------------- */
/* Public API                                                       */
/* ---------------------------------------------------------------- */

ugly_status ugly_rt_new(ugly_ctx *ctx, ugly_lang *lang, ugly_rt **out){
	ugly_status st = ctx_check(ctx) ;
	if (st != UGLY_OK){
		return st ;
	}
	if ((lang == NULL)||(out == NULL)||(__atomic_load_n(&lang->loads, __ATOMIC_RELAXED) <= 0)){
		return ctx_fail(ctx, UGLY_ERR_USAGE, "core", "", "ugly_rt_new: invalid language or out") ;
	}
	*out = NULL ;
	if ((! (lang->plugin->caps & UGLY_CAP_MULTI_RUNTIME))&&(lang->runtimes > 0)){
		return ctx_fail(ctx, UGLY_ERR_NOT_SUPPORTED, lang->name, "", "%s supports one runtime per process",
			lang->name) ;
	}
	return rt_create(ctx, lang, NULL, 0, out) ;
}


ugly_status ugly_rt_attach(ugly_ctx *ctx, ugly_lang *lang, void *native, ugly_rt **out){
	ugly_status st = ctx_check(ctx) ;
	if (st != UGLY_OK){
		return st ;
	}
	if ((lang == NULL)||(out == NULL)||(__atomic_load_n(&lang->loads, __ATOMIC_RELAXED) <= 0)){
		return ctx_fail(ctx, UGLY_ERR_USAGE, "core", "", "ugly_rt_attach: invalid language or out") ;
	}
	*out = NULL ;
	if ((! (lang->plugin->caps & UGLY_CAP_ATTACH))||(lang->plugin->rt_attach == NULL)){
		return ctx_fail(ctx, UGLY_ERR_NOT_SUPPORTED, lang->name, "", "%s can't attach to an existing interpreter",
			lang->name) ;
	}
	if ((! (lang->plugin->caps & UGLY_CAP_MULTI_RUNTIME))&&(lang->runtimes > 0)){
		return ctx_fail(ctx, UGLY_ERR_NOT_SUPPORTED, lang->name, "", "%s supports one runtime per process",
			lang->name) ;
	}
	return rt_create(ctx, lang, native, 1, out) ;
}


ugly_status ugly_rt_delete(ugly_ctx *ctx, ugly_rt *rt){
	ugly_status st = ctx_check(ctx) ;
	if (st != UGLY_OK){
		return st ;
	}
	if (rt == NULL){
		return UGLY_OK ;
	}
	if (rt == ctx->host){
		return ctx_fail(ctx, UGLY_ERR_USAGE, "core", "", "the host runtime is deleted with its ctx") ;
	}
	if ((! rt_any_thread(rt))&&(! on_thread(LOAD(rt->thread)))){
		return ctx_fail(ctx, UGLY_ERR_WRONG_THREAD, "core", "", "runtime deleted from another thread") ;
	}
	return rt_destroy(ctx, rt) ;
}


ugly_lang *ugly_rt_lang(const ugly_rt *rt){
	return rt->lang ;
}


/* import/globals/eval: same frame discipline as the protocol operations. */
static ugly_status rt_op(ugly_ctx *ctx, ugly_rt *rt, const char *op, const char *name, const char *code,
	size_t len, ugly_kind want, ugly_val *out){

	ugly_status st = ctx_check(ctx) ;
	if (st != UGLY_OK){
		return st ;
	}
	if ((rt == NULL)||(out == NULL)){
		return ctx_fail(ctx, UGLY_ERR_USAGE, "core", "", "%s: invalid arguments", op) ;
	}
	*out = ugly_null() ;
	const ugly_plugin *p = rt->lang->plugin ;
	frame f ;
	st = rt_enter(ctx, rt, LOAD(rt->incarnation), &f) ;     /* the host's own runtime pointer */
	if (st != UGLY_OK){
		return st ;
	}
	if (strcmp(op, "import") == 0){
		st = (p->import ? p->import(ctx, rt, name, out) : UGLY_ERR_NOT_IMPLEMENTED) ;
	}
	else if (strcmp(op, "globals") == 0){
		st = (p->globals ? p->globals(ctx, rt, out) : UGLY_ERR_NOT_IMPLEMENTED) ;
	}
	else if ((p->eval != NULL)&&(p->caps & UGLY_CAP_EVAL)){
		st = p->eval(ctx, rt, code, len, want, out) ;
	}
	else {
		st = UGLY_ERR_NOT_SUPPORTED ;
	}
	rt_leave(ctx, rt, &f) ;
	return after_call(ctx, rt, st, op, want, out) ;
}


ugly_status ugly_rt_import(ugly_ctx *ctx, ugly_rt *rt, const char *name, ugly_handle *out){
	if (out != NULL){
		*out = UGLY_NO_HANDLE ;
	}
	ugly_val v ;
	ugly_status st = rt_op(ctx, rt, "import", name, NULL, 0, UGLY_HANDLE, (out != NULL ? &v : NULL)) ;
	if (st == UGLY_OK){
		*out = v.as.h ;
	}
	return st ;
}


ugly_status ugly_rt_globals(ugly_ctx *ctx, ugly_rt *rt, ugly_handle *out){
	if (out != NULL){
		*out = UGLY_NO_HANDLE ;
	}
	ugly_val v ;
	ugly_status st = rt_op(ctx, rt, "globals", NULL, NULL, 0, UGLY_HANDLE, (out != NULL ? &v : NULL)) ;
	if (st == UGLY_OK){
		*out = v.as.h ;
	}
	return st ;
}


ugly_status ugly_rt_eval(ugly_ctx *ctx, ugly_rt *rt, const char *code, size_t len, ugly_kind want, ugly_val *out){
	return rt_op(ctx, rt, "eval", NULL, code, len, want, out) ;
}


void *ugly_rt_native(const ugly_rt *rt){
	return rt->native ;
}


ugly_rt *ugly_rt_find(ugly_ctx *ctx, ugly_lang *lang){
	if ((ctx == NULL)||(lang == NULL)||(! on_thread(ctx->thread))){
		return NULL ;
	}
	return lang_find_rt_on_thread(lang) ;
}


ugly_status ugly_rt_get(ugly_ctx *ctx, const char *name, ugly_rt **out){
	ugly_status st = ctx_check(ctx) ;
	if (st != UGLY_OK){
		return st ;
	}
	if (out == NULL){
		return ctx_fail(ctx, UGLY_ERR_USAGE, "core", "", "ugly_rt_get: out is required") ;
	}
	*out = NULL ;
	ugly_lang *lang = lang_find(name) ;
	ugly_lang *loaded = NULL ;
	if (lang == NULL){
		st = ugly_lang_load(ctx, name, &lang) ;
		if (st != UGLY_OK){
			return st ;
		}
		loaded = lang ;
	}
	/* One this ctx already holds, or one created on this thread. */
	size_t i ;
	ugly_rt *rt = NULL ;
	for (i = 0 ; (i < ctx->nautos)&&(rt == NULL) ; i++){
		ugly_rt *a = ctx->autos[i].rt ;
		if ((a != NULL)&&(a->lang == lang)&&(! __atomic_load_n(&a->dying, __ATOMIC_SEQ_CST))
			&&(! __atomic_load_n(&a->closing, __ATOMIC_SEQ_CST))){
			rt = a ;
		}
	}
	if (rt == NULL){
		rt = lang_find_rt_on_thread(lang) ;
	}
	if (rt != NULL){
		if (loaded != NULL){
			ugly_lang_unload(ctx, loaded) ;     /* can't happen (a new language has no runtime), but stay balanced */
		}
		*out = rt ;
		return UGLY_OK ;
	}
	if (ctx->nautos == ctx->autos_cap){
		size_t ncap = (ctx->autos_cap ? ctx->autos_cap * 2 : 4) ;
		struct auto_rt *na = realloc(ctx->autos, ncap * sizeof(struct auto_rt)) ;
		if (na == NULL){
			if (loaded != NULL){
				ugly_lang_unload(ctx, loaded) ;
			}
			return ctx_fail(ctx, UGLY_ERR_NOMEM, "core", "", "out of memory") ;
		}
		ctx->autos = na ;
		ctx->autos_cap = ncap ;
	}
	/* A language whose runtimes any thread may enter: share the one there is (Python has only one). */
	if (lang->plugin->caps & UGLY_CAP_ANY_THREAD){
		rt = lang_share_rt(lang) ;
		if (rt != NULL){
			ctx->autos[ctx->nautos].rt = rt ;
			ctx->autos[ctx->nautos].loaded = loaded ;
			ctx->nautos++ ;
			*out = rt ;
			return UGLY_OK ;
		}
	}
	st = ugly_rt_new(ctx, lang, &rt) ;
	if (st == UGLY_OK){
		lang_rt_shares(rt, 1, 1) ;     /* this ctx's share; the last one destroys it */
	}
	if (lang->plugin->caps & UGLY_CAP_ANY_THREAD){
		lang_created(lang) ;     /* the threads waiting to share it (lang_share_rt) go on */
	}
	if (st != UGLY_OK){
		if (loaded != NULL){
			ugly_error *e = ugly_take_error(ctx) ;
			ugly_lang_unload(ctx, loaded) ;
			ctx_set_error(ctx, e) ;
		}
		return st ;
	}
	ctx->autos[ctx->nautos].rt = rt ;
	ctx->autos[ctx->nautos].loaded = loaded ;
	ctx->nautos++ ;
	*out = rt ;
	return UGLY_OK ;
}
