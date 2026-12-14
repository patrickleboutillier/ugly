/* UGLY v2 core: internal types shared by the core's source files. */
#ifndef UGLY_INTERNAL_H
#define UGLY_INTERNAL_H

#include <pthread.h>
#include <stdarg.h>

#include "ugly.h"
#include "ugly_plugin.h"


/* A call frame: one per call from the core into a plugin, on this thread's ctx. */
typedef struct frame {
	struct frame *up ;
	ugly_rt *rt ;                /* the runtime entered */
	ugly_handle *borrows ;       /* borrow slots minted for this call's arguments */
	size_t nborrows, cap ;
	ugly_handle inline_borrows[8] ;
} frame ;

struct ugly_ctx {
	pthread_t thread ;
	ugly_error *error ;          /* the last call's error, or NULL */
	frame *top ;                 /* innermost active call */
	int depth ;                  /* active frames */
	ugly_rt *host ;              /* home of this thread's C callables, lists and maps */

	/*
	 * Interruption (rt.c). Both atomic: ugly_interrupt reads and writes them
	 * from other threads and from signal handlers.
	 */
	ugly_rt *running ;           /* the innermost frame's runtime, or NULL */
	int interrupt ;              /* asked to stop, and not delivered yet */

	/* Runtimes ugly_rt_get created (deleted with the ctx), and whether it loaded their language. */
	struct auto_rt { ugly_rt *rt ; ugly_lang *loaded ; } *autos ;
	size_t nautos, autos_cap ;
} ;

struct ugly_error {
	ugly_status status ;
	char *language ;
	char *type ;
	char *message ;
	ugly_handle payload ;        /* owned, or UGLY_NO_HANDLE */
} ;

struct ugly_lang {
	struct ugly_lang *next ;     /* the process-wide list of loaded languages */
	const char *name ;           /* interned (lang_intern): never freed, so a stale ugly_rt's name stays readable */
	char *dir ;
	void *dl ;                   /* dlopen handle, NULL for built-in languages */
	const ugly_plugin *plugin ;
	int loads ;                  /* outstanding ugly_lang_load calls (under langs_lock; written atomically, since ugly_rt_new reads it without) */
	int runtimes ;               /* live runtimes */
	int initialized ;
	ugly_rt *rts ;               /* live runtimes, linked through ugly_rt.lang_next (langs lock) */
	int creating ;               /* a thread is making the runtime the others will share (langs lock) */
	pthread_t creator ;
} ;

/*
 * A runtime. Its struct is never freed, only recycled for a later runtime
 * (rt_alloc, rt_free), with 'incarnation' bumped: a thread that looked up a
 * handle just before its runtime was deleted may still reach the struct
 * (rt_enter), and must find a runtime it can tell isn't its own. So the
 * fields rt_enter and ugly_interrupt read before they know (thread,
 * any_thread, host_serialized, depth, peeking, dying, closing, closer,
 * lang_name, incarnation)
 * are atomic, and depth is never reset: every late reader's increment has
 * its decrement.
 */
struct ugly_rt {
	ugly_lang *lang ;            /* read only once entered: a language may go with its last runtime */
	const char *lang_name ;      /* the language's interned name, for messages before that (atomic) */
	struct ugly_rt *lang_next ;
	struct ugly_rt *free_next ;  /* recycled structs (rt.c) */
	uint32_t incarnation ;       /* bumped each time the struct is recycled; a handle records it (atomic) */
	int any_thread ;             /* UGLY_CAP_ANY_THREAD, copied (atomic) */
	void *native ;
	pthread_t thread ;           /* the creator: the only thread that may enter, unless any-thread (atomic) */
	int depth ;                  /* calls into this runtime in progress, on all threads (atomic) */
	int peeking ;                /* ugly_interrupt calls looking at it, perhaps telling its plugin; never reset, like depth (atomic) */
	int dying ;                  /* being torn down: no entry at all (atomic) */
	int closing ;                /* deletion started: only 'closer' may still enter (atomic) */
	int host_serialized ;        /* any thread may enter: the host lets one in at a time (atomic) */
	pthread_t closer ;           /* (atomic) */

	/*
	 * Shared runtimes (UGLY_CAP_ANY_THREAD; langs lock). Each ctx auto entry
	 * that holds the runtime is a share. One that ugly_rt_get created
	 * (auto_created) is destroyed with its last share; one that is destroyed
	 * while shared stays allocated, dead, until its last share goes.
	 */
	int shares ;
	int auto_created ;
	int destroyed ;

