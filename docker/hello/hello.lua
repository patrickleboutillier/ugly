-- lua5.4 hello.lua: Lua using Python and JavaScript.
local ugly = require "ugly"

local json = ugly.module("python", "json")
local data = json.loads('{"name": "ugly", "scores": [3, 1, 4, 1, 5]}')
print(data.name, #data.scores, data.scores[1])              --> ugly    5    3

local shout = ugly.eval("js", "(s, n) => s.toUpperCase() + '!'.repeat(n)")
print(shout("hello from js", 3))                            --> HELLO FROM JS!!!
