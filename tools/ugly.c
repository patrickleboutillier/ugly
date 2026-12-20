/*
 * ugly: runs a script of blocks, each in its own language.
 *
 *     #!/usr/bin/ugly
 *
 *     pl>
 *     our $str = "Caf&#233; &#945;&#955;&#966;&#945; Tokyo" ;
 *     $str =~ s/&#(\d+);/chr $1/ge ;
 *
 *     js>
 *     var words = [...pl.str.matchAll(/\p{L}+/gu)].map(([w]) => w) ;
 *
 *     py>
 *     print(len(js.words), args)
 *
 * A line that is only a language's marker (py>, lua>, js>, pl>) opens a
 * block of that language's code, which goes on to the next marker; code
 * after the marker on its line (py> x = 1) is the block's first line. The
 * languages are the interpreted ones, which run code at run time; a
 * compiled one (Java, C#, Haskell) is used as a library, from any block
 * (ugly.module("java", "java.util.UUID")), and its marker is refused.
 *
 * Nothing is shown but what the code prints. Each language keeps its state
 * from one block to its next and sees the others' globals by name (pl.str,
 * js.words; $py, $lua, $js in Perl); `args` is the script's arguments, a
 * list of its own in each language ($args in Perl), and `ugly` is the
 * module "ugly". A line that is # or starts with '# ' is a comment in any
 * block, as are the lines before the first marker. The first error ends
 * the script, with status 1 and the line it came from. Ctrl-C ends the
 * process.
 *
 * Only the languages a script has blocks in are loaded, each when the
 * script starts, in the order they first appear. This program links
 * libugly alone: it is a C host, and every block goes through
 * ugly_rt_eval.
 *
 * In the build tree, ugly.paths beside the program names the plugins'
 * directories (Meson writes it); installed, the core finds them itself.
 */
#define _GNU_SOURCE
#include <ctype.h>
#include <errno.h>
#include <limits.h>
#include <stdarg.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <unistd.h>

#include "ugly.h"

#ifndef UGLY_HS_MODULES
#define UGLY_HS_MODULES ""      /* where Primes.so is installed */
#endif


/* --- The languages -------------------------------------------------------- */

struct lang {
	const char *tag ;           /* the marker's, and the name its globals have in the others */
	const char *name ;          /* the plugin's */
	const char *start ;         /* run once, before anything else */
	const char *args_open, *args_close ;    /* `args`, as a list of the language's own */
	char quote ;                /* how a control character is written in a '...' literal: x, d, or 0 for as it is */
	ugly_rt *rt ;
	ugly_handle globals ;
	int used ;                  /* the script has a block of it */
} ;

static struct lang langs[] = {
	{ "py", "python", "import ugly", "args = [", "]", 'x', NULL, UGLY_NO_HANDLE, 0 },
	{ "lua", "lua", "ugly = require 'ugly'", "args = {", "}", 'd', NULL, UGLY_NO_HANDLE, 0 },
	/* import() settles when the call returns. */
	{ "js", "js", "import('ugly').then(u => { globalThis.ugly = u; })", "globalThis.args = [", "]", 'x', NULL, UGLY_NO_HANDLE, 0 },
	{ "pl", "perl5", "$| = 1 ; 1", "our $args = [", "] ; 1", 0, NULL, UGLY_NO_HANDLE, 0 },
} ;
#define NLANGS (sizeof langs / sizeof langs[0])

static const char *const aliases[][2] = {
	{ "python", "py" }, { "javascript", "js" }, { "perl", "pl" }, { "perl5", "pl" },
} ;

/* A compiled language's marker, and the library to name in the refusal. */
static const char *const compiled[][3] = {
	{ "java", "java", "java.util.UUID" },
	{ "cs", "dotnet", "System.Guid" }, { "c#", "dotnet", "System.Guid" },
	{ "csharp", "dotnet", "System.Guid" }, { "dotnet", "dotnet", "System.Guid" },
	{ "hs", "haskell", "Primes" }, { "haskell", "haskell", "Primes" },
} ;


