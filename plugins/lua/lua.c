/*
 * The Lua 5.4 plugin. Each runtime is a lua_State.
 *
 * - Native refs are registry references (luaL_ref), encoded as pointers.
 *   Identity is lua_topointer() for tables, functions, userdata and threads.
 * - Every operation runs its body under lua_pcall, so a Lua error never
 *   longjmps across the core: Lua code that fails becomes a ugly_error at
 *   the boundary.
 * - Foreign values appear in Lua as "ugly.proxy" userdata (one owned handle
 *   each; released by __gc), cached per handle in a weak table so the same
 *   foreign value is the same proxy (== holds). Proxies unwrap to their
 *   handle on the way out.
 * - A ugly_error raised into Lua travels as an "ugly.error" userdata. If it
 *   escapes Lua unhandled, the original error is restored unchanged; if Lua
 *   code reads e.payload, it gets the original exception object.
 * - Elements are 0-based in the protocol and 1-based in Lua: ugly index i is
 *   Lua index i + 1, in both directions.
 */
#include <limits.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

#include <lua.h>
#include <lauxlib.h>
#include <lualib.h>

/* Lua 5.3 and 5.4 (-Dlua_version): what 5.4 added that this file uses. */
#if LUA_VERSION_NUM < 503
#error "the Lua plugin needs Lua 5.3 or 5.4"
#elif LUA_VERSION_NUM == 503
#define lua_newuserdatauv(L, size, nuv) lua_newuserdata((L), (size))
#define lua_setiuservalue(L, idx, n) lua_setuservalue((L), (idx))
#define lua_getiuservalue(L, idx, n) lua_getuservalue((L), (idx))
#endif

#include "ugly_plugin.h"


#define PROXY_MT "ugly.proxy"
#define ERROR_MT "ugly.error"
#define KW_MT "ugly.kw"
#define OPTS_MT "ugly.opts"
#define ITER_MT "ugly.iterator"
#define PROXY_CACHE "ugly.proxies"

#define REF(p) ((int)(intptr_t)(p))

/*
 * Stack slots to ask Lua for before pushing n arguments (lua_checkstack):
 * the arguments, plus what converting one needs. Lua doesn't check pushes,
 * and guarantees a C function only 20 free slots. Too many to count is
 * refused by Lua like any size past its limit.
 */
#define ARG_SLOTS(n) ((n) < (size_t)(INT_MAX - 8) ? (int)(n) + 8 : INT_MAX)
#define PTR(r) ((void *)(intptr_t)(r))

#define RT_KEY "ugly.rt"

typedef struct lrt {
	lua_State *L ;       /* the main state */
	ugly_rt *urt ;
	int owns ;           /* created by rt_new (closed on delete), not attached */
	int shared ;         /* run by several threads, one at a time (ugly.shared_by_threads) */

	/* The hook interrupt_hook took the place of (the host's, in an attached state), put back when it runs. */
	lua_Hook hook ;
	int hook_mask, hook_count ;
} lrt ;

typedef struct { ugly_handle h ; uint32_t traits ; } proxy ;     /* traits: the value's, as described when the proxy was made */

static int proxy_fn(lua_State *L) ;

/*
 * Our proxy at idx, or NULL. A foreign function (callable, not a class) is
 * a C closure, proxy_fn, holding its proxy userdata as upvalue 1, so that
 * Lua's C library takes it wherever it wants a function (string.gsub,
 * table.sort, coroutine.wrap...); everything else is the userdata itself.
 */
static proxy *to_proxy(lua_State *L, int idx){
	proxy *p = luaL_testudata(L, idx, PROXY_MT) ;
	if ((p == NULL)&&(lua_tocfunction(L, idx) == proxy_fn)&&(lua_getupvalue(L, idx, 1) != NULL)){
		p = luaL_testudata(L, -1, PROXY_MT) ;     /* the closure keeps it alive */
		lua_pop(L, 1) ;
	}
	return p ;
}
typedef struct { ugly_error *err ; } errbox ;

/*
 * An iterator over a Lua function (ugly_iter): the generic for's state.
 * Its user value is { f, control }; each step is f(nil, control), and the
 * first value returned is the next control, until nil.
 */
typedef struct { int done ; } lua_iter ;


/* One step of the iterator at idx: pushes the value and returns 1, or returns 0 at the end. May raise. */
static int iter_advance(lua_State *L, int idx){
	lua_iter *it = luaL_checkudata(L, idx, ITER_MT) ;
	if (it->done){
		return 0 ;
	}
	idx = lua_absindex(L, idx) ;
	lua_getiuservalue(L, idx, 1) ;
	lua_rawgeti(L, -1, 1) ;
	lua_pushnil(L) ;
	lua_rawgeti(L, -3, 2) ;
	lua_call(L, 2, 1) ;
	if (lua_isnil(L, -1)){
		it->done = 1 ;     /* the for loop would stop here: so does the iterator */
		lua_pop(L, 2) ;
		return 0 ;
	}
	lua_pushvalue(L, -1) ;
	lua_rawseti(L, -3, 2) ;
	lua_remove(L, -2) ;
	return 1 ;
}


/* The runtime a state (or one of its coroutines) belongs to, from the registry. */
static lrt *R(lua_State *L){
	lua_getfield(L, LUA_REGISTRYINDEX, RT_KEY) ;
	lrt *r = lua_touserdata(L, -1) ;
	lua_pop(L, 1) ;
	return r ;
}


/* ---------------------------------------------------------------- */
/* Strings                                                          */
/* ---------------------------------------------------------------- */

static int valid_utf8(const unsigned char *s, size_t len){
	size_t i = 0 ;
	while (i < len){
		unsigned char c = s[i] ;
		size_t n ;
		uint32_t cp ;
		if (c < 0x80){ i++ ; continue ; }
		else if ((c & 0xE0) == 0xC0){ n = 1 ; cp = c & 0x1F ; }
		else if ((c & 0xF0) == 0xE0){ n = 2 ; cp = c & 0x0F ; }
		else if ((c & 0xF8) == 0xF0){ n = 3 ; cp = c & 0x07 ; }
		else { return 0 ; }
		if (i + n >= len){
			return 0 ;     /* truncated sequence */
		}
		size_t k ;
		for (k = 1 ; k <= n ; k++){
			if ((s[i + k] & 0xC0) != 0x80){
				return 0 ;
			}
			cp = (cp << 6) | (s[i + k] & 0x3F) ;
		}
		if ((n == 1 && cp < 0x80)||(n == 2 && cp < 0x800)||(n == 3 && cp < 0x10000)||
			(cp > 0x10FFFF)||((cp >= 0xD800)&&(cp <= 0xDFFF))){
			return 0 ;     /* overlong, out of range, or a surrogate */
		}
		i += n + 1 ;
	}
	return 1 ;
}


/* ---------------------------------------------------------------- */
/* Lua -> ugly_val                                                  */
/* ---------------------------------------------------------------- */

static ugly_status type_error(ugly_ctx *ctx, lrt *r, const char *what, int idx){
	char msg[160] ;
	snprintf(msg, sizeof(msg), "can't convert a Lua %s to %s", luaL_typename(r->L, idx), what) ;
	return ugly_fail(ctx, r->urt, UGLY_ERR_TYPE, "TypeError", msg) ;
}


/* Exports the Lua value at idx as an owned handle (unwrapping our proxies). */
static ugly_status export(ugly_ctx *ctx, lrt *r, lua_State *L, int idx, ugly_handle *out){
	proxy *p = to_proxy(L, idx) ;
	if (p != NULL){
		return ugly_dup(ctx, p->h, out) ;
	}
	uintptr_t identity = (uintptr_t)lua_topointer(L, idx) ;
	lua_pushvalue(L, idx) ;
	int ref = luaL_ref(L, LUA_REGISTRYINDEX) ;
	return ugly_export(ctx, r->urt, PTR(ref), identity, out) ;
}


/* The Lua value at idx as a result of kind 'want', by Lua's own conversion rules. */
static ugly_status to_val(ugly_ctx *ctx, lrt *r, lua_State *L, int idx, ugly_kind want, ugly_val *out){
	idx = lua_absindex(L, idx) ;
	int t = lua_type(L, idx) ;
	*out = ugly_null() ;

	if (want == UGLY_ANY){
		switch (t){
			case LUA_TNIL: case LUA_TNONE: return UGLY_OK ;
			case LUA_TBOOLEAN: want = UGLY_BOOL ; break ;
			case LUA_TNUMBER: want = (lua_isinteger(L, idx) ? UGLY_INT : UGLY_DOUBLE) ; break ;
			case LUA_TSTRING: {
				size_t len ;
				const char *s = lua_tolstring(L, idx, &len) ;
				want = (valid_utf8((const unsigned char *)s, len) ? UGLY_STRING : UGLY_BYTES) ;
				break ;
			}
			default: want = UGLY_HANDLE ; break ;
		}
	}

	switch (want){
		case UGLY_NULL:
			return (t == LUA_TNIL ? UGLY_OK : type_error(ctx, r, "null", idx)) ;
		case UGLY_BOOL:
			/* Lua's truthiness: only nil and false are false. */
			*out = ugly_bool(lua_toboolean(L, idx)) ;
			return UGLY_OK ;
		case UGLY_INT: {
			int isnum = 0 ;
			lua_Integer i = lua_tointegerx(L, idx, &isnum) ;    /* exact floats and numeric strings convert */
			if (! isnum){
				return type_error(ctx, r, "an integer", idx) ;
			}
			*out = ugly_int((int64_t)i) ;
			return UGLY_OK ;
		}
		case UGLY_DOUBLE: {
			int isnum = 0 ;
			lua_Number d = lua_tonumberx(L, idx, &isnum) ;
			if (! isnum){
				return type_error(ctx, r, "a double", idx) ;
			}
			*out = ugly_double((double)d) ;
			return UGLY_OK ;
		}
		case UGLY_STRING:
		case UGLY_BYTES: {
			if ((t != LUA_TSTRING)&&(t != LUA_TNUMBER)){
				return type_error(ctx, r, (want == UGLY_STRING ? "a string" : "bytes"), idx) ;
			}
			lua_pushvalue(L, idx) ;                /* lua_tolstring converts numbers in place: use a copy */
			size_t len ;
			const char *s = lua_tolstring(L, -1, &len) ;
			ugly_status st ;
			if (want == UGLY_STRING){
				st = (valid_utf8((const unsigned char *)s, len)
					? ugly_val_set_string(ctx, out, s, len)
					: ugly_fail(ctx, r->urt, UGLY_ERR_TYPE, "TypeError", "string is not valid UTF-8")) ;
			}
			else {
				st = ugly_val_set_bytes(ctx, out, (const uint8_t *)s, len) ;
			}
			lua_pop(L, 1) ;
			return st ;
		}
		case UGLY_HANDLE: {
			if ((t != LUA_TTABLE)&&(t != LUA_TFUNCTION)&&(t != LUA_TUSERDATA)&&(t != LUA_TTHREAD)){
				return type_error(ctx, r, "a handle", idx) ;
			}
			ugly_handle h ;
			ugly_status st = export(ctx, r, L, idx, &h) ;
			if (st == UGLY_OK){
				*out = ugly_hval(h) ;
			}
			return st ;
		}
		default:
			return UGLY_ERR_USAGE ;
	}
}


/* ---------------------------------------------------------------- */
/* ugly_val -> Lua                                                  */
/* ---------------------------------------------------------------- */

/*
 * Pushes a proxy for a foreign handle: one per value (cached), owning one
 * reference. A function (callable, not a class) becomes a real Lua function
 * (to_proxy); the cost is f.attr on it, since Lua functions share one
 * metatable. Classes stay userdata, so date.today() still works.
 */
static ugly_status push_proxy(ugly_ctx *ctx, lrt *r, lua_State *L, ugly_handle borrowed){
	ugly_handle h ;
	ugly_status st = ugly_dup(ctx, borrowed, &h) ;     /* the owned handle: the same id for the same value */
	if (st != UGLY_OK){
		return st ;
	}
	lua_getfield(L, LUA_REGISTRYINDEX, PROXY_CACHE) ;
	lua_rawgetp(L, -1, (void *)(uintptr_t)h) ;
	if (! lua_isnil(L, -1)){
		lua_remove(L, -2) ;
		ugly_release(ctx, h) ;    /* the cached proxy already holds a reference */
		return UGLY_OK ;
	}
	lua_pop(L, 1) ;
	uint32_t traits = 0 ;
	ugly_val type_name = ugly_null() ;
	if (ugly_describe(ctx, h, &traits, &type_name) == UGLY_OK){
		ugly_val_release(ctx, &type_name) ;
	}
	proxy *p = lua_newuserdatauv(L, sizeof(proxy), 0) ;
	p->h = h ;
	p->traits = traits ;
	luaL_setmetatable(L, PROXY_MT) ;
	if ((traits & UGLY_TRAIT_CALLABLE)&&(! (traits & UGLY_TRAIT_INSTANTIABLE))){
		lua_pushcclosure(L, proxy_fn, 1) ;
	}
	lua_pushvalue(L, -1) ;
	lua_rawsetp(L, -3, (void *)(uintptr_t)h) ;
	lua_remove(L, -2) ;
	return UGLY_OK ;
}


