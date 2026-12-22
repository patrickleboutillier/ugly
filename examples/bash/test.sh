# The bash builtin's test: bash test.sh path/to/ug.so
#
# Each check runs a command in this shell (not in a $(...), which forks)
# and compares what it printed (stdout and stderr, with the script's name
# and line taken out of bash's error prefix) and its status with what is
# expected. Python, Lua, Perl and JS are required; Java is checked when
# UGLY_TEST_LANGS has it.

so="$1"
enable -f "$so" ug || exit 1

out=$(mktemp)
trap 'rm -f "$out"' EXIT
failures=0
n=0

check(){   # check 'expected output' expected-status command...
	local want="$1" want_st="$2" got st
	shift 2
	"$@" > "$out" 2>&1
	st=$?
	got=$(sed -E 's/^.*: line [0-9]+: //' "$out")
	n=$((n + 1))
	if [[ "$got" != "$want" || "$st" != "$want_st" ]]; then
		echo "not ok $n: $*"
		echo "  want [$want] status $want_st"
		echo "  got  [$got] status $st"
		failures=$((failures + 1))
	else
		echo "ok $n: $*"
	fi
}

show(){    # runs the builtin in this shell, then prints the variable named last
	local name="${*: -1}"
	set -- "${@:1:$#-1}"
	"$@" || return
	declare -p "$name" | sed -E 's/^declare -[-aA]+ //'
}

show_assoc(){   # the same for an associative array, sorted by key (bash's own order is its hash's)
	local name="${*: -1}"
	set -- "${@:1:$#-1}"
	"$@" || return
	local -n a="$name"
	local k
	for k in $(printf '%s\n' "${!a[@]}" | sort); do
		echo "$k=${a[$k]}"
	done
}

# Summing what grep found: lines from stdin, as numbers, as one list.
# The pipeline's last stage runs in this shell (lastpipe: no job control).
shopt -s lastpipe
sum_grep(){ printf 'size=%s\n' 10 20 30.5 | grep -o '[0-9.]*$' | ug -lnL py sum ; }
check '60.5' 0 sum_grep

# -L passes the language's own list: it prints, and is a list to its code.
check '[1, 2, 3]' 0 ug -nL py 'lambda xs: xs' 1 2 3
check 'list [3, 1, 2]' 0 ug -nL py 'lambda xs: f"{type(xs).__name__} {xs}"' 3 1 2
check 'table 3' 0 ug -L lua 'function(t) return type(t) .. " " .. #t end' a b c
check 'true 2' 0 ug -L js 'xs => `${Array.isArray(xs)} ${xs.length}`' a b
check 'ARRAY 2' 0 ug -L pl 'sub { ref($_[0]) . " " . scalar(@{$_[0]}) }' a b

# -n: an integer past 64 bits keeps its digits, as a string.
check "str 123456789012345678901234567890" 0 ug -n py 'lambda x: f"{type(x).__name__} {x}"' 123456789012345678901234567890

# Called with the arguments, as strings, in each language.
nums=(10 20 30.5)
check 'total="60.5"' 0 show ug -v total py 'lambda *a: sum(map(float, a))' "${nums[@]}" total
check 'total="60.5"' 0 show ug -v total pl 'sub { my $s = 0; $s += $_ for @_; $s }' "${nums[@]}" total
check 'total="60.5"' 0 show ug -v total lua 'function(...) local s = 0 for _, x in ipairs{...} do s = s + x end return s end' "${nums[@]}" total
check 'total="60.5"' 0 show ug -v total js '(...a) => a.reduce((s, x) => s + Number(x), 0)' "${nums[@]}" total

# -n: numbers cross as numbers; -m: a module's member.
check 'integer,float' 0 ug -n lua 'function(a, b) return math.type(a) .. "," .. math.type(b) end' 3 3.5
check '2.5' 0 ug -nL -m statistics py median 3 1 2 10
check '6.5' 0 ug -n -m List::Util pl sum 1 2 3.5

# Statements, and state that lasts between calls.
ug py 'import re'
ug py 'seen = {}'
for w in a b a c a; do
	ug py 'lambda w: seen.__setitem__(w, seen.get(w, 0) + 1)' "$w"
