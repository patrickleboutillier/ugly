# perl hello.pl: Perl using Python and Java.
use strict ;
use warnings ;
use Ugly python => [ 'math', 'json' ], java => 'java.util.ArrayList' ;

print math::sqrt(16), "\n" ;                                # 4
my $l = json::loads('[1, 2, 3]') ;                          # a Python list, as an array ref
push @$l, 4 ;
print json::dumps($l), "\n" ;                               # [1, 2, 3, 4]

my $al = java::util::ArrayList->new ;
$al->add("from perl") ;
print $al->size, " ", $al->get(0), "\n" ;                   # 1 from perl
