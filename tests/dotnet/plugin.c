/*
 * The C# plugin's own rules, from C (TAP): what the conformance suite
 * doesn't reach because only C# has it.
 */
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <time.h>

#include "ugly.h"

static ugly_ctx *ctx ;
static int count = 0, failures = 0 ;

static void ok(int cond, const char *what){
	count++ ;
	if (! cond){
		failures++ ;
	}
	printf("%s %d - %s\n", (cond ? "ok" : "not ok"), count, what) ;
}

static void need(ugly_status st, const char *what){
	if (st != UGLY_OK){
		const ugly_error *e = ugly_last_error(ctx) ;
		printf("Bail out! %s: %s\n", what, e ? ugly_error_message(e) : "?") ;
		exit(1) ;
	}
}

static ugly_handle member(ugly_handle h, const char *name){
	ugly_val v ;
	need(ugly_get_member(ctx, h, name, UGLY_HANDLE, &v), name) ;
	return v.as.h ;
}

/* Whether h's member_names lists name. */
static int lists(ugly_handle h, const char *name){
	ugly_handle names ;
	int64_t n = 0 ;
	int found = 0 ;
	need(ugly_member_names(ctx, h, &names), "member_names") ;
	need(ugly_length(ctx, names, &n), "length") ;
	for (int64_t i = 0 ; (i < n)&&! found ; i++){
		ugly_val v ;
		need(ugly_get_index(ctx, names, i, UGLY_STRING, &v), "a name") ;
		found = (v.as.str.len == strlen(name))&&(memcmp(v.as.str.ptr, name, v.as.str.len) == 0) ;
		ugly_val_release(ctx, &v) ;
	}
	ugly_release(ctx, names) ;
	return found ;
}

static int is_type(ugly_handle h, uint32_t want, const char *type_name){
	uint32_t traits ;
	ugly_val tn ;
	need(ugly_describe(ctx, h, &traits, &tn), "describe") ;
	int r = (traits == want)&&(tn.as.str.len == strlen(type_name))&&(memcmp(tn.as.str.ptr, type_name, tn.as.str.len) == 0) ;
	ugly_val_release(ctx, &tn) ;
	return r ;
}

static int built(const char *lang){
	const char *l = getenv("UGLY_TEST_LANGS") ;
	return (l != NULL)&&(strstr(l, lang) != NULL) ;
}

static volatile int late_called = 0 ;

static ugly_status late_fn(ugly_ctx *c, void *data, const ugly_val *args, size_t nargs, ugly_kind want, ugly_val *out){
	(void)c ; (void)data ; (void)args ; (void)nargs ; (void)want ;
	late_called = 1 ;
	*out = ugly_null() ;
	return UGLY_OK ;
}

