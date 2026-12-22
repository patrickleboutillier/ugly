# The Perl binding: a plain perl program uses Python, Lua and JS through Ugly (TAP).
use strict ;
use warnings ;
use Ugly ;
use File::Basename () ;
use File::Spec () ;
use Config () ;

# Options for Python before anything starts it (the "use Ugly python => ..." below runs at compile time).
BEGIN {
	my $configured = File::Spec->rel2abs(File::Basename::dirname(__FILE__) . '/../configured') ;
	Ugly::configure(python => { path => [ $configured ] }) ;
}

my ($count, $failures) = (0, 0) ;
my %built = map { ($_ => 1) } split(/,/, $ENV{UGLY_TEST_LANGS} // '') ;
sub skip_test { my ($what, $lang) = @_ ; $count++ ; print "ok $count - $what # SKIP $lang isn't built\n" }
sub ok {
	my ($cond, $what) = @_ ;
	$count++ ;
	$failures++ unless $cond ;
	print(($cond ? "ok" : "not ok") . " $count - $what\n") ;
}

my $py = Ugly::module("python", "conformance") ;
ok(Ugly::is_proxy($py), "Ugly::module('python', ...) gives a Python module, as a proxy") ;
my $pylist = Ugly::eval("python", "[1, 2]") ;
ok(Ugly::language($pylist) eq 'python' && join(',', Ugly::traits($pylist)) eq 'members,elements,iterable',
	"Ugly::language and Ugly::traits of a Python list: python, " . join(',', Ugly::traits($pylist))) ;
ok(! eval { Ugly::language([1, 2]) ; 1 } && $@ =~ /not a foreign value/, "Ugly::language of a Perl array: dies, it isn't foreign") ;
# Ugly::globals($lang): a language's global namespace, its variables its members.
Ugly::eval("python", "shared_x = 42") ;
my $pyg = Ugly::globals("python") ;
$pyg->{shared_y} = 7 ;
ok($pyg->{shared_x} == 42 && Ugly::eval("python", "shared_y") == 7, "Ugly::globals('python'): its globals, read and set") ;
ok(! eval { Ugly::globals("perl5") ; 1 } && $@ =~ /Perl itself/, "Ugly::globals('perl5'): dies, Perl has main::") ;
my $text = "h\x{e9}llo" ;
utf8::upgrade($text) ;
ok($py->echo($text) eq $text, "a character string goes to Python and back") ;
ok($py->kind_of($text) eq "string", "  ... as a Python str") ;
ok($py->apply(sub { $_[0] * 2 }, 21) == 42, "Python calls a Perl sub") ;

# A string since used as a number, and a number since printed. From 5.36 a string stays one (POK says it
# was made a string: builtin::created_as_string); before, a printed number has POK too, so the number wins.
{
	my $s = "42" ;
	my $used = ($s == 42) ;
	my $n = 42 ;
	my $printed = "$n" ;
	my $expect = ($] >= 5.036 ? "string" : "int") ;
	ok($py->kind_of($s) eq $expect, "\"42\" used as a number goes out as: " . $py->kind_of($s) . " (Perl $])") ;
	ok($py->kind_of($n) eq "int", "  ... and 42 once printed, as: " . $py->kind_of($n)) ;
}

my $c = $py->make_counter ;
$c->inc ;
ok($c->inc == 2, "a method call on a Python object: \$c->inc") ;
ok($c->{count} == 2, "a member of a Python object: \$c->{count}") ;
ok(@{ $c->{items} } == 2 && $c->{items}[0] == 1 && $c->{items}[1] == 2, "a Python list: \@{...} and [0]") ;
ok($py->echo($c) == $c, "a Python object round trip gives the same object (==)") ;
my $h = {} ;
ok($py->echo($h) == $h, "a Perl reference round trip gives the original") ;

