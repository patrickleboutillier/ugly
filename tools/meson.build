# ugly (ugly.c) runs a script of blocks, each in its own language
# (words.ugly): a C host, linking libugly alone, what #!/usr/bin/ugly names
# with prefix /usr. In the build tree it reads ugly.paths beside it for the
# plugins' directories; installed, the core finds them itself.
#
# Primes.so (Primes.hs) is a small Haskell library that comes with it and
# with ugly-repl: lazy lists for the other languages. Both put its
# directory on Haskell's path, so ugly.module("haskell", "Primes") finds it.
tools_depends = []
hs_modules = ''
hs_modules_installed = ''
if test_plugins.contains('haskell')
  hs_modules = meson.current_build_dir()
  hs_modules_installed = get_option('prefix') / get_option('libdir') / 'ugly' / 'haskell' / 'modules'
  tools_depends += custom_target('Primes.so',
    input: 'Primes.hs', output: 'Primes.so',
    command: ghc_module + ['-this-unit-id', 'ugly-primes'],
    depends: ghc_module_depends,
    build_by_default: true,
    install: true, install_dir: get_option('libdir') / 'ugly' / 'haskell' / 'modules')
endif

configure_file(input: 'ugly.paths.in', output: 'ugly.paths',
  configuration: {'PLUGINS': ':'.join(plugin_dirs), 'HS': hs_modules})
ugly_tool = executable('ugly', 'ugly.c', dependencies: ugly_dep,
  c_args: ['-DUGLY_HS_MODULES="' + hs_modules_installed + '"'],
  install: true, install_rpath: ugly_install_rpath)

# Scripts: blocks of each language, what they print, where an error is.
# When every language is built: the scripts use Java, .NET and Primes.
tools_ok = true
foreach l : ['lua', 'python', 'js', 'perl5', 'java', 'dotnet', 'haskell']
  tools_ok = tools_ok and test_plugins.contains(l)
endforeach
if tools_ok
  test('ugly-script', pyinst, args: [files('check_script.py'), ugly_tool, meson.current_source_dir()],
    env: test_env_base, suite: ['tools', 'jvm', 'clr', 'ghc'], depends: plugins + bindings + tools_depends)
endif
