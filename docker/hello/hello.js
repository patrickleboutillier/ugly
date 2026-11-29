// qjs hello.js: JavaScript using Python and Lua.
import * as ugly from "/opt/ugly/build/plugins/js/binding/ugly.so";

const functools = ugly.module("python", "functools");
console.log(functools.reduce((a, b) => a * b, [1, 2, 3, 4, 5]));   // 120: Python calls a JS function

const date = ugly.module("python", "datetime").date(2026, 11, 25);
console.log(date.isoformat(), date.year);                           // 2026-11-25 2026

console.log(ugly.module("lua", "string").rep("ab", 3));             // ababab
