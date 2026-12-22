/*
 * The bash plugin: the shell that loaded the builtin, as an attached
 * runtime, so other languages call back into it. Attach only (a bash can't
 * be created, only joined), one runtime, the shell's thread.
 *
 * - Its globals are the shell's names: a variable is a member (a scalar a
 *   string, an indexed array a sequence, an associative array a keyed
 *   collection, both live, by name), and a function, where no variable has
 *   the name, is a callable. Invoking a name calls the function first.
 * - Calling a function runs it in this shell, without a fork, with the
 *   arguments as $1...: what it sets stays set. Its result is what it
 *   printed (fd 1, through a memfd), trailing newlines removed, as $(f)
 *   would give, or null if it printed nothing. A status other than 0
 *   raises "status" (or, where BOOL is wanted, is false). Eval is the same
 *   for a string of code. The memfd is what bash 5.3's ${ f; } uses.
 * - exit, set -e and the like longjmp to bash's top level. Each call sets its
 *   own target, so no jump crosses the core or another language: the jump
 *   becomes an "exit" error, which unwinds the callers as an exception, and
 *   the builtin makes it again once it is back in bash's own frame
 *   (bash_rethrow). Until then, every call into the shell raises it again.
 * - What crosses into bash is text: numbers as numbers print, a bash value
 *   as its name (a function, an array: what `local -n` takes), another
 *   language's value as its language stringifies it. Assigning a sequence
 *   or a keyed collection to a member makes an indexed or associative array.
 */
#include "loadables.h"     /* first: its config.h defines _GNU_SOURCE, for memfd_create */
#include "arrayfunc.h"
#include "bashjmp.h"

#include <errno.h>
#include <float.h>
#include <math.h>
#include <signal.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <sys/mman.h>
#include <unistd.h>

#include "ugly_plugin.h"
#include "bash_plugin.h"

/* Not in the headers bash-builtins installs. */
extern int execute_shell_function(SHELL_VAR *, WORD_LIST *) ;
extern int return_catch_flag, loop_level, breaking, continuing, last_command_exit_value ;
extern char *this_command_name ;


enum kind { GLOBALS, ARRAY_VAR, ASSOC_VAR, FUNC, ITER_ARRAY, ITER_KEYS } ;

typedef struct bref {
	enum kind kind ;
	char *name ;           /* the variable or function */
	arrayind_t at ;        /* ITER_ARRAY: the next index to look from */
	char **keys ;          /* ITER_KEYS: a snapshot of the keys */
	size_t nkeys, pos ;
} bref ;


static ugly_rt *the_rt ;
static int pending ;          /* a jump to make again once back in bash: its code */
static int pending_status ;
const struct sigaction *bash_sigint ;


static bref *ref_new(enum kind kind, const char *name){
	bref *r = xmalloc(sizeof(bref)) ;
	memset(r, 0, sizeof(*r)) ;
	r->kind = kind ;
	r->name = (name != NULL) ? savestring(name) : NULL ;
	return r ;
}


/* A new ref's identity is itself: only an iterator asked for its iterator finds it again (b_iter). */
static ugly_status export(ugly_ctx *ctx, ugly_rt *rt, enum kind kind, const char *name, ugly_val *out){
	ugly_handle h ;
	bref *r = ref_new(kind, name) ;
	ugly_status st = ugly_export(ctx, rt, r, (uintptr_t)r, &h) ;
	if (st == UGLY_OK){
		*out = ugly_hval(h) ;
	}
	return st ;
}


/* ------------------------------------------------------------------ */
/* Text, both ways                                                    */
/* ------------------------------------------------------------------ */

static void double_text(double d, char *s, size_t n){
	if (isnan(d) || isinf(d)){
		snprintf(s, n, "%s", isnan(d) ? "nan" : (d > 0 ? "inf" : "-inf")) ;
		return ;
	}
	for (int prec = 1 ; prec <= DBL_DECIMAL_DIG ; prec++){
		snprintf(s, n, "%.*g", prec, d) ;
		if (strtod(s, NULL) == d){
			return ;
		}
	}
}


