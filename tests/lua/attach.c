/*
 * Attach mode's own rules for Lua, from C (TAP): what the conformance groups
 * built with lua/attach.h don't reach, because it's about the host's state
 * before the attach, after the detach, and attached twice.
 */
#include "conformance.h"

#include <lauxlib.h>
#include <lua.h>
#include <lualib.h>


static ugly_status answer(ugly_ctx *ctx, void *data, const ugly_val *args, size_t n, ugly_kind want, ugly_val *out){
	(void)ctx ; (void)data ; (void)args ; (void)n ; (void)want ;
	*out = ugly_int(42) ;
	return UGLY_OK ;
}


/* Runs code in the host's state, outside UGLY: 1 if it ran, 0 if it raised (the message in msg). */
static int host_run(lua_State *L, const char *code, char *msg, size_t size){
	int top = lua_gettop(L) ;
	int ran = (luaL_dostring(L, code) == LUA_OK) ;
	if (! ran){
		const char *m = luaL_tolstring(L, -1, NULL) ;
		snprintf(msg, size, "%s", m ? m : "?") ;
	}
	lua_settop(L, top) ;
	return ran ;
}


/* Host code that must raise a Lua error (not crash) now that the state is detached. */
static void refused(lua_State *L, const char *code, const char *what){
	char msg[256] = "" ;
	int ran = host_run(L, code, msg, sizeof(msg)) ;
	ok(! ran, "%s", what) ;
	diag("  %s", ran ? "it ran" : msg) ;
}


