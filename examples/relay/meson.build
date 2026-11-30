# The relay (relay.py): Python calls Lua calls JS calls Perl calls Java calls
# C# calls Haskell calls Python, one call nested through all seven. The
# scripts are copied beside the compiled legs, so this build directory is the
# whole program: python3 build/examples/relay/relay.py.
relay_py = configure_file(input: 'relay.py', output: 'relay.py', copy: true)
foreach f : ['relay.lua', 'relay.js', 'Relay.pm']
  configure_file(input: f, output: f, copy: true)
endforeach

relay_jar = jar('relay', 'Relay.java', link_with: ugly_jar)

relay_dll = custom_target('Relay.dll',
  input: ['Relay.csproj', 'Relay.cs'],
  output: 'Relay.dll',
  command: [dotnet, 'build', '@INPUT0@', '--nologo', '-v', 'quiet', '-c', 'Release',
    '-p:UglyDll=' + ugly_dll[0].full_path(), '--artifacts-path', '@PRIVATE_DIR@', '-o', '@OUTDIR@'],
  env: dotnet_env,
  depends: ugly_dll,
)

relay_so = custom_target('Relay.so',
  input: 'Relay.hs',
  output: 'Relay.so',
  command: ghc_module + ['-this-unit-id', 'relay'],
  depends: ghc_module_depends,
)

env = environment(test_env_vars)
env.prepend('PYTHONPATH', binding_dirs['python'])
test('relay', pyinst, args: [relay_py], env: env,
  suite: ['examples', 'jvm', 'clr', 'ghc'],
  depends: plugins + bindings + [relay_jar, relay_dll, relay_so])
