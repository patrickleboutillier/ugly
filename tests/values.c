/* Values: every kind round-trips through echo; 'want' follows the home language's rules (§1). */
#include <stdint.h>
#include "conformance.h"


static void roundtrip(fixture *f, ugly_val in, const char *what){
	ugly_val out ;
	ugly_status st = fcall(f, f->mod, "echo", &in, 1, UGLY_ANY, &out) ;
	if (! is_status(f->ctx, st, UGLY_OK, what)){
		return ;
	}
	int same = (out.kind == in.kind) ;
	if (same){
		switch (in.kind){
			case UGLY_BOOL: same = (out.as.b == in.as.b) ; break ;
			case UGLY_INT: same = (out.as.i == in.as.i) ; break ;
			case UGLY_DOUBLE: same = (isnan(in.as.d) ? isnan(out.as.d) : out.as.d == in.as.d) ; break ;
			case UGLY_STRING: same = (out.as.str.len == in.as.str.len)
				&&(memcmp(out.as.str.ptr, in.as.str.ptr, in.as.str.len) == 0) ; break ;
			case UGLY_BYTES: same = (out.as.bytes.len == in.as.bytes.len)
				&&(memcmp(out.as.bytes.ptr, in.as.bytes.ptr, in.as.bytes.len) == 0) ; break ;
			default: break ;
		}
	}
	ok(same, "%s: same kind and value back", what) ;
	ugly_val_release(f->ctx, &out) ;
}


static void want(fixture *f, ugly_val in, ugly_kind k, ugly_status expect, const char *what, ugly_val *out){
	ugly_status st = fcall(f, f->mod, "echo", &in, 1, k, out) ;
	is_status(f->ctx, st, expect, what) ;
}


/* A conversion a language may or may not allow: either the exact value, or UGLY_ERR_TYPE. */
static void want_either(fixture *f, ugly_val in, ugly_kind k, ugly_val expect, const char *what){
	ugly_val out ;
	ugly_status st = fcall(f, f->mod, "echo", &in, 1, k, &out) ;
	int good = (st == UGLY_ERR_TYPE) ;
	if (st == UGLY_OK){
		switch (k){
			case UGLY_INT: good = (out.as.i == expect.as.i) ; break ;
			case UGLY_STRING: good = (out.as.str.len == expect.as.str.len)
				&&(memcmp(out.as.str.ptr, expect.as.str.ptr, expect.as.str.len) == 0) ; break ;
			default: break ;
		}
	}
	ok(good, "%s: %s", what, st == UGLY_OK ? "converted, to the exact value" : "refused with UGLY_ERR_TYPE") ;
	if (! good){
		diag("  got %s", status_name(st)) ;
	}
	ugly_val_release(f->ctx, &out) ;
}


/* Whether s[0..n) is UTF-8: no overlong forms, no surrogates, nothing past U+10FFFF. */
static int is_utf8(const char *str, size_t n){
	const unsigned char *s = (const unsigned char *)str ;
	static const uint32_t least[5] = { 0, 0, 0x80, 0x800, 0x10000 } ;
	size_t i = 0, k, len ;
	while (i < n){
		unsigned char c = s[i] ;
		len = (c < 0x80 ? 1 : (c & 0xE0) == 0xC0 ? 2 : (c & 0xF0) == 0xE0 ? 3 : (c & 0xF8) == 0xF0 ? 4 : 0) ;
		if ((len == 0)||(len > n - i)){
			return 0 ;
		}
		uint32_t cp = (len == 1 ? c : (uint32_t)(c & (0x7F >> len))) ;
		for (k = 1 ; k < len ; k++){
			if ((s[i + k] & 0xC0) != 0x80){
				return 0 ;
			}
			cp = (cp << 6) | (s[i + k] & 0x3F) ;
		}
		if ((len > 1)&&((cp < least[len])||((cp >= 0xD800)&&(cp <= 0xDFFF))||(cp > 0x10FFFF))){
			return 0 ;
		}
		i += len ;
	}
	return 1 ;
}


static void kind_of(fixture *f, ugly_val in, const char *expect, const char *what){
	ugly_val out ;
	ugly_status st = fcall(f, f->mod, "kind_of", &in, 1, UGLY_STRING, &out) ;
	if (is_status(f->ctx, st, UGLY_OK, what)){
		is_str(sval(&out), expect, what) ;
		ugly_val_release(f->ctx, &out) ;
	}
}