static struct lang *lang_of(const char *tag, size_t len){
	for (size_t i = 0 ; i < sizeof aliases / sizeof aliases[0] ; i++){
		if ((strlen(aliases[i][0]) == len)&&(memcmp(aliases[i][0], tag, len) == 0)){
			tag = aliases[i][1] ;
			len = strlen(tag) ;
			break ;
		}
	}
	for (size_t i = 0 ; i < NLANGS ; i++){
		if ((strlen(langs[i].tag) == len)&&(memcmp(langs[i].tag, tag, len) == 0)){
			return &langs[i] ;
		}
	}
	return NULL ;
}


static const char *const *compiled_of(const char *tag, size_t len){
	for (size_t i = 0 ; i < sizeof compiled / sizeof compiled[0] ; i++){
		if ((strlen(compiled[i][0]) == len)&&(memcmp(compiled[i][0], tag, len) == 0)){
			return compiled[i] ;
		}
	}
	return NULL ;
}


/* --- A growing string ----------------------------------------------------- */

struct buf {
	char *p ;
	size_t len, cap ;
} ;

static void buf_add(struct buf *b, const char *s, size_t n){
	if (b->len + n + 1 > b->cap){
		b->cap = (b->len + n + 1) * 2 ;
		b->p = realloc(b->p, b->cap) ;
		if (b->p == NULL){
			fputs("ugly: out of memory\n", stderr) ;
			exit(2) ;
		}
	}
	memcpy(b->p + b->len, s, n) ;
	b->len += n ;
	b->p[b->len] = '\0' ;
}

static void buf_str(struct buf *b, const char *s){
	buf_add(b, s, strlen(s)) ;
}


/* --- The script's blocks -------------------------------------------------- */

struct block {
	struct lang *lang ;         /* NULL for a compiled language's */
	const char *const *refused ;
	int line ;                  /* the marker's */
	/* The file up to the block's end, every line that isn't the block's
	 * left empty: a language's own line numbers are the file's. */
	struct buf code ;
	int has_code ;
} ;

static struct block *blocks ;
static size_t nblocks ;


/* The marker a line is, if it is one: its tag, and the code after it. */
static int marker(const char *line, size_t len, size_t *tag_len, const char **rest, size_t *rest_len){
	size_t i = 0 ;
	while ((i < len)&&(isalnum((unsigned char)line[i]) || (line[i] == '_') || (line[i] == '#'))){
		i++ ;
	}
	if ((i == 0)||(i == len)||(line[i] != '>')){
		return 0 ;
	}
	if ((i + 1 < len)&&(! isspace((unsigned char)line[i + 1]))){
		return 0 ;
	}
	if ((lang_of(line, i) == NULL)&&(compiled_of(line, i) == NULL)){
		return 0 ;
	}
	*tag_len = i ;
	*rest = line + ((i + 1 < len) ? i + 2 : i + 1) ;
	*rest_len = len - (size_t)(*rest - line) ;
	return 1 ;
}


static int blank(const char *s, size_t len){
	for (size_t i = 0 ; i < len ; i++){
		if (! isspace((unsigned char)s[i])){
			return 0 ;
		}
	}
	return 1 ;
}


static void parse(const char *text, size_t size){
	struct block *cur = NULL ;
	int n = 0 ;
	for (size_t at = 0 ; at < size ; ){
		const char *line = text + at ;
		const char *nl = memchr(line, '\n', size - at) ;
		size_t len = (nl != NULL) ? (size_t)(nl - line) : size - at ;
		at += len + 1 ;
		n++ ;
		if ((len > 0)&&(line[len - 1] == '\r')){
			len-- ;
		}
		size_t tag_len, rest_len ;
		const char *rest ;
		if (marker(line, len, &tag_len, &rest, &rest_len)){
			blocks = realloc(blocks, (nblocks + 1) * sizeof *blocks) ;
			if (blocks == NULL){
				fputs("ugly: out of memory\n", stderr) ;
				exit(2) ;
			}
			cur = &blocks[nblocks++] ;
			memset(cur, 0, sizeof *cur) ;
			cur->lang = lang_of(line, tag_len) ;
			cur->refused = compiled_of(line, tag_len) ;
			cur->line = n ;
			for (int i = 1 ; i < n ; i++){
				buf_add(&cur->code, "\n", 1) ;
			}
			line = rest ;
			len = rest_len ;
		}
		else if (cur == NULL){
			continue ;                                  /* before the first marker */
		}
		else {
			buf_add(&cur->code, "\n", 1) ;
			if (((len == 1)&&(line[0] == '#'))||((len >= 2)&&(line[0] == '#')&&(line[1] == ' '))){
				continue ;                              /* a comment, in any language */
			}
		}
		if (! blank(line, len)){
			buf_add(&cur->code, line, len) ;
			cur->has_code = 1 ;
		}
	}
}