/* Pushes an argument (borrowed): our own values resolve to the original (rule 5), foreign ones get a proxy. */
static ugly_status push_val(ugly_ctx *ctx, lrt *r, lua_State *L, ugly_val v){
	switch (v.kind){
		case UGLY_NULL: lua_pushnil(L) ; return UGLY_OK ;
		case UGLY_BOOL: lua_pushboolean(L, v.as.b) ; return UGLY_OK ;
		case UGLY_INT: lua_pushinteger(L, (lua_Integer)v.as.i) ; return UGLY_OK ;
		case UGLY_DOUBLE: lua_pushnumber(L, (lua_Number)v.as.d) ; return UGLY_OK ;
		case UGLY_STRING: lua_pushlstring(L, v.as.str.ptr, v.as.str.len) ; return UGLY_OK ;
		case UGLY_BYTES: lua_pushlstring(L, (const char *)v.as.bytes.ptr, v.as.bytes.len) ; return UGLY_OK ;
		case UGLY_HANDLE: {
			void *ref = NULL ;
			ugly_status st = ugly_resolve(ctx, r->urt, v.as.h, &ref) ;
			if (st != UGLY_OK){
				return st ;
			}
			if (ref != NULL){
				lua_rawgeti(L, LUA_REGISTRYINDEX, REF(ref)) ;
				return UGLY_OK ;
			}
			return push_proxy(ctx, r, L, v.as.h) ;
		}
		default:
			return UGLY_ERR_USAGE ;
	}
}


/* ---------------------------------------------------------------- */
/* Errors at the boundary                                           */
/* ---------------------------------------------------------------- */

/*
 * Raises the ctx's current error in Lua. If its payload is one of our own
 * values (a Lua error coming home), that original value is raised (rule 7);
 * otherwise an ugly.error. Never returns.
 */
static int throw_ugly_error(lua_State *L, ugly_ctx *ctx, ugly_status st){
	lrt *r = R(L) ;
	if (ugly_last_error(ctx) == NULL){
		/* A failure that recorded no error (e.g. a stale handle met while converting). */
		ugly_fail(ctx, r->urt, st, "Error", "operation failed") ;
	}
	ugly_error *err = ugly_take_error(ctx) ;
	ugly_handle payload = UGLY_NO_HANDLE ;
	void *ref = NULL ;
	if ((err != NULL)&&(ugly_error_payload(ctx, err, &payload) == UGLY_OK)&&(payload != UGLY_NO_HANDLE)
		&&(ugly_resolve(ctx, r->urt, payload, &ref) == UGLY_OK)&&(ref != NULL)){
		lua_rawgeti(L, LUA_REGISTRYINDEX, REF(ref)) ;
		ugly_release(ctx, payload) ;
		ugly_error_free(err) ;
		return lua_error(L) ;
	}
	ugly_release(ctx, payload) ;
	errbox *b = lua_newuserdatauv(L, sizeof(errbox), 1) ;
	b->err = err ;
	luaL_setmetatable(L, ERROR_MT) ;
	return lua_error(L) ;
}


/*
 * An ugly.error that escapes gives its error back to the core (rule 7), so
 * it keeps a copy of what Lua code reads from it (type, message, language,
 * payload) in its user value: Lua may hold on to it, read it, or raise it
 * again. The box is at idx.
 */
static void error_keep(ugly_ctx *ctx, lrt *r, lua_State *L, int idx, const ugly_error *e){
	idx = lua_absindex(L, idx) ;
	lua_createtable(L, 0, 5) ;
	lua_pushstring(L, ugly_error_type(e)) ;
	lua_setfield(L, -2, "type") ;
	lua_pushstring(L, ugly_error_message(e)) ;
	lua_setfield(L, -2, "message") ;
	lua_pushstring(L, ugly_error_language(e)) ;
	lua_setfield(L, -2, "language") ;
	lua_pushboolean(L, ugly_error_status(e) == UGLY_ERR_INTERRUPTED) ;
	lua_setfield(L, -2, "interrupted") ;
	ugly_handle h = UGLY_NO_HANDLE ;
	if ((ugly_error_payload(ctx, e, &h) == UGLY_OK)&&(h != UGLY_NO_HANDLE)){
		if (push_val(ctx, r, L, ugly_hval(h)) == UGLY_OK){
			lua_setfield(L, -2, "payload") ;
		}
		ugly_release(ctx, h) ;
	}
	lua_setiuservalue(L, idx, 1) ;
}


/*
 * Interruption (rule 10). lua_interrupt, in a signal handler on the thread
 * that runs the state, sets this hook as lua.c's own handler does (Lua
 * allows lua_sethook there, and nowhere else: from another thread it would
 * walk frames the running state may free). The hook runs at the state's
 * next instruction, call or return, puts back the hook it replaced, and
 * raises an ugly.error with status UGLY_ERR_INTERRUPTED if the core says
 * the interrupt is still to be taken. It is set on the main thread of the
 * state: a coroutine that loops is stopped when it yields or returns.
 */
static void interrupt_hook(lua_State *L, lua_Debug *ar){
	(void)ar ;
	lrt *r = R(L) ;
	if (r == NULL){
		lua_sethook(L, NULL, 0, 0) ;     /* detached since */
		return ;
	}
	lua_sethook(L, r->hook, r->hook_mask, r->hook_count) ;
	ugly_ctx *ctx = ugly_current_ctx() ;
	if (ugly_interrupted(ctx)){
		throw_ugly_error(L, ctx, ugly_fail(ctx, r->urt, UGLY_ERR_INTERRUPTED, "Interrupted", "interrupted")) ;
	}
}


static void lua_interrupt(ugly_rt *rt, void *native, ugly_ctx *target){
	(void)rt ;
	lrt *r = native ;
	if (! ugly_ctx_on_thread(target)){
		return ;     /* not ours to tell from here: the core stops it at its next call out */
	}
	lua_Hook now = lua_gethook(r->L) ;
	if (now != interrupt_hook){
		r->hook = now ;
		r->hook_mask = lua_gethookmask(r->L) ;
		r->hook_count = lua_gethookcount(r->L) ;
	}
	lua_sethook(r->L, interrupt_hook, LUA_MASKCALL | LUA_MASKRET | LUA_MASKCOUNT, 1) ;
}


/* The Lua error value at the top of the stack, escaping to the core (popped). */
static ugly_status lua_failure(ugly_ctx *ctx, lrt *r){
	lua_State *L = r->L ;

	/* Our own wrapper: the original error goes back out unchanged (rule 7). */
	errbox *b = luaL_testudata(L, -1, ERROR_MT) ;
	if ((b != NULL)&&(b->err != NULL)){
		ugly_error *e = b->err ;
		error_keep(ctx, r, L, -1, e) ;
		b->err = NULL ;
		lua_pop(L, 1) ;
		return ugly_restore_error(ctx, e) ;
	}
	/* Raised again after it escaped once: its foreign payload, with its type and message (as Python does). */
	if (b != NULL){
		lua_getiuservalue(L, -1, 1) ;
		if (lua_istable(L, -1)){
			char type[64] ;
			/* An interruption stays one, however often Lua raises it again. */
			lua_getfield(L, -1, "interrupted") ;
			int interrupted = lua_toboolean(L, -1) ;
			lua_pop(L, 1) ;
			if (interrupted){
				lua_getfield(L, -1, "type") ;
				snprintf(type, sizeof(type), "%s", (lua_isstring(L, -1) ? lua_tostring(L, -1) : "Interrupted")) ;
				lua_getfield(L, -2, "message") ;
				ugly_status st = ugly_fail(ctx, r->urt, UGLY_ERR_INTERRUPTED, type,
					(lua_isstring(L, -1) ? lua_tostring(L, -1) : "interrupted")) ;
				lua_pop(L, 4) ;
				return st ;
			}
			lua_getfield(L, -1, "type") ;
			snprintf(type, sizeof(type), "%s", (lua_isstring(L, -1) ? lua_tostring(L, -1) : "error")) ;
			lua_getfield(L, -2, "message") ;     /* stays on the stack while it's used */
			const char *message = (lua_isstring(L, -1) ? lua_tostring(L, -1) : type) ;
			lua_getfield(L, -3, "payload") ;
			proxy *p = to_proxy(L, -1) ;
			if (p != NULL){
				ugly_handle h ;
				ugly_status st = ugly_dup(ctx, p->h, &h) ;
				st = ugly_raise_handle(ctx, r->urt, type, message, (st == UGLY_OK ? h : UGLY_NO_HANDLE)) ;
				lua_pop(L, 5) ;
				return st ;
			}
			/* No foreign payload: the box itself is the payload, below, with the kept type and message. */
			lua_pop(L, 1) ;
			lua_pushvalue(L, -4) ;
			int ref = luaL_ref(L, LUA_REGISTRYINDEX) ;
			ugly_status st = ugly_raise_native(ctx, r->urt, type, message, PTR(ref), (uintptr_t)lua_topointer(L, -4)) ;
			lua_pop(L, 4) ;
			return st ;
		}
		lua_pop(L, 1) ;
	}

	/* type: the metatable's __name, or "error" for a string, or the Lua type. */
	char type[64] ;
	if (luaL_getmetafield(L, -1, "__name") == LUA_TSTRING){
		snprintf(type, sizeof(type), "%s", lua_tostring(L, -1)) ;
		lua_pop(L, 1) ;
	}
	else {
		snprintf(type, sizeof(type), "%s", (lua_type(L, -1) == LUA_TSTRING ? "error" : luaL_typename(L, -1))) ;
	}

	/*
	 * message: the string itself, or a 'message' field (raw: no metamethods
	 * outside a pcall), or the type. Whole: it points into the error value,
	 * which stays on the stack (and keeps its field alive) until the error
	 * is recorded, and the core copies it.
	 */
	const char *message = type ;
	if (lua_type(L, -1) == LUA_TSTRING){
		message = lua_tostring(L, -1) ;
	}
	else if (lua_type(L, -1) == LUA_TTABLE){
		lua_pushliteral(L, "message") ;
		if (lua_rawget(L, -2) == LUA_TSTRING){
			message = lua_tostring(L, -1) ;
		}
		lua_pop(L, 1) ;
	}

	/* A rethrown proxy: the payload is the foreign value itself. */
	proxy *p = to_proxy(L, -1) ;
	if (p != NULL){
		ugly_handle h ;
		ugly_status st = ugly_dup(ctx, p->h, &h) ;
		if (st != UGLY_OK){
			h = UGLY_NO_HANDLE ;
		}
		st = ugly_raise_handle(ctx, r->urt, type, message, h) ;
		lua_pop(L, 1) ;
		return st ;
	}

	/* Anything else: the error value is the payload. */
	if (lua_isnil(L, -1)){
		lua_pop(L, 1) ;
		return ugly_raise_native(ctx, r->urt, type, message, NULL, 0) ;
	}
	int t = lua_type(L, -1) ;
	uintptr_t identity = (((t == LUA_TTABLE)||(t == LUA_TUSERDATA)||(t == LUA_TFUNCTION)||(t == LUA_TTHREAD))
		? (uintptr_t)lua_topointer(L, -1) : 0) ;
	lua_pushvalue(L, -1) ;
	int ref = luaL_ref(L, LUA_REGISTRYINDEX) ;
	ugly_status st = ugly_raise_native(ctx, r->urt, type, message, PTR(ref), identity) ;
	lua_pop(L, 1) ;
	return st ;
}


/* ---------------------------------------------------------------- */
/* Operations, each run under lua_pcall                             */
/* ---------------------------------------------------------------- */

enum { OP_IMPORT, OP_GLOBALS, OP_EVAL, OP_DESCRIBE, OP_GET_MEMBER, OP_SET_MEMBER, OP_MEMBER_NAMES,
	OP_LENGTH, OP_GET_INDEX, OP_SET_INDEX, OP_INVOKE, OP_NEW, OP_DELETE_MEMBER, OP_SPLICE,
	OP_ITER, OP_NEXT, OP_TO_STRING, OP_GET_ENTRY, OP_SET_ENTRY, OP_DELETE_ENTRY, OP_ENTRY_COUNT, OP_ENTRY_KEYS } ;

typedef struct op {
	int code ;
	ugly_ctx *ctx ;
	lrt *r ;
	void *ref ;
	const char *name ;
	size_t len ;
	int64_t index ;
	int64_t count ;       /* splice: how many to remove; next: how many were made */
	const ugly_val *args ;
	size_t nargs ;
	ugly_kind want ;
	ugly_val *out ;
	ugly_val v ;
	ugly_val key ;        /* entries */
	uint32_t *traits ;
	int64_t *length ;
	ugly_handle *hout ;
	ugly_status st ;      /* set by the body for failures that aren't Lua errors */
} op ;


#define FAIL(o, status, type, msg) do { (o)->st = ugly_fail((o)->ctx, (o)->r->urt, (status), (type), (msg)) ; return 0 ; } while (0)
#define CHECK(o, expr) do { if (((o)->st = (expr)) != UGLY_OK){ return 0 ; } } while (0)