int main(void){
	fixture f ;
	fx_setup(&f) ;

	roundtrip(&f, ugly_null(), "null") ;
	roundtrip(&f, ugly_bool(true), "bool true") ;
	roundtrip(&f, ugly_bool(false), "bool false") ;
	roundtrip(&f, ugly_int(0), "int 0") ;
	roundtrip(&f, ugly_int(INT64_MAX), "int64 max") ;
	roundtrip(&f, ugly_int(INT64_MIN), "int64 min") ;
	roundtrip(&f, ugly_double(3.5), "double") ;
	roundtrip(&f, ugly_double(NAN), "NaN") ;
	roundtrip(&f, ugly_double(INFINITY), "+inf") ;
	roundtrip(&f, ugly_double(-INFINITY), "-inf") ;
	roundtrip(&f, ugly_str("", 0), "empty string") ;
	roundtrip(&f, ugly_str("h\xc3\xa9llo \xe2\x82\xac", 10), "non-ASCII UTF-8 string") ;
	roundtrip(&f, ugly_str("a\0b", 3), "string with an embedded NUL") ;
	static const uint8_t bytes[] = { 0, 1, 127, 128, 255 } ;
	roundtrip(&f, ugly_bytes(bytes, sizeof(bytes)), "bytes, including 0 and 255") ;

	/*
	 * The caller's 'want', converted by the home plugin with its own rules.
	 * Some conversions every language makes; others depend on the language
	 * (Perl and Lua numify "42", Python refuses), and must then be exact or
	 * refused.
	 */
	ugly_val out ;
	want(&f, ugly_int(7), UGLY_DOUBLE, UGLY_OK, "want DOUBLE from 7: converted", &out) ;
	ok((out.kind == UGLY_DOUBLE)&&(out.as.d == 7.0), "  ... to 7.0") ;
	want_either(&f, ugly_str("42", 2), UGLY_INT, ugly_int(42), "want INT from \"42\"") ;
	want_either(&f, ugly_int(7), UGLY_STRING, ugly_str("7", 1), "want STRING from 7") ;
	want_either(&f, ugly_double(2.0), UGLY_INT, ugly_int(2), "want INT from 2.0") ;
	want(&f, ugly_str("x", 1), UGLY_INT, UGLY_ERR_TYPE, "want INT from \"x\": UGLY_ERR_TYPE", &out) ;
	const ugly_error *e = ugly_last_error(f.ctx) ;
	is_str(e ? ugly_error_language(e) : NULL, plugin_name(), "  ... reported by the home language") ;
	want(&f, ugly_double(2.5), UGLY_INT, UGLY_ERR_TYPE, "want INT from 2.5: UGLY_ERR_TYPE", &out) ;
	ok(out.kind == UGLY_NULL, "  ... and no value") ;
	want(&f, ugly_int(1), UGLY_HANDLE, UGLY_ERR_TYPE, "want HANDLE from 1: UGLY_ERR_TYPE", &out) ;

	/* A STRING is UTF-8: bytes that aren't are refused, or decoded by the language's rules (Perl's Latin-1). */
	static const uint8_t latin[] = { 'A', 0xff, 0xc0, 0x80 } ;
	ugly_val lb = ugly_bytes(latin, sizeof(latin)) ;
	ugly_status st = fcall(&f, f.mod, "echo", &lb, 1, UGLY_STRING, &out) ;
	ok((st == UGLY_ERR_TYPE)||((st == UGLY_OK)&&(out.kind == UGLY_STRING)&&(is_utf8(out.as.str.ptr, out.as.str.len))),
		"want STRING from bytes that aren't UTF-8: %s", st == UGLY_OK ? "valid UTF-8" : status_name(st)) ;
	ugly_val_release(f.ctx, &out) ;

	/* Inside the language, each kind arrives as its native type. */
	kind_of(&f, ugly_null(), "null", "kind_of(null)") ;
	kind_of(&f, ugly_int(1), "int", "kind_of(int)") ;
	kind_of(&f, ugly_double(1.5), "double", "kind_of(double)") ;
	kind_of(&f, ugly_str("s", 1), "string", "kind_of(string)") ;

	if (strcmp(plugin_name(), "dotnet") == 0){
		/* C#'s integers wider than int64: refused as an INT, and their own value (not a wrapped one) as a DOUBLE. */
		ugly_val w ;
		is_status(f.ctx, fcall(&f, f.mod, "huge", NULL, 0, UGLY_ANY, &w), UGLY_ERR_TYPE, "ulong.MaxValue as it is: UGLY_ERR_TYPE") ;
		ugly_status st = fcall(&f, f.mod, "huge", NULL, 0, UGLY_DOUBLE, &w) ;
		ok((st == UGLY_OK)&&(w.kind == UGLY_DOUBLE)&&(w.as.d == 18446744073709551616.0), "  ... as a DOUBLE: 2^64") ;
		st = fcall(&f, f.mod, "huger", NULL, 0, UGLY_DOUBLE, &w) ;
		ok((st == UGLY_OK)&&(w.kind == UGLY_DOUBLE)&&(w.as.d == 170141183460469231731687303715884105728.0),
			"Int128.MaxValue as a DOUBLE: 2^127") ;
	}

	fx_teardown(&f) ;
	return done_testing() ;
}