done
check 'a=3
b=1
c=1' 0 show_assoc ug -A counts py 'seen' counts
check 'parts=([0]="x" [1]="y" [2]="" [3]="z")' 0 show ug -a parts py 'lambda s: s.split(",")' 'x,y,,z' parts
check 'squares=([0]="0" [1]="1" [2]="4" [3]="9")' 0 show ug -a squares py '(i * i for i in range(4))' squares
check 'squares=([0]="0" [1]="1" [2]="4")' 0 show ug -a squares js '[0, 1, 4]' squares
check '{"a": [1, 2.5, null]}' 0 ug py '__import__("json").dumps({"a": [1, 2.5, None]})'
check '0.1' 0 ug py '0.1'

# A boolean is the exit status, unless it is stored.
check '' 0 ug py 'lambda s: bool(re.fullmatch(r"\d+", s))' 123
check '' 1 ug py 'lambda s: bool(re.fullmatch(r"\d+", s))' 12x
check 'ok="0"' 0 show ug -v ok py 'lambda s: bool(re.fullmatch(r"\d+", s))' 12x ok

# Errors: the language's, then the builtin's.
check 'ug: [python] ZeroDivisionError: division by zero' 2 ug py '1/0'
check "ug: [python] ValueError: invalid literal for int() with base 10: 'abc'" 2 ug py 'lambda x: int(x)' abc
check "ug: 42 is an integer, not something to call: with arguments, ug calls CODE's value; leave them out to get the value itself" 2 ug py '42' x
declare -A an_assoc=([k]=v)
check "ug: bash.an_assoc is an associative array, not something to call: with arguments, ug calls CODE's value; leave them out to get the value itself" 2 ug py 'bash.an_assoc' x
check "ug: [1, 2] is a list, not something to call: with -l and -L, ug calls CODE's value; leave them out to get the value itself" 2 ug -lL py '[1, 2]' < /dev/null
check 'ug: `1bad'"'"': not a valid identifier' 1 ug -v 1bad py '1'
check 'ug: -a: the result is not a collection' 2 ug -a arr py '42'

# A result that can't be stored leaves the variable as it was.
kept=(a b)
declare -A kept_assoc=([k]=v)
check 'ug: -a: the result is not a collection' 2 ug -a kept py '42'
check 'ug: -a: the result is not a sequence' 2 ug -a kept py 'object()'
check 'ug: -A: the result is not a keyed collection' 2 ug -A kept_assoc py '[1]'
check 'kept=([0]="a" [1]="b")' 0 show true kept
check 'k=v' 0 show_assoc true kept_assoc

# A name is looked up at each call, as it can be defined again; an
# expression's value is kept (CACHE_MAX of them: more than that still work).
ug py 'exec("def version(x): return 1")'
check '1' 0 ug py version x
ug py 'exec("def version(x): return 2")'
check '2' 0 ug py version x
many(){ local i t=0 r; for i in {1..200}; do ug -v r -n py "lambda x: x + $i" 1; t=$((t + r)); done; echo $t; }
check '20300' 0 many
check '20300' 0 many

# Output comes in order with the shell's, on a file or a pipe too.
in_order(){ echo 1; ug pl 'print "2\n"'; echo 3; ug py 'print(4)'; echo 5; ug lua 'print(6)'; }
check '1
2
3
4
5
6' 0 in_order

# Calls back into the shell: `bash` in each language is its globals.
log(){ echo "[log] $*" >&2; }
double(){ echo $(( $1 * 2 )); }
greet(){ printf 'hello %s\n\n' "$1"; greeted="$1"; }
fail(){ echo "partial"; return 3; }
size(){ echo "${#1}"; }
files=(a.txt "b c.txt" d.txt)
declare -A conf=([host]=example.org [port]=8080)
DEST=/srv/www
check '42' 0 ug py 'bash.double(21)'
check '[log] from python 42' 0 ug py 'bash.log("from python", 42)'      # printed nothing: null
check 'hello world' 0 ug py 'bash.greet("world")'                     # trailing newlines go, as in $(...)
check 'world' 0 echo "$greeted"                                          # set in this shell: no fork
check '/srv/www' 0 ug py 'bash.DEST'
check "(3, 'b c.txt')" 0 ug py 'len(bash.files), bash.files[1]'
check "['a.txt', 'b c.txt', 'd.txt']" 0 ug py 'list(bash.files)'
check "[('host', 'example.org'), ('port', '8080')]" 0 ug py 'sorted(dict(bash.conf).items())'
check 'sorted=([0]="a" [1]="bb" [2]="ccc")' 0 show ug -a sorted py 'lambda *a: sorted(a, key=lambda s: int(bash.size(s)))' ccc a bb sorted
check '10' 0 ug lua 'bash.double(5)'
check '14' 0 ug js 'bash.double(7)'
check '16' 0 ug pl '$bash->double(8)'
check '/srv/www' 0 ug pl '$bash->{DEST}'