static int indexable(lua_State *L, int idx){
	if (lua_type(L, idx) == LUA_TTABLE){
		return 1 ;
	}
	if (lua_type(L, idx) == LUA_TUSERDATA){
		int has = (luaL_getmetafield(L, idx, "__index") != LUA_TNIL) ;
		if (has){
			lua_pop(L, 1) ;
		}
		return has ;
	}
	return 0 ;
}


static int callable(lua_State *L, int idx){
	if (lua_type(L, idx) == LUA_TFUNCTION){
		return 1 ;
	}
	int has = (luaL_getmetafield(L, idx, "__call") != LUA_TNIL) ;
	if (has){
		lua_pop(L, 1) ;
	}
	return has ;
}


/* Inside op_body (a pcall): too many for Lua's stack is a Lua error. */
static int push_args(op *o){
	size_t i ;
	luaL_checkstack(o->r->L, ARG_SLOTS(o->nargs), "too many arguments") ;
	for (i = 0 ; i < o->nargs ; i++){
		if ((o->st = push_val(o->ctx, o->r, o->r->L, o->args[i])) != UGLY_OK){
			return 0 ;
		}
	}
	return 1 ;
}


/* One step over a table's keys, as the generic for calls it: (state, control) -> the next key. The table is upvalue 1. */
static int keys_step(lua_State *L){
	lua_settop(L, 2) ;
	return (lua_next(L, lua_upvalueindex(1)) ? (lua_pop(L, 1), 1) : 0) ;
}


static int op_body(lua_State *L){
	op *o = lua_touserdata(L, 1) ;
	lrt *r = o->r ;
	ugly_ctx *ctx = o->ctx ;
	o->st = UGLY_OK ;
	if (o->ref != NULL){
		lua_rawgeti(L, LUA_REGISTRYINDEX, REF(o->ref)) ;     /* the target, at index 2 */
	}

	switch (o->code){
		case OP_IMPORT:
			lua_getglobal(L, "require") ;
			lua_pushstring(L, o->name) ;
			lua_call(L, 1, 1) ;
			if (! indexable(L, -1) && ! callable(L, -1)){
				FAIL(o, UGLY_ERR_TYPE, "ImportError", "the module is not a table") ;
			}
			o->st = to_val(ctx, r, L, -1, UGLY_HANDLE, o->out) ;
			return 0 ;

		case OP_GLOBALS:
			lua_pushglobaltable(L) ;
			o->st = to_val(ctx, r, L, -1, UGLY_HANDLE, o->out) ;
			return 0 ;

		case OP_EVAL: {
			/*
			 * An expression's value, as lua.c's REPL gives it: "return <code>"
			 * first, then the code as a chunk if that doesn't compile (its
			 * error is the one reported). A chunk gives what it returns.
			 */
			lua_pushliteral(L, "return ") ;
			lua_pushlstring(L, o->name, o->len) ;
			lua_concat(L, 2) ;
			size_t rlen = 0 ;
			const char *ret = lua_tolstring(L, -1, &rlen) ;
			if (luaL_loadbuffer(L, ret, rlen, "=eval") == LUA_OK){
				lua_remove(L, -2) ;     /* the source string */
			}
			else {
				lua_pop(L, 2) ;
				if (luaL_loadbuffer(L, o->name, o->len, "=eval") != LUA_OK){
					return lua_error(L) ;
				}
			}
			lua_call(L, 0, 1) ;
			o->st = to_val(ctx, r, L, -1, o->want, o->out) ;
			return 0 ;
		}

		case OP_DESCRIBE: {
			uint32_t t = 0 ;
			int lt = lua_type(L, 2) ;
			if (lt == LUA_TTABLE){
				/* A table is all three at once: its string keys are its members, and among its entries. */
				t |= UGLY_TRAIT_MEMBERS | UGLY_TRAIT_ELEMENTS | UGLY_TRAIT_ENTRIES ;
				if (lua_getfield(L, 2, "new") == LUA_TFUNCTION){
					t |= UGLY_TRAIT_INSTANTIABLE ;
				}
				lua_pop(L, 1) ;
			}
			else if ((lt == LUA_TUSERDATA)&&(indexable(L, 2))){
				t |= UGLY_TRAIT_MEMBERS ;
			}
			/* Lua's iterators are functions: every one is, with the generic for's meaning. */
			if ((lt == LUA_TFUNCTION)||(luaL_testudata(L, 2, ITER_MT) != NULL)){
				t |= UGLY_TRAIT_ITERABLE ;
			}
			if (callable(L, 2)){
				t |= UGLY_TRAIT_CALLABLE ;
			}
			*o->traits = t ;
			const char *name = luaL_typename(L, 2) ;
			if (luaL_getmetafield(L, 2, "__name") == LUA_TSTRING){
				name = lua_tostring(L, -1) ;
			}
			o->st = ugly_val_set_string(ctx, o->out, name, strlen(name)) ;
			return 0 ;
		}

		case OP_GET_MEMBER:
			if (! indexable(L, 2)){
				FAIL(o, UGLY_ERR_NOT_CAPABLE, "TypeError", "value has no members") ;
			}
			if (lua_getfield(L, 2, o->name) == LUA_TNIL){
				FAIL(o, UGLY_ERR_NOT_FOUND, "KeyError", o->name) ;
			}
			o->st = to_val(ctx, r, L, -1, o->want, o->out) ;
			return 0 ;

		case OP_SET_MEMBER:
			if (! indexable(L, 2)){
				FAIL(o, UGLY_ERR_NOT_CAPABLE, "TypeError", "value has no members") ;
			}
			CHECK(o, push_val(ctx, r, L, o->v)) ;
			lua_setfield(L, 2, o->name) ;
			return 0 ;

		case OP_DELETE_MEMBER:
			if (! indexable(L, 2)){
				FAIL(o, UGLY_ERR_NOT_CAPABLE, "TypeError", "value has no members") ;
			}
			lua_pushnil(L) ;
			lua_setfield(L, 2, o->name) ;
			return 0 ;

		case OP_SPLICE: {
			/* On the sequence 1..#t, through the table's metamethods like set_index. */
			if (lua_type(L, 2) != LUA_TTABLE){
				FAIL(o, UGLY_ERR_NOT_CAPABLE, "TypeError", "value has no elements") ;
			}
			lua_Integer n = luaL_len(L, 2), off = (lua_Integer)o->index, rm = (lua_Integer)o->count ;
			lua_Integer ins = (lua_Integer)o->nargs, i ;
			luaL_checkstack(L, (int)o->nargs + 2, "too many values to insert") ;
			int base = lua_gettop(L) ;
			if (! push_args(o)){     /* convert them all before changing anything */
				return 0 ;
			}
			if (ins < rm){
				for (i = off + rm + 1 ; i <= n ; i++){
					lua_geti(L, 2, i) ;
					lua_seti(L, 2, i - rm + ins) ;
				}
				for (i = n ; i > n - rm + ins ; i--){
					lua_pushnil(L) ;
					lua_seti(L, 2, i) ;
				}
			}
			else if (ins > rm){
				for (i = n ; i > off + rm ; i--){
					lua_geti(L, 2, i) ;
					lua_seti(L, 2, i + ins - rm) ;
				}
			}
			for (i = 0 ; i < ins ; i++){
				lua_pushvalue(L, base + 1 + (int)i) ;
				lua_seti(L, 2, off + 1 + i) ;
			}
			return 0 ;
		}

		case OP_MEMBER_NAMES: {
			if (lua_type(L, 2) != LUA_TTABLE){
				FAIL(o, UGLY_ERR_NOT_CAPABLE, "TypeError", "only tables list their members") ;
			}
			size_t n = 0, cap = 16 ;
			ugly_val *names = malloc(cap * sizeof(ugly_val)) ;
			lua_pushnil(L) ;
			while (lua_next(L, 2) != 0){
				if (lua_type(L, -2) == LUA_TSTRING){
					if (n == cap){
						cap *= 2 ;
						names = realloc(names, cap * sizeof(ugly_val)) ;
					}
					/* The key string is anchored by the table itself, so the pointer stays valid. */
					size_t len ;
					const char *k = lua_tolstring(L, -2, &len) ;
					names[n++] = ugly_str(k, len) ;
				}
				lua_pop(L, 1) ;
			}
			o->st = ugly_list_new(ctx, names, n, o->hout) ;
			free(names) ;
			return 0 ;
		}

		case OP_LENGTH:
			if ((lua_type(L, 2) != LUA_TTABLE)&&(luaL_getmetafield(L, 2, "__len") == LUA_TNIL)){
				FAIL(o, UGLY_ERR_NOT_CAPABLE, "TypeError", "value has no length") ;
			}
			*o->length = (int64_t)luaL_len(L, 2) ;
			return 0 ;

		case OP_GET_INDEX:
		case OP_SET_INDEX: {
			if (lua_type(L, 2) != LUA_TTABLE){
				FAIL(o, UGLY_ERR_NOT_CAPABLE, "TypeError", "value has no elements") ;
			}
			lua_Integer len = luaL_len(L, 2) ;
			lua_Integer last = (o->code == OP_GET_INDEX ? len - 1 : len) ;     /* set may append */
			if ((o->index < 0)||(o->index > last)){
				FAIL(o, UGLY_ERR_NOT_FOUND, "IndexError", "index out of range") ;
			}
			if (o->code == OP_GET_INDEX){
				lua_geti(L, 2, (lua_Integer)o->index + 1) ;
				o->st = to_val(ctx, r, L, -1, o->want, o->out) ;
			}
			else {
				CHECK(o, push_val(ctx, r, L, o->v)) ;
				lua_seti(L, 2, (lua_Integer)o->index + 1) ;
			}
			return 0 ;
		}

		case OP_INVOKE: {
			/*
			 * Lua's convention: a method found through the metatable is
			 * obj:method(args), with the receiver first; a plain field
			 * (a module's function) is obj.f(args), without it.
			 */
			if (! indexable(L, 2)){
				FAIL(o, UGLY_ERR_NOT_CAPABLE, "TypeError", "value has no methods") ;
			}
			int plain = 0 ;
			if (lua_type(L, 2) == LUA_TTABLE){
				lua_pushstring(L, o->name) ;
				plain = (lua_rawget(L, 2) != LUA_TNIL) ;
				lua_pop(L, 1) ;
			}
			if (lua_getfield(L, 2, o->name) == LUA_TNIL){
				FAIL(o, UGLY_ERR_NOT_FOUND, "KeyError", o->name) ;
			}
			if (! plain){
				lua_pushvalue(L, 2) ;
			}
			if (! push_args(o)){
				return 0 ;
			}
			lua_call(L, (int)o->nargs + (plain ? 0 : 1), 1) ;
			o->st = to_val(ctx, r, L, -1, o->want, o->out) ;
			return 0 ;
		}

		case OP_NEW:
			/* Class.new(args), or Class(args) for a callable class. */
			if (indexable(L, 2)&&(lua_getfield(L, 2, "new") == LUA_TFUNCTION)){
				/* the constructor is on the stack */
			}
			else if (callable(L, 2)){
				lua_settop(L, 2) ;
			}
			else {
				FAIL(o, UGLY_ERR_NOT_CAPABLE, "TypeError", "value is not instantiable") ;
			}
			if (! push_args(o)){
				return 0 ;
			}
			lua_call(L, (int)o->nargs, 1) ;
			{
				ugly_val v ;
				o->st = to_val(ctx, r, L, -1, UGLY_HANDLE, &v) ;
				if (o->st == UGLY_OK){
					*o->hout = v.as.h ;
				}
			}
			return 0 ;

		/*
		 * Entries: a table's, by any key (contract §2). Through the table's
		 * metamethods, like its members; a key Lua can't have (nil, NaN)
		 * isn't there, and can't be set.
		 */
		case OP_GET_ENTRY:
		case OP_SET_ENTRY:
		case OP_DELETE_ENTRY: {
			if (lua_type(L, 2) != LUA_TTABLE){
				FAIL(o, UGLY_ERR_NOT_CAPABLE, "TypeError", "value has no entries") ;
			}
			CHECK(o, push_val(ctx, r, L, o->key)) ;
			int bad = lua_isnil(L, -1)||((lua_type(L, -1) == LUA_TNUMBER)&&(! lua_isinteger(L, -1))
				&&(lua_tonumber(L, -1) != lua_tonumber(L, -1))) ;
			if (o->code == OP_GET_ENTRY){
				if (bad ||(lua_gettable(L, 2) == LUA_TNIL)){
					FAIL(o, UGLY_ERR_NOT_FOUND, "KeyError", "no such entry") ;
				}
				o->st = to_val(ctx, r, L, -1, o->want, o->out) ;
			}
			else if (o->code == OP_DELETE_ENTRY){
				if (! bad){
					lua_pushnil(L) ;
					lua_settable(L, 2) ;
				}
			}
			else {
				if (bad){
					FAIL(o, UGLY_ERR_TYPE, "TypeError", "a table's key can't be nil or NaN") ;
				}
				CHECK(o, push_val(ctx, r, L, o->v)) ;
				lua_settable(L, 2) ;
			}
			return 0 ;
		}

		case OP_ENTRY_COUNT: {
			if (lua_type(L, 2) != LUA_TTABLE){
				FAIL(o, UGLY_ERR_NOT_CAPABLE, "TypeError", "value has no entries") ;
			}
			int64_t n = 0 ;
			lua_pushnil(L) ;
			while (lua_next(L, 2)){
				lua_pop(L, 1) ;
				n++ ;
			}
			*o->length = n ;
			return 0 ;
		}

		case OP_ENTRY_KEYS: {
			/* An iterator like any Lua iterator function's (OP_ITER), over next(t, key). */
			if (lua_type(L, 2) != LUA_TTABLE){
				FAIL(o, UGLY_ERR_NOT_CAPABLE, "TypeError", "value has no entries") ;
			}
			lua_iter *it = lua_newuserdatauv(L, sizeof(lua_iter), 1) ;
			it->done = 0 ;
			luaL_setmetatable(L, ITER_MT) ;
			lua_createtable(L, 2, 0) ;
			lua_pushvalue(L, 2) ;
			lua_pushcclosure(L, keys_step, 1) ;
			lua_rawseti(L, -2, 1) ;
			lua_setiuservalue(L, -2, 1) ;
			ugly_val v ;
			o->st = to_val(ctx, r, L, -1, UGLY_HANDLE, &v) ;
			if (o->st == UGLY_OK){
				*o->hout = v.as.h ;
			}
			return 0 ;
		}

		case OP_ITER:
			if (luaL_testudata(L, 2, ITER_MT) != NULL){
				lua_pushvalue(L, 2) ;     /* an iterator's iterator is itself */
			}
			else if (lua_type(L, 2) == LUA_TFUNCTION){
				lua_iter *it = lua_newuserdatauv(L, sizeof(lua_iter), 1) ;
				it->done = 0 ;
				luaL_setmetatable(L, ITER_MT) ;
				lua_createtable(L, 2, 0) ;
				lua_pushvalue(L, 2) ;
				lua_rawseti(L, -2, 1) ;
				lua_setiuservalue(L, -2, 1) ;
			}
			else {
				FAIL(o, UGLY_ERR_NOT_CAPABLE, "TypeError", "value is not iterable (Lua's iterators are functions)") ;
			}
			{
				ugly_val v ;
				o->st = to_val(ctx, r, L, -1, UGLY_HANDLE, &v) ;
				if (o->st == UGLY_OK){
					*o->hout = v.as.h ;
				}
			}
			return 0 ;

		case OP_NEXT: {
			/* As the generic for: f(nil, control) until nil, at most len steps. o->count survives an error. */
			if (luaL_testudata(L, 2, ITER_MT) == NULL){
				FAIL(o, UGLY_ERR_NOT_CAPABLE, "TypeError", "value is not an iterator") ;
			}
			while ((o->count < (int64_t)o->len)&&iter_advance(L, 2)){
				CHECK(o, to_val(ctx, r, L, -1, o->want, &o->out[o->count])) ;
				o->count++ ;
				lua_pop(L, 1) ;
			}
			return 0 ;
		}

		case OP_TO_STRING:
			/* tostring(): __tostring, or __name and the address; STRING if valid UTF-8, else BYTES. */
			luaL_tolstring(L, 2, NULL) ;
			o->st = to_val(ctx, r, L, -1, UGLY_ANY, o->out) ;
			return 0 ;
	}
	return 0 ;
}


