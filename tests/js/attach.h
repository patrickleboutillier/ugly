/*
 * The host's side of attach mode for JS (conformance.h, UGLY_TEST_ATTACH):
 * a QuickJS runtime and context the test creates and frees itself, with its
 * own module loader and its own job loop, as a program with QuickJS built
 * in would, and the plugin attached to the context in between. Linked with
 * export_dynamic, as qjs is: the plugin then uses this program's engine.
 */
#include "quickjs.h"


T_FN void attach_start(void){
}


T_FN void attach_stop(void){
}


/* The host's loader: <dir>/<name>.js for a dir in UGLY_JS_PATH. It knows nothing of "ugly". */
static JSModuleDef *attach_loader(JSContext *c, const char *name, void *opaque){
	(void)opaque ;
	const char *path = getenv("UGLY_JS_PATH") ;
	char *search = strdup(path != NULL ? path : "") ;
	char *save = NULL, *dir, *src = NULL ;
	long size = 0 ;
	for (dir = strtok_r(search, ":", &save) ; (dir != NULL)&&(src == NULL) ; dir = strtok_r(NULL, ":", &save)){
		char file[4096] ;
		snprintf(file, sizeof(file), "%s/%s.js", dir, name) ;
		FILE *f = fopen(file, "rb") ;
		if (f != NULL){
			fseek(f, 0, SEEK_END) ;
			size = ftell(f) ;
			fseek(f, 0, SEEK_SET) ;
			src = calloc(1, (size_t)size + 1) ;
			if (fread(src, 1, (size_t)size, f) != (size_t)size){
				free(src) ;
				src = NULL ;
			}
			fclose(f) ;
		}
	}
	free(search) ;
	if (src == NULL){
		JS_ThrowReferenceError(c, "the host has no module '%s'", name) ;
		return NULL ;
	}
	JSValue fn = JS_Eval(c, src, (size_t)size, name, JS_EVAL_TYPE_MODULE | JS_EVAL_FLAG_COMPILE_ONLY) ;
	free(src) ;
	if (JS_IsException(fn)){
		return NULL ;
	}
	JSModuleDef *m = JS_VALUE_GET_PTR(fn) ;
	JS_FreeValue(c, fn) ;
	return m ;
}


T_FN void *attach_new(void){
	JSRuntime *rt = JS_NewRuntime() ;
	JSContext *c = (rt != NULL ? JS_NewContext(rt) : NULL) ;
	if (c == NULL){
		return NULL ;
	}
	JS_SetModuleLoaderFunc(rt, NULL, attach_loader, NULL) ;
	return c ;
}


/* After the detach: freeing the runtime runs the finalizers left, proxies' included, and asserts nothing is held. */
T_FN void attach_free(void *native){
	JSContext *c = native ;
	JSRuntime *rt = JS_GetRuntime(c) ;
	JS_FreeContext(c) ;
	JS_FreeRuntime(rt) ;
}


/*
 * Runs code in the host's context, outside UGLY, then the host's job loop:
 * 1 if it ran, 0 if it threw (the message in msg). Code that begins with
 * "import" is a module.
 */
T_FN int attach_run(void *native, const char *code, char *msg, size_t size){
	JSContext *c = native ;
	int module = (strncmp(code, "import ", 7) == 0) ;
	JSValue v = JS_Eval(c, code, strlen(code), "<host>", module ? JS_EVAL_TYPE_MODULE : JS_EVAL_TYPE_GLOBAL) ;
	JSContext *c2 ;
	while (JS_ExecutePendingJob(JS_GetRuntime(c), &c2) > 0){
	}
	if ((! JS_IsException(v))&&module&&(JS_PromiseState(c, v) == JS_PROMISE_REJECTED)){
		JSValue reason = JS_PromiseResult(c, v) ;
		JS_FreeValue(c, v) ;
		v = JS_Throw(c, reason) ;
	}
	int ran = ! JS_IsException(v) ;
	if (! ran){
		JSValue e = JS_GetException(c) ;
		const char *m = JS_ToCString(c, e) ;
		snprintf(msg, size, "%s", m ? m : "?") ;
		JS_FreeCString(c, m) ;
		JS_FreeValue(c, e) ;
	}
	JS_FreeValue(c, v) ;
	return ran ;
}


T_FN int attach_settled(void *native){
	(void)native ;
	return 1 ;
}


T_FN void attach_more(ugly_ctx *ctx, ugly_lang *lang, void *native){
	(void)native ;
	ugly_rt *rt2 ;
	ugly_status st = ugly_rt_attach(ctx, lang, NULL, &rt2) ;
	is_status(ctx, st, UGLY_ERR_USAGE, "attaching to no context: UGLY_ERR_USAGE") ;
}


/* The host's code for tests/attach.c. */
#define A_BEFORE "var before = 41 ; function double(x) { return 2 * x }"
#define A_SEES "before + 1"
#define A_USE "import * as ugly from 'ugly' ; globalThis.ugly = ugly ; globalThis.after = answer()"
#define A_AFTER "after"
#define A_TWICE UGLY_ERR_IN_USE
#define A_CHECK "if (double(before) != 82 || after != 42) throw new Error('wrong')"
#define A_REFUSED "answer()", "ugly.eval('lua', '1')", "ugly.module('python', 'os')", "ugly.language(answer)"
#define A_STILL "if (! ugly.isProxy(answer) || ugly.isError(answer)) throw new Error('not a proxy')"
#define A_AFTER_DOUBLED "double(after)"
#define A_AGAIN "if (answer() != 42) throw new Error('wrong')"