# ...and sets its variables: a sequence or a keyed collection makes an array.
ug py 'bash.COUNT = 10'
check '10' 0 echo "$COUNT"
ug py 'bash.names = ["x", "y"]'
check 'names=([0]="x" [1]="y")' 0 show true names
ug py 'bash.files.append("e.txt")'
check 'files=([0]="a.txt" [1]="b c.txt" [2]="d.txt" [3]="e.txt")' 0 show true files
ug py 'bash.conf["user"] = "me"'
check 'host=example.org
port=8080
user=me' 0 show_assoc true conf

# A status other than 0 raises, and what the function printed first goes to the shell's
# output, as if it had run there; eval is code, its output captured.
check 'partial
ug: [bash] status: fail: status 3' 2 ug py 'bash.fail()'
check 'partial
caught: fail: status 3' 0 ug py '
try:
    bash.fail()
except Exception as e:
    print("caught:", e)'
check 'ug: [bash] NameError: nosuch: no such function' 2 ug py 'bash.nosuch()'
# A sparse array: as long by iteration as by index, its unset elements null.
sparse=([0]=a [5]=f)
check "(6, ['a', None, None, None, None, 'f'], 'f')" 0 ug py 'len(bash.sparse), list(bash.sparse), bash.sparse[5]'
ug py 'import ugly'
check '42' 0 ug py 'ugly.eval("bash", "echo $((6 * 7)); from_eval=yes")'
check 'yes' 0 echo "$from_eval"
inner(){ ug py "'inner python got ' + '$1'"; }
check 'inner python got x' 0 ug py 'bash.inner("x")'

# exit (or set -e) in a callback: the languages between unwind (Python's
# finally runs, a call back in is refused), then the shell exits, quietly.
# Each in a new shell, its script on stdin.
script=$(mktemp)
trap 'rm -f "$out" "$script"' EXIT
exits(){   # exits 'expected output' expected-status < script
	{ echo "enable -f '$so' ug"; cat; } > "$script"
	check "$1" "$2" "$BASH" "$script"
}
exits 'caught: the shell is exiting (status 7)
refused: the shell is exiting (status 7)
finally
trap: 7' 7 <<'EOF'
trap 'echo "trap: $?"' EXIT
quit(){ echo quitting; exit 7; }
log(){ echo "$*"; }
ug py '
try:
    bash.quit()
except Exception as e:
    print("caught:", e)
    try:
        bash.log(1)
    except Exception as e2:
        print("refused:", e2)
finally:
    print("finally")
'
echo not reached
EOF
exits 'python unwound' 9 <<'EOF'
deep(){ ug lua 'bash.bye()'; echo not reached; }
bye(){ exit 9; }
ug py '
try:
    bash.deep()
finally:
    print("python unwound")
'
echo not reached
EOF
exits '' 1 <<'EOF'
set -e
g(){ false; echo not reached; }
ug py 'bash.g()'
echo not reached
EOF
# return and break in eval are bash's errors, not jumps out of the builtin's caller.
exits 'f goes on, status 2
loop 1
loop 2' 0 <<'EOF'
ug py 'import ugly'
f(){ ug py 'ugly.eval("bash", "return 5")' 2>/dev/null; echo "f goes on, status $?"; }
f
for i in 1 2; do ug py 'ugly.eval("bash", "break")' 2>/dev/null; echo "loop $i"; done
EOF