static ugly_status run(op *o){
	lua_State *L = o->r->L ;
	int top = lua_gettop(L) ;
	lua_pushcfunction(L, op_body) ;
	lua_pushlightuserdata(L, o) ;
	ugly_status st ;
	if (lua_pcall(L, 1, 0, 0) != LUA_OK){
		st = lua_failure(o->ctx, o->r) ;
	}
	else {
		st = o->st ;
	}
	lua_settop(L, top) ;
	return st ;
}


static op mkop(int code, ugly_ctx *ctx, ugly_rt *rt, void *ref){
	op o ;
	memset(&o, 0, sizeof(o)) ;
	o.code = code ;
	o.ctx = ctx ;
	o.r = ugly_rt_native(rt) ;
	o.ref = ref ;
	return o ;
}


/* ---------------------------------------------------------------- */
/* Proxies: foreign values inside Lua                               */
/* ---------------------------------------------------------------- */

#ifdef UGLY_BINDING
static void binding_attach(lua_State *L) ;
static void binding_mark_shared(lua_State *L) ;
#endif

static ugly_ctx *need_ctx(lua_State *L){
#ifdef UGLY_BINDING
	binding_attach(L) ;     /* the first use attaches, on this thread */
#endif
	ugly_ctx *ctx = ugly_current_ctx() ;
	lrt *r = R(L) ;
	if ((ctx == NULL)&&(r != NULL)&&r->shared){
		ugly_ctx_thread(&ctx) ;     /* another of the threads that take turns in this state */
	}
	if (r == NULL){
		/* A state the host attached and detached: what it kept of ugly raises, until it's attached again. */
		luaL_error(L, "ugly: this Lua state isn't attached: its runtime was deleted") ;
	}
	if (ctx == NULL){
		/* Attached already, by another thread: one Lua state run by several threads. */
		luaL_error(L, "ugly: this Lua state belongs to another thread. If the host runs it on several "
			"threads one at a time (HAProxy's lua-load with nbthread > 1), call ugly.shared_by_threads()") ;
	}
#ifdef UGLY_BINDING
	if (r != NULL){
		ugly_rt_drain(r->urt) ;     /* releases other threads queued: the host's Lua is running here */
	}
#endif
	return ctx ;
}


/* Converts Lua values [from, top] to owned ugly_vals. Returns how many were made (all, on success). */
static int lua_args(lua_State *L, ugly_ctx *ctx, int from, ugly_val *args, int n, ugly_status *st){
	int i ;
	for (i = 0 ; i < n ; i++){
		*st = to_val(ctx, R(L), L, from + i, UGLY_ANY, &args[i]) ;
		if (*st != UGLY_OK){
			return i ;
		}
	}
	*st = UGLY_OK ;
	return n ;
}


static void free_args(ugly_ctx *ctx, ugly_val *args, int n){
	int i ;
	for (i = 0 ; i < n ; i++){
		ugly_val_release(ctx, &args[i]) ;
	}
	free(args) ;
}


/* Pushes a result and releases it; raises the ctx's error in Lua on failure. */
static int finish(lua_State *L, ugly_ctx *ctx, ugly_status st, ugly_val *out){
	if (st != UGLY_OK){
		return throw_ugly_error(L, ctx, st) ;
	}
	st = push_val(ctx, R(L), L, *out) ;
	ugly_val_release(ctx, out) ;
	if (st != UGLY_OK){
		return throw_ugly_error(L, ctx, st) ;
	}
	return 1 ;
}


/*
 * Keyword arguments (contract §11): ugly.kw{ name = value } as the last
 * argument of a call. Its string keys, sorted (a table has no order), point
 * into the table, which stays on the stack for the call; values are owned.
 */
typedef struct { ugly_opts o ; ugly_kwarg *kw ; } lua_kw ;

static int is_marker(lua_State *L, int idx, const char *mt){
	if ((lua_type(L, idx) != LUA_TTABLE)||(! lua_getmetatable(L, idx))){
		return 0 ;
	}
	luaL_getmetatable(L, mt) ;
	int yes = lua_rawequal(L, -1, -2) ;
	lua_pop(L, 2) ;
	return yes ;
}


/* ugly.opts{ hint = ..., context = ... }: the strings stay in the table, on the stack for the call. */
static void take_opts(lua_State *L, int idx, ugly_opts *o){
	if (lua_getfield(L, idx, "hint") == LUA_TSTRING){
		o->hint = lua_tostring(L, -1) ;
	}
	lua_pop(L, 1) ;
	if (lua_getfield(L, idx, "context") == LUA_TSTRING){
		o->context = lua_tostring(L, -1) ;
	}
	lua_pop(L, 1) ;
}

static int kw_order(const void *a, const void *b){
	return strcmp(((const ugly_kwarg *)a)->name, ((const ugly_kwarg *)b)->name) ;
}

/*
 * Takes the trailing ugly.kw{...} and ugly.opts{...} (at most one of each,
 * in either order) off the n arguments from 'first' (*n shrinks) into k.
 */
static ugly_status take_kw(lua_State *L, ugly_ctx *ctx, int first, int *n, lua_kw *k){
	k->o = (ugly_opts)UGLY_OPTS_INIT ;
	k->kw = NULL ;
	int idx = 0, have_opts = 0 ;
	while (*n > 0){
		int last = first + *n - 1 ;
		if ((! have_opts)&&is_marker(L, last, OPTS_MT)){
			take_opts(L, last, &k->o) ;
			have_opts = 1 ;
		}
		else if ((idx == 0)&&is_marker(L, last, KW_MT)){
			idx = last ;
		}
		else {
			break ;
		}
		(*n)-- ;
	}
	if (idx == 0){
		return UGLY_OK ;
	}
	size_t cap = 8, count = 0 ;
	k->kw = calloc(cap, sizeof(ugly_kwarg)) ;
	ugly_status st = UGLY_OK ;
	lua_pushnil(L) ;
	while ((st == UGLY_OK)&&(lua_next(L, idx) != 0)){
		if (lua_type(L, -2) != LUA_TSTRING){
			st = ugly_fail(ctx, R(L)->urt, UGLY_ERR_USAGE, "TypeError", "ugly.kw takes names") ;
			lua_pop(L, 2) ;
			break ;
		}
		if (count == cap){
			cap *= 2 ;
			k->kw = realloc(k->kw, cap * sizeof(ugly_kwarg)) ;
		}
		k->kw[count].name = lua_tostring(L, -2) ;
		if ((st = to_val(ctx, R(L), L, -1, UGLY_ANY, &k->kw[count].value)) == UGLY_OK){
			count++ ;
		}
		lua_pop(L, 1) ;
	}
	if (st != UGLY_OK){
		while (count-- > 0){
			ugly_val_release(ctx, &k->kw[count].value) ;
		}
		free(k->kw) ;
		k->kw = NULL ;
		return st ;
	}
	qsort(k->kw, count, sizeof(ugly_kwarg), kw_order) ;
	k->o.kwargs = k->kw ;
	k->o.nkwargs = count ;
	return UGLY_OK ;
}

static void free_kw(ugly_ctx *ctx, lua_kw *k){
	size_t i ;
	for (i = 0 ; i < k->o.nkwargs ; i++){
		ugly_val_release(ctx, &k->kw[i].value) ;
	}
	free(k->kw) ;
}


/* ugly.opts{ hint = "...", context = "scalar" }: call options, for the last argument of a call. */
static int api_opts(lua_State *L){
	luaL_checktype(L, 1, LUA_TTABLE) ;
	lua_settop(L, 1) ;
	luaL_newmetatable(L, OPTS_MT) ;
	lua_setmetatable(L, 1) ;
	return 1 ;
}


/* ugly.kw{ name = value, ... }: keyword arguments, for the last argument of a call. */
static int api_kw(lua_State *L){
	luaL_checktype(L, 1, LUA_TTABLE) ;
	lua_settop(L, 1) ;
	luaL_newmetatable(L, KW_MT) ;     /* the binding may not have attached yet */
	lua_setmetatable(L, 1) ;
	return 1 ;
}


/*
 * Calling a proxy (a callable object or a class). A class that can't be
 * called but can be instantiated (a Perl package, a Java class) is
 * constructed, as calling a class is in Python: Point(3, 4).
 */
static int proxy_call(lua_State *L){
	proxy *p = luaL_checkudata(L, 1, PROXY_MT) ;
	ugly_ctx *ctx = need_ctx(L) ;
	/*
	 * A class got as a member that is callable too (proxy_index) knows its
	 * owner: { owner, name } is its user value, and calling it invokes the
	 * member on the owner, as a method closure would.
	 */
	int top = lua_gettop(L), first = 2 ;
	ugly_handle owner = UGLY_NO_HANDLE ;
	const char *member = NULL ;
	if (lua_getiuservalue(L, 1, 1) == LUA_TTABLE){
		lua_rawgeti(L, -1, 1) ;
		proxy *o = to_proxy(L, -1) ;
		lua_rawgeti(L, -2, 2) ;
		member = lua_tostring(L, -1) ;     /* the table keeps both alive */
		if ((o != NULL)&&(member != NULL)){
			owner = o->h ;
			if ((top >= 2)&&lua_rawequal(L, 2, -2)){
				first = 3 ;     /* called with ':': the receiver isn't an argument */
			}
		}
	}
	lua_settop(L, top) ;
	int n = top - first + 1 ;
	lua_kw k ;
	ugly_status st = take_kw(L, ctx, first, &n, &k) ;
	if (st != UGLY_OK){
		return throw_ugly_error(L, ctx, st) ;
	}
	ugly_val *args = calloc((size_t)n + 1, sizeof(ugly_val)) ;
	int made = lua_args(L, ctx, first, args, n, &st) ;
	ugly_val out = ugly_null() ;
	if (st == UGLY_OK){
		uint32_t traits = 0 ;
		ugly_val tn = ugly_null() ;
		if (ugly_describe(ctx, p->h, &traits, &tn) == UGLY_OK){
			ugly_val_release(ctx, &tn) ;
		}
		if (owner != UGLY_NO_HANDLE){
			st = ugly_invoke_opts(ctx, owner, member, args, (size_t)n, &k.o, UGLY_ANY, &out) ;
		}
		else if ((traits & UGLY_TRAIT_INSTANTIABLE)&&(! (traits & UGLY_TRAIT_CALLABLE))){
			ugly_handle h = UGLY_NO_HANDLE ;
			st = ugly_new_opts(ctx, p->h, args, (size_t)n, &k.o, &h) ;
			out = ugly_hval(h) ;
		}
		else {
			st = ugly_call_opts(ctx, p->h, args, (size_t)n, &k.o, UGLY_ANY, &out) ;
		}
	}
	free_args(ctx, args, made) ;
	free_kw(ctx, &k) ;
	return finish(L, ctx, st, &out) ;
}