eval { $py->raise_error("boom") } ;
ok(Ugly::is_error($@) && $@->type eq "ConformanceError" && $@->message eq "boom" && $@->language eq "python",
	"a Python error is an Ugly::Error, with type, message and language") ;

my $mine = bless {}, 'Mine' ;
eval { $py->apply(sub { die $mine }, 1) } ;
ok(ref($@) && $@ == $mine, "a Perl exception object crossing Python comes back as itself") ;

ok(abs(Ugly::module("python", "math")->sqrt(2) - 1.4142135623731) < 1e-9, "Python's math.sqrt from Perl") ;
ok(Ugly::module("lua", "string")->upper("abc") eq "ABC", "Lua's string.upper from Perl") ;
if ($built{js}){ ok(Ugly::module("js", "conformance")->echo(41) + 1 == 42, "a JS module from Perl") }
else { skip_test("a JS module from Perl", "js") }
ok(Ugly::eval("python", "6 * 7") == 42, "Ugly::eval('python', code)") ;

# Python code using Perl through its own ugly module, reaching back into this very interpreter.
our $shared = 42 ;
ok(Ugly::eval("python", "__import__('ugly').eval('perl5', '\$main::shared')") == 42,
	"embedded Python uses ugly.eval('perl5', ...) to reach this program's globals") ;

# isa, can, DOES and VERSION are Perl's own on a proxy; Ugly::invoke calls a method of any name.
{
	my $o = Ugly::eval("python", "type('O', (), {'isa': lambda self, c: 'foreign isa ' + c, 'VERSION': lambda self: 'v9'})()") ;
	ok($o->isa('Ugly::Proxy') && ! $o->isa('Other') && $o->DOES('Ugly::Proxy'), "isa and DOES on a proxy are Perl's") ;
	ok(Ugly::invoke($o, 'isa', 'X') eq 'foreign isa X' && Ugly::invoke($o, 'VERSION') eq 'v9',
		"Ugly::invoke calls a foreign method named isa or VERSION") ;
	ok(Ugly::invoke($o, '__repr__') =~ /^<O object/, "  ... or any other name: __repr__") ;
}

# A proxy as a number: the number its language prints it as, an error otherwise (not its text's 0).
{
	my $d = Ugly::eval("python", "__import__('decimal').Decimal('3.5')") ;
	ok($d + 1 == 4.5 && 2 * $d == 7 && sprintf('%d', $d) eq '3', "a Python Decimal in arithmetic is its number") ;
	my $e = Ugly::eval("python", "__import__('decimal').Decimal('10')") ;
	ok(($d <=> $e) == -1 && join(' ', map { "$_" } sort { $a <=> $b } $e, $d) eq '3.5 10', "  ... and <=> compares two as numbers") ;
	ok(($d cmp $e) == 1, "  ... cmp as strings") ;
	my $o = Ugly::eval("python", "object()") ;
	ok(! eval { my $x = $o + 1 ; 1 } && $@ =~ /not a number used as one: <object object/, "a Python object in arithmetic dies: it isn't a number") ;
	ok(! eval { my $x = $pylist <=> $d ; 1 } && $@ =~ /not a number/, "  ... as does <=> on a list") ;
	ok($d == $d && $d != $e && !($d == 3.5), "  ... and == is still identity") ;
}