/* --- Running -------------------------------------------------------------- */

static const char *script = "<stdin>" ;


static int python_line(ugly_ctx *ctx, ugly_handle exc, const char *type, int fallback) ;

/* file:line: tag> [language] Type: message, for the error ctx holds. Its
 * text is copied first: finding a Python error's line asks its exception,
 * and every call replaces the ctx's error. */
static int fail_at(ugly_ctx *ctx, int line, const char *tag){
	const ugly_error *e = ugly_last_error(ctx) ;
	fflush(NULL) ;
	if (e == NULL){
		fprintf(stderr, "%s:%d: %s> failed\n", script, line, tag) ;
		return 1 ;
	}
	char *language = strdup(ugly_error_language(e)), *type = strdup(ugly_error_type(e)), *msg = strdup(ugly_error_message(e)) ;
	if ((language == NULL)||(type == NULL)||(msg == NULL)){
		fputs("ugly: out of memory\n", stderr) ;
		exit(2) ;
	}
	size_t len = strlen(msg) ;
	while ((len > 0)&&isspace((unsigned char)msg[len - 1])){
		len-- ;
	}
	ugly_handle exc = UGLY_NO_HANDLE ;
	if ((strcmp(language, "python") == 0)&&(ugly_error_payload(ctx, e, &exc) == UGLY_OK)&&(exc != UGLY_NO_HANDLE)){
		line = python_line(ctx, exc, type, line) ;
		ugly_release(ctx, exc) ;
	}
	fprintf(stderr, "%s:%d: %s> [%s] %s: %.*s\n", script, line, tag, language, type, (int)len, msg) ;
	free(language) ;
	free(type) ;
	free(msg) ;
	return 1 ;
}


static ugly_status run(ugly_ctx *ctx, struct lang *l, const char *code, size_t len){
	ugly_val out ;
	ugly_status st = ugly_rt_eval(ctx, l->rt, code, len, UGLY_ANY, &out) ;
	if (st == UGLY_OK){
		ugly_val_release(ctx, &out) ;
	}
	return st ;
}


/* JS embedded has no console: print(...) and console.log(...), made here. */
static ugly_status js_print(ugly_ctx *ctx, void *data, const ugly_val *args, size_t nargs, ugly_kind want, ugly_val *out){
	(void)data ; (void)want ;
	for (size_t i = 0 ; i < nargs ; i++){
		if (i > 0){
			putchar(' ') ;
		}
		const ugly_val *v = &args[i] ;
		char num[40] ;
		switch (v->kind){
			case UGLY_NULL: fputs("null", stdout) ; break ;
			case UGLY_BOOL: fputs(v->as.b ? "true" : "false", stdout) ; break ;
			case UGLY_INT: printf("%lld", (long long)v->as.i) ; break ;
			case UGLY_DOUBLE:
				snprintf(num, sizeof num, "%.15g", v->as.d) ;
				if (strtod(num, NULL) != v->as.d){
					snprintf(num, sizeof num, "%.17g", v->as.d) ;
				}
				fputs(num, stdout) ;
				break ;
			case UGLY_STRING: fwrite(v->as.str.ptr, 1, v->as.str.len, stdout) ; break ;
			case UGLY_BYTES: fwrite(v->as.bytes.ptr, 1, v->as.bytes.len, stdout) ; break ;
			case UGLY_HANDLE: {
				ugly_val s ;
				ugly_status st = ugly_to_string(ctx, v->as.h, &s) ;
				if (st != UGLY_OK){
					return st ;
				}
				fwrite(s.as.str.ptr, 1, s.as.str.len, stdout) ;
				ugly_val_release(ctx, &s) ;
				break ;
			}
			default: break ;
		}
	}
	putchar('\n') ;
	fflush(stdout) ;     /* as the other languages' prints do: a call out from this block may print next */
	*out = ugly_null() ;
	return UGLY_OK ;
}