/* A value as bash text, in memory the caller frees. A NUL ends it, as in bash. */
static ugly_status text_in(ugly_ctx *ctx, ugly_rt *rt, ugly_val v, char **out){
	char s[64] ;
	switch (v.kind){
	case UGLY_NULL:
		*out = savestring("") ;
		return UGLY_OK ;
	case UGLY_BOOL:
		*out = savestring(v.as.b ? "1" : "0") ;
		return UGLY_OK ;
	case UGLY_INT:
		snprintf(s, sizeof(s), "%lld", (long long)v.as.i) ;
		*out = savestring(s) ;
		return UGLY_OK ;
	case UGLY_DOUBLE:
		double_text(v.as.d, s, sizeof(s)) ;
		*out = savestring(s) ;
		return UGLY_OK ;
	case UGLY_STRING:
		*out = substring(v.as.str.ptr, 0, (int)strnlen(v.as.str.ptr, v.as.str.len)) ;
		return UGLY_OK ;
	case UGLY_BYTES:
		*out = substring((const char *)v.as.bytes.ptr, 0, (int)strnlen((const char *)v.as.bytes.ptr, v.as.bytes.len)) ;
		return UGLY_OK ;
	case UGLY_HANDLE: {
		void *ref ;
		ugly_status st = ugly_resolve(ctx, rt, v.as.h, &ref) ;
		if (st != UGLY_OK){
			return st ;
		}
		if (ref != NULL){
			bref *r = ref ;
			*out = savestring(r->name ? r->name : "") ;
			return UGLY_OK ;
		}
		ugly_val t ;
		st = ugly_to_string(ctx, v.as.h, &t) ;
		if (st == UGLY_OK){
			if ((t.kind == UGLY_STRING)||(t.kind == UGLY_BYTES)){
				st = text_in(ctx, rt, t, out) ;
			}
			else {
				st = ugly_fail(ctx, rt, UGLY_ERR_TYPE, "TypeError", "a value with no text") ;
			}
			ugly_val_release(ctx, &t) ;
		}
		return st ;
	}
	default:
		return ugly_fail(ctx, rt, UGLY_ERR_TYPE, "TypeError", "a value of unknown kind") ;
	}
}


/* Text out, converted to what's wanted as bash would read it (as arithmetic does, for numbers). */
static ugly_status text_out(ugly_ctx *ctx, ugly_rt *rt, const char *s, ugly_kind want, ugly_val *out){
	char *end ;
	switch (want){
	case UGLY_ANY:
	case UGLY_STRING:
		return ugly_val_set_string(ctx, out, s, strlen(s)) ;
	case UGLY_BYTES:
		return ugly_val_set_bytes(ctx, out, (const uint8_t *)s, strlen(s)) ;
	case UGLY_BOOL:
		*out = ugly_bool((*s != '\0')&&(strcmp(s, "0") != 0)) ;
		return UGLY_OK ;
	case UGLY_INT: {
		errno = 0 ;
		long long i = strtoll(s, &end, 0) ;
		if ((*s != '\0')&&(*end == '\0')&&(errno == 0)){
			*out = ugly_int(i) ;
			return UGLY_OK ;
		}
		break ;
	}
	case UGLY_DOUBLE: {
		double d = strtod(s, &end) ;
		if ((*s != '\0')&&(*end == '\0')){
			*out = ugly_double(d) ;
			return UGLY_OK ;
		}
		break ;
	}
	case UGLY_NULL:
		if (*s == '\0'){
			*out = ugly_null() ;
			return UGLY_OK ;
		}
		break ;
	default:
		break ;
	}
	char msg[200] ;
	snprintf(msg, sizeof(msg), "'%.100s' doesn't convert to the kind wanted", s) ;
	return ugly_fail(ctx, rt, UGLY_ERR_TYPE, "TypeError", msg) ;
}


/* A variable (or a function, where 'functions'), as a value. */
static ugly_status var_out(ugly_ctx *ctx, ugly_rt *rt, const char *name, int functions, ugly_kind want,
		ugly_val *out){
	SHELL_VAR *v = find_variable(name) ;
	if ((v != NULL)&& ! invisible_p(v)){
		if (array_p(v)){
			return export(ctx, rt, ARRAY_VAR, v->name, out) ;
		}
		if (assoc_p(v)){
			return export(ctx, rt, ASSOC_VAR, v->name, out) ;
		}
		return text_out(ctx, rt, value_cell(v) ? value_cell(v) : "", want, out) ;
	}
	if (functions && (find_function(name) != NULL)){
		return export(ctx, rt, FUNC, name, out) ;
	}
	char msg[200] ;
	snprintf(msg, sizeof(msg), "%.100s: no such variable%s", name, functions ? " or function" : "") ;
	return ugly_fail(ctx, rt, UGLY_ERR_NOT_FOUND, "NameError", msg) ;
}


/* The array variable a ref names, still of its kind. */
static SHELL_VAR *var_of(ugly_ctx *ctx, ugly_rt *rt, bref *r){
	SHELL_VAR *v = find_variable(r->name) ;
	if ((v == NULL)|| invisible_p(v)||((r->kind == ARRAY_VAR) ? ! array_p(v) : ! assoc_p(v))){
		char msg[200] ;
		snprintf(msg, sizeof(msg), "%.100s: no longer an %s array", r->name,
			(r->kind == ARRAY_VAR) ? "indexed" : "associative") ;
		ugly_fail(ctx, rt, UGLY_ERR_NOT_FOUND, "NameError", msg) ;
		return NULL ;
	}
	return v ;
}


static ugly_status assignable(ugly_ctx *ctx, ugly_rt *rt, const char *name){
	SHELL_VAR *v = find_variable(name) ;
	char msg[200] ;
	if (! legal_identifier(name)){
		snprintf(msg, sizeof(msg), "`%.100s': not a valid identifier", name) ;
		return ugly_fail(ctx, rt, UGLY_ERR_USAGE, "NameError", msg) ;
	}
	if ((v != NULL)&&(readonly_p(v)||noassign_p(v))){
		snprintf(msg, sizeof(msg), "%.100s: readonly variable", name) ;
		return ugly_fail(ctx, rt, UGLY_ERR_NOT_CAPABLE, "ReadonlyError", msg) ;
	}
	return UGLY_OK ;
}


