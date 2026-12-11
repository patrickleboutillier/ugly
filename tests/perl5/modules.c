/*
 * ugly_configure("perl5", "modules", ...) with a module that isn't there
 * (TAP): the runtime doesn't start, and says which module. The module that
 * is there is tests/python/test_binding.py's.
 */
#include "conformance.h"


int main(void){
	ugly_ctx *ctx ;
	ugly_lang *lang ;
	ugly_rt *rt ;
	if (ugly_ctx_new(&ctx) != UGLY_OK){
		printf("Bail out! no ctx\n") ;
		return 1 ;
	}
	is_status(ctx, ugly_configure(ctx, "perl5", "modules", "strict"), UGLY_OK, "configure a module that exists") ;
	is_status(ctx, ugly_configure(ctx, "perl5", "modules", "No::Such::Module"), UGLY_OK, "  ... and one that doesn't") ;
	is_status(ctx, ugly_lang_load(ctx, "perl5", &lang), UGLY_OK, "perl5 loads") ;
	for (int i = 0 ; i < 2 ; i++){
		ugly_status st = ugly_rt_new(ctx, lang, &rt) ;
		is_status(ctx, st, UGLY_ERR_NOT_FOUND, i == 0 ? "a runtime doesn't start: UGLY_ERR_NOT_FOUND" : "  ... nor the next one") ;
		const ugly_error *e = ugly_last_error(ctx) ;
		const char *msg = (e != NULL ? ugly_error_message(e) : "") ;
		if (! ok(strstr(msg, "can't load module No::Such::Module: Can't locate No/Such/Module.pm") != NULL, "  ... and says which module")){
			diag("  %s", msg) ;
		}
	}
	is_status(ctx, ugly_lang_unload(ctx, lang), UGLY_OK, "unload") ;
	ugly_ctx_delete(ctx) ;
	return done_testing() ;
}