/* `args` in language l: a literal of its own, each argument in '...'. */
static ugly_status define_args(ugly_ctx *ctx, struct lang *l, int argc, char **argv){
	struct buf b = { NULL, 0, 0 } ;
	buf_str(&b, l->args_open) ;
	for (int i = 0 ; i < argc ; i++){
		buf_str(&b, (i > 0) ? ", '" : "'") ;
		for (const unsigned char *p = (const unsigned char *)argv[i] ; *p != '\0' ; p++){
			char esc[8] ;
			if ((*p == '\\')||(*p == '\'')){
				esc[0] = '\\' ; esc[1] = (char)*p ; esc[2] = '\0' ;
			}
			else if ((*p < 0x20)&&(l->quote != 0)){
				snprintf(esc, sizeof esc, (l->quote == 'x') ? "\\x%02x" : "\\%03d", *p) ;
			}
			else {
				esc[0] = (char)*p ; esc[1] = '\0' ;
			}
			buf_str(&b, esc) ;
		}
		buf_str(&b, "'") ;
	}
	buf_str(&b, l->args_close) ;
	ugly_status st = run(ctx, l, b.p, b.len) ;
	free(b.p) ;
	return st ;
}


/* name = value in l's globals: a member, or an entry where they are a keyed collection (Python's). */
static ugly_status define(ugly_ctx *ctx, struct lang *l, const char *name, ugly_val v){
	ugly_status st = ugly_set_member(ctx, l->globals, name, v) ;
	if (st != UGLY_OK){
		st = ugly_set_entry(ctx, l->globals, ugly_str(name, strlen(name)), v) ;
	}
	return st ;
}


static ugly_status start(ugly_ctx *ctx, struct lang *l, int argc, char **argv){
	ugly_status st = ugly_rt_get(ctx, l->name, &l->rt) ;
	if (st == UGLY_OK){
		st = run(ctx, l, l->start, strlen(l->start)) ;
	}
	if (st == UGLY_OK){
		st = ugly_rt_globals(ctx, l->rt, &l->globals) ;
	}
	if ((st == UGLY_OK)&&(strcmp(l->tag, "js") == 0)){
		ugly_handle print ;
		st = ugly_callable_new(ctx, js_print, NULL, NULL, &print) ;
		if (st == UGLY_OK){
			st = define(ctx, l, "print", ugly_hval(print)) ;
			ugly_release(ctx, print) ;
		}
		if (st == UGLY_OK){
			const char *console = "globalThis.console = { log: print } ; undefined" ;
			st = run(ctx, l, console, strlen(console)) ;
		}
	}
	if (st == UGLY_OK){
		st = define_args(ctx, l, argc, argv) ;
	}
	/* Its globals in those started before it, and theirs in it. */
	for (size_t i = 0 ; (st == UGLY_OK)&&(i < NLANGS) ; i++){
		struct lang *o = &langs[i] ;
		if ((o == l)||(o->globals == UGLY_NO_HANDLE)){
			continue ;
		}
		st = define(ctx, o, l->tag, ugly_hval(l->globals)) ;
		if (st == UGLY_OK){
			st = define(ctx, l, o->tag, ugly_hval(o->globals)) ;
		}
	}
	return st ;
}


/* An int member of h, or -1. */
static long member_int(ugly_ctx *ctx, ugly_handle h, const char *name){
	ugly_val v ;
	if (ugly_get_member(ctx, h, name, UGLY_INT, &v) != UGLY_OK){
		return -1 ;
	}
	return (long)v.as.i ;
}