/* ------------------------------------------------------------------ */
/* Running bash code: captured, and with its jumps caught             */
/* ------------------------------------------------------------------ */

static ugly_status raise_pending(ugly_ctx *ctx, ugly_rt *rt){
	char msg[64] ;
	snprintf(msg, sizeof(msg), "the shell is exiting (status %d)", pending_status) ;
	return ugly_raise_native(ctx, rt, "exit", msg, NULL, 0) ;
}


/*
 * Runs a function (words: its name, then the arguments) or, with words NULL,
 * code, with fd 1 sent to a memfd. Returns the status, or -1 for a jump
 * (pending is set) or a failure to capture (errno).
 */
static int run(SHELL_VAR *fn, WORD_LIST *words, const char *code, char **output, int *printed){
	*output = NULL ;
	*printed = 0 ;
	int mfd = memfd_create("ugly-bash", MFD_CLOEXEC) ;
	if (mfd < 0){
		return -1 ;
	}
	fflush(stdout) ;
	int saved = dup(1) ;
	if ((saved < 0)||(dup2(mfd, 1) < 0)){
		int e = errno ;
		close(mfd) ;
		if (saved >= 0){
			close(saved) ;
		}
		errno = e ;
		return -1 ;
	}

	/* What the builtin's command is in the middle of, which the code mustn't see or change. */
	procenv_t outer ;
	COPY_PROCENV(top_level, outer) ;
	char *command_name = this_command_name ;
	int return_flag = return_catch_flag, loops = loop_level, brk = breaking, cont = continuing ;
	return_catch_flag = 0 ;    /* a `return' outside a function is an error, not a jump out of the builtin's */
	loop_level = breaking = continuing = 0 ;

	/* The shell's own SIGINT while its code runs, where the builtin put a language's in. */
	struct sigaction lang_act ;
	const struct sigaction *volatile shell_act = bash_sigint ;
	if (shell_act != NULL){
		sigaction(SIGINT, shell_act, &lang_act) ;
	}

	volatile int status ;
	int code_jumped = setjmp_nosigs(top_level) ;
	if (code_jumped == 0){
		if (fn != NULL){
			status = execute_shell_function(fn, words) ;
		}
		else {
			status = parse_and_execute(savestring(code), "ug", SEVAL_NOHIST) ;
		}
	}
	else {
		pending = code_jumped ;
		pending_status = last_command_exit_value ;
		status = -1 ;
	}

	if (shell_act != NULL){
		sigaction(SIGINT, &lang_act, NULL) ;
	}
	COPY_PROCENV(outer, top_level) ;
	this_command_name = command_name ;
	return_catch_flag = return_flag ;
	loop_level = loops ;
	breaking = brk ;
	continuing = cont ;

	fflush(stdout) ;
	dup2(saved, 1) ;
	close(saved) ;

	/* What it printed, without its trailing newlines. */
	off_t len = lseek(mfd, 0, SEEK_END) ;
	char *text = xmalloc((len > 0 ? (size_t)len : 0) + 1) ;
	ssize_t got = (len > 0) ? pread(mfd, text, (size_t)len, 0) : 0 ;
	got = (got < 0) ? 0 : got ;
	*printed = (got > 0) ;
	while ((got > 0)&&(text[got - 1] == '\n')){
		got-- ;
	}
	text[got] = '\0' ;
	close(mfd) ;
	*output = text ;
	return status ;
}


/* A function's or code's outcome as a result. */
static ugly_status outcome(ugly_ctx *ctx, ugly_rt *rt, const char *what, int status, char *output,
		int printed, ugly_kind want, ugly_val *out){
	ugly_status st ;
	char msg[200] ;
	if (status < 0){
		if (pending){
			st = raise_pending(ctx, rt) ;
		}
		else {
			snprintf(msg, sizeof(msg), "can't capture the output: %s", strerror(errno)) ;
			st = ugly_fail(ctx, rt, UGLY_ERR_INTERNAL, "OSError", msg) ;
		}
	}
	else if (want == UGLY_BOOL){
		*out = ugly_bool(status == 0) ;
		st = UGLY_OK ;
	}
	else if (status != 0){
		/* What it printed before failing isn't a result any more: to the shell's output, as if run there. */
		if (printed){
			printf("%s\n", output) ;
			fflush(stdout) ;
		}
		snprintf(msg, sizeof(msg), "%.100s: status %d", what, status) ;
		st = ugly_raise_native(ctx, rt, "status", msg, NULL, 0) ;
	}
	else if ((*output == '\0')&&(! printed)&&((want == UGLY_ANY)||(want == UGLY_NULL))){
		*out = ugly_null() ;     /* printed nothing at all: a call for its effects, as most are */
		st = UGLY_OK ;
	}
	else {
		st = text_out(ctx, rt, output, want, out) ;
	}
	free(output) ;
	return st ;
}