/* A foreign function called from Lua (the closure to_proxy describes). */
static int proxy_fn(lua_State *L){
	proxy *p = lua_touserdata(L, lua_upvalueindex(1)) ;
	ugly_ctx *ctx = need_ctx(L) ;
	int n = lua_gettop(L) ;
	lua_kw k ;
	ugly_status st = take_kw(L, ctx, 1, &n, &k) ;
	if (st != UGLY_OK){
		return throw_ugly_error(L, ctx, st) ;
	}
	ugly_val *args = calloc((size_t)n + 1, sizeof(ugly_val)) ;
	int made = lua_args(L, ctx, 1, args, n, &st) ;
	ugly_val out = ugly_null() ;
	if (st == UGLY_OK){
		st = ugly_call_opts(ctx, p->h, args, (size_t)n, &k.o, UGLY_ANY, &out) ;
	}
	free_args(ctx, args, made) ;
	free_kw(ctx, &k) ;
	return finish(L, ctx, st, &out) ;
}


/* obj:method(...) on a proxy: invoke with the foreign language's receiver semantics. */
static int proxy_method(lua_State *L){
	proxy *p = lua_touserdata(L, lua_upvalueindex(1)) ;
	const char *method = lua_tostring(L, lua_upvalueindex(2)) ;
	ugly_ctx *ctx = need_ctx(L) ;
	int first = 1 ;
	if ((lua_gettop(L) >= 1)&&(lua_rawequal(L, 1, lua_upvalueindex(1)))){
		first = 2 ;     /* called with ':': the receiver isn't an argument */
	}
	int n = lua_gettop(L) - first + 1 ;
	lua_kw k ;
	ugly_status st = take_kw(L, ctx, first, &n, &k) ;
	if (st != UGLY_OK){
		return throw_ugly_error(L, ctx, st) ;
	}
	ugly_val *args = calloc((size_t)n + 1, sizeof(ugly_val)) ;
	int made = lua_args(L, ctx, first, args, n, &st) ;
	ugly_val out = ugly_null() ;
	if (st == UGLY_OK){
		st = ugly_invoke_opts(ctx, p->h, method, args, (size_t)n, &k.o, UGLY_ANY, &out) ;
	}
	free_args(ctx, args, made) ;
	free_kw(ctx, &k) ;
	return finish(L, ctx, st, &out) ;
}


/* Whether the key at idx is an element's index: an integer, or a float with an integer's value (t[1.0] is t[1] in Lua). */
static int index_key(lua_State *L, int idx, lua_Integer *i){
	int is = 0 ;
	if (lua_type(L, idx) == LUA_TNUMBER){
		*i = lua_tointegerx(L, idx, &is) ;
	}
	return is ;
}


/* p's entry under the key at idx, pushed: nil if it isn't there. */
static int entry_get(lua_State *L, ugly_ctx *ctx, proxy *p, int idx){
	ugly_val key, out = ugly_null() ;
	ugly_status st = to_val(ctx, R(L), L, idx, UGLY_ANY, &key) ;
	if (st == UGLY_OK){
		st = ugly_get_entry(ctx, p->h, key, UGLY_ANY, &out) ;
		ugly_val_release(ctx, &key) ;
	}
	if (st == UGLY_ERR_NOT_FOUND){
		lua_pushnil(L) ;
		return 1 ;
	}
	return finish(L, ctx, st, &out) ;
}


/* Sets p's entry under the key at kidx to the value at vidx; nil deletes it, as t[k] = nil does. */
static int entry_set(lua_State *L, ugly_ctx *ctx, proxy *p, int kidx, int vidx){
	ugly_val key, v = ugly_null() ;
	ugly_status st = to_val(ctx, R(L), L, kidx, UGLY_ANY, &key) ;
	if (st == UGLY_OK){
		if (lua_isnil(L, vidx)){
			st = ugly_delete_entry(ctx, p->h, key) ;
		}
		else if ((st = to_val(ctx, R(L), L, vidx, UGLY_ANY, &v)) == UGLY_OK){
			st = ugly_set_entry(ctx, p->h, key, v) ;
			ugly_val_release(ctx, &v) ;
		}
		ugly_val_release(ctx, &key) ;
	}
	if (st != UGLY_OK){
		return throw_ugly_error(L, ctx, st) ;
	}
	return 0 ;
}


static int proxy_index(lua_State *L){
	proxy *p = luaL_checkudata(L, 1, PROXY_MT) ;
	ugly_ctx *ctx = need_ctx(L) ;
	ugly_val out = ugly_null() ;
	ugly_status st ;
	lua_Integer at = 0 ;
	int entries = ((p->traits & UGLY_TRAIT_ENTRIES) != 0) ;
	if (index_key(L, 2, &at)&&((p->traits & UGLY_TRAIT_ELEMENTS)||(! entries))){
		st = ugly_get_index(ctx, p->h, (int64_t)at - 1, UGLY_ANY, &out) ;
		if (st == UGLY_ERR_NOT_FOUND){
			lua_pushnil(L) ;
			return 1 ;
		}
		return finish(L, ctx, st, &out) ;
	}
	if (lua_type(L, 2) != LUA_TSTRING){
		/*
		 * A key that isn't a name (a number on what isn't a sequence, a
		 * boolean, a table): an entry of a keyed collection, as t[k] is.
		 */
		if (! entries){
			return luaL_argerror(L, 2, "a name, or an index of a sequence, expected (the value has no entries)") ;
		}
		return entry_get(L, ctx, p, 2) ;
	}
	/*
	 * A name: the member, then the entry. Lua has one way to say both, and
	 * a member hides an entry of the same name (ugly.entry reaches it).
	 */
	const char *name = lua_tostring(L, 2) ;
	st = ugly_get_member(ctx, p->h, name, UGLY_ANY, &out) ;
	int method = ((st == UGLY_ERR_NOT_FOUND)||(st == UGLY_ERR_NOT_CAPABLE)) ;
	if (method && entries){
		ugly_val key = ugly_str(name, strlen(name)), e = ugly_null() ;
		ugly_status est = ugly_get_entry(ctx, p->h, key, UGLY_ANY, &e) ;
		if (est == UGLY_OK){
			return finish(L, ctx, est, &e) ;
		}
		if (est != UGLY_ERR_NOT_FOUND){
			return throw_ugly_error(L, ctx, est) ;
		}
		/* Neither: nil, as a table's missing key is. Not a method to try: "if t.k then" must work. */
		lua_pushnil(L) ;
		return 1 ;
	}
	if ((st == UGLY_OK)&&(out.kind == UGLY_HANDLE)){
		/*
		 * A callable member is a method: invoke it, with the foreign
		 * language's receiver rules. A class is the class itself, so its
		 * own members stay reachable (datetime.date.today()); calling it
		 * still works, through __call.
		 */
		uint32_t traits = 0 ;
		ugly_val tn = ugly_null() ;
		if ((ugly_describe(ctx, out.as.h, &traits, &tn) == UGLY_OK)&&(traits & UGLY_TRAIT_CALLABLE)){
			if (! (traits & UGLY_TRAIT_INSTANTIABLE)){
				method = 1 ;
				ugly_val_release(ctx, &out) ;
			}
			else {
				/*
				 * A class that is callable too (a JS function is also a
				 * constructor; a Python class): the class, and it remembers
				 * its owner for when it is called (proxy_call). Its own
				 * proxy, not the cached one of that value.
				 */
				ugly_val_release(ctx, &tn) ;
				proxy *m = lua_newuserdatauv(L, sizeof(proxy), 1) ;
				m->h = out.as.h ;     /* the result's reference is the proxy's */
				m->traits = traits ;
				luaL_setmetatable(L, PROXY_MT) ;
				lua_createtable(L, 2, 0) ;
				lua_pushvalue(L, 1) ;
				lua_rawseti(L, -2, 1) ;
				lua_pushstring(L, name) ;
				lua_rawseti(L, -2, 2) ;
				lua_setiuservalue(L, -2, 1) ;
				return 1 ;
			}
		}
		ugly_val_release(ctx, &tn) ;
	}
	if (method){
		/* Called as obj:name(...) or obj.name(...): either way, invoke name on obj. */
		lua_pushvalue(L, 1) ;
		lua_pushstring(L, name) ;
		lua_pushcclosure(L, proxy_method, 2) ;
		return 1 ;
	}
	return finish(L, ctx, st, &out) ;
}


static int proxy_newindex(lua_State *L){
	proxy *p = luaL_checkudata(L, 1, PROXY_MT) ;
	ugly_ctx *ctx = need_ctx(L) ;
	/*
	 * A keyed collection takes what isn't an index of a sequence as an
	 * entry: t[k] = v stores, and a nil removes. Elsewhere a name is a
	 * member.
	 */
	lua_Integer at = 0 ;
	int index = index_key(L, 2, &at) ;
	if ((p->traits & UGLY_TRAIT_ENTRIES)&&(! (index &&(p->traits & UGLY_TRAIT_ELEMENTS)))){
		return entry_set(L, ctx, p, 2, 3) ;
	}
	/* The key first: a bad one is a Lua error, which would skip releasing the converted value. */
	const char *name = (index ? NULL : luaL_checkstring(L, 2)) ;
	ugly_val v ;
	ugly_status st = to_val(ctx, R(L), L, 3, UGLY_ANY, &v) ;
	if (st == UGLY_OK){
		if (name == NULL){
			st = ugly_set_index(ctx, p->h, (int64_t)at - 1, v) ;
		}
		else {
			st = ugly_set_member(ctx, p->h, name, v) ;
		}
		ugly_val_release(ctx, &v) ;
	}
	if (st != UGLY_OK){
		return throw_ugly_error(L, ctx, st) ;
	}
	return 0 ;
}


static int proxy_len(lua_State *L){
	proxy *p = luaL_checkudata(L, 1, PROXY_MT) ;
	ugly_ctx *ctx = need_ctx(L) ;
	int64_t n = 0 ;
	ugly_status st = ugly_length(ctx, p->h, &n) ;
	if (st != UGLY_OK){
		return throw_ugly_error(L, ctx, st) ;
	}
	lua_pushinteger(L, (lua_Integer)n) ;
	return 1 ;
}


static int proxy_eq(lua_State *L){
	proxy *a = luaL_testudata(L, 1, PROXY_MT) ;
	proxy *b = luaL_testudata(L, 2, PROXY_MT) ;
	bool same = false ;
	if ((a != NULL)&&(b != NULL)){
		ugly_same(need_ctx(L), a->h, b->h, &same) ;
	}
	lua_pushboolean(L, same) ;
	return 1 ;
}


/* tostring(p): the value as its language makes it a string (ugly_to_string); where it has none, ugly.proxy(<handle>). */
/* A foreign value's own string (ugly_to_string), pushed. */
static int foreign_string(lua_State *L, proxy *p) ;
static int proxy_method(lua_State *L) ;

/*
 * A foreign function read as a member (obj.name: a proxy_method closure
 * over its owner and its name, so that calling it invokes) is no proxy of
 * its own. The member itself, as a handle the caller owns, or 0.
 */
static int method_member(lua_State *L, int idx, ugly_handle *h){
	if (lua_tocfunction(L, idx) != proxy_method){
		return 0 ;
	}
	lua_getupvalue(L, idx, 1) ;
	lua_getupvalue(L, idx, 2) ;
	proxy *owner = lua_touserdata(L, -2) ;
	const char *name = lua_tostring(L, -1) ;
	ugly_ctx *ctx = need_ctx(L) ;
	ugly_val out = ugly_null() ;
	ugly_status st = ugly_get_member(ctx, owner->h, name, UGLY_ANY, &out) ;
	lua_pop(L, 2) ;
	if ((st != UGLY_OK)||(out.kind != UGLY_HANDLE)){
		ugly_val_release(ctx, &out) ;
		return 0 ;
	}
	*h = out.as.h ;
	return 1 ;
}