	/* Native refs whose last handle reference was dropped on another thread
	 * (protected by the handle table's lock; h_drain reads npending without
	 * it, atomically, so writers store it atomically). */
	void **pending ;
	size_t npending, pending_cap ;
} ;


/* ctx.c */
ugly_status ctx_check(ugly_ctx *ctx) ;
int rt_any_thread(const ugly_rt *rt) ;
void rt_free(ugly_rt *rt) ;
void rt_unshare(ugly_ctx *ctx, ugly_rt *rt) ;                      /* right thread; clears the error */
ugly_status ctx_fail(ugly_ctx *ctx, ugly_status status, const char *language, const char *type,
	const char *fmt, ...) ;
void ctx_set_error(ugly_ctx *ctx, ugly_error *err) ;
ugly_error *error_new(ugly_status status, const char *language, const char *type, const char *message,
	ugly_handle payload) ;

/* handles.c */
ugly_status h_export(ugly_rt *rt, void *ref, uintptr_t identity, ugly_handle *out, int *duplicate) ;
ugly_status h_lookup(ugly_handle h, ugly_rt **home, void **ref, uint32_t *incarnation) ;     /* incarnation: home's, when the handle was made */
ugly_status h_dup(ugly_handle h, ugly_handle *out) ;
ugly_status h_release(ugly_handle h) ;
ugly_status h_borrow(ugly_handle h, ugly_handle *out) ;
void h_revoke(ugly_handle borrow) ;
ugly_status h_same(ugly_handle a, ugly_handle b, int *out) ;
/* Frees every slot whose home is rt; returns the native refs to release (caller frees the array). */
void h_invalidate(ugly_rt *rt, void ***refs, size_t *nrefs) ;
/* Releases the native refs queued for rt by other threads. Call on rt's thread. */
void h_drain(ugly_rt *rt) ;
/* Holds the handle table's lock across a fork (lang.c's handlers), so no child inherits it locked. */
void h_fork_lock(void) ;
void h_fork_unlock(void) ;

/* lang.c: the core's fork handlers (pthread_atfork), registered once by ugly_ctx_new. */
void lang_fork_safety(void) ;

/* rt.c */
ugly_status rt_create(ugly_ctx *ctx, ugly_lang *lang, void *existing, int attach, ugly_rt **out) ;
ugly_status rt_destroy(ugly_ctx *ctx, ugly_rt *rt) ;
ugly_status rt_enter(ugly_ctx *ctx, ugly_rt *rt, uint32_t incarnation, frame *f) ;     /* incarnation: from h_lookup */
void rt_leave(ugly_ctx *ctx, ugly_rt *rt, frame *f) ;
ugly_status rt_interrupted(ugly_ctx *ctx) ;     /* fails with UGLY_ERR_INTERRUPTED if an interrupt is pending (taking it) */
ugly_status frame_borrow_args(ugly_ctx *ctx, frame *f, const ugly_val *in, size_t n, ugly_val *out) ;
ugly_status after_call(ugly_ctx *ctx, ugly_rt *rt, ugly_status st, const char *op, ugly_kind want, ugly_val *out) ;

/* lang.c */
ugly_lang *lang_builtin_c(void) ;
const char *lang_intern(const char *name) ;           /* a copy that is never freed, one per name */
void lang_add_rt(ugly_lang *lang, ugly_rt *rt) ;
void lang_remove_rt(ugly_lang *lang, ugly_rt *rt) ;
ugly_lang *lang_find(const char *name) ;
ugly_rt *lang_find_rt_on_thread(ugly_lang *lang) ;
/*
 * A live runtime on any thread, with one more share; or NULL, and then the
 * caller is the one thread that creates it (others wait here meanwhile) and
 * calls lang_created when it has, or has failed.
 */
ugly_rt *lang_share_rt(ugly_lang *lang) ;
void lang_created(ugly_lang *lang) ;
void lang_rt_shares(ugly_rt *rt, int delta, int auto_created) ;
enum { RT_KEEP, RT_DESTROY, RT_FREE } ;
int lang_rt_unshare(ugly_rt *rt) ;                    /* drops a share: what the caller must do now */
int lang_rt_mark_destroyed(ugly_rt *rt) ;              /* 1 if no share is left, so it can be freed */     /* the oldest live runtime owned by this thread */     /* a loaded language, or NULL; no load is counted */

/* host.c: the built-in "c" language (callables, lists, maps) */
extern const ugly_plugin ugly_c_plugin ;

/* Small helpers */
char *xstrdup(const char *s) ;
int on_thread(pthread_t t) ;

#endif