# Namespace import: modules of other languages as Perl packages.
use Ugly python => [ 'math', 'json', 'conformance' ], lua => { string => 'LuaString' } ;
ok(math::sqrt(16) == 4, "use Ugly python => 'math': math::sqrt(16)") ;
ok(math->sqrt(81) == 9, "  ... and as a class method, math->sqrt(81)") ;
ok(defined(&math::sqrt), "  ... the sub is defined after its first call") ;
ok(abs(math::pi() - 3.14159265) < 1e-6, "a member that isn't callable reads as a sub: math::pi()") ;
ok(ref(math->can('floor')) eq 'CODE' && math->can('floor')->(2.5) == 2, "math->can('floor') gives a sub") ;
ok(! defined(math->can('no_such_thing')), "  ... and undef for a missing member") ;
eval { math::no_such_thing() } ;
ok(scalar($@ =~ /no member 'no_such_thing'/), "calling a missing member dies with its name") ;
ok(scalar(@{ json::loads('[1, 2, 3]') }) == 3, "json::loads returns a Python list") ;
ok(LuaString::upper("abc") eq "ABC", "use Ugly lua => { string => 'LuaString' }: LuaString::upper") ;
ok(conformance::Point->new(3, 4)->norm2 == 25, "a class becomes a package with new(): conformance::Point->new(3, 4)") ;

# An instance is blessed into its class's package, which is an Ugly::Proxy.
{
	my $p = conformance::Point->new(3, 4) ;
	ok(ref($p) eq 'conformance::Point' && $p->isa('conformance::Point') && $p->isa('Ugly::Proxy') && Ugly::is_proxy($p),
		"ref(\$obj) is the package of its class, and it is still a proxy") ;
	ok($p->norm2 == 25 && $p->{x} == 3 && "$p" =~ /Point/ && $p == $p && Ugly::language($p) eq 'python',
		"  ... with its methods, members, overloads and Ugly:: functions") ;
	ok($p->norm2 == 25 && ! defined(&conformance::Point::norm2), "  ... an instance's method isn't defined as a sub of the class") ;
	ok(ref($p->can('norm2')) eq 'CODE' && $p->can('norm2')->($p) == 25 && ! defined($p->can('no_such_thing')), "  ... can() asks the instance") ;
	my $same = Ugly::module("python", "conformance")->echo($p) ;
	ok(ref($same) eq 'conformance::Point' && $same == $p, "  ... and it has the class wherever it comes back from") ;
	ok(ref(Ugly::eval("python", "__import__('conformance').Point(1, 2)")) eq 'Ugly::Proxy', "an instance Perl didn't make with new() is an Ugly::Proxy") ;

	# A class's own members against its instances' methods: the instance wins.
	Ugly::eval("python", <<'PY') ;
exec("""
import sys, types
m = types.ModuleType('ugly_bless')
class K:
    def __init__(self, n): self.n = n
    def get(self): return self.n
    @staticmethod
    def describe(x): return 'static ' + type(x).__name__
    @classmethod
    def make(cls, n): return cls(n + 1)
m.K = K
sys.modules['ugly_bless'] = m
""")
PY
	Ugly::bind_module('python', 'ugly_bless') ;
	my $k = ugly_bless::K->new(7) ;
	ok(ref($k) eq 'ugly_bless::K' && $k->get == 7, "a class bound at run time: its instance's method") ;
	ok(ugly_bless::K->describe($k) eq 'static K', "a static of the class, called on the class: K->describe(\$k)") ;
	ok(ugly_bless::K::describe(5) eq 'static int', "  ... or as a function, with something else first") ;
	ok(! eval { ugly_bless::K::describe($k) ; 1 }, "  ... as a function with an instance first, it is that instance's method (here, an error)") ;
	ok($k->get == 7 && ugly_bless::K::get($k) == 7, "the instance wins: K::get(\$k) is \$k->get") ;
	my $made = ugly_bless::K->make(1) ;
	ok(ref($made) eq 'Ugly::Proxy' && $made->get == 2, "an instance from a class method isn't blessed: only new()'s are") ;
}

