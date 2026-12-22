#!/bin/sh
# Runs docker/hello/ in the image's environment, each language's program
# through its own interpreter or compiler, and compares what it prints. The
# Dockerfile runs it last, so an image that builds is one where these work.
# All but the relay use UGLY as installed in /usr/local, not the build tree.
set -eu
cd "$(dirname "$0")/hello"
tmp=$(mktemp -d)
trap 'rm -rf "$tmp"' EXIT
failed=0

check() {    # check NAME EXPECTED COMMAND...
    name=$1 expected=$2
    shift 2
    if actual=$("$@" 2>"$tmp/err") && [ "$actual" = "$expected" ]; then
        echo "ok   $name"
    else
        echo "FAIL $name"
        printf 'expected:\n%s\ngot:\n%s\n' "$expected" "${actual:-}"
        cat "$tmp/err"
        failed=1
    fi
}

check python 'HELLO FROM LUA
Hello World
2-4-6-8-10' python3 hello.py

check lua 'ugly	5	3
HELLO FROM JS!!!' lua5.4 hello.lua

check perl '4
[1, 2, 3, 4]
1 from perl' perl hello.pl

check js '120
2026-11-25 2026
ababab' qjs hello.js

check java '4.0
6
HELLO FROM LUA' java Hello.java

check dotnet '3
{
  "scores": [
    3,
    1,
    4
  ]
}
6
HELLO FROM LUA' dotnet run --project dotnet --artifacts-path "$tmp/dotnet"

ghc -v0 -dynamic -threaded -package ugly -outputdir "$tmp/hs" -o "$tmp/hello" Hello.hs
check haskell '6
42' "$tmp/hello"

# Modules in the current directory, imported by another language.
mkdir "$tmp/own"
echo 'def hello(who): return "python greets " + who' > "$tmp/own/greet.py"
echo 'package Greet ; sub hello { "perl greets $_[0]" } 1 ;' > "$tmp/own/Greet.pm"
echo 'export function hello(who) { return "js greets " + who; }' > "$tmp/own/greet.js"
cat > "$tmp/own/main.lua" <<'LUA'
local ugly = require "ugly"
print(ugly.module("python", "greet").hello("lua"))
print(ugly.module("perl5", "Greet").hello("lua"))
print(ugly.module("js", "greet").hello("lua"))
LUA
check 'own modules' 'python greets lua
perl greets lua
js greets lua' sh -c "cd '$tmp/own' && lua5.4 main.lua"

# The relay: one call through all seven languages, run from the build tree.
# Its whole output is in README; it checks itself, so its last line is enough.
check relay 'Python caught its own exception object: True' \
    sh -c 'out=$(python3 ../../build/examples/relay/relay.py) && printf "%s\n" "$out" | tail -n 1'

# The REPL: a JS array, sorted in Perl, its ends compared by a Java class;
# then the Haskell library installed with it, a lazy list taken from JS.
check repl '30' sh -c 'printf "%s\n" "js> [3, 1, 2].map(x => x * 10)" "pl> [sort { \$a <=> \$b } @\$_]" "py> ugly.module(\"java\", \"java.lang.Math\").max(_[0], _[2])" | ugly-repl | tail -n 1'

check repl-haskell '1009' sh -c 'printf "%s\n" "py> hs = ugly.module(\"haskell\", \"Primes\")" "js> (() => { for (const p of py.hs.primesFrom(1000)) return p })()" | ugly-repl | tail -n 1'

# A script: blocks in Perl, JS, Python and Lua, with Java and .NET as
# libraries, run by the installed `ugly`.
check script "[('Latin', 2), ('Greek', 2)]
Latin=2, Greek=2
36 4.0" ugly ../../tools/words.ugly

# The bash builtin, found along bash's own path for loadables: Python on a
# list, JS calling a function of the shell's, and a Java method.
check bash '60.5
42
9' bash -c 'enable -f ug.so ug || exit 1
double(){ echo $(($1 * 2)); }
ug -nL py sum 10 20 30.5
ug js "bash.double(21)"
ug -n -m java.lang.Math java max 3 9'

# A C host: the example, compiled against the installed headers and library.
cc -o "$tmp/polyglot" ../../examples/polyglot.c $(pkg-config --cflags --libs ugly)
check c 'sqrt(2) = 1.4142135623731
[python] ValueError: math domain error' "$tmp/polyglot"

exit $failed
