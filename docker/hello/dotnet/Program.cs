// C# using Python and Lua.
using Ugly;

dynamic json = Interop.Module("python", "json");
dynamic data = json.loads("{\"scores\": [3, 1, 4]}");
Console.WriteLine(data["scores"][0]);                          // 3
Console.WriteLine(json.dumps(data, indent: 2));                // named arguments are keyword arguments

var functools = Interop.Module("python", "functools");
Func<object?, object?, object?> times = (a, b) => (long)a! * (long)b!;
Console.WriteLine(functools.Invoke("reduce", times, new List<object> { 1L, 2L, 3L }));   // 6: Python calls a C# lambda

dynamic str = Interop.Module("lua", "string");
Console.WriteLine(str.upper("hello from lua"));                // HELLO FROM LUA

Interop.Shutdown();