static ugly_status call_function(ugly_ctx *ctx, ugly_rt *rt, const char *name, const ugly_val *args,
		size_t nargs, ugly_kind want, ugly_val *out){
	if (pending){
		return raise_pending(ctx, rt) ;
	}
	SHELL_VAR *fn = find_function(name) ;
	if (fn == NULL){
		char msg[200] ;
		snprintf(msg, sizeof(msg), "%.100s: no such function", name) ;
		return ugly_fail(ctx, rt, UGLY_ERR_NOT_FOUND, "NameError", msg) ;
	}
	WORD_LIST *words = NULL ;
	for (size_t i = nargs ; i > 0 ; i--){
		char *t ;
		ugly_status st = text_in(ctx, rt, args[i - 1], &t) ;
		if (st != UGLY_OK){
			dispose_words(words) ;
			return st ;
		}
		words = make_word_list(make_word(t), words) ;
		free(t) ;
	}
	words = make_word_list(make_word(name), words) ;
	char *output ;
	int printed ;
	int status = run(fn, words, NULL, &output, &printed) ;
	dispose_words(words) ;
	return outcome(ctx, rt, name, status, output, printed, want, out) ;
}


/* ------------------------------------------------------------------ */
/* The plugin                                                         */
/* ------------------------------------------------------------------ */

static ugly_status b_rt_new(ugly_ctx *ctx, ugly_rt *rt, void **native){
	return ugly_fail(ctx, rt, UGLY_ERR_NOT_SUPPORTED, "", "a bash runtime is the shell that loaded the builtin: attach only") ;
}


static ugly_status b_rt_attach(ugly_ctx *ctx, ugly_rt *rt, void *existing, void **native){
	the_rt = rt ;
	*native = NULL ;
	return UGLY_OK ;
}


static ugly_status b_rt_delete(ugly_ctx *ctx, ugly_rt *rt, void *native){
	the_rt = NULL ;
	return UGLY_OK ;
}


static ugly_status b_import(ugly_ctx *ctx, ugly_rt *rt, const char *name, ugly_val *out){
	return ugly_fail(ctx, rt, UGLY_ERR_NOT_SUPPORTED, "", "bash has no modules: use eval(\"source file\")") ;
}


static ugly_status b_globals(ugly_ctx *ctx, ugly_rt *rt, ugly_val *out){
	return export(ctx, rt, GLOBALS, NULL, out) ;
}


static ugly_status b_eval(ugly_ctx *ctx, ugly_rt *rt, const char *code, size_t len, ugly_kind want, ugly_val *out){
	if (pending){
		return raise_pending(ctx, rt) ;
	}
	char *src = substring(code, 0, (int)len) ;
	char *output ;
	int printed ;
	int status = run(NULL, NULL, src, &output, &printed) ;
	ugly_status st = outcome(ctx, rt, "eval", status, output, printed, want, out) ;
	free(src) ;
	return st ;
}


static ugly_status b_describe(ugly_ctx *ctx, ugly_rt *rt, void *ref, uint32_t *traits, ugly_val *type_name){
	static const struct { uint32_t traits ; const char *name ; } kinds[] = {
		[GLOBALS] = { UGLY_TRAIT_MEMBERS, "shell" },
		[ARRAY_VAR] = { UGLY_TRAIT_ELEMENTS | UGLY_TRAIT_ITERABLE, "array" },
		[ASSOC_VAR] = { UGLY_TRAIT_ENTRIES, "associative array" },
		[FUNC] = { UGLY_TRAIT_CALLABLE, "function" },
		[ITER_ARRAY] = { UGLY_TRAIT_ITERABLE, "iterator" },
		[ITER_KEYS] = { UGLY_TRAIT_ITERABLE, "iterator" },
	} ;
	bref *r = ref ;
	*traits = kinds[r->kind].traits ;
	return ugly_val_set_string(ctx, type_name, kinds[r->kind].name, strlen(kinds[r->kind].name)) ;
}


static ugly_status no_members(ugly_ctx *ctx, ugly_rt *rt){
	return ugly_fail(ctx, rt, UGLY_ERR_NOT_CAPABLE, "TypeError", "only the shell itself has members") ;
}


static ugly_status b_get_member(ugly_ctx *ctx, ugly_rt *rt, void *ref, const char *name, ugly_kind want, ugly_val *out){
	if (((bref *)ref)->kind != GLOBALS){
		return no_members(ctx, rt) ;
	}
	return var_out(ctx, rt, name, 1, want, out) ;
}


