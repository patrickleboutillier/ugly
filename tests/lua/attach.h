/*
 * The host's side of attach mode for Lua (conformance.h, UGLY_TEST_ATTACH):
 * a state the test creates and closes itself, as lua, HAProxy or Neovim
 * would, with the plugin attached to it in between.
 */
#include <lauxlib.h>
#include <lua.h>
#include <lualib.h>


/* Before the language loads, and after it's unloaded: nothing for Lua. */
T_FN void attach_start(void){
}


T_FN void attach_stop(void){
}


T_FN void *attach_new(void){
	lua_State *L = luaL_newstate() ;
	if (L != NULL){
		luaL_openlibs(L) ;
	}
	return L ;
}


/* After the detach: closing the state collects what it still holds, proxies included. */
T_FN void attach_free(void *native){
	lua_close(native) ;
}


/* Runs code in the host's state, outside UGLY: 1 if it ran, 0 if it raised (the message in msg). */
T_FN int attach_run(void *native, const char *code, char *msg, size_t size){
	lua_State *L = native ;
	int top = lua_gettop(L) ;
	int ran = (luaL_dostring(L, code) == LUA_OK) ;
	if (! ran){
		const char *m = luaL_tolstring(L, -1, NULL) ;
		snprintf(msg, size, "%s", m ? m : "?") ;
	}
	lua_settop(L, top) ;
	return ran ;
}


/* Whether the plugin left the host's stack as it was (the tests leave it empty). */
T_FN int attach_settled(void *native){
	return lua_gettop(native) == 0 ;
}


/* A coroutine of the state is the state. */
T_FN void attach_more(ugly_ctx *ctx, ugly_lang *lang, void *native){
	lua_State *L = native ;
	ugly_rt *rt2 ;
	lua_State *co = lua_newthread(L) ;
	ugly_status st = ugly_rt_attach(ctx, lang, co, &rt2) ;
	is_status(ctx, st, UGLY_ERR_IN_USE, "  ... through one of its coroutines too") ;
	if (st == UGLY_OK){
		ugly_rt_delete(ctx, rt2) ;
	}
	lua_pop(L, 1) ;
	st = ugly_rt_attach(ctx, lang, NULL, &rt2) ;
	is_status(ctx, st, UGLY_ERR_USAGE, "attaching to no state: UGLY_ERR_USAGE") ;
}


/* The host's code for tests/attach.c. */
#define A_BEFORE "before = 41 ; function double(x) return 2 * x end"
#define A_SEES "before + 1"
#define A_USE "after = answer() ; ugly = require 'ugly' ; assert(not ugly.is_error(answer))"
#define A_AFTER "after"
#define A_TWICE UGLY_ERR_IN_USE
#define A_CHECK "assert(double(before) == 82 and after == 42)"
#define A_REFUSED "return answer()", "return ugly.eval('lua', '1')", "return ugly.module('python', 'os')", \
	"return ugly.language(answer)"
#define A_STILL "assert(ugly.module('lua', 'string') == string and ugly.globals('lua') == _G and tostring(answer))"
#define A_AFTER_DOUBLED "double(after)"
#define A_AGAIN "assert(answer() == 42)"