# Ties: arrays resize through ugly_splice, hashes delete through ugly_delete_member.
my $l = Ugly::eval("python", "[1, 2, 3]") ;
push @$l, 4, 5 ;
ok(scalar(@$l) == 5, "push on a Python list") ;
ok(pop(@$l) == 5 && shift(@$l) == 1, "pop and shift") ;
unshift @$l, 0 ;
my @gone = splice(@$l, 1, 2, 'a', 'b', 'c') ;
ok("@gone" eq "2 3" && join(',', @$l) eq '0,a,b,c,4', "unshift, then splice returns the removed elements") ;
ok(join(',', splice(@$l, -2)) eq 'c,4' && join(',', @$l) eq '0,a,b', "splice with a negative offset") ;
$#$l = 0 ;
ok(join(',', @$l) eq '0', "\$#list = 0 truncates") ;
@$l = (7, 8, 9) ;
ok(Ugly::module("python", "builtins")->len($l) == 3 && $l->[2] == 9, "list assignment: Python sees [7, 8, 9]") ;
@$l = () ;
ok(scalar(@$l) == 0, "assigning () clears") ;

my $t = Ugly::eval("lua", "return { 1, 2, 3 }") ;
push @$t, 4 ;
splice(@$t, 0, 1) ;
ok(join(',', @$t) eq '2,3,4', "push and splice on a Lua table") ;
if ($built{js}){
	my $a = Ugly::eval("js", "[2, 3]") ;
	unshift @$a, 1 ;
	ok(join(',', @$a) eq '1,2,3', "unshift on a JS array") ;
}
else { skip_test("unshift on a JS array", "js") }

my $d = Ugly::eval("python", "{'a': 1, 'b': None}") ;
ok(exists($d->{b}) && ! defined($d->{b}), "exists on a member whose value is None") ;
ok(! exists($d->{zz}), "  ... and not on a missing one") ;
ok(delete($d->{a}) == 1 && ! exists($d->{a}), "delete returns the value and removes the key") ;
%$d = (x => 1, y => 2) ;
ok(join(',', sort keys %$d) eq 'x,y', "hash assignment clears, then stores") ;
if ($built{js}){
	my $obj = Ugly::eval("js", "({ k: 1 })") ;
	delete $obj->{k} ;
	ok(! exists($obj->{k}), "delete on a JS object") ;
}
else { skip_test("delete on a JS object", "js") }

ok(Ugly::module("python", "ugly_configured")->{where} eq "configured", "Ugly::configure(python => { path => ... }): Python finds the module") ;
eval { Ugly::configure(python => { path => '/too/late' }) } ;
ok(Ugly::is_error($@) && $@->message =~ /already started/, "  ... and configuring it again once started dies") ;

# Keyword arguments (contract §11): Ugly::kw(...) last.
ok($py->kw(1, Ugly::kw(c => 3, b => 2)) eq "1 2 3", "keyword arguments reach Python: kw(1, Ugly::kw(c => 3, b => 2))") ;
ok(conformance::KwBox->new(Ugly::kw(value => 5))->add(Ugly::kw(n => 10)) == 15, "  ... and a class, through use Ugly: KwBox->new(Ugly::kw(value => 5))") ;
ok(json::dumps(json::loads('[3, 1]'), Ugly::kw(separators => Ugly::eval("python", "(',', ':')"))) eq "[3,1]", "json::dumps with separators") ;
eval { $py->kw(1, Ugly::opts(context => 'scalar')) } ;
ok(Ugly::is_error($@) && $@->message =~ /no call context/, "Ugly::opts(context => ...) into Python: refused") ;
ok($py->kw(1, Ugly::opts(), Ugly::kw(c => 3)) eq "1 0 3", "  ... and Ugly::opts and Ugly::kw last, in either order") ;
eval { LuaString::upper("x", Ugly::kw(a => 1)) } ;
ok(Ugly::is_error($@) && $@->message =~ /takes no call options/, "keyword arguments to Lua are refused") ;

