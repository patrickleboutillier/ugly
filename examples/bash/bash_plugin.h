/* The bash plugin (bash_plugin.c), compiled into the builtin. */
#ifndef BASH_PLUGIN_H
#define BASH_PLUGIN_H

#include <signal.h>

#include "ugly_plugin.h"

/* Registers the plugin as "bash" and attaches the shell that loaded the builtin. */
ugly_status bash_attach(ugly_ctx *ctx, ugly_rt **out) ;
/*
 * Makes again, from the builtin's frame, a jump (exit, set -e...) that bash
 * code called from another language made and the plugin caught. Returns if
 * there is none.
 */
void bash_rethrow(void) ;
/* Whether such a jump is waiting to be made: the shell is exiting, and every call into it raises. */
int bash_exiting(void) ;
/*
 * The shell's own SIGINT action, while the builtin has another language's in
 * its place (NULL otherwise): the plugin puts it back around the shell code
 * that language calls, so Ctrl-C stops a shell loop as it always does.
 */
extern const struct sigaction *bash_sigint ;

#endif