/* An indexed or associative array from a sequence or a keyed collection: kind 1 or 3 (find_or_make_array_variable). */
static ugly_status fill_array(ugly_ctx *ctx, ugly_rt *rt, const char *name, ugly_handle h, int kind){
	ugly_status st ;
	SHELL_VAR *v = find_variable(name) ;
	if ((v != NULL)&&((kind & 2) ? ! assoc_p(v) : ! array_p(v))){
		unbind_variable(name) ;    /* a scalar or the other kind of array becomes this one */
	}
	v = find_or_make_array_variable((char *)name, kind) ;
	if (v == NULL){
		return ugly_fail(ctx, rt, UGLY_ERR_TYPE, "TypeError", "can't make the array") ;
	}
	VUNSETATTR(v, att_invisible) ;
	if (kind & 2){
		ugly_handle keys ;
		assoc_flush(assoc_cell(v)) ;
		st = ugly_entry_keys(ctx, h, &keys) ;
		while (st == UGLY_OK){
			ugly_val k, val ;
			size_t got ;
			st = ugly_next(ctx, keys, UGLY_ANY, &k, 1, &got) ;
			if ((st != UGLY_OK)||(got == 0)){
				break ;
			}
			st = ugly_get_entry(ctx, h, k, UGLY_ANY, &val) ;
			char *kt = NULL, *vt = NULL ;
			if (st == UGLY_OK){
				st = text_in(ctx, rt, k, &kt) ;
			}
			if (st == UGLY_OK){
				st = text_in(ctx, rt, val, &vt) ;
			}
			if (st == UGLY_OK){
				bind_assoc_variable(v, v->name, kt, vt, 0) ;    /* takes the key */
				kt = NULL ;
			}
			free(kt) ;
			free(vt) ;
			ugly_val_release(ctx, &k) ;
			ugly_val_release(ctx, &val) ;
		}
		ugly_release(ctx, keys) ;
		return st ;
	}
	int64_t n ;
	array_flush(array_cell(v)) ;
	st = ugly_length(ctx, h, &n) ;
	for (int64_t i = 0 ; (st == UGLY_OK)&&(i < n) ; i++){
		ugly_val item ;
		char *t ;
		st = ugly_get_index(ctx, h, i, UGLY_ANY, &item) ;
		if (st == UGLY_OK){
			st = text_in(ctx, rt, item, &t) ;
			ugly_val_release(ctx, &item) ;
		}
		if (st == UGLY_OK){
			bind_array_element(v, (arrayind_t)i, t, 0) ;
			free(t) ;
		}
	}
	return st ;
}


static ugly_status b_set_member(ugly_ctx *ctx, ugly_rt *rt, void *ref, const char *name, ugly_val v){
	if (((bref *)ref)->kind != GLOBALS){
		return no_members(ctx, rt) ;
	}
	ugly_status st = assignable(ctx, rt, name) ;
	if (st != UGLY_OK){
		return st ;
	}
	if (v.kind == UGLY_HANDLE){
		void *home ;
		uint32_t traits = 0 ;
		ugly_val tname ;
		st = ugly_resolve(ctx, rt, v.as.h, &home) ;
		if ((st == UGLY_OK)&&(home == NULL)&&(ugly_describe(ctx, v.as.h, &traits, &tname) == UGLY_OK)){
			ugly_val_release(ctx, &tname) ;
			if (traits & UGLY_TRAIT_ENTRIES){
				return fill_array(ctx, rt, name, v.as.h, 3) ;
			}
			if (traits & UGLY_TRAIT_ELEMENTS){
				return fill_array(ctx, rt, name, v.as.h, 1) ;
			}
		}
	}
	char *t ;
	st = text_in(ctx, rt, v, &t) ;
	if (st != UGLY_OK){
		return st ;
	}
	SHELL_VAR *var = find_variable(name) ;
	if ((var != NULL)&&(array_p(var)||assoc_p(var))){
		unbind_variable(name) ;    /* as name=value would set element 0, a scalar replaces it */
	}
	bind_variable(name, t, 0) ;
	free(t) ;
	return UGLY_OK ;
}


static ugly_status b_delete_member(ugly_ctx *ctx, ugly_rt *rt, void *ref, const char *name){
	if (((bref *)ref)->kind != GLOBALS){
		return no_members(ctx, rt) ;
	}
	ugly_status st = assignable(ctx, rt, name) ;
	if ((st == UGLY_OK)&&(find_variable(name) != NULL)){
		unbind_variable(name) ;
	}
	return st ;
}


static ugly_status b_member_names(ugly_ctx *ctx, ugly_rt *rt, void *ref, ugly_handle *out){
	if (((bref *)ref)->kind != GLOBALS){
		return ugly_list_new(ctx, NULL, 0, out) ;
	}
	SHELL_VAR **vars = all_shell_variables(), **fns = all_shell_functions() ;
	size_t n = 0, i = 0 ;
	for (SHELL_VAR **p = vars ; p && *p ; p++){
		n++ ;
	}
	for (SHELL_VAR **p = fns ; p && *p ; p++){
		n++ ;
	}
	ugly_val *names = xmalloc((n + 1) * sizeof(ugly_val)) ;
	for (SHELL_VAR **p = vars ; p && *p ; p++){
		names[i++] = ugly_str((*p)->name, strlen((*p)->name)) ;
	}
	for (SHELL_VAR **p = fns ; p && *p ; p++){
		if ((find_variable((*p)->name) == NULL)){    /* a variable of the name hides it */
			names[i++] = ugly_str((*p)->name, strlen((*p)->name)) ;
		}
	}
	ugly_status st = ugly_list_new(ctx, names, i, out) ;
	free(names) ;
	free(vars) ;
	free(fns) ;
	return st ;
}