# Iteration (contract §2): Ugly::iter, and next until the empty list.
sub drain { my $it = Ugly::iter($_[0]) ; my @all ; while (my ($x) = $it->next){ push @all, (defined $x ? $x : 'undef') } ; join(',', @all) }
ok(drain($py->count_to(3)) eq '0,1,2', "Ugly::iter over a Python generator: 0,1,2") ;
my $gen = Ugly::iter($py->count_to(2)) ;
$gen->next ;
ok($py->produced == 1, "  ... which runs only as far as asked") ;
ok(drain(Ugly::eval("python", "iter([None, 1])")) eq 'undef,1', "  ... an undef value isn't the end") ;
ok(drain(Ugly::eval("lua", "return { 5, 6 }")) eq '5,6', "a Lua table, which Lua doesn't iterate: walked by index") ;
ok(drain([7, 8]) eq '7,8', "a Perl array") ;
my $nat = Ugly::iter($py->naturals) ;
$nat->next for 1 .. 3 ;
ok(($nat->next)[0] == 3, "an infinite Python generator, stepped") ;
my $failing = Ugly::iter($py->fail_after(1)) ;
eval { $failing->next for 1 .. 2 } ;
ok(Ugly::is_error($@) && $@->type eq 'ConformanceError', "an error while iterating is an Ugly::Error") ;
eval { Ugly::iter(42) } ;
ok(scalar($@ =~ /not iterable/), "Ugly::iter(42) dies") ;

package Countdown { sub new { bless { n => $_[1] }, $_[0] } sub next { my $s = shift ; return if $s->{n} <= 0 ; $s->{n}-- } }
ok($py->sum_iter(Countdown->new(3)) == 6, "Python loops over a Perl object with a next method: 3+2+1") ;
ok($py->sum_iter([1, 2, 3]) == 6, "  ... and over a Perl array") ;
ok(Ugly::eval("python", "list(__import__('ugly').eval('perl5', 'Countdown->new(2)'))")->[1] == 1, "  ... list() over a Perl iterator") ;