static int proxy_tostring(lua_State *L){
	return foreign_string(L, luaL_checkudata(L, 1, PROXY_MT)) ;
}

/*
 * ugly.tostring(v): tostring, and for a foreign function its own language's
 * string. A foreign function is a real Lua function (a closure, so Lua's
 * library takes it), and Lua's tostring of one is its address: functions
 * share one metatable, which isn't ours to give a __tostring.
 */
static int api_tostring(lua_State *L){
	luaL_checkany(L, 1) ;
	proxy *p = to_proxy(L, 1) ;
	if (p != NULL){
		return foreign_string(L, p) ;
	}
	ugly_handle member ;
	if (method_member(L, 1, &member)){
		/* A function read as a member (mod.f): the member's own string. The box releases it if that throws. */
		proxy *m = lua_newuserdatauv(L, sizeof(proxy), 1) ;
		m->h = member ;
		m->traits = 0 ;
		luaL_setmetatable(L, PROXY_MT) ;
		return foreign_string(L, m) ;
	}
	luaL_tolstring(L, 1, NULL) ;
	return 1 ;
}

static int foreign_string(lua_State *L, proxy *p){
	ugly_ctx *ctx = need_ctx(L) ;
	ugly_val v = ugly_null() ;
	ugly_status st = ugly_to_string(ctx, p->h, &v) ;
	if (st == UGLY_ERR_RAISED){
		return throw_ugly_error(L, ctx, st) ;     /* its str() raised */
	}
	if (st != UGLY_OK){
		lua_pushfstring(L, "ugly.proxy(%p)", (void *)(uintptr_t)p->h) ;
		return 1 ;
	}
	if (v.kind == UGLY_STRING){
		lua_pushlstring(L, v.as.str.ptr, v.as.str.len) ;
	}
	else {
		lua_pushlstring(L, (const char *)v.as.bytes.ptr, v.as.bytes.len) ;
	}
	ugly_val_release(ctx, &v) ;
	return 1 ;
}


/* A step of ugly.iter(p): the next value, or nil at the end. Upvalue 1 is the iterator's proxy. */
static int iter_step(lua_State *L){
	proxy *p = to_proxy(L, lua_upvalueindex(1)) ;
	ugly_ctx *ctx = need_ctx(L) ;
	ugly_val v = ugly_null() ;
	size_t got = 0 ;
	ugly_status st = ugly_next(ctx, p->h, UGLY_ANY, &v, 1, &got) ;
	if ((st == UGLY_OK)&&(got == 0)){
		lua_pushnil(L) ;
		return 1 ;
	}
	return finish(L, ctx, st, &v) ;
}


/* A step of ugly.iter(it), for an iterator over a Lua function come home: upvalue 1. */
static int iter_native(lua_State *L){
	if (! iter_advance(L, lua_upvalueindex(1))){
		lua_pushnil(L) ;
	}
	return 1 ;
}


/*
 * ugly.iter(x): for v in ugly.iter(x) do. A foreign iterable gives a
 * function over its own iteration, one value per step (a nil value ends
 * Lua's loop, as it would any iterator); a Lua function is returned as is,
 * and an iterator over one (ugly_iter's, come home) goes on from where it is.
 */
static int api_iter(lua_State *L){
	proxy *p = to_proxy(L, 1) ;
	if ((p == NULL)&&(lua_type(L, 1) == LUA_TFUNCTION)){
		lua_settop(L, 1) ;
		return 1 ;
	}
	if (luaL_testudata(L, 1, ITER_MT) != NULL){
		lua_settop(L, 1) ;
		lua_pushcclosure(L, iter_native, 1) ;
		return 1 ;
	}
	if (p == NULL){
		return luaL_argerror(L, 1, "a foreign value or a function expected") ;
	}
	ugly_ctx *ctx = need_ctx(L) ;
	ugly_handle it = UGLY_NO_HANDLE ;
	ugly_status st = ugly_iter(ctx, p->h, &it) ;
	if (st != UGLY_OK){
		return throw_ugly_error(L, ctx, st) ;
	}
	st = push_val(ctx, R(L), L, ugly_hval(it)) ;
	ugly_release(ctx, it) ;
	if (st != UGLY_OK){
		return throw_ugly_error(L, ctx, st) ;
	}
	if (luaL_testudata(L, -1, ITER_MT) != NULL){
		lua_pushcclosure(L, iter_native, 1) ;
		return 1 ;
	}
	if (to_proxy(L, -1) == NULL){
		return luaL_error(L, "ugly.iter: the foreign value's iterator is a Lua value") ;
	}
	lua_pushcclosure(L, iter_step, 1) ;
	return 1 ;
}


/*
 * Entries by name, for what Lua's one syntax can't say: ugly.entry(p, k) is
 * the entry even where a member of that name hides it, ugly.set_entry(p, k,
 * v) stores one (nil removes it), and ugly.entries(p) is the generic for's
 * iterator over keys and values, which pairs(p) gives too.
 */
static proxy *check_entries(lua_State *L){
	proxy *p = to_proxy(L, 1) ;
	if (p == NULL){
		luaL_argerror(L, 1, "a foreign value expected") ;
	}
	return p ;
}

static int api_entry(lua_State *L){
	luaL_checkany(L, 2) ;
	return entry_get(L, need_ctx(L), check_entries(L), 2) ;
}

static int api_set_entry(lua_State *L){
	luaL_checkany(L, 3) ;
	return entry_set(L, need_ctx(L), check_entries(L), 2, 3) ;
}

/* One step: upvalue 1 is the keys' iterator (a proxy, or one of ours come home), upvalue 2 the collection. */
static int entries_step(lua_State *L){
	ugly_ctx *ctx = need_ctx(L) ;
	proxy *it = to_proxy(L, lua_upvalueindex(1)), *p = to_proxy(L, lua_upvalueindex(2)) ;
	ugly_val key = ugly_null(), v = ugly_null() ;
	size_t got = 0 ;
	ugly_status st = ugly_next(ctx, it->h, UGLY_ANY, &key, 1, &got) ;
	if (st != UGLY_OK){
		return throw_ugly_error(L, ctx, st) ;
	}
	if (got == 0){
		return 0 ;
	}
	st = ugly_get_entry(ctx, p->h, key, UGLY_ANY, &v) ;
	if (st == UGLY_ERR_NOT_FOUND){
		st = UGLY_OK ;     /* gone since its key was listed: a nil value would end the loop, so false */
		v = ugly_bool(false) ;
	}
	if (st == UGLY_OK){
		st = push_val(ctx, R(L), L, key) ;
	}
	ugly_val_release(ctx, &key) ;
	if (st != UGLY_OK){
		ugly_val_release(ctx, &v) ;
		return throw_ugly_error(L, ctx, st) ;
	}
	st = push_val(ctx, R(L), L, v) ;
	ugly_val_release(ctx, &v) ;
	if (st != UGLY_OK){
		return throw_ugly_error(L, ctx, st) ;
	}
	return 2 ;
}

static int api_entries(lua_State *L){
	proxy *p = check_entries(L) ;
	ugly_ctx *ctx = need_ctx(L) ;
	ugly_handle it = UGLY_NO_HANDLE ;
	ugly_status st = ugly_entry_keys(ctx, p->h, &it) ;
	if (st != UGLY_OK){
		return throw_ugly_error(L, ctx, st) ;
	}
	/* The iterator as a proxy of its own: a foreign collection's keys iterator is foreign. */
	proxy *ip = lua_newuserdatauv(L, sizeof(proxy), 0) ;
	ip->h = it ;
	ip->traits = 0 ;
	luaL_setmetatable(L, PROXY_MT) ;
	lua_pushvalue(L, 1) ;
	lua_pushcclosure(L, entries_step, 2) ;
	return 1 ;
}

/* pairs(p): a keyed collection's entries; otherwise nothing to walk. */
static int proxy_pairs(lua_State *L){
	proxy *p = luaL_checkudata(L, 1, PROXY_MT) ;
	if (! (p->traits & UGLY_TRAIT_ENTRIES)){
		return luaL_error(L, "ugly: pairs() takes a foreign value with entries (use ugly.iter for its own iteration)") ;
	}
	return api_entries(L) ;
}


static int proxy_gc(lua_State *L){
	proxy *p = luaL_checkudata(L, 1, PROXY_MT) ;
	if (p->h != UGLY_NO_HANDLE){
		ugly_release(ugly_current_ctx(), p->h) ;
		p->h = UGLY_NO_HANDLE ;
	}
	return 0 ;
}


/* ---------------------------------------------------------------- */
/* Error wrappers: e.type, e.message, e.language, e.payload         */
/* ---------------------------------------------------------------- */

static int error_index(lua_State *L){
	errbox *b = luaL_checkudata(L, 1, ERROR_MT) ;
	const char *k = luaL_checkstring(L, 2) ;
	if (b->err == NULL){     /* it escaped once: what it kept */
		if (lua_getiuservalue(L, 1, 1) == LUA_TTABLE){
			lua_getfield(L, -1, k) ;
			return 1 ;
		}
		lua_pushnil(L) ;
		return 1 ;
	}
	if (strcmp(k, "type") == 0){ lua_pushstring(L, ugly_error_type(b->err)) ; return 1 ; }
	if (strcmp(k, "message") == 0){ lua_pushstring(L, ugly_error_message(b->err)) ; return 1 ; }
	if (strcmp(k, "language") == 0){ lua_pushstring(L, ugly_error_language(b->err)) ; return 1 ; }
	if (strcmp(k, "interrupted") == 0){ lua_pushboolean(L, ugly_error_status(b->err) == UGLY_ERR_INTERRUPTED) ; return 1 ; }
	if (strcmp(k, "payload") == 0){
		ugly_ctx *ctx = need_ctx(L) ;
		ugly_handle h = UGLY_NO_HANDLE ;
		if ((ugly_error_payload(ctx, b->err, &h) != UGLY_OK)||(h == UGLY_NO_HANDLE)){
			lua_pushnil(L) ;
			return 1 ;
		}
		ugly_status st = push_val(ctx, R(L), L, ugly_hval(h)) ;
		ugly_release(ctx, h) ;
		if (st != UGLY_OK){
			lua_pushnil(L) ;
		}
		return 1 ;
	}
	lua_pushnil(L) ;
	return 1 ;
}


static int error_tostring(lua_State *L){
	errbox *b = luaL_checkudata(L, 1, ERROR_MT) ;
	if (b->err == NULL){
		if (lua_getiuservalue(L, 1, 1) == LUA_TTABLE){
			lua_getfield(L, -1, "language") ;
			lua_getfield(L, -2, "type") ;
			lua_getfield(L, -3, "message") ;
			lua_pushfstring(L, "[%s] %s: %s", lua_tostring(L, -3), lua_tostring(L, -2), lua_tostring(L, -1)) ;
		}
		else {
			lua_pushliteral(L, "ugly.error") ;
		}
	}
	else {
		lua_pushfstring(L, "[%s] %s: %s", ugly_error_language(b->err), ugly_error_type(b->err),
			ugly_error_message(b->err)) ;
	}
	return 1 ;
}


static int error_gc(lua_State *L){
	errbox *b = luaL_checkudata(L, 1, ERROR_MT) ;
	ugly_error_free(b->err) ;
	b->err = NULL ;
	return 0 ;
}


/* ---------------------------------------------------------------- */
/* The plugin                                                       */
/* ---------------------------------------------------------------- */

/* ---------------------------------------------------------------- */
/* The in-language API: require "ugly"                              */
/* ---------------------------------------------------------------- */

/* The runtime of another language, for this thread (the core finds or makes it). */
static ugly_rt *other(lua_State *L, ugly_ctx *ctx, const char *lang){
	ugly_rt *rt ;
	ugly_status st = ugly_rt_get(ctx, lang, &rt) ;
	if (st != UGLY_OK){
		throw_ugly_error(L, ctx, st) ;
	}
	return rt ;
}


/* ugly.module(lang, name): a module of any language; Lua's own come from require. */
static int api_module(lua_State *L){
	const char *lang = luaL_checkstring(L, 1) ;
	const char *name = luaL_checkstring(L, 2) ;
	if (strcmp(lang, "lua") == 0){
		lua_getglobal(L, "require") ;
		lua_pushvalue(L, 2) ;
		lua_call(L, 1, 1) ;
		return 1 ;
	}
	ugly_ctx *ctx = need_ctx(L) ;
	ugly_rt *rt = other(L, ctx, lang) ;
	ugly_handle h ;
	ugly_status st = ugly_rt_import(ctx, rt, name, &h) ;
	ugly_val v = ugly_hval(h) ;
	return finish(L, ctx, st, &v) ;
}


/* ugly.globals(lang): a language's global namespace (Python's __main__, JS's globalThis, Perl's main::); Lua's is _G. */
static int api_globals(lua_State *L){
	const char *lang = luaL_checkstring(L, 1) ;
	if (strcmp(lang, "lua") == 0){
		lua_pushglobaltable(L) ;
		return 1 ;
	}
	ugly_ctx *ctx = need_ctx(L) ;
	ugly_rt *rt = other(L, ctx, lang) ;
	ugly_handle h ;
	ugly_status st = ugly_rt_globals(ctx, rt, &h) ;
	ugly_val v = ugly_hval(h) ;
	return finish(L, ctx, st, &v) ;
}


