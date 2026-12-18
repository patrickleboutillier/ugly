/*
 * What Haskell code prints reaches a pipe: stdout is block-buffered there,
 * and the RTS that would flush it at its exit is never stopped, so the
 * plugin flushes when a runtime is deleted and at exit. Each case runs this
 * program again (argv[1] names the case) with its stdout on a pipe, and
 * checks what came out; this one's stdout is the TAP.
 */
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <sys/wait.h>
#include <unistd.h>

#include "ugly.h"

static int n, failed ;

static void ok(int cond, const char *what){
	printf("%sok %d - %s\n", cond ? "" : "not ", ++n, what) ;
	failed |= ! cond ;
}


/* The child: Smoke's say prints a line, then the case ends its own way. */
static int child(const char *how){
	ugly_ctx *ctx = NULL ;
	ugly_lang *lang ;
	ugly_rt *rt = NULL ;
	ugly_handle mod, say ;
	ugly_val arg = ugly_str("said", 4), out = ugly_null() ;
	if ((ugly_ctx_new(&ctx) != UGLY_OK)||(ugly_lang_load(ctx, "haskell", &lang) != UGLY_OK)
		||(ugly_rt_new(ctx, lang, &rt) != UGLY_OK)||(ugly_rt_import(ctx, rt, "Smoke", &mod) != UGLY_OK)
		||(ugly_get_member(ctx, mod, "say", UGLY_ANY, &out) != UGLY_OK)||(out.kind != UGLY_HANDLE)){
		return 2 ;
	}
	say = out.as.h ;
	if (ugly_call(ctx, say, &arg, 1, UGLY_ANY, &out) != UGLY_OK){
		return 2 ;
	}
	ugly_release(ctx, say) ;
	ugly_release(ctx, mod) ;
	if (strcmp(how, "delete") == 0){
		/* Flushed by the delete: the line comes before this one, written past every buffer. */
		ugly_rt_delete(ctx, rt) ;
		static const char mark[] = "deleted\n" ;
		if (write(1, mark, sizeof mark - 1) != (ssize_t)(sizeof mark - 1)){
			return 2 ;
		}
		ugly_ctx_delete(ctx) ;
	}
	if (strcmp(how, "fork") == 0){
		/*
		 * A fork's child that exits leaves the line to its parent: flushing
		 * it there too would print it twice, and entering an RTS whose
		 * threads stayed in the parent can wait forever.
		 */
		pid_t pid = fork() ;
		if (pid == 0){
			exit(0) ;
		}
		int status ;
		if ((pid < 0)||(waitpid(pid, &status, 0) != pid)||(status != 0)){
			return 2 ;
		}
	}
	return 0 ;     /* "exit": nothing deleted, flushed at exit */
}


/* Runs this program as case 'how', and checks that its stdout is 'want'. */
static int prints(const char *self, const char *how, const char *want){
	char cmd[4096], got[256] ;
	snprintf(cmd, sizeof cmd, "'%s' %s", self, how) ;
	FILE *p = popen(cmd, "r") ;
	if (p == NULL){
		return 0 ;
	}
	size_t len = fread(got, 1, sizeof got - 1, p) ;
	got[len] = '\0' ;
	int status = pclose(p) ;
	int same = (status == 0)&&(strcmp(got, want) == 0) ;
	for (char *c = got ; *c != '\0' ; c++){
		*c = (*c == '\n' ? '|' : *c) ;     /* one line of TAP */
	}
	printf("# %s: status %d, printed \"%s\"\n", how, status, got) ;
	return same ;
}


int main(int argc, char **argv){
	if (argc > 1){
		return child(argv[1]) ;
	}
	setvbuf(stdout, NULL, _IOLBF, 0) ;
	ok(prints(argv[0], "delete", "said\ndeleted\n"), "a runtime deleted: what it printed comes out then") ;
	ok(prints(argv[0], "exit", "said\n"), "the process exits with a runtime still there: flushed at exit") ;
	ok(prints(argv[0], "fork", "said\n"), "a fork's child exits first: it flushes nothing, the parent does") ;
	printf("1..%d\n", n) ;
	return failed ;
}
