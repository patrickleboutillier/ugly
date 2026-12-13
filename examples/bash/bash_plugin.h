/* The bash plugin (bash_plugin.c), compiled into the builtin. */
#ifndef BASH_PLUGIN_H
#define BASH_PLUGIN_H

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

#endif