static ugly_status b_length(ugly_ctx *ctx, ugly_rt *rt, void *ref, int64_t *out){
	bref *r = ref ;
	if (r->kind != ARRAY_VAR){
		return ugly_fail(ctx, rt, UGLY_ERR_NOT_CAPABLE, "TypeError", "not an indexed array") ;
	}
	SHELL_VAR *v = var_of(ctx, rt, r) ;
	if (v == NULL){
		return UGLY_ERR_NOT_FOUND ;
	}
	ARRAY *a = array_cell(v) ;
	*out = array_empty(a) ? 0 : (int64_t)array_max_index(a) + 1 ;    /* a sparse array's unset elements are null */
	return UGLY_OK ;
}


static ugly_status b_get_index(ugly_ctx *ctx, ugly_rt *rt, void *ref, int64_t i, ugly_kind want, ugly_val *out){
	int64_t n ;
	ugly_status st = b_length(ctx, rt, ref, &n) ;
	if (st != UGLY_OK){
		return st ;
	}
	if ((i < 0)||(i >= n)){
		return ugly_fail(ctx, rt, UGLY_ERR_NOT_FOUND, "IndexError", "index out of range") ;
	}
	char *s = array_reference(array_cell(find_variable(((bref *)ref)->name)), (arrayind_t)i) ;
	if (s == NULL){
		*out = ugly_null() ;
		return UGLY_OK ;
	}
	return text_out(ctx, rt, s, want, out) ;
}


static ugly_status b_set_index(ugly_ctx *ctx, ugly_rt *rt, void *ref, int64_t i, ugly_val v){
	bref *r = ref ;
	ugly_status st ;
	if (r->kind != ARRAY_VAR){
		return ugly_fail(ctx, rt, UGLY_ERR_NOT_CAPABLE, "TypeError", "not an indexed array") ;
	}
	SHELL_VAR *var = var_of(ctx, rt, r) ;
	if (var == NULL){
		return UGLY_ERR_NOT_FOUND ;
	}
	if ((st = assignable(ctx, rt, r->name)) != UGLY_OK){
		return st ;
	}
	if (i < 0){
		return ugly_fail(ctx, rt, UGLY_ERR_NOT_FOUND, "IndexError", "index out of range") ;
	}
	char *t ;
	if ((st = text_in(ctx, rt, v, &t)) != UGLY_OK){
		return st ;
	}
	bind_array_element(var, (arrayind_t)i, t, 0) ;
	free(t) ;
	return UGLY_OK ;
}


static ugly_status b_splice(ugly_ctx *ctx, ugly_rt *rt, void *ref, int64_t offset, int64_t remove,
		const ugly_val *insert, size_t n){
	bref *r = ref ;
	SHELL_VAR *var = var_of(ctx, rt, r) ;
	ugly_status st ;
	if (var == NULL){
		return UGLY_ERR_NOT_FOUND ;
	}
	if ((st = assignable(ctx, rt, r->name)) != UGLY_OK){
		return st ;
	}
	/* Rebuilt, dense: elements as they are, by index, with the range replaced. */
	ARRAY *a = array_cell(var) ;
	int64_t len = array_empty(a) ? 0 : (int64_t)array_max_index(a) + 1 ;
	size_t total = (size_t)(len - remove) + n ;
	char **items = xmalloc((total + 1) * sizeof(char *)) ;
	size_t k = 0 ;
	for (int64_t i = 0 ; i < offset ; i++){
		char *s = array_reference(a, (arrayind_t)i) ;
		items[k++] = savestring(s ? s : "") ;
	}
	for (size_t j = 0 ; j < n ; j++){
		if ((st = text_in(ctx, rt, insert[j], &items[k])) != UGLY_OK){
			while (k > 0){
				free(items[--k]) ;
			}
			free(items) ;
			return st ;
		}
		k++ ;
	}
	for (int64_t i = offset + remove ; i < len ; i++){
		char *s = array_reference(a, (arrayind_t)i) ;
		items[k++] = savestring(s ? s : "") ;
	}
	array_flush(a) ;
	for (size_t j = 0 ; j < k ; j++){
		bind_array_element(var, (arrayind_t)j, items[j], 0) ;
		free(items[j]) ;
	}
	free(items) ;
	return UGLY_OK ;
}


static ugly_status b_call(ugly_ctx *ctx, ugly_rt *rt, void *ref, const ugly_val *args, size_t nargs,
		ugly_kind want, ugly_val *out){
	bref *r = ref ;
	if (r->kind != FUNC){
		return ugly_fail(ctx, rt, UGLY_ERR_NOT_CAPABLE, "TypeError", "not a function") ;
	}
	return call_function(ctx, rt, r->name, args, nargs, want, out) ;
}