int main(void){
	ugly_lang *lang ;
	ugly_rt *rt ;
	ugly_handle mod ;
	ugly_val v ;
	need(ugly_ctx_new(&ctx), "ctx") ;
	need(ugly_lang_load(ctx, "dotnet", &lang), "load dotnet") ;
	need(ugly_rt_new(ctx, lang, &rt), "runtime") ;
	need(ugly_rt_import(ctx, rt, "conformance", &mod), "import conformance") ;

	/* A 2-D array is an IList, but has no elements to index by one int. */
	need(ugly_call(ctx, member(mod, "grid"), NULL, 0, UGLY_HANDLE, &v), "grid") ;
	uint32_t traits = 0 ;
	ugly_val type ;
	need(ugly_describe(ctx, v.as.h, &traits, &type), "describe") ;
	ugly_val_release(ctx, &type) ;
	int64_t n ;
	ok(! (traits & UGLY_TRAIT_ELEMENTS), "a 2-D array doesn't report ELEMENTS") ;
	ok(ugly_length(ctx, v.as.h, &n) == UGLY_ERR_NOT_CAPABLE, "  ... and its length is NOT_CAPABLE") ;
	ugly_release(ctx, v.as.h) ;

	/*
	 * A namespace is a module: its members are its types and the namespaces
	 * below it, one value per namespace; it lists its public types.
	 */
	ugly_handle sys, io, path, json ;
	bool same ;
	need(ugly_rt_import(ctx, rt, "System", &sys), "import System") ;
	ok(is_type(sys, UGLY_TRAIT_MEMBERS, "namespace"), "System is a namespace, with MEMBERS only") ;
	need(ugly_rt_import(ctx, rt, "System.IO", &io), "import System.IO") ;
	v.as.h = member(sys, "IO") ;
	ok((ugly_same(ctx, v.as.h, io, &same) == UGLY_OK)&&same, "System's IO is System.IO") ;
	ugly_release(ctx, v.as.h) ;
	path = member(io, "Path") ;
	ok(is_type(path, UGLY_TRAIT_MEMBERS, "module"), "System.IO's Path is the static class") ;
	ok(lists(io, "File")&&lists(io, "Enumeration")&&lists(sys, "IO")&&! lists(sys, "Path"),
		"a namespace lists its public types and the namespaces below it") ;
	ok(ugly_get_member(ctx, io, "Nope", UGLY_ANY, &v) == UGLY_ERR_NOT_FOUND, "a name that's neither is NOT_FOUND") ;
	ok(ugly_set_member(ctx, io, "x", ugly_int(1)) == UGLY_ERR_NOT_CAPABLE, "a namespace's members can't be set") ;
	ok(ugly_rt_import(ctx, rt, "System.Nope", &v.as.h) == UGLY_ERR_NOT_FOUND, "a namespace no assembly has is NOT_FOUND") ;
	need(ugly_rt_import(ctx, rt, "System.Text.Json.Serialization", &json), "import System.Text.Json.Serialization") ;
	ok(lists(json, "JsonIgnoreAttribute"), "a namespace of an assembly not yet loaded (System.Text.Json's)") ;
	need(ugly_rt_import(ctx, rt, "Ugly", &v.as.h), "import Ugly") ;
	ok(lists(v.as.h, "Interop")&&! lists(v.as.h, "Protocol"), "Ugly lists its public types") ;
	ugly_release(ctx, v.as.h) ;

	/* A type's static members come first, then the Type object's own. */
	ugly_handle math ;
	need(ugly_rt_import(ctx, rt, "System.Math", &math), "System.Math") ;
	ok((ugly_get_member(ctx, math, "FullName", UGLY_STRING, &v) == UGLY_OK)&&(strcmp(v.as.str.ptr, "System.Math") == 0),
		"Math.FullName is the Type's") ;
	ugly_val_release(ctx, &v) ;
	ugly_val name = ugly_str("Max", 3) ;
	ok((ugly_invoke(ctx, math, "GetMethods", NULL, 0, UGLY_HANDLE, &v) == UGLY_OK), "  ... and Math.GetMethods() too") ;
	ugly_release(ctx, v.as.h) ;
	ok((ugly_invoke(ctx, math, "GetMethod", &name, 1, UGLY_HANDLE, &v) == UGLY_ERR_RAISED), "  ... GetMethod(\"Max\") is ambiguous, as in C#") ;
	ugly_val ab[] = { ugly_int(1), ugly_int(2) } ;
	ok((ugly_invoke(ctx, math, "Max", ab, 2, UGLY_INT, &v) == UGLY_OK)&&(v.as.i == 2), "  ... and a static method still comes first") ;
	ok(! lists(math, "FullName"), "  ... which Math doesn't list") ;
	ugly_release(ctx, math) ;
	ugly_release(ctx, json) ;
	ugly_release(ctx, path) ;
	ugly_release(ctx, io) ;
	ugly_release(ctx, sys) ;

	/* An exception whose payload's home runtime was deleted: raised without it, not thrown out of C#. */
	if (built("lua")){
		ugly_lang *ll ;
		ugly_rt *lrt ;
		need(ugly_lang_load(ctx, "lua", &ll), "load lua") ;
		need(ugly_rt_new(ctx, ll, &lrt), "lua runtime") ;
		ugly_val t ;
		need(ugly_rt_eval(ctx, lrt, "{}", 2, UGLY_HANDLE, &t), "a Lua table") ;
		need(ugly_call(ctx, member(mod, "keep"), &t, 1, UGLY_ANY, &v), "keep") ;
		ugly_release(ctx, t.as.h) ;
		need(ugly_rt_delete(ctx, lrt), "delete Lua") ;
		ugly_status st = ugly_call(ctx, member(mod, "rethrow_kept"), NULL, 0, UGLY_ANY, &v) ;
		ugly_handle p = 1 ;
		const ugly_error *e = ugly_last_error(ctx) ;
		ok((st == UGLY_ERR_RAISED)&&(e != NULL)&&(ugly_error_payload(ctx, e, &p) == UGLY_OK)&&(p == UGLY_NO_HANDLE),
			"rethrowing a foreign value whose runtime was deleted: RAISED, with no payload") ;
	}
	else {
		count++ ;
		printf("ok %d - rethrowing a foreign value whose runtime was deleted # SKIP lua isn't built\n", count) ;
	}

	/* Last, since it deletes the runtime: a C# thread calling a foreign callable after that is refused. */
	ugly_handle late ;
	need(ugly_callable_new(ctx, late_fn, NULL, NULL, &late), "callable") ;
	ugly_val later[] = { ugly_hval(late), ugly_int(200) } ;
	need(ugly_call(ctx, member(mod, "call_later"), later, 2, UGLY_ANY, &v), "call_later") ;
	ugly_release(ctx, late) ;
	need(ugly_rt_delete(ctx, rt), "delete the runtime") ;
	struct timespec wait = { 0, 600 * 1000 * 1000 } ;
	nanosleep(&wait, NULL) ;
	ok(late_called == 0, "a C# thread using a foreign value after the runtime was deleted is refused") ;

	printf("1..%d\n", count) ;
	return (failures ? 1 : 0) ;
}
