# The relay's Perl leg (relay.py): a substitution, and an eval that sees an
# error go by on its way up and rethrows it.
package Relay ;

use strict ;
use warnings ;


# make($next_leg) is this leg: it changes the text and hands it on itself.
sub make {
	my ($next_leg) = @_ ;
	return sub {
		my ($s, $log) = @_ ;
		(my $t = $s) =~ s/(\w{5,})/\U$1/g ;
		$log->append("s/(\\w{5,})/\\U\$1/g\t$t") ;
		my $r = eval { $next_leg->($t, $log) } ;
		if (my $e = $@){
			$log->append(sprintf("eval saw a %s %s go by\t%s", $e->language, $e->type, $e->message)) ;
			die $e->payload ;    # the original exception, on its way
		}
		return $r ;
	} ;
}


1 ;