static ugly_status b_invoke(ugly_ctx *ctx, ugly_rt *rt, void *ref, const char *method, const ugly_val *args,
		size_t nargs, ugly_kind want, ugly_val *out){
	if (((bref *)ref)->kind != GLOBALS){
		return no_members(ctx, rt) ;
	}
	return call_function(ctx, rt, method, args, nargs, want, out) ;
}


static ugly_status b_new_instance(ugly_ctx *ctx, ugly_rt *rt, void *ref, const ugly_val *args, size_t nargs,
		ugly_handle *out){
	return ugly_fail(ctx, rt, UGLY_ERR_NOT_CAPABLE, "TypeError", "bash has no classes") ;
}


static ugly_status b_iter(ugly_ctx *ctx, ugly_rt *rt, void *ref, ugly_handle *out){
	bref *r = ref ;
	ugly_val v ;
	ugly_status st ;
	switch (r->kind){
	case ITER_ARRAY:
	case ITER_KEYS:
		/* An iterator's is itself: a stand-in with its identity finds its handle, and is released. */
		return ugly_export(ctx, rt, ref_new(r->kind, r->name), (uintptr_t)r, out) ;
	case ARRAY_VAR:
		if (var_of(ctx, rt, r) == NULL){
			return UGLY_ERR_NOT_FOUND ;
		}
		st = export(ctx, rt, ITER_ARRAY, r->name, &v) ;
		*out = v.as.h ;
		return st ;
	default:
		return ugly_fail(ctx, rt, UGLY_ERR_NOT_CAPABLE, "TypeError", "not iterable") ;
	}
}


static ugly_status b_next(ugly_ctx *ctx, ugly_rt *rt, void *ref, ugly_kind want, ugly_val *out, size_t max,
		size_t *got){
	bref *r = ref ;
	ugly_status st = UGLY_OK ;
	*got = 0 ;
	if (r->kind == ITER_KEYS){
		while ((*got < max)&&(r->pos < r->nkeys)&&(st == UGLY_OK)){
			st = text_out(ctx, rt, r->keys[r->pos++], want, &out[*got]) ;
			*got += (st == UGLY_OK) ;
		}
		return st ;
	}
	if (r->kind != ITER_ARRAY){
		return ugly_fail(ctx, rt, UGLY_ERR_NOT_CAPABLE, "TypeError", "not an iterator") ;
	}
	/* The elements in index order, from where it was, an unset one as null: as many as its length (b_length). */
	SHELL_VAR *v = find_variable(r->name) ;
	if ((v == NULL)|| ! array_p(v)){
		return UGLY_OK ;     /* gone: the end */
	}
	ARRAY *a = array_cell(v) ;
	while ((*got < max)&&(st == UGLY_OK)&& ! array_empty(a)&&(r->at <= array_max_index(a))){
		char *s = array_reference(a, r->at++) ;
		if (s == NULL){
			out[(*got)++] = ugly_null() ;
		}
		else {
			st = text_out(ctx, rt, s, want, &out[*got]) ;
			*got += (st == UGLY_OK) ;
		}
	}
	return st ;
}


static ugly_status b_to_string(ugly_ctx *ctx, ugly_rt *rt, void *ref, ugly_val *out){
	bref *r = ref ;
	const char *s = "" ;
	char *joined = NULL ;
	SHELL_VAR *v ;
	switch (r->kind){
	case GLOBALS:
		s = "bash" ;
		break ;
	case FUNC:
	case ITER_ARRAY:
	case ITER_KEYS:
		s = r->name ;
		break ;
	case ARRAY_VAR:
	case ASSOC_VAR:
		/* "${a[*]}": the values, joined by spaces. */
		if ((v = var_of(ctx, rt, r)) == NULL){
			return UGLY_ERR_NOT_FOUND ;
		}
		joined = (r->kind == ARRAY_VAR) ? array_to_string(array_cell(v), " ", 0)
			: assoc_to_string(assoc_cell(v), " ", 0) ;
		s = joined ? joined : "" ;
		break ;
	}
	ugly_status st = ugly_val_set_string(ctx, out, s, strlen(s)) ;
	free(joined) ;
	return st ;
}


static ugly_status assoc_of(ugly_ctx *ctx, ugly_rt *rt, void *ref, SHELL_VAR **v){
	bref *r = ref ;
	*v = NULL ;
	if (r->kind != ASSOC_VAR){
		return ugly_fail(ctx, rt, UGLY_ERR_NOT_CAPABLE, "TypeError", "not an associative array") ;
	}
	*v = var_of(ctx, rt, r) ;
	return (*v != NULL) ? UGLY_OK : UGLY_ERR_NOT_FOUND ;
}


