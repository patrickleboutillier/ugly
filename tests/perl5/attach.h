/*
 * The host's side of attach mode for Perl (conformance.h, UGLY_TEST_ATTACH):
 * an interpreter the test creates and destroys itself, as a program with
 * perl embedded would, with the plugin attached to it in between.
 */
#include <EXTERN.h>
#include <perl.h>

extern char **environ ;
EXTERN_C void boot_DynaLoader(pTHX_ CV *cv) ;


static void attach_xs_init(pTHX){
	newXS("DynaLoader::boot_DynaLoader", boot_DynaLoader, __FILE__) ;
}


/* Before the language loads, and after it's unloaded: nothing for Perl (the plugin does PERL_SYS_INIT3). */
T_FN void attach_start(void){
}


T_FN void attach_stop(void){
}


/* The caller's interpreter stays current: the plugin switches on every entry. */
T_FN void *attach_new(void){
	PerlInterpreter *saved = PERL_GET_CONTEXT ;
	PerlInterpreter *my_perl = perl_alloc() ;
	if (my_perl != NULL){
		static char *args[] = { "", "-e", "0", NULL } ;
		perl_construct(my_perl) ;
		PL_exit_flags |= PERL_EXIT_DESTRUCT_END ;
		if ((perl_parse(my_perl, attach_xs_init, 3, args, environ) != 0)||(perl_run(my_perl) != 0)){
			perl_destruct(my_perl) ;
			perl_free(my_perl) ;
			my_perl = NULL ;
		}
	}
	PERL_SET_CONTEXT(saved) ;
	return my_perl ;
}


/* After the detach: destroying the interpreter runs the DESTROYs left, proxies' included. */
T_FN void attach_free(void *native){
	PerlInterpreter *saved = PERL_GET_CONTEXT ;
	PerlInterpreter *my_perl = native ;
	PERL_SET_CONTEXT(my_perl) ;
	PL_perl_destruct_level = 1 ;
	perl_destruct(my_perl) ;
	perl_free(my_perl) ;
	PERL_SET_CONTEXT(saved == my_perl ? NULL : saved) ;
}


/* Runs code in the host's interpreter, outside UGLY: 1 if it ran, 0 if it died (the message in msg). */
T_FN int attach_run(void *native, const char *code, char *msg, size_t size){
	PerlInterpreter *saved = PERL_GET_CONTEXT ;
	PerlInterpreter *my_perl = native ;
	PERL_SET_CONTEXT(my_perl) ;
	ENTER ;
	SAVETMPS ;
	eval_pv(code, FALSE) ;
	int ran = ! (SvROK(ERRSV)||SvTRUE(ERRSV)) ;
	if (! ran){
		snprintf(msg, size, "%s", SvPV_nolen(ERRSV)) ;
	}
	FREETMPS ;
	LEAVE ;
	PERL_SET_CONTEXT(saved) ;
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
	is_status(ctx, st, UGLY_ERR_USAGE, "attaching to no interpreter: UGLY_ERR_USAGE") ;
}


/* The host's code for tests/attach.c. */
#define A_BEFORE "our $before = 41 ; sub double { 2 * $_[0] }"
#define A_SEES "$before + 1"
#define A_USE "our $after = $main::answer->() ; die 'no Ugly' unless defined &Ugly::module"
#define A_AFTER "$after"
#define A_TWICE UGLY_ERR_IN_USE
#define A_CHECK "die 'wrong' unless double($main::before) == 82 && $main::after == 42"
#define A_REFUSED "$main::answer->()", "Ugly::eval('perl5', '1')", "Ugly::module('python', 'os')", \
	"Ugly::language($main::answer)"
#define A_STILL "die 'not a proxy' unless ref($main::answer) eq 'Ugly::Proxy'"
#define A_AFTER_DOUBLED "double($after)"
#define A_AGAIN "die 'wrong' unless $main::answer->() == 42"