int main(void){
	ugly_ctx *ctx ;
	ugly_lang *lang ;
	ugly_rt *rt, *rt2 ;
	ugly_val v ;
	ugly_status st ;
	char msg[256] ;

	if ((ugly_ctx_new(&ctx) != UGLY_OK)||(ugly_lang_load(ctx, "lua", &lang) != UGLY_OK)){
		printf("Bail out! can't load lua\n") ;
		return 1 ;
	}

	st = ugly_rt_attach(ctx, lang, NULL, &rt) ;
	is_status(ctx, st, UGLY_ERR_USAGE, "attaching to no state: UGLY_ERR_USAGE") ;

	/* The host's state, with something in it before UGLY arrives. */
	lua_State *L = luaL_newstate() ;
	luaL_openlibs(L) ;
	ok(host_run(L, "before = 41 ; function double(x) return 2 * x end", msg, sizeof(msg)), "the host runs its own code first") ;
	int top = lua_gettop(L) ;

	st = ugly_rt_attach(ctx, lang, L, &rt) ;
	is_status(ctx, st, UGLY_OK, "attach to the host's state") ;
	ok(lua_gettop(L) == top, "  ... which leaves the host's stack as it was") ;
	st = ugly_rt_eval(ctx, rt, "before + 1", 10, UGLY_INT, &v) ;
	ok((st == UGLY_OK)&&(v.as.i == 42), "the attached runtime sees what the host defined") ;
	ugly_handle g ;
	st = ugly_rt_globals(ctx, rt, &g) ;
	is_status(ctx, st, UGLY_OK, "its globals are the host's") ;
	ugly_val a = ugly_int(21) ;
	st = ugly_invoke(ctx, g, "double", &a, 1, UGLY_INT, &v) ;
	ok((st == UGLY_OK)&&(v.as.i == 42), "  ... a host function, called through UGLY") ;

	/* The host's own code uses the ugly module and a foreign value, with no binding loaded. */
	ugly_handle cb ;
	ugly_callable_new(ctx, answer, NULL, NULL, &cb) ;
	st = ugly_set_member(ctx, g, "answer", ugly_hval(cb)) ;
	is_status(ctx, st, UGLY_OK, "a C callable stored in a host global") ;
	ok(host_run(L, "after = answer() ; ugly = require 'ugly' ; assert(ugly.is_proxy(answer) or type(answer) == 'function')",
		msg, sizeof(msg)), "host code, run by the host, calls it and requires ugly") ;
	lua_getglobal(L, "after") ;
	ok(lua_tointeger(L, -1) == 42, "  ... and got 42") ;
	lua_pop(L, 1) ;

	/* A second attach to a state that's attached. */
	st = ugly_rt_attach(ctx, lang, L, &rt2) ;
	is_status(ctx, st, UGLY_ERR_IN_USE, "attaching to a state that's attached: UGLY_ERR_IN_USE") ;
	if (st == UGLY_OK){
		ugly_rt_delete(ctx, rt2) ;
	}
	st = ugly_rt_eval(ctx, rt, "before + 1", 10, UGLY_INT, &v) ;
	ok((st == UGLY_OK)&&(v.as.i == 42), "  ... and the first runtime still works") ;

	/* A coroutine of the state is the state. */
	lua_State *co = lua_newthread(L) ;
	st = ugly_rt_attach(ctx, lang, co, &rt2) ;
	is_status(ctx, st, UGLY_ERR_IN_USE, "  ... through one of its coroutines too") ;
	if (st == UGLY_OK){
		ugly_rt_delete(ctx, rt2) ;
	}

	/* Detach: the state is the host's, and goes on. */
	ugly_val fn ;
	st = ugly_get_member(ctx, g, "double", UGLY_HANDLE, &fn) ;
	is_status(ctx, st, UGLY_OK, "a handle to a host function") ;
	top = lua_gettop(L) ;
	st = ugly_rt_delete(ctx, rt) ;
	is_status(ctx, st, UGLY_OK, "detach") ;
	ok(lua_gettop(L) == top, "  ... which leaves the host's stack as it was") ;
	st = ugly_call(ctx, fn.as.h, &a, 1, UGLY_INT, &v) ;
	is_status(ctx, st, UGLY_ERR_STALE_HANDLE, "  ... the handles to its values are stale") ;
	ugly_release(ctx, fn.as.h) ;
	ugly_release(ctx, g) ;
	ok(host_run(L, "assert(double(before) == 82 and after == 42)", msg, sizeof(msg)), "the host's state still runs its own code") ;

	/* What the host kept from UGLY is an error to use, not a crash. */
	refused(L, "return answer()", "calling a foreign function kept past the detach raises") ;
	refused(L, "return ugly.eval('lua', '1')", "ugly.eval after the detach raises") ;
	refused(L, "return ugly.module('python', 'os')", "ugly.module of another language after the detach raises") ;
	refused(L, "return ugly.language(answer)", "ugly.language after the detach raises") ;
	ok(host_run(L, "assert(ugly.module('lua', 'string') == string and ugly.globals('lua') == _G)", msg, sizeof(msg)),
		"Lua's own modules and globals need no runtime") ;
	ok(host_run(L, "return tostring(answer), ugly.is_proxy(answer), ugly.is_error(answer)", msg, sizeof(msg)),
		"tostring and the predicates still answer") ;

	/* Attached again: the same state, a new runtime. */
	st = ugly_rt_attach(ctx, lang, co, &rt) ;
	is_status(ctx, st, UGLY_OK, "attach again to the same state, given one of its coroutines") ;
	st = ugly_rt_eval(ctx, rt, "double(after)", 13, UGLY_INT, &v) ;
	ok((st == UGLY_OK)&&(v.as.i == 84), "  ... and it works") ;
	ok(host_run(L, "assert(answer() == 42)", msg, sizeof(msg)), "  ... as does the foreign function the host kept") ;
	st = ugly_rt_delete(ctx, rt) ;
	is_status(ctx, st, UGLY_OK, "detach again") ;
	lua_pop(L, 1) ;     /* the coroutine */

	/* The host closes its state: what it kept is released then. */
	ugly_release(ctx, cb) ;
	lua_close(L) ;
	ok(1, "the host closes its state after the detach") ;

	st = ugly_lang_unload(ctx, lang) ;
	is_status(ctx, st, UGLY_OK, "unload") ;
	ugly_ctx_delete(ctx) ;
	return done_testing() ;
}