# Ctrl-C (SIGINT) stops Python's and Perl's code, then reaches the shell: here
# its trap, after the command, whose status is 130. Code that catches the
# interrupt goes on, and the shell still gets the signal. A loop in Lua or
# JS, which have no SIGINT handler, is stopped through ugly_interrupt (if it
# isn't, the test times out).
exits 'trap
python 130 stopped
trap
perl 130 stopped
caught
trap
caught 130
4
trap
lua 130 stopped
trap
js 130 stopped
6' 0 <<'EOF'
trap 'echo trap' INT
interrupt(){ ( sleep 0.3; kill -INT $$ ) & }
stopped(){ (( SECONDS < 5 )) && echo stopped; }
SECONDS=0; interrupt; ug py '__import__("time").sleep(10)'; echo "python $? $(stopped)"
SECONDS=0; interrupt; ug pl 'sleep 10; 1'; echo "perl $? $(stopped)"
interrupt; ug py '
try:
    __import__("time").sleep(10)
except KeyboardInterrupt:
    print("caught")
'; echo "caught $?"
ug py '2 + 2'
SECONDS=0; interrupt; ug lua 'while true do end'; echo "lua $? $(stopped)"
SECONDS=0; interrupt; ug js 'for (;;) {}'; echo "js $? $(stopped)"
ug lua '2 + 4'
EOF

# Every language calls back into the shell: Java, C# and Haskell, which have
# no `bash` of their own here, given a bash function by Python (the
# conformance fixtures' call_twice, from the test environment's paths).
# Stdout only: with -Xcheck:jni (UGLY_JAVA_CHECK), the JVM warns on stderr
# when the CLR puts in its signal handlers ("handler modified"), harmlessly.
stdout_only(){ "$@" 2>/dev/null; }
ug py 'import ugly'
for l in java dotnet haskell; do
	if [[ ",$UGLY_TEST_LANGS," == *,$l,* ]]; then
		check '20' 0 stdout_only ug py "ugly.module('$l', 'conformance').call_twice(bash.double, 5)"
	fi
done

# A subshell is a fork: Python carries on in it.
x=$(ug py '6 * 7')
check '42' 0 echo "$x"

# ...but the JVM's threads don't survive one: in a subshell, it is refused,
# and the subshell exits without shutting it down.
if [[ ",$UGLY_TEST_LANGS," == *,java,* ]]; then
	check '42' 0 ug java 'bash.invoke("double", 21)'
	check '/srv/www' 0 ug java 'bash.get("DEST")'
	check 'up="HELLO"' 0 show ug -v up java '(java.util.function.Function<String, String>) s -> s.toUpperCase()' hello up
	check '9' 0 ug -n -m java.lang.Math java max 3 9
	check 'ArrayList 3' 0 ug -L java '(java.util.function.Function<Object, String>) xs -> xs.getClass().getSimpleName() + " " + ((java.util.List<?>) xs).size()' a b c
	y=$(ug java '1 + 1' 2>&1; echo "status $?")
	check 'ug: java: not in a subshell (the shell forked it; use -v in the shell itself)
status 2' 0 echo "$y"
	y=$(ug py '"python still is"')
	check 'python still is' 0 echo "$y"
	# The shell's signals are for its own thread: after a fork (the one above), no
	# thread of the JVM's has SIGCHLD unblocked, the ones made since it started
	# included, or bash's handler would reap the shell's children there.
	unmasked(){
		local t blocked n=0
		for t in /proc/$$/task/*; do
			[[ "${t##*/}" == "$$" ]] && continue
			blocked=$(sed -n 's/^SigBlk:[[:space:]]*//p' "$t/status" 2>/dev/null)
			[[ -n "$blocked" ]] && (( (0x$blocked & 0x10000) == 0 )) && n=$((n + 1))
		done
		echo "$n"
	}
	check '0' 0 unmasked
	# A JVM a subshell starts is its own: the shell's starts after, and only a later subshell is refused.
	exits '2
4
refused' 0 <<'EOF'
exec 2>/dev/null    # -Xcheck:jni's "handler modified" at exit
ug py 'None'
x=$(ug java '1 + 1'); echo "$x"
ug java '2 + 2'
y=$(ug java '3') || echo refused
EOF
fi

echo "1..$n"
exit $((failures > 0))