static ugly_status b_get_entry(ugly_ctx *ctx, ugly_rt *rt, void *ref, ugly_val key, ugly_kind want, ugly_val *out){
	SHELL_VAR *v = NULL ;
	char *k ;
	ugly_status st = assoc_of(ctx, rt, ref, &v) ;
	if ((st != UGLY_OK)||((st = text_in(ctx, rt, key, &k)) != UGLY_OK)){
		return st ;
	}
	char *s = assoc_reference(assoc_cell(v), k) ;
	if (s == NULL){
		char msg[200] ;
		snprintf(msg, sizeof(msg), "%.100s: no such key", k) ;
		st = ugly_fail(ctx, rt, UGLY_ERR_NOT_FOUND, "KeyError", msg) ;
	}
	else {
		st = text_out(ctx, rt, s, want, out) ;
	}
	free(k) ;
	return st ;
}


static ugly_status b_set_entry(ugly_ctx *ctx, ugly_rt *rt, void *ref, ugly_val key, ugly_val val){
	SHELL_VAR *v = NULL ;
	char *k, *t ;
	ugly_status st = assoc_of(ctx, rt, ref, &v) ;
	if ((st != UGLY_OK)||((st = assignable(ctx, rt, v->name)) != UGLY_OK)
			||((st = text_in(ctx, rt, key, &k)) != UGLY_OK)){
		return st ;
	}
	if ((st = text_in(ctx, rt, val, &t)) != UGLY_OK){
		free(k) ;
		return st ;
	}
	bind_assoc_variable(v, v->name, k, t, 0) ;    /* takes the key */
	free(t) ;
	return UGLY_OK ;
}


static ugly_status b_delete_entry(ugly_ctx *ctx, ugly_rt *rt, void *ref, ugly_val key){
	SHELL_VAR *v = NULL ;
	char *k ;
	ugly_status st = assoc_of(ctx, rt, ref, &v) ;
	if ((st != UGLY_OK)||((st = assignable(ctx, rt, v->name)) != UGLY_OK)
			||((st = text_in(ctx, rt, key, &k)) != UGLY_OK)){
		return st ;
	}
	assoc_remove(assoc_cell(v), k) ;
	free(k) ;
	return UGLY_OK ;
}


static ugly_status b_entry_count(ugly_ctx *ctx, ugly_rt *rt, void *ref, int64_t *out){
	SHELL_VAR *v = NULL ;
	ugly_status st = assoc_of(ctx, rt, ref, &v) ;
	if (st == UGLY_OK){
		*out = assoc_num_elements(assoc_cell(v)) ;
	}
	return st ;
}


static ugly_status b_entry_keys(ugly_ctx *ctx, ugly_rt *rt, void *ref, ugly_handle *out){
	SHELL_VAR *v = NULL ;
	ugly_status st = assoc_of(ctx, rt, ref, &v) ;
	if (st != UGLY_OK){
		return st ;
	}
	HASH_TABLE *h = assoc_cell(v) ;
	bref *it = ref_new(ITER_KEYS, v->name) ;
	it->keys = xmalloc(((size_t)assoc_num_elements(h) + 1) * sizeof(char *)) ;
	for (int b = 0 ; b < h->nbuckets ; b++){
		for (BUCKET_CONTENTS *e = h->bucket_array[b] ; e != NULL ; e = e->next){
			it->keys[it->nkeys++] = savestring(e->key) ;
		}
	}
	return ugly_export(ctx, rt, it, (uintptr_t)it, out) ;
}


static void b_release(ugly_rt *rt, void *ref){
	bref *r = ref ;
	for (size_t i = 0 ; i < r->nkeys ; i++){
		free(r->keys[i]) ;
	}
	free(r->keys) ;
	free(r->name) ;
	free(r) ;
}


static const ugly_plugin plugin = {
	.abi = UGLY_PLUGIN_ABI,
	.caps = UGLY_CAP_ATTACH | UGLY_CAP_EVAL,
	.name = "bash",
	.rt_new = b_rt_new,
	.rt_attach = b_rt_attach,
	.rt_delete = b_rt_delete,
	.import = b_import,
	.globals = b_globals,
	.eval = b_eval,
	.describe = b_describe,
	.get_member = b_get_member,
	.set_member = b_set_member,
	.member_names = b_member_names,
	.length = b_length,
	.get_index = b_get_index,
	.set_index = b_set_index,
	.delete_member = b_delete_member,
	.splice = b_splice,
	.call = b_call,
	.invoke = b_invoke,
	.new_instance = b_new_instance,
	.iter = b_iter,
	.next = b_next,
	.to_string = b_to_string,
	.get_entry = b_get_entry,
	.set_entry = b_set_entry,
	.delete_entry = b_delete_entry,
	.entry_count = b_entry_count,
	.entry_keys = b_entry_keys,
	.release = b_release,
} ;


ugly_status bash_attach(ugly_ctx *ctx, ugly_rt **out){
	ugly_lang *lang ;
	ugly_status st = ugly_lang_register(ctx, &plugin, &lang) ;
	if (st == UGLY_OK){
		st = ugly_rt_attach(ctx, lang, NULL, out) ;
	}
	return st ;
}


int bash_exiting(void){
	return pending != 0 ;
}


void bash_rethrow(void){
	if (pending){
		int code = pending ;
		pending = 0 ;
		last_command_exit_value = pending_status ;
		jump_to_top_level(code) ;
	}
}