/* ugly.eval(lang, code): the value of code in any language. */
static int api_eval(lua_State *L){
	const char *lang = luaL_checkstring(L, 1) ;
	size_t len ;
	const char *code = luaL_checklstring(L, 2, &len) ;
	ugly_ctx *ctx = need_ctx(L) ;
	ugly_rt *rt = other(L, ctx, lang) ;
	ugly_val out = ugly_null() ;
	ugly_status st = ugly_rt_eval(ctx, rt, code, len, UGLY_ANY, &out) ;
	return finish(L, ctx, st, &out) ;
}


/* ugly.configure(lang, { path = "dir" or { ... }, ... }): options for lang, before its first use. */
static int api_configure(lua_State *L){
	const char *lang = luaL_checkstring(L, 1) ;
	luaL_checktype(L, 2, LUA_TTABLE) ;
	ugly_ctx *ctx = need_ctx(L) ;
	lua_pushnil(L) ;
	while (lua_next(L, 2) != 0){
		if (lua_type(L, -2) != LUA_TSTRING){
			return luaL_error(L, "ugly.configure: option names are strings") ;
		}
		const char *key = lua_tostring(L, -2) ;
		lua_Integer i, n = (lua_type(L, -1) == LUA_TTABLE ? luaL_len(L, -1) : 1) ;
		for (i = 1 ; i <= n ; i++){
			if (lua_type(L, -1) == LUA_TTABLE){
				lua_geti(L, -1, i) ;
			}
			else {
				lua_pushvalue(L, -1) ;
			}
			if (lua_type(L, -1) != LUA_TSTRING){
				return luaL_error(L, "ugly.configure: %s takes a string or a list of strings", key) ;
			}
			ugly_status st = ugly_configure(ctx, lang, key, lua_tostring(L, -1)) ;
			if (st != UGLY_OK){
				return throw_ugly_error(L, ctx, st) ;
			}
			lua_pop(L, 1) ;
		}
		lua_pop(L, 1) ;
	}
	return 0 ;
}


/*
 * ugly.shared_by_threads(): this state is run by several threads, one at a
 * time, the host serializing them (HAProxy's lua-load, where core.thread is
 * 0). Any of them may then use ugly. The host's promise is the only
 * guarantee: values of this state mustn't reach threads it doesn't
 * serialize. Without it, a state belongs to the thread that first used ugly.
 */
static int api_shared_by_threads(lua_State *L){
#ifdef UGLY_BINDING
	binding_mark_shared(L) ;
#endif
	lrt *r = R(L) ;
	if (r != NULL){
		r->shared = 1 ;
		ugly_rt_set_host_serialized(r->urt) ;
	}
	return 0 ;
}


/* ugly.is_error(e): whether e is an error from another language (with .type, .message, .language, .payload). */
static int api_is_error(lua_State *L){
	lua_pushboolean(L, luaL_testudata(L, 1, ERROR_MT) != NULL) ;
	return 1 ;
}


/* ugly.is_proxy(x): whether x is a value from another language. */
static int api_is_proxy(lua_State *L){
	lua_pushboolean(L, (to_proxy(L, 1) != NULL)||(lua_tocfunction(L, 1) == proxy_method)) ;     /* mod.f is foreign too */
	return 1 ;
}


/* ugly.language(p): the language a foreign value lives in ("python", "java"...). */
static int api_language(lua_State *L){
	proxy *p = to_proxy(L, 1) ;
	luaL_argcheck(L, p != NULL, 1, "not a foreign value") ;
	ugly_ctx *ctx = need_ctx(L) ;
	ugly_rt *home = NULL ;
	ugly_status st = ugly_handle_rt(ctx, p->h, &home) ;
	if (st != UGLY_OK){
		return throw_ugly_error(L, ctx, st) ;
	}
	lua_pushstring(L, ugly_lang_name(ugly_rt_lang(home))) ;
	return 1 ;
}


/* ugly.traits(p): what a foreign value supports, as a set: { elements = true, entries = true... }. */
static int api_traits(lua_State *L){
	proxy *p = to_proxy(L, 1) ;
	luaL_argcheck(L, p != NULL, 1, "not a foreign value") ;
	ugly_ctx *ctx = need_ctx(L) ;
	uint32_t traits = 0 ;
	ugly_val tn = ugly_null() ;
	ugly_status st = ugly_describe(ctx, p->h, &traits, &tn) ;
	if (st != UGLY_OK){
		return throw_ugly_error(L, ctx, st) ;
	}
	ugly_val_release(ctx, &tn) ;
	lua_newtable(L) ;
	int bit ;
	for (bit = 0 ; bit < 32 ; bit++){
		const char *n = ((traits >> bit) & 1u ? ugly_trait_name(1u << bit) : NULL) ;
		if (n != NULL){
			lua_pushboolean(L, 1) ;
			lua_setfield(L, -2, n) ;
		}
	}
	return 1 ;
}


static const luaL_Reg api[] = {
	{ "module", api_module }, { "globals", api_globals }, { "eval", api_eval }, { "configure", api_configure },
	{ "shared_by_threads", api_shared_by_threads }, { "kw", api_kw }, { "opts", api_opts }, { "is_error", api_is_error }, { "is_proxy", api_is_proxy },
	{ "iter", api_iter }, { "tostring", api_tostring }, { "language", api_language }, { "traits", api_traits },
	{ "entry", api_entry }, { "set_entry", api_set_entry }, { "entries", api_entries },
	{ NULL, NULL }
} ;


/* ---------------------------------------------------------------- */
/* The plugin                                                       */
/* ---------------------------------------------------------------- */

/* What every runtime needs, created or attached: the registry entry, metatables, proxy cache, and the ugly module. */
static void setup_state(lua_State *L, lrt *r){
	lua_pushlightuserdata(L, r) ;
	lua_setfield(L, LUA_REGISTRYINDEX, RT_KEY) ;

	static const luaL_Reg proxy_mt[] = {
		{ "__index", proxy_index }, { "__newindex", proxy_newindex }, { "__call", proxy_call },
		{ "__len", proxy_len }, { "__eq", proxy_eq }, { "__tostring", proxy_tostring }, { "__gc", proxy_gc },
		{ "__pairs", proxy_pairs },
		{ NULL, NULL }
	} ;
	luaL_newmetatable(L, PROXY_MT) ;
	luaL_setfuncs(L, proxy_mt, 0) ;
	lua_pop(L, 1) ;

	static const luaL_Reg error_mt[] = {
		{ "__index", error_index }, { "__tostring", error_tostring }, { "__gc", error_gc }, { NULL, NULL }
	} ;
	luaL_newmetatable(L, ERROR_MT) ;
	luaL_setfuncs(L, error_mt, 0) ;
	lua_pop(L, 1) ;

	luaL_newmetatable(L, KW_MT) ;     /* marks ugly.kw{...} tables */
	lua_pop(L, 1) ;

	luaL_newmetatable(L, ITER_MT) ;     /* iterators over functions (ugly_iter), named for describe */
	lua_pushliteral(L, "iterator") ;
	lua_setfield(L, -2, "__name") ;
	lua_pop(L, 1) ;

	/* Proxy cache: handle -> proxy, with weak values. */
	lua_newtable(L) ;
	lua_newtable(L) ;
	lua_pushliteral(L, "v") ;
	lua_setfield(L, -2, "__mode") ;
	lua_setmetatable(L, -2) ;
	lua_setfield(L, LUA_REGISTRYINDEX, PROXY_CACHE) ;

	/* require "ugly" finds the API already loaded (the binding may have made it already). */
	luaL_getsubtable(L, LUA_REGISTRYINDEX, LUA_LOADED_TABLE) ;
	if (lua_getfield(L, -1, "ugly") != LUA_TTABLE){
		luaL_newlib(L, api) ;
		lua_setfield(L, -3, "ugly") ;
	}
	lua_pop(L, 2) ;
}


/* ugly_configure("lua", "path"/"cpath", ...): ahead of package.path/cpath (and so of LUA_PATH), in the order given. */
static void prepend_paths(lua_State *L, const char *key, const char *field){
	if (ugly_option("lua", key, 0) == NULL){
		return ;
	}
	lua_getglobal(L, "package") ;
	int pkg = lua_gettop(L), pieces = 0 ;
	const char *v ;
	size_t i ;
	for (i = 0 ; (v = ugly_option("lua", key, i)) != NULL ; i++){
		lua_pushstring(L, v) ;
		lua_pushliteral(L, ";") ;
		pieces += 2 ;
	}
	lua_getfield(L, pkg, field) ;
	lua_concat(L, pieces + 1) ;
	lua_setfield(L, pkg, field) ;
	lua_settop(L, pkg - 1) ;
}


static ugly_status lua_rt_new(ugly_ctx *ctx, ugly_rt *rt, void **native){
	lrt *r = calloc(1, sizeof(lrt)) ;
	if (r == NULL){
		return UGLY_ERR_NOMEM ;
	}
	lua_State *L = luaL_newstate() ;
	if (L == NULL){
		free(r) ;
		return ugly_fail(ctx, rt, UGLY_ERR_NOMEM, "MemoryError", "can't create a Lua state") ;
	}
	r->L = L ;
	r->urt = rt ;
	r->owns = 1 ;
	luaL_openlibs(L) ;
	prepend_paths(L, "path", "path") ;
	prepend_paths(L, "cpath", "cpath") ;
	setup_state(L, r) ;
	*native = r ;
	return UGLY_OK ;
}


/* An existing state: the host's own, when Lua is the host (the binding). */
static ugly_status lua_rt_attach(ugly_ctx *ctx, ugly_rt *rt, void *existing, void **native){
	lua_State *L = existing ;
	if (L == NULL){
		return ugly_fail(ctx, rt, UGLY_ERR_USAGE, "Error", "attach needs a lua_State") ;
	}
	/* The state's main thread, whichever of its coroutines was given; one runtime per state. */
	lua_rawgeti(L, LUA_REGISTRYINDEX, LUA_RIDX_MAINTHREAD) ;
	lua_State *main = lua_tothread(L, -1) ;
	lua_pop(L, 1) ;
	if (R(L) != NULL){
		return ugly_fail(ctx, rt, UGLY_ERR_IN_USE, "Error", "this Lua state is attached already") ;
	}
	lrt *r = calloc(1, sizeof(lrt)) ;
	if (r == NULL){
		return UGLY_ERR_NOMEM ;
	}
	r->L = main ;
	r->urt = rt ;
	r->owns = 0 ;
	setup_state(r->L, r) ;
	*native = r ;
	return UGLY_OK ;
}


static ugly_status lua_rt_delete(ugly_ctx *ctx, ugly_rt *rt, void *native){
	(void)ctx ; (void)rt ;
	lrt *r = native ;
	if (r->owns){
		lua_close(r->L) ;     /* runs __gc: proxies release their handles */
	}
	else {
		/* Detach: the host keeps its state; our entry points stop resolving it. */
		lua_pushnil(r->L) ;
		lua_setfield(r->L, LUA_REGISTRYINDEX, RT_KEY) ;
	}
	free(r) ;
	return UGLY_OK ;
}


static ugly_status lua_import(ugly_ctx *ctx, ugly_rt *rt, const char *name, ugly_val *out){
	op o = mkop(OP_IMPORT, ctx, rt, NULL) ;
	o.name = name ;
	o.out = out ;
	return run(&o) ;
}


static ugly_status lua_globals(ugly_ctx *ctx, ugly_rt *rt, ugly_val *out){
	op o = mkop(OP_GLOBALS, ctx, rt, NULL) ;
	o.out = out ;
	return run(&o) ;
}


static ugly_status lua_eval(ugly_ctx *ctx, ugly_rt *rt, const char *code, size_t len, ugly_kind want, ugly_val *out){
	op o = mkop(OP_EVAL, ctx, rt, NULL) ;
	o.name = code ;
	o.len = len ;
	o.want = want ;
	o.out = out ;
	return run(&o) ;
}


static ugly_status lua_describe(ugly_ctx *ctx, ugly_rt *rt, void *ref, uint32_t *traits, ugly_val *type_name){
	op o = mkop(OP_DESCRIBE, ctx, rt, ref) ;
	o.traits = traits ;
	o.out = type_name ;
	return run(&o) ;
}


static ugly_status lua_get_member(ugly_ctx *ctx, ugly_rt *rt, void *ref, const char *name, ugly_kind want, ugly_val *out){
	op o = mkop(OP_GET_MEMBER, ctx, rt, ref) ;
	o.name = name ;
	o.want = want ;
	o.out = out ;
	return run(&o) ;
}


static ugly_status lua_set_member(ugly_ctx *ctx, ugly_rt *rt, void *ref, const char *name, ugly_val v){
	op o = mkop(OP_SET_MEMBER, ctx, rt, ref) ;
	o.name = name ;
	o.v = v ;
	return run(&o) ;
}