/* A member of h that is an object: an owned handle, or UGLY_NO_HANDLE. */
static ugly_handle member_handle(ugly_ctx *ctx, ugly_handle h, const char *name){
	ugly_val v ;
	if (ugly_get_member(ctx, h, name, UGLY_ANY, &v) != UGLY_OK){
		return UGLY_NO_HANDLE ;
	}
	if (v.kind != UGLY_HANDLE){
		ugly_val_release(ctx, &v) ;
		return UGLY_NO_HANDLE ;
	}
	return v.as.h ;
}


/* The line of the script a Python exception came from, if it says: a
 * SyntaxError's own, else the last frame of its traceback that is a
 * block's (the plugin compiles eval's code as "<eval>"). */
static int python_line(ugly_ctx *ctx, ugly_handle exc, const char *type, int fallback){
	if ((strcmp(type, "SyntaxError") == 0)||(strcmp(type, "IndentationError") == 0)||(strcmp(type, "TabError") == 0)){
		long n = member_int(ctx, exc, "lineno") ;
		return (n > 0) ? (int)n : fallback ;
	}
	int line = fallback ;
	ugly_handle tb = member_handle(ctx, exc, "__traceback__") ;
	while (tb != UGLY_NO_HANDLE){
		ugly_handle frame = member_handle(ctx, tb, "tb_frame") ;
		ugly_handle code = (frame != UGLY_NO_HANDLE) ? member_handle(ctx, frame, "f_code") : UGLY_NO_HANDLE ;
		ugly_val file ;
		if ((code != UGLY_NO_HANDLE)&&(ugly_get_member(ctx, code, "co_filename", UGLY_STRING, &file) == UGLY_OK)){
			if ((file.as.str.len == 6)&&(memcmp(file.as.str.ptr, "<eval>", 6) == 0)){
				long n = member_int(ctx, tb, "tb_lineno") ;
				line = (n > 0) ? (int)n : line ;
			}
			ugly_val_release(ctx, &file) ;
		}
		if (code != UGLY_NO_HANDLE){
			ugly_release(ctx, code) ;
		}
		if (frame != UGLY_NO_HANDLE){
			ugly_release(ctx, frame) ;
		}
		ugly_handle next = member_handle(ctx, tb, "tb_next") ;
		ugly_release(ctx, tb) ;
		tb = next ;
	}
	return line ;
}


/* --- Where the build tree's parts are ------------------------------------- */

/* ugly.paths beside the program (the build tree's): KEY=value lines. */
static void build_paths(ugly_ctx *ctx, int *hs_done){
	char exe[PATH_MAX] ;
	ssize_t n = readlink("/proc/self/exe", exe, sizeof exe - 1) ;
	if (n <= 0){
		return ;
	}
	exe[n] = '\0' ;
	char *slash = strrchr(exe, '/') ;
	if ((slash == NULL)||((size_t)(slash - exe) + sizeof "/ugly.paths" > sizeof exe)){
		return ;
	}
	strcpy(slash, "/ugly.paths") ;
	FILE *f = fopen(exe, "r") ;
	if (f == NULL){
		return ;
	}
	char line[8192] ;
	while (fgets(line, sizeof line, f) != NULL){
		line[strcspn(line, "\n")] = '\0' ;
		char *eq = strchr(line, '=') ;
		if ((eq == NULL)||(eq[1] == '\0')){
			continue ;
		}
		*eq = '\0' ;
		if (strcmp(line, "PLUGIN_PATH") == 0){
			const char *env = getenv("UGLY_PLUGIN_PATH") ;
			struct buf b = { NULL, 0, 0 } ;
			buf_str(&b, eq + 1) ;
			if ((env != NULL)&&(env[0] != '\0')){
				buf_str(&b, ":") ;
				buf_str(&b, env) ;
			}
			setenv("UGLY_PLUGIN_PATH", b.p, 1) ;
			free(b.p) ;
		}
		else if (strcmp(line, "HS_MODULES") == 0){
			ugly_configure(ctx, "haskell", "path", eq + 1) ;
			*hs_done = 1 ;
		}
	}
	fclose(f) ;
}