# Stringification: a proxy's "" is its language's.
my $sc = $py->make_counter ;
$sc->inc ;
ok("$sc" eq "counter(1)", "\"\$proxy\" is Python's str(): counter(1)") ;
ok($py->stringify(Countdown->new(1)) =~ /^Countdown=HASH\(0x/, "Python's str() of a Perl object is Perl's own: Countdown=HASH(0x...)") ;

# Proxies compare by identity, both ways.
{
	my ($a, $b) = (Ugly::eval("python", "[1]"), Ugly::eval("python", "[1]")) ;
	my $same = $py->echo($a) ;
	ok($a == $same && !($a != $same) && $a eq $same && !($a ne $same), "== and eq on the same foreign value, != and ne false") ;
	ok($a != $b && !($a == $b) && $a ne $b && !($a eq $b), "!= and ne on two foreign values that look alike") ;
}

# Every method of a proxy is the foreign value's, whatever its name.
{
	my $o = Ugly::eval("python", "type('O', (), {'_get': lambda self, k: 'got ' + k, '_release': lambda self: 'kept', 'm': lambda self: 1})()") ;
	ok($o->_get('k') eq 'got k', "a foreign method named _get is the foreign one") ;
	ok($o->_release eq 'kept' && $o->m == 1, "  ... and one named _release doesn't release the proxy") ;
}

# Hash keys beyond ASCII, seen from another language: character keys, and undecoded UTF-8 ones.
{
	use utf8 ;
	my %h = ("日本" => 1, "é" => 2, abc => 3) ;
	my $bytes = "\xc3\xb1u" ;     # "ñu" as undecoded UTF-8, as text read from a file is
	$h{$bytes} = 4 ;
	my $get = Ugly::eval("python", "lambda d, k: d[k]") ;
	my $set = Ugly::eval("python", "lambda d, k, v: d.__setitem__(k, v)") ;
	ok($get->(\%h, "日本") == 1 && $get->(\%h, "é") == 2, "Python reads Perl hash members with character keys (two CJK characters, e acute)") ;
	if ($built{js}){
		my $listed = Ugly::eval("js", "(d) => Object.keys(d).length + ':' + ['日本', 'é', 'ñu', 'abc'].every(k => Object.keys(d).includes(k))")->(\%h) ;
		ok($listed eq "4:true", "  ... and JS lists them all as text: $listed") ;
	}
	else { skip_test("a Perl hash's keys listed", "js") }
	ok($get->(\%h, "ñu") == 4, "  ... and one whose key is undecoded UTF-8") ;
	$set->(\%h, "ö", 5) ;
	$set->(\%h, "ñu", 6) ;
	ok($h{"ö"} == 5 && $h{$bytes} == 6 && keys(%h) == 5, "Python stores a new character key, and into the undecoded one") ;
	$set->(\%h, "é", undef) ;
	delete $h{abc} ;
	ok(exists $h{"é"} && !defined $h{"é"}, "  ... and sets an existing character key") ;
}

# Entries (contract §2): a Python dict behind %$proxy, apart from its methods.
{
	my $pd = Ugly::eval("python", "{'name': 'ugly', 3: 'three', 'keys': 'an entry'}") ;
	ok($pd->{name} eq 'ugly' && $pd->{3} eq 'three' && !exists $pd->{missing} && exists $pd->{3},
		"a Python dict's entries: \$d->{name}, and \$d->{3} finds the integer key") ;
	ok($pd->{keys} eq 'an entry' && Ugly::is_proxy($pd->keys),
		"\$d->{keys} is the entry, \$d->keys the method") ;
	$pd->{added} = 1 ;
	Ugly::set_entry($pd, 2.5, "a float key") ;
	delete $pd->{name} ;
	ok(Ugly::entry($pd, 2.5) eq "a float key" && Ugly::has_entry($pd, "added") && !Ugly::has_entry($pd, "name")
		&& join(",", sort map { "$_" } Ugly::entry_keys($pd)) eq "2.5,3,added,keys" && scalar(keys %$pd) == 4,
		"stores and deletes are entries; Ugly::entry and friends take any key: " . join(",", sort map { "$_" } Ugly::entry_keys($pd))) ;
}

# A Perl die that crosses another language comes home as what was thrown, text and all.
eval { $py->apply(sub { die "kept text\n" }, 1) } ;
ok($@ eq "kept text\n", "a Perl die with a string, through Python, comes home as that string") ;

# A croak in Perl's API, during an operation another language asked for, is that operation's error.
{
	require Hash::Util ;
	my %locked = (a => 1) ;
	Hash::Util::lock_ref_keys(\%locked) ;
	my $store = Ugly::eval("python", "lambda d, k, v: d.__setitem__(k, v)") ;
	eval { $store->(\%locked, "b", 2) } ;
	ok(scalar($@ =~ /disallowed key/), "Python storing into a restricted hash: Perl's error, raised in Python and back here") ;
	my %open ;
	$store->(\%open, "b", 2) ;
	ok($open{b} == 2, "  ... and the next store works") ;
}

# Keys of a proxy, when listing them comes back into Perl and moves its stack.
{
	my $grow = sub { my @big = (1) x 200000 ; my @r = sub { @_ }->(@big) ; scalar(@r) } ;
	my $obj = Ugly::eval("python",
		"lambda cb: type('O', (), {'__dir__': lambda self: (cb(), ['alpha', 'beta'])[1], 'alpha': 1, 'beta': 2})()")->($grow) ;
	my @keys = sort grep { ! /^_/ } keys %$obj ;
	ok("@keys" eq "alpha beta", "keys %\$proxy while Python's __dir__ calls back into Perl: @keys") ;
}

# ithreads: a thread gets no copy of a proxy, so ending it releases nothing.
if ($Config::Config{useithreads}){
	require threads ;
	my $dict = Ugly::eval("python", "{'a': 1}") ;
	my $err = do { eval { $py->raise_error("kept") } ; $@ } ;
	threads->create(sub { 1 })->join ;
	ok(eval { $dict->{a} == 1 }, "a proxy still works after a thread started and ended") ;
	ok($err->message eq "kept", "  ... and so does an Ugly::Error") ;
}
else {
	ok(1, "ithreads # SKIP this perl has none") for 1 .. 2 ;
}

# A JS value dropped by JS's GC while it holds a Perl value that holds an open JS iterator:
# the iterator is closed (its finally runs) after the collection, not inside it.
if ($built{js}){
	my $hold = sub { my $it = Ugly::iter($_[0]) ; $it->next ; return { it => $it } } ;
	my $run = Ugly::eval("js", q{
		(hold) => {
			globalThis.closed = 0 ;
			function* gen(){ try { yield 1 ; yield 2 } finally { let junk = [] ; for (let i = 0 ; i < 1000 ; i++) junk.push({ i, s: "x" + i }) ; globalThis.closed++ } }
			let holder = hold(gen()) ;
			holder = null ;
			return 1 ;
		}}) ;
	$run->($hold) ;
	Ugly::eval("js", 'import("ugly").then(m => { m.gc() }) ; 0') ;
	ok(Ugly::eval("js", "globalThis.closed") == 1, "a JS iterator released from JS's own collection is closed afterwards") ;
}
else { skip_test("releases from a JS finalizer", "js") }

# A JS call that fails with a job pending: the job runs after it, and its calls out don't erase the error.
if ($built{js}){
	my $fails = Ugly::eval("js", '(cb) => { Promise.resolve().then(() => cb()) ; throw new RangeError("boom") }') ;
	my $ran = 0 ;
	eval { $fails->(sub { $ran++ }) } ;
	ok(Ugly::is_error($@) && $@->type eq 'RangeError' && $@->message eq 'boom' && $ran == 1,
		"a JS error survives the job that runs after it: " . (Ugly::is_error($@) ? $@->type : $@)) ;
}
else { skip_test("a JS error and a pending job", "js") }

# An argument whose tied FETCH dies, after others were converted: what they hold is released.
{
	package DiesOnFetch ; sub TIESCALAR { bless {}, shift } sub FETCH { die "fetch dies\n" }
	package Held ; our $gone = 0 ; sub new { bless {}, shift } sub DESTROY { $gone++ }
	package main ;
	tie my $dies, 'DiesOnFetch' ;
	my $f = Ugly::eval("python", "lambda *a, **k: len(a)") ;
	{ my $o = Held->new ; eval { $f->($o, $dies, 1) } ; }
	ok($Held::gone == 1, "arguments converted before one whose FETCH dies are released: $Held::gone of 1") ;
	{ my $o = Held->new ; eval { $f->(1, $dies, Ugly::kw(x => $o)) } ; }
	ok($Held::gone == 2, "  ... and keyword arguments: $Held::gone of 2") ;
	ok($f->(1, 2) == 2, "  ... and calls still work") ;
}

# A class proxy that is held, not bound to a package: new constructs, and so does calling one that can't be called.
if ($built{js} && $built{lua} && $built{python}){
	my $P = Ugly::eval('js', '(class P { constructor(x) { this.x = x } })') ;
	ok($P->new(4)->{x} == 4, "\$cls->new(...) constructs a JS class") ;
	ok($P->(5)->{x} == 5, "\$cls->(...) constructs a class that can only be instantiated") ;
	my $L = Ugly::eval('lua', 'local C = {} ; C.__index = C ; function C.new(x) return setmetatable({ x = x * 2 }, C) end ; return C') ;
	ok($L->new(4)->{x} == 8, "\$cls->new(...) on a Lua class is its own new") ;
	my $F = Ugly::module('python', 'fractions')->{Fraction} ;
	ok($F->new(1, 2) . '' eq '1/2' && $F->(1, 4) . '' eq '1/4', "a Python class: new constructs, and calling it does as in Python") ;
}

print "1..$count\n" ;
exit($failures ? 1 : 0) ;