static ugly_status lua_member_names(ugly_ctx *ctx, ugly_rt *rt, void *ref, ugly_handle *out){
	op o = mkop(OP_MEMBER_NAMES, ctx, rt, ref) ;
	o.hout = out ;
	return run(&o) ;
}


static ugly_status lua_length_op(ugly_ctx *ctx, ugly_rt *rt, void *ref, int64_t *out){
	op o = mkop(OP_LENGTH, ctx, rt, ref) ;
	o.length = out ;
	return run(&o) ;
}


static ugly_status lua_get_index(ugly_ctx *ctx, ugly_rt *rt, void *ref, int64_t i, ugly_kind want, ugly_val *out){
	op o = mkop(OP_GET_INDEX, ctx, rt, ref) ;
	o.index = i ;
	o.want = want ;
	o.out = out ;
	return run(&o) ;
}


static ugly_status lua_set_index(ugly_ctx *ctx, ugly_rt *rt, void *ref, int64_t i, ugly_val v){
	op o = mkop(OP_SET_INDEX, ctx, rt, ref) ;
	o.index = i ;
	o.v = v ;
	return run(&o) ;
}


static ugly_status lua_delete_member(ugly_ctx *ctx, ugly_rt *rt, void *ref, const char *name){
	op o = mkop(OP_DELETE_MEMBER, ctx, rt, ref) ;
	o.name = name ;
	return run(&o) ;
}


static ugly_status lua_splice(ugly_ctx *ctx, ugly_rt *rt, void *ref, int64_t offset, int64_t remove,
	const ugly_val *insert, size_t n){

	op o = mkop(OP_SPLICE, ctx, rt, ref) ;
	o.index = offset ;
	o.count = remove ;
	o.args = insert ;
	o.nargs = n ;
	return run(&o) ;
}


/*
 * Calls are the hot path of re-entry, and Lua limits nested C calls (about
 * 200), so a call costs one: the target is pcalled directly, not through
 * op_body. Nothing here can raise a Lua error except running out of memory.
 */
static ugly_status lua_call_op(ugly_ctx *ctx, ugly_rt *rt, void *ref, const ugly_val *args, size_t nargs,
	ugly_kind want, ugly_val *out){

	lrt *r = ugly_rt_native(rt) ;
	lua_State *L = r->L ;
	int top = lua_gettop(L) ;
	ugly_status st = UGLY_OK ;
	lua_rawgeti(L, LUA_REGISTRYINDEX, REF(ref)) ;
	if (! callable(L, -1)){
		st = ugly_fail(ctx, rt, UGLY_ERR_NOT_CAPABLE, "TypeError", "value is not callable") ;
	}
	if ((st == UGLY_OK)&&(! lua_checkstack(L, ARG_SLOTS(nargs)))){
		st = ugly_raise_native(ctx, rt, "error", "stack overflow (too many arguments)", NULL, 0) ;
	}
	size_t i ;
	for (i = 0 ; (i < nargs)&&(st == UGLY_OK) ; i++){
		st = push_val(ctx, r, L, args[i]) ;
	}
	if (st == UGLY_OK){
		st = (lua_pcall(L, (int)nargs, 1, 0) != LUA_OK ? lua_failure(ctx, r) : to_val(ctx, r, L, -1, want, out)) ;
	}
	lua_settop(L, top) ;
	return st ;
}


static ugly_status lua_invoke(ugly_ctx *ctx, ugly_rt *rt, void *ref, const char *method, const ugly_val *args,
	size_t nargs, ugly_kind want, ugly_val *out){

	op o = mkop(OP_INVOKE, ctx, rt, ref) ;
	o.name = method ;
	o.args = args ;
	o.nargs = nargs ;
	o.want = want ;
	o.out = out ;
	return run(&o) ;
}


static ugly_status lua_new_instance(ugly_ctx *ctx, ugly_rt *rt, void *ref, const ugly_val *args, size_t nargs,
	ugly_handle *out){

	op o = mkop(OP_NEW, ctx, rt, ref) ;
	o.args = args ;
	o.nargs = nargs ;
	o.hout = out ;
	return run(&o) ;
}


static ugly_status lua_get_entry(ugly_ctx *ctx, ugly_rt *rt, void *ref, ugly_val key, ugly_kind want, ugly_val *out){
	op o = mkop(OP_GET_ENTRY, ctx, rt, ref) ;
	o.key = key ;
	o.want = want ;
	o.out = out ;
	return run(&o) ;
}

static ugly_status lua_set_entry(ugly_ctx *ctx, ugly_rt *rt, void *ref, ugly_val key, ugly_val v){
	op o = mkop(OP_SET_ENTRY, ctx, rt, ref) ;
	o.key = key ;
	o.v = v ;
	return run(&o) ;
}

static ugly_status lua_delete_entry(ugly_ctx *ctx, ugly_rt *rt, void *ref, ugly_val key){
	op o = mkop(OP_DELETE_ENTRY, ctx, rt, ref) ;
	o.key = key ;
	return run(&o) ;
}

static ugly_status lua_entry_count(ugly_ctx *ctx, ugly_rt *rt, void *ref, int64_t *out){
	op o = mkop(OP_ENTRY_COUNT, ctx, rt, ref) ;
	o.length = out ;
	return run(&o) ;
}

static ugly_status lua_entry_keys(ugly_ctx *ctx, ugly_rt *rt, void *ref, ugly_handle *out){
	op o = mkop(OP_ENTRY_KEYS, ctx, rt, ref) ;
	o.hout = out ;
	return run(&o) ;
}


static ugly_status lua_iter_op(ugly_ctx *ctx, ugly_rt *rt, void *ref, ugly_handle *out){
	op o = mkop(OP_ITER, ctx, rt, ref) ;
	o.hout = out ;
	return run(&o) ;
}


static ugly_status lua_next_op(ugly_ctx *ctx, ugly_rt *rt, void *ref, ugly_kind want, ugly_val *out, size_t max, size_t *got){
	op o = mkop(OP_NEXT, ctx, rt, ref) ;
	o.want = want ;
	o.out = out ;
	o.len = max ;
	ugly_status st = run(&o) ;
	*got = (size_t)o.count ;     /* what was made before an error too */
	return st ;
}


static ugly_status lua_to_string(ugly_ctx *ctx, ugly_rt *rt, void *ref, ugly_val *out){
	op o = mkop(OP_TO_STRING, ctx, rt, ref) ;
	o.out = out ;
	return run(&o) ;
}


static void lua_release(ugly_rt *rt, void *ref){
	lrt *r = ugly_rt_native(rt) ;
	luaL_unref(r->L, LUA_REGISTRYINDEX, REF(ref)) ;
}


static const ugly_plugin plugin = {
	.abi = UGLY_PLUGIN_ABI,
	.caps = UGLY_CAP_MULTI_RUNTIME | UGLY_CAP_RESTARTABLE | UGLY_CAP_EVAL | UGLY_CAP_ATTACH | UGLY_CAP_INTERRUPT,
	.name = "lua",
	.interrupt = lua_interrupt,
	.rt_new = lua_rt_new,
	.options = (const char *const []){ "path", "cpath", NULL },
	.rt_attach = lua_rt_attach,
	.rt_delete = lua_rt_delete,
	.import = lua_import,
	.globals = lua_globals,
	.eval = lua_eval,
	.describe = lua_describe,
	.get_member = lua_get_member,
	.set_member = lua_set_member,
	.member_names = lua_member_names,
	.length = lua_length_op,
	.get_index = lua_get_index,
	.set_index = lua_set_index,
	.delete_member = lua_delete_member,
	.splice = lua_splice,
	.call = lua_call_op,
	.invoke = lua_invoke,
	.new_instance = lua_new_instance,
	.iter = lua_iter_op,
	.next = lua_next_op,
	.to_string = lua_to_string,
	.get_entry = lua_get_entry,
	.set_entry = lua_set_entry,
	.delete_entry = lua_delete_entry,
	.entry_count = lua_entry_count,
	.entry_keys = lua_entry_keys,
	.release = lua_release,
} ;


const ugly_plugin *ugly_plugin_lua(void){
	return &plugin ;
}


#ifdef UGLY_BINDING
/* ---------------------------------------------------------------- */
/* The binding: require "ugly" from a plain lua process             */
/* ---------------------------------------------------------------- */

/*
 * Built from this same file as ugly.so, without liblua: its Lua symbols come
 * from the host interpreter. It registers this plugin as "lua" (loading
 * ugly_lua.so would bring a second Lua into the process), attaches to the
 * host's state, and returns the same ugly module embedded runtimes get.
 * Everything it created is torn down by a __gc sentinel when the host closes
 * its state.
 *
 * It attaches on the first use of ugly, not at require: a host may load a
 * state on one thread and run it on another. HAProxy loads every Lua state
 * on its main thread, then runs each lua-load-per-thread state on its own
 * worker; the runtime belongs to that worker, with that thread's ctx
 * (ugly_ctx_thread). So does Python, if it's started there and not in a
 * master process before it forks.
 */
typedef struct { ugly_ctx *ctx ; ugly_lang *lang ; ugly_rt *rt ; int owns_ctx ; int shared ; int done ; } binding ;


/* ugly.shared_by_threads() before the state is attached: applied when it is. */
static void binding_mark_shared(lua_State *L){
	lua_getfield(L, LUA_REGISTRYINDEX, "ugly.binding") ;
	binding *b = lua_touserdata(L, -1) ;
	lua_pop(L, 1) ;
	if (b != NULL){
		b->shared = 1 ;
	}
}

/* Teardown, when the host closes its state: for good (a finalizer that runs after this one can't attach again). */
static int binding_gc(lua_State *L){
	binding *b = lua_touserdata(L, 1) ;
	b->done = 1 ;
	if (b->rt != NULL){
		ugly_rt_delete(b->ctx, b->rt) ;
		ugly_lang_unload(b->ctx, b->lang) ;
		if (b->owns_ctx){
			ugly_ctx_delete(b->ctx) ;     /* also deletes the runtimes ugly.module created */
		}
		b->rt = NULL ;
	}
	return 0 ;
}


/* Attaches this state (its main thread, not a coroutine) on this thread, unless it's attached already. */
static void binding_attach(lua_State *L){
	lua_getfield(L, LUA_REGISTRYINDEX, RT_KEY) ;
	int attached = ! lua_isnil(L, -1) ;
	lua_pop(L, 1) ;
	if (attached){
		return ;
	}
	lua_getfield(L, LUA_REGISTRYINDEX, "ugly.binding") ;
	binding *b = lua_touserdata(L, -1) ;
	lua_pop(L, 1) ;
	if (b == NULL){
		return ;
	}
	if (b->done){
		luaL_error(L, "ugly: torn down: the Lua state is closing") ;
	}
	b->ctx = ugly_current_ctx() ;
	if (b->ctx == NULL){
		if (ugly_ctx_thread(&b->ctx) != UGLY_OK){
			luaL_error(L, "ugly: can't create a context") ;
		}
		b->owns_ctx = 1 ;
	}
	lua_rawgeti(L, LUA_REGISTRYINDEX, LUA_RIDX_MAINTHREAD) ;
	lua_State *main = lua_tothread(L, -1) ;
	lua_pop(L, 1) ;
	ugly_status st = ugly_lang_register(b->ctx, &plugin, &b->lang) ;
	if (st == UGLY_OK){
		st = ugly_rt_attach(b->ctx, b->lang, main, &b->rt) ;
	}
	if (st != UGLY_OK){
		const ugly_error *e = ugly_last_error(b->ctx) ;
		luaL_error(L, "ugly: can't attach: %s", e ? ugly_error_message(e) : "?") ;
	}
	if (b->shared){
		R(L)->shared = 1 ;
		ugly_rt_set_host_serialized(b->rt) ;
	}
}


int luaopen_ugly(lua_State *L){
	lua_getfield(L, LUA_REGISTRYINDEX, "ugly.binding") ;
	int loaded = ! lua_isnil(L, -1) ;
	lua_pop(L, 1) ;
	lua_getfield(L, LUA_REGISTRYINDEX, RT_KEY) ;
	int embedded = ! lua_isnil(L, -1) ;     /* a runtime UGLY created: attached already */
	lua_pop(L, 1) ;
	if ((! loaded)&&(! embedded)){
		binding *b = lua_newuserdatauv(L, sizeof(binding), 0) ;
		memset(b, 0, sizeof(*b)) ;
		lua_newtable(L) ;
		lua_pushcfunction(L, binding_gc) ;
		lua_setfield(L, -2, "__gc") ;
		lua_setmetatable(L, -2) ;
		lua_setfield(L, LUA_REGISTRYINDEX, "ugly.binding") ;
		/* The API now; the runtime on first use (binding_attach). */
		luaL_getsubtable(L, LUA_REGISTRYINDEX, LUA_LOADED_TABLE) ;
		luaL_newlib(L, api) ;
		lua_setfield(L, -2, "ugly") ;
		lua_pop(L, 1) ;
	}
	luaL_getsubtable(L, LUA_REGISTRYINDEX, LUA_LOADED_TABLE) ;
	lua_getfield(L, -1, "ugly") ;
	return 1 ;
}
#endif
