/*
 * UGLY v2 public API: approved 2026-11-24. See doc/contract.md.
 *
 * This is what a host program (or a language binding acting as one) uses.
 * Plugins implement ugly_plugin.h.
 *
 * Conventions:
 * - Every call takes the calling thread's ugly_ctx and returns a ugly_status.
 *   It clears the ctx's error first; on anything other than UGLY_OK,
 *   ugly_last_error() describes the failure. The exceptions, which leave the
 *   error alone so that cleanup can't erase it, are ugly_release,
 *   ugly_val_release and ugly_error_payload.
 * - Results come back through out-parameters and are owned by the caller:
 *   release them with ugly_val_release() / ugly_release().
 * - Arguments are borrowed: the callee copies what it keeps, including
 *   handles (ugly_dup()).
 */
#ifndef UGLY_H
#define UGLY_H

#include <stdbool.h>
#include <stddef.h>
#include <stdint.h>

#ifdef __cplusplus
extern "C" {
#endif

#define UGLY_API_VERSION 2

/*
 * The deepest the core lets calls nest (frames on one thread's ctx) before
 * failing with UGLY_ERR_TOO_DEEP, so runaway re-entry is an error rather
 * than a C stack overflow. A language may have a lower limit of its own (Lua:
 * about 200 nested C calls), which its plugin reports as an error.
 */
#define UGLY_MAX_DEPTH 1000


/* ------------------------------------------------------------------ */
/* Status codes                                                       */
/* ------------------------------------------------------------------ */

typedef enum ugly_status {
	UGLY_OK = 0,
	UGLY_ERR_RAISED,           /* a language raised an exception: see the error's payload */
	UGLY_ERR_TYPE,             /* a value can't be converted to the kind asked for */
	UGLY_ERR_NOT_FOUND,        /* no such member, index, library or language */
	UGLY_ERR_NOT_CAPABLE,      /* the handle lacks the trait the operation needs */
	UGLY_ERR_STALE_HANDLE,     /* released, revoked (borrow ended) or its runtime is gone */
	UGLY_ERR_WRONG_THREAD,     /* runtime or ctx used from a thread that doesn't own it */
	UGLY_ERR_IN_USE,           /* can't delete: still has live dependents */
	UGLY_ERR_TOO_DEEP,         /* calls nested past the core's limit (UGLY_MAX_DEPTH) */
	UGLY_ERR_NOT_SUPPORTED,    /* the language can't do this */
	UGLY_ERR_NOT_IMPLEMENTED,  /* the language could, the plugin doesn't (yet) */
	UGLY_ERR_USAGE,            /* invalid arguments to the API itself */
	UGLY_ERR_NOMEM,
	UGLY_ERR_INTERNAL,
	UGLY_ERR_INTERRUPTED       /* the call was asked to stop (ugly_interrupt; libugly 2.10) */
} ugly_status;


/* ------------------------------------------------------------------ */
/* Opaque types                                                       */
/* ------------------------------------------------------------------ */

typedef struct ugly_ctx ugly_ctx;           /* per thread: error slot, call frames */
typedef struct ugly_lang ugly_lang;         /* a loaded plugin */
typedef struct ugly_rt ugly_rt;             /* one interpreter / VM instance */
typedef struct ugly_error ugly_error;       /* a structured error */

/*
 * A handle names a non-primitive value (object, function, list, map, module,
 * class...) that lives in some runtime, its "home". It is an index plus a
 * generation into the core's handle table, never a pointer: a stale handle is
 * detected (UGLY_ERR_STALE_HANDLE), not dereferenced.
 */
typedef uint64_t ugly_handle;
#define UGLY_NO_HANDLE ((ugly_handle)0)


/* ------------------------------------------------------------------ */
/* Values                                                             */
/* ------------------------------------------------------------------ */

typedef enum ugly_kind {
	UGLY_ANY = 0,      /* only as a "want": let the home language pick */
	UGLY_NULL,
	UGLY_BOOL,
	UGLY_INT,          /* int64 */
	UGLY_DOUBLE,
	UGLY_STRING,       /* UTF-8, explicit length, may contain NUL */
	UGLY_BYTES,
	UGLY_HANDLE
} ugly_kind;

/*
 * Primitives cross by value; everything else crosses as a handle. Passed by
 * value, no allocation for primitives. String and bytes pointers in arguments
 * are borrowed for the duration of the call; in results they point to memory
 * owned by the value (free it with ugly_val_release()).
 */
typedef struct ugly_val {
	ugly_kind kind;
	union {
		bool b;
		int64_t i;
		double d;
		struct { const char *ptr; size_t len; } str;
		struct { const uint8_t *ptr; size_t len; } bytes;
		ugly_handle h;
	} as;
} ugly_val;

/* Constructors for arguments: nothing is copied or allocated. */
static inline ugly_val ugly_null(void){ ugly_val v = { UGLY_NULL, { .i = 0 } } ; return v ; }
static inline ugly_val ugly_bool(bool b){ ugly_val v = { UGLY_BOOL, { .b = b } } ; return v ; }
static inline ugly_val ugly_int(int64_t i){ ugly_val v = { UGLY_INT, { .i = i } } ; return v ; }
static inline ugly_val ugly_double(double d){ ugly_val v = { UGLY_DOUBLE, { .d = d } } ; return v ; }
static inline ugly_val ugly_str(const char *p, size_t len){ ugly_val v = { UGLY_STRING, { .str = { p, len } } } ; return v ; }
static inline ugly_val ugly_bytes(const uint8_t *p, size_t len){ ugly_val v = { UGLY_BYTES, { .bytes = { p, len } } } ; return v ; }
static inline ugly_val ugly_hval(ugly_handle h){ ugly_val v = { UGLY_HANDLE, { .h = h } } ; return v ; }

/* Releases what a result value owns (string/bytes memory, a handle). Sets it to NULL. */
void ugly_val_release(ugly_ctx *ctx, ugly_val *v) ;


/* ------------------------------------------------------------------ */
/* Contexts and errors                                                */
/* ------------------------------------------------------------------ */

/* A ctx belongs to the thread that created it. One per thread: a second ugly_ctx_new on the same thread is UGLY_ERR_USAGE. */
ugly_status ugly_ctx_new(ugly_ctx **out) ;
void ugly_ctx_delete(ugly_ctx *ctx) ;
/*
 * This thread's ctx: the one it has, or a new one that is deleted when the
 * thread exits. For bindings, whose host language starts and ends threads
 * on its own (Python's threading, Java threads).
 */
ugly_status ugly_ctx_thread(ugly_ctx **out) ;

/*
 * Asks the call ctx has in progress to stop (libugly 2.10; contract §6,
 * "Blocking and interruption"). The one function made to be called from
 * another thread or from a signal handler: it is async-signal-safe, takes
 * no lock and records no error. Returns whether ctx had a call in progress;
 * with none, it does nothing. ctx must be alive: keeping it so is the
 * caller's part (a signal handler on ctx's own thread has nothing to do).
 *
 * The innermost call in progress then fails with UGLY_ERR_INTERRUPTED, once:
 * - a language with UGLY_CAP_INTERRUPT stops its own code as soon as its
 *   interpreter can, as it would for its own interruption. Some can only
 *   be told on the thread that runs them (Lua, whose hook is set from a
 *   signal handler there): they stop when this is called on ctx's own
 *   thread, and from any thread only with UGLY_CAP_INTERRUPT_ANY_THREAD.
 *   A host whose signal may land on another thread sends it on first
 *   (pthread_kill to ctx's thread, from its handler);
 * - any other (and C code) runs on until it calls out through the core,
 *   which refuses that call; if it returns first, the interrupt passes to
 *   the call around it, and is dropped when the outermost one returns.
 * The error is an ordinary one from there: the languages between see it,
 * may catch it, and their runtimes stay usable. Results are never thrown
 * away: a call that completes is not interrupted. Calls block (a call
 * returns when its language returns): a host that can't wait runs them on
 * a thread of their own, or bounds them with this.
 */
bool ugly_interrupt(ugly_ctx *ctx) ;

/* The error from the last call on ctx, or NULL. Valid until the next call on ctx. */
const ugly_error *ugly_last_error(const ugly_ctx *ctx) ;

ugly_status ugly_error_status(const ugly_error *err) ;
const char *ugly_error_language(const ugly_error *err) ;  /* "lua", "python", "perl5", "core", "c"... */
const char *ugly_error_type(const ugly_error *err) ;      /* in that language's terms, e.g. "ZeroDivisionError" */
const char *ugly_error_message(const ugly_error *err) ;
/*
 * The three are valid UTF-8, whatever the error was made from: the core
 * drops a character that the end of the text cuts, and puts U+FFFD for any
 * other byte that isn't UTF-8.
 */

/*
 * The original exception object, as an owned handle, or UGLY_NO_HANDLE.
 * When it travels back to its home runtime, the home plugin rethrows that
 * object itself, so its identity survives the round trip.
 */
ugly_status ugly_error_payload(ugly_ctx *ctx, const ugly_error *err, ugly_handle *out) ;

/*
 * For a C callable (ugly_callable_new) failing: records an error in ctx with
 * language "c" and returns 'status', so a callback can 'return ugly_raise(...)'.
 * Ownership of 'payload' (or UGLY_NO_HANDLE) moves to the error.
 */
ugly_status ugly_raise(ugly_ctx *ctx, ugly_status status, const char *type, const char *message,
	ugly_handle payload) ;


/* ------------------------------------------------------------------ */
/* Languages and runtimes                                             */
/* ------------------------------------------------------------------ */

/* What a plugin can do. Tests skip by capability instead of failing. */
#define UGLY_CAP_MULTI_RUNTIME  (1u << 0)  /* several runtimes per process */
#define UGLY_CAP_RESTARTABLE    (1u << 1)  /* can unload and load again in one process */
#define UGLY_CAP_ATTACH         (1u << 2)  /* can attach to an interpreter it didn't create */
#define UGLY_CAP_EVAL           (1u << 3)  /* supports ugly_rt_eval */
#define UGLY_CAP_ANY_THREAD     (1u << 4)  /* runtimes can be entered from any thread, concurrently (§6) */
#define UGLY_CAP_INTERRUPT      (1u << 5)  /* ugly_interrupt stops the language's own code, loops included, when called on the ctx's own thread (§6) */
#define UGLY_CAP_INTERRUPT_ANY_THREAD (1u << 6)  /* ... and when called from any other thread too */

/*
 * Loads ugly_<name>.so by full path, from the first directory in UGLY_PLUGIN_PATH
 * (colon-separated) that has it, else from the compiled-in plugin directory.
 * Loading a language that is already loaded returns the same ugly_lang.
 */
ugly_status ugly_lang_load(ugly_ctx *ctx, const char *name, ugly_lang **out) ;
/*
 * Sets an option for language 'lang', read by its plugin when it starts:
 * "path" (where its modules are found) for every language but Java,
 * "cpath" for Lua, "modules" for Perl (required when a runtime starts),
 * "classpath" and "options" (JVM options) for Java, "rts" (RTS options)
 * for Haskell. Options are lists: each
 * call appends 'value', and a NULL value clears 'key'. They are
 * process-wide, and come before the environment variables that play the
 * same part (LUA_PATH, PYTHONPATH...). They must be set before the language
 * starts: UGLY_ERR_IN_USE once it has loaded, and after unloading too,
 * unless its plugin was torn down (UGLY_CAP_RESTARTABLE with a 'term'). A
 * key its plugin doesn't take fails the load with UGLY_ERR_USAGE.
 */
ugly_status ugly_configure(ugly_ctx *ctx, const char *lang, const char *key, const char *value) ;
const char *ugly_lang_name(const ugly_lang *lang) ;
uint32_t ugly_lang_caps(const ugly_lang *lang) ;
/*
 * Undoes one ugly_lang_load. The last one is refused with UGLY_ERR_IN_USE while
 * runtimes are alive. A plugin without UGLY_CAP_RESTARTABLE stays mapped.
 */
ugly_status ugly_lang_unload(ugly_ctx *ctx, ugly_lang *lang) ;

/* A new interpreter, owned by (and bound to) the calling thread. */
ugly_status ugly_rt_new(ugly_ctx *ctx, ugly_lang *lang, ugly_rt **out) ;

/*
 * Wraps an interpreter that already exists (the host's own), so its values
 * can be exported as handles. This is how a language binding works: a binding
 * is that language's plugin in attach mode. 'native' is plugin-specific
 * (a PerlInterpreter*, a lua_State*, ...). Requires UGLY_CAP_ATTACH.
 * (Python ignores it; Java takes a JNIEnv*, JS a JSContext*.)
 * ugly_rt_delete detaches: the interpreter stays the host's, and may be
 * attached again. An interpreter has one runtime: UGLY_ERR_IN_USE for a
 * second attach, UGLY_ERR_NOT_SUPPORTED where the language has one runtime
 * per process and it exists.
 */
ugly_status ugly_rt_attach(ugly_ctx *ctx, ugly_lang *lang, void *native, ugly_rt **out) ;

/*
 * Destroys the interpreter (or detaches). Live handles whose home is rt are
 * released first, while the interpreter still runs (so finalizers run), and
 * then become stale: proxies for them in other runtimes fail with
 * UGLY_ERR_STALE_HANDLE from then on. Not refused for live handles (see
 * contract.md, section 7), but UGLY_ERR_IN_USE while a call into rt is in
 * progress. A call on another thread that comes too late gets
 * UGLY_ERR_STALE_HANDLE, even with a handle it looked up just before.
 * The rt pointer must not be used after this returns UGLY_OK: its memory
 * may already hold another runtime.
 */
ugly_status ugly_rt_delete(ugly_ctx *ctx, ugly_rt *rt) ;
ugly_lang *ugly_rt_lang(const ugly_rt *rt) ;

/*
 * "The runtime of language 'name' for this thread": the oldest live runtime
 * of it owned by this thread (whoever created it), or else a new one, which
 * the ctx owns and deletes in ugly_ctx_delete (unloading the language if
 * this call loaded it). What a binding's ugly.module(lang, name) uses.
 *
 * For a language with UGLY_CAP_ANY_THREAD, a live runtime created on another
 * thread is shared rather than a new one made (Python has only one): the ctx
 * holds a share, and a runtime ugly_rt_get created is deleted with its last
 * share, on whichever thread drops it. One deleted while shared is dead at
 * once (its handles are stale) and freed with its last share.
 */
ugly_status ugly_rt_get(ugly_ctx *ctx, const char *name, ugly_rt **out) ;
/* The oldest live runtime of lang owned by the calling thread, or NULL. */
ugly_rt *ugly_rt_find(ugly_ctx *ctx, ugly_lang *lang) ;

/*
 * Loads a library/module ("calc", "os.path", "./x.js") and returns it as a
 * handle. A compiled language finds only modules built for it (Haskell's
 * module libraries), and may refuse globals with UGLY_ERR_NOT_SUPPORTED.
 */
ugly_status ugly_rt_import(ugly_ctx *ctx, ugly_rt *rt, const char *name, ugly_handle *out) ;
/* The runtime's global namespace (Lua _G, Python __main__, JS globalThis, Perl main::). */
ugly_status ugly_rt_globals(ugly_ctx *ctx, ugly_rt *rt, ugly_handle *out) ;
/* Optional (UGLY_CAP_EVAL): an expression's value; statements give what their language makes of them (contract §2). */
ugly_status ugly_rt_eval(ugly_ctx *ctx, ugly_rt *rt, const char *code, size_t len, ugly_kind want, ugly_val *out) ;


/* ------------------------------------------------------------------ */
/* Handles: ownership                                                 */
/* ------------------------------------------------------------------ */

/* Another owned reference to the same value (for keeping a borrowed handle). */
ugly_status ugly_dup(ugly_ctx *ctx, ugly_handle h, ugly_handle *out) ;
/*
 * Drops an owned reference. Safe from any thread, and ctx may be NULL (a GC
 * finalizer thread may have none): off the home thread, the native release
 * is deferred to the next entry into the home runtime.
 */
void ugly_release(ugly_ctx *ctx, ugly_handle h) ;
/* Whether two handles (owned or borrowed) name the same value. */
ugly_status ugly_same(ugly_ctx *ctx, ugly_handle a, ugly_handle b, bool *out) ;
/*
 * A handle's home runtime: the language its value lives in is
 * ugly_lang_name(ugly_rt_lang(rt)), "c" for C callables and core lists and
 * maps (libugly 2.9). UGLY_ERR_STALE_HANDLE once that runtime is gone; the
 * pointer is only good while the handle is live.
 */
ugly_status ugly_handle_rt(ugly_ctx *ctx, ugly_handle h, ugly_rt **out) ;


/* ------------------------------------------------------------------ */
/* Handles: the interop protocol                                      */
/* ------------------------------------------------------------------ */

/* What a handle supports. A value can have several traits (a Python list has ELEMENTS and MEMBERS). */
#define UGLY_TRAIT_MEMBERS       (1u << 0)  /* named: what the language's dot reaches (fields, attributes, methods) */
#define UGLY_TRAIT_ELEMENTS      (1u << 1)  /* integer-indexed, with a length */
#define UGLY_TRAIT_CALLABLE      (1u << 2)  /* ugly_call */
#define UGLY_TRAIT_INSTANTIABLE  (1u << 3)  /* ugly_new: classes, constructors */
/*
 * ELEMENTS whose count never changes (a tuple, an array, an immutable or lazy
 * list): ugly_splice is refused without asking for the length. A plugin
 * reports it where it knows, and must for a sequence that may be unbounded.
 */
#define UGLY_TRAIT_FIXED_SIZE    (1u << 4)
/*
 * Its language's own loop takes it (Python for, JS for...of, Lua's generic
 * for over a function, Java's for-each, C# foreach): ugly_iter (libugly 2.7).
 */
#define UGLY_TRAIT_ITERABLE      (1u << 5)
/*
 * A keyed collection: a Python dict, a Lua table, a Perl hash, a JS Map, a
 * Java Map, a C# dictionary (libugly 2.8). Its entries are apart from its
 * members: a dict's key "get" is an entry, its method get a member.
 */
#define UGLY_TRAIT_ENTRIES       (1u << 6)

/* Traits, plus the type name in the home language's terms ("dict", "HASH", "table"). */
ugly_status ugly_describe(ugly_ctx *ctx, ugly_handle h, uint32_t *traits, ugly_val *type_name) ;
/*
 * One trait's name, the same in every binding: "members", "elements",
 * "callable", "instantiable", "fixed_size", "iterable", "entries"; NULL for
 * anything but one known trait (libugly 2.9).
 */
const char *ugly_trait_name(uint32_t trait) ;

ugly_status ugly_get_member(ugly_ctx *ctx, ugly_handle h, const char *name, ugly_kind want, ugly_val *out) ;
ugly_status ugly_set_member(ugly_ctx *ctx, ugly_handle h, const char *name, ugly_val v) ;
/*
 * Removes a member (Python del, Lua t[k] = nil, JS delete, Perl delete,
 * Map.remove). A member that isn't there is not an error.
 * UGLY_ERR_NOT_CAPABLE if the value's members can't be removed.
 */
ugly_status ugly_delete_member(ugly_ctx *ctx, ugly_handle h, const char *name) ;
/* The member names, as a core list handle of strings. */
ugly_status ugly_member_names(ugly_ctx *ctx, ugly_handle h, ugly_handle *out) ;

/*
 * Entries (contract §2, libugly 2.8): a keyed collection's, by key. A key is
 * any value, compared as the collection's own language compares keys; one it
 * can't hold (a Perl hash takes strings) isn't there to get or delete
 * (UGLY_ERR_NOT_FOUND, and nothing to delete), and is UGLY_ERR_TYPE to set.
 * Deleting an entry that isn't there is not an error. UGLY_ERR_NOT_CAPABLE
 * for a value without UGLY_TRAIT_ENTRIES, or one whose entries can't change.
 */
ugly_status ugly_get_entry(ugly_ctx *ctx, ugly_handle h, ugly_val key, ugly_kind want, ugly_val *out) ;
ugly_status ugly_set_entry(ugly_ctx *ctx, ugly_handle h, ugly_val key, ugly_val v) ;
ugly_status ugly_delete_entry(ugly_ctx *ctx, ugly_handle h, ugly_val key) ;
/* How many entries. */
ugly_status ugly_entry_count(ugly_ctx *ctx, ugly_handle h, int64_t *out) ;
/*
 * An iterator over the keys, for ugly_next: an owned handle, in the
 * collection's own order. What changing the collection meanwhile does is its
 * language's rule (Python raises, Lua's next is undefined for a new key).
 */
ugly_status ugly_entry_keys(ugly_ctx *ctx, ugly_handle h, ugly_handle *out) ;

/*
 * A sequence may be unbounded (a lazy Haskell list): its length then doesn't
 * return. To walk one, read by index until UGLY_ERR_NOT_FOUND.
 */
ugly_status ugly_length(ugly_ctx *ctx, ugly_handle h, int64_t *out) ;
ugly_status ugly_get_index(ugly_ctx *ctx, ugly_handle h, int64_t i, ugly_kind want, ugly_val *out) ;
ugly_status ugly_set_index(ugly_ctx *ctx, ugly_handle h, int64_t i, ugly_val v) ;
/*
 * Replaces 'remove' elements from 'offset' with the 'n' values of 'insert',
 * resizing the sequence: append is (length, 0, v, 1), pop is (length - 1,
 * 1, NULL, 0), clear is (0, length, NULL, 0). The range must lie within
 * 0..length, otherwise UGLY_ERR_NOT_FOUND (the core checks it, with
 * ugly_length, before the plugin runs). UGLY_ERR_NOT_CAPABLE for a sequence
 * of fixed size (a Java array, a Python tuple): from the core, before that
 * check, when describe reports UGLY_TRAIT_FIXED_SIZE, else from the plugin.
 */
ugly_status ugly_splice(ugly_ctx *ctx, ugly_handle h, int64_t offset, int64_t remove, const ugly_val *insert, size_t n) ;

/*
 * Iteration (contract §2, libugly 2.7): what the value's language's own loop
 * does, or UGLY_ERR_NOT_CAPABLE. ugly_iter gives an iterator, an owned
 * handle whose home is h's; on an iterator, it gives that iterator again.
 * Releasing the last reference closes it, as an early break would (a Python
 * generator's close, JS return(), C# Dispose()).
 */
ugly_status ugly_iter(ugly_ctx *ctx, ugly_handle h, ugly_handle *out) ;
/*
 * Runs iterator 'it' for at most 'max' (>= 1) more values, each converted to
 * 'want', into out[0..*got), owned by the caller. *got < max means it is
 * exhausted (*got == 0: it already was). Nothing runs ahead: a generator's
 * code runs only as far as the values asked for, so an infinite one is fine.
 * On an error, out[0..*got) still holds the values before it (owned), and
 * the error is the ctx's.
 */
ugly_status ugly_next(ugly_ctx *ctx, ugly_handle it, ugly_kind want, ugly_val *out, size_t max, size_t *got) ;

/*
 * h as its language stringifies it (Python str(), Lua tostring, Perl "",
 * JS String(), Java toString(), C# ToString(), Haskell show): a STRING, or
 * BYTES where the language's string isn't valid UTF-8 (Lua, Perl).
 * UGLY_ERR_NOT_SUPPORTED where the language has none for the value. Not
 * want = STRING, which converts only what the language converts implicitly.
 */
ugly_status ugly_to_string(ugly_ctx *ctx, ugly_handle h, ugly_val *out) ;

/*
 * 'want' is the kind the caller needs back. UGLY_ANY lets the home language
 * pick its natural kind; anything else is converted by the home plugin with
 * that language's own rules (a Perl "42" becomes INT; a Python "42" is
 * UGLY_ERR_TYPE). A plugin may also use it to choose what runs (Haskell: a
 * polymorphic function's instantiation, by its result), never to return
 * another kind.
 */
ugly_status ugly_call(ugly_ctx *ctx, ugly_handle fn, const ugly_val *args, size_t nargs, ugly_kind want, ugly_val *out) ;
/* A method call, with the language's own receiver semantics (self, this, invocant, ':'). */
ugly_status ugly_invoke(ugly_ctx *ctx, ugly_handle obj, const char *method, const ugly_val *args, size_t nargs, ugly_kind want, ugly_val *out) ;
/* Constructs an instance (Python Class(), JS new, Perl Class->new, Lua Class.new). */
ugly_status ugly_new(ugly_ctx *ctx, ugly_handle cls, const ugly_val *args, size_t nargs, ugly_handle *out) ;

/*
 * Call options (contract §11): keyword arguments, an overload hint, a call
 * context. The callee's language honours each with its own meaning (Python
 * **kwargs, Perl trailing name => value pairs and call context, a Java
 * overload), or refuses the call with UGLY_ERR_NOT_SUPPORTED: options are
 * never dropped. Keyword values are borrowed for the call, like arguments.
 * With no options (opts NULL or empty), these are ugly_call, ugly_invoke
 * and ugly_new.
 */
typedef struct ugly_kwarg {
	const char *name ;           /* UTF-8 */
	ugly_val value ;
} ugly_kwarg ;

typedef struct ugly_opts {
	uint32_t size ;              /* sizeof(ugly_opts), so fields can be added */
	const ugly_kwarg *kwargs ;
	size_t nkwargs ;
	const char *hint ;           /* language-specific (Java: "int,java.lang.String"); NULL for none */
	const char *context ;        /* "list", "scalar" or "void"; NULL for the language's default */
} ugly_opts ;

#define UGLY_OPTS_INIT { sizeof(ugly_opts), NULL, 0, NULL, NULL }

ugly_status ugly_call_opts(ugly_ctx *ctx, ugly_handle fn, const ugly_val *args, size_t nargs,
	const ugly_opts *opts, ugly_kind want, ugly_val *out) ;
ugly_status ugly_invoke_opts(ugly_ctx *ctx, ugly_handle obj, const char *method, const ugly_val *args,
	size_t nargs, const ugly_opts *opts, ugly_kind want, ugly_val *out) ;
ugly_status ugly_new_opts(ugly_ctx *ctx, ugly_handle cls, const ugly_val *args, size_t nargs,
	const ugly_opts *opts, ugly_handle *out) ;


/* ------------------------------------------------------------------ */
/* Values made by the host                                            */
/* ------------------------------------------------------------------ */

/*
 * A C function as a callable handle: the callback mechanism. Any runtime can
 * call it like a native function. Its home is the calling thread's host
 * runtime. free_data runs when the last reference is released.
 */
typedef ugly_status (*ugly_c_fn)(ugly_ctx *ctx, void *data, const ugly_val *args, size_t nargs,
	ugly_kind want, ugly_val *out) ;
ugly_status ugly_callable_new(ugly_ctx *ctx, ugly_c_fn fn, void *data, void (*free_data)(void *),
	ugly_handle *out) ;

/* Core-owned containers that implement the protocol, so a host can pass a list or a map to any runtime. */
ugly_status ugly_list_new(ugly_ctx *ctx, const ugly_val *items, size_t n, ugly_handle *out) ;
ugly_status ugly_map_new(ugly_ctx *ctx, ugly_handle *out) ;

/* For a C function returning a value it computed: copies into memory the result owns. */
ugly_status ugly_val_set_string(ugly_ctx *ctx, ugly_val *out, const char *p, size_t len) ;
ugly_status ugly_val_set_bytes(ugly_ctx *ctx, ugly_val *out, const uint8_t *p, size_t len) ;


#ifdef __cplusplus
}
#endif

#endif
