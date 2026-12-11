/*
 * The host's side of attach mode for Lua (conformance.h, UGLY_TEST_ATTACH):
 * a state the test creates and closes itself, as lua, HAProxy or Neovim
 * would, with the plugin attached to it in between.
 */
#include <lauxlib.h>
#include <lua.h>
#include <lualib.h>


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
