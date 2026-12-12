# The bash builtin's test: bash test.sh path/to/ugly.so
#
# Each check runs a command in this shell (not in a $(...), which forks)
# and compares what it printed (stdout and stderr, with the script's name
# and line taken out of bash's error prefix) and its status with what is
# expected. Python, Lua, Perl and JS are required; Java is checked when
# UGLY_TEST_LANGS has it.

enable -f "$1" ugly || exit 1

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
sum_grep(){ printf 'size=%s\n' 10 20 30.5 | grep -o '[0-9.]*$' | ugly -lnL py sum ; }
check '60.5' 0 sum_grep

# Called with the arguments, as strings, in each language.
nums=(10 20 30.5)
check 'total="60.5"' 0 show ugly -v total py 'lambda *a: sum(map(float, a))' "${nums[@]}" total
check 'total="60.5"' 0 show ugly -v total pl 'sub { my $s = 0; $s += $_ for @_; $s }' "${nums[@]}" total
check 'total="60.5"' 0 show ugly -v total lua 'function(...) local s = 0 for _, x in ipairs{...} do s = s + x end return s end' "${nums[@]}" total
check 'total="60.5"' 0 show ugly -v total js '(...a) => a.reduce((s, x) => s + Number(x), 0)' "${nums[@]}" total

# -n: numbers cross as numbers; -m: a module's member.
check 'integer,float' 0 ugly -n lua 'function(a, b) return math.type(a) .. "," .. math.type(b) end' 3 3.5
check '2.5' 0 ugly -nL -m statistics py median 3 1 2 10
check '6.5' 0 ugly -n -m List::Util pl sum 1 2 3.5

# Statements, and state that lasts between calls.
ugly py 'import re'
ugly py 'seen = {}'
for w in a b a c a; do
	ugly py 'lambda w: seen.__setitem__(w, seen.get(w, 0) + 1)' "$w"
done
check 'a=3
b=1
c=1' 0 show_assoc ugly -A counts py 'seen' counts
check 'parts=([0]="x" [1]="y" [2]="" [3]="z")' 0 show ugly -a parts py 'lambda s: s.split(",")' 'x,y,,z' parts
check 'squares=([0]="0" [1]="1" [2]="4" [3]="9")' 0 show ugly -a squares py '(i * i for i in range(4))' squares
check 'squares=([0]="0" [1]="1" [2]="4")' 0 show ugly -a squares js '[0, 1, 4]' squares
check '{"a": [1, 2.5, null]}' 0 ugly py '__import__("json").dumps({"a": [1, 2.5, None]})'
check '0.1' 0 ugly py '0.1'

# A boolean is the exit status, unless it is stored.
check '' 0 ugly py 'lambda s: bool(re.fullmatch(r"\d+", s))' 123
check '' 1 ugly py 'lambda s: bool(re.fullmatch(r"\d+", s))' 12x
check 'ok="0"' 0 show ugly -v ok py 'lambda s: bool(re.fullmatch(r"\d+", s))' 12x ok

# Errors: the language's, then the builtin's.
check 'ugly: [python] ZeroDivisionError: division by zero' 2 ugly py '1/0'
check "ugly: [python] ValueError: invalid literal for int() with base 10: 'abc'" 2 ugly py 'lambda x: int(x)' abc
check 'ugly: 42: not something to call' 2 ugly py '42' x
check 'ugly: `1bad'"'"': not a valid identifier' 1 ugly -v 1bad py '1'
check 'ugly: -a: the result is not a collection' 2 ugly -a arr py '42'

# A subshell is a fork: Python carries on in it.
x=$(ugly py '6 * 7')
check '42' 0 echo "$x"

# ...but the JVM's threads don't survive one: in a subshell, it is refused,
# and the subshell exits without shutting it down.
if [[ ",$UGLY_TEST_LANGS," == *,java,* ]]; then
	check 'up="HELLO"' 0 show ugly -v up java '(java.util.function.Function<String, String>) s -> s.toUpperCase()' hello up
	check '9' 0 ugly -n -m java.lang.Math java max 3 9
	y=$(ugly java '1 + 1' 2>&1; echo "status $?")
	check 'ugly: java: not in a subshell (the shell forked it; use -v in the shell itself)
status 2' 0 echo "$y"
	y=$(ugly py '"python still is"')
	check 'python still is' 0 echo "$y"
fi

echo "1..$n"
exit $((failures > 0))
