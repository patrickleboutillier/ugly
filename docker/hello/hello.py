# python3 hello.py: Python using Lua and Perl.
import ugly

string = ugly.module("lua", "string")
print(string.upper("hello from lua"))                       # HELLO FROM LUA
print(string.gsub("hello world", "%w+", str.capitalize))    # Lua calls a Python function

print(ugly.eval("perl5", "join '-', map { $_ * 2 } 1 .. 5"))   # 2-4-6-8-10