static char *slurp(FILE *f, size_t *size){
	struct buf b = { NULL, 0, 0 } ;
	char chunk[65536] ;
	size_t n ;
	buf_add(&b, "", 0) ;
	while ((n = fread(chunk, 1, sizeof chunk, f)) > 0){
		buf_add(&b, chunk, n) ;
	}
	*size = b.len ;
	return b.p ;
}


int main(int argc, char **argv){
	if ((argc > 1)&&((strcmp(argv[1], "-h") == 0)||(strcmp(argv[1], "--help") == 0))){
		puts("usage: ugly [script [argument...]]\n"
			"Runs a script of blocks, each opened by a language's marker on a line of\n"
			"its own: py>, lua>, js> or pl>. With no script, reads it from standard input.") ;
		return 0 ;
	}
	FILE *f = stdin ;
	if ((argc > 1)&&(strcmp(argv[1], "-") != 0)){
		script = argv[1] ;
		f = fopen(script, "r") ;
		if (f == NULL){
			fprintf(stderr, "ugly: %s: %s\n", script, strerror(errno)) ;
			return 2 ;
		}
	}
	size_t size ;
	char *text = slurp(f, &size) ;
	if (ferror(f)){     /* a directory opens, and fails at the first read */
		fprintf(stderr, "ugly: %s: %s\n", script, strerror(errno)) ;
		return 2 ;
	}
	if (f != stdin){
		fclose(f) ;
	}
	parse(text, size) ;
	free(text) ;
	int nargs = (argc > 2) ? argc - 2 : 0 ;
	char **args = argv + ((argc > 2) ? 2 : argc) ;

	ugly_ctx *ctx ;
	if (ugly_ctx_new(&ctx) != UGLY_OK){
		fputs("ugly: no context\n", stderr) ;
		return 2 ;
	}
	int hs_done = 0 ;
	build_paths(ctx, &hs_done) ;
	if ((! hs_done)&&(UGLY_HS_MODULES[0] != '\0')){
		ugly_configure(ctx, "haskell", "path", UGLY_HS_MODULES) ;
	}
	setenv("PYTHONUNBUFFERED", "1", 0) ;       /* what Python prints comes out in the script's order */

	int status = 0 ;
	/* The languages the script has blocks in, each started before any block
	 * runs: a block may use the globals of a language whose first block
	 * comes later (lua.string, js.JSON). */
	for (size_t i = 0 ; (status == 0)&&(i < nblocks) ; i++){
		struct block *b = &blocks[i] ;
		if (b->refused != NULL){
			continue ;
		}
		if ((! b->lang->used)&&b->has_code){
			b->lang->used = 1 ;
			if (start(ctx, b->lang, nargs, args) != UGLY_OK){
				status = fail_at(ctx, b->line, b->lang->tag) ;
			}
		}
	}
	for (size_t i = 0 ; (status == 0)&&(i < nblocks) ; i++){
		struct block *b = &blocks[i] ;
		if (b->refused != NULL){
			fflush(NULL) ;
			fprintf(stderr, "%s:%d: %s> isn't a language of a script (Python, Lua, JS and Perl are): "
				"use it as a library, ugly.module(\"%s\", \"%s\")\n", script, b->line, b->refused[0],
				b->refused[1], b->refused[2]) ;
			status = 1 ;
			break ;
		}
		if (! b->has_code){
			continue ;
		}
		if (run(ctx, b->lang, b->code.p, b->code.len) != UGLY_OK){
			status = fail_at(ctx, b->line, b->lang->tag) ;
		}
		fflush(NULL) ;
	}

	for (size_t i = 0 ; i < NLANGS ; i++){
		if (langs[i].globals != UGLY_NO_HANDLE){
			ugly_release(ctx, langs[i].globals) ;
		}
	}
	ugly_ctx_delete(ctx) ;
	for (size_t i = 0 ; i < nblocks ; i++){
		free(blocks[i].code.p) ;
	}
	free(blocks) ;
	fflush(NULL) ;
	return status ;
}
