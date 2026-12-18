# The REPL (repl.py): one prompt, four languages, the last result shared.
# Meson writes it as ugly-repl with the build tree's paths in it, so
# build/examples/repl/ugly-repl runs as it is. Its test runs tour.txt, a
# session through the four (with Java and .NET as libraries), stopping at the first error; repl-quiet runs
# quiet.txt with --quiet (check_quiet.py); repl-script runs scripts.
# Primes.so, a small Haskell library that comes with it (Primes.hs): lazy
# lists for the other languages. The REPL puts its directory on Haskell's
# path, so ugly.module("haskell", "Primes") finds it.
repl_depends = []
hs_modules = ''
hs_modules_installed = ''
if test_plugins.contains('haskell')
  hs_modules = meson.current_build_dir()
  hs_modules_installed = get_option('prefix') / get_option('libdir') / 'ugly' / 'haskell' / 'modules'
  repl_depends += custom_target('Primes.so',
    input: 'Primes.hs', output: 'Primes.so',
    command: ghc_module + ['-this-unit-id', 'ugly-repl-primes'],
    depends: ghc_module_depends,
    build_by_default: true,
    install: true, install_dir: get_option('libdir') / 'ugly' / 'haskell' / 'modules')
endif
if binding_dirs.has_key('python')
  ugly_repl = configure_file(input: 'repl.py', output: 'ugly-repl', configuration: {
      'PLUGIN_PATH': ':'.join(plugin_dirs),
      'PYTHON_BINDING': binding_dirs['python'],
      'HS_MODULES': hs_modules,
    })
endif
# ugly (ugly.c) runs a script of blocks (words.ugly): a C host, linking
# libugly alone, what #!/usr/bin/ugly names with prefix /usr. In the build
# tree it reads ugly.paths beside it for the plugins' directories.
configure_file(output: 'ugly.paths', configuration: {'PLUGINS': ':'.join(plugin_dirs), 'HS': hs_modules},
  input: 'ugly.paths.in')
ugly_script = executable('ugly', 'ugly.c', dependencies: ugly_dep,
  c_args: ['-DUGLY_HS_MODULES="' + hs_modules_installed + '"'],
  install: true, install_rpath: ugly_install_rpath)

# Installed (bin/ugly-repl) with the installed paths: the plugins from
# libugly's own directory, the Python binding from its site directory.
if test_plugins.contains('python')
  installed_repl = configure_file(input: 'repl.py', output: 'ugly-repl.installed', configuration: {
      'PLUGIN_PATH': '',
      'PYTHON_BINDING': python_site_dir,
      'HS_MODULES': hs_modules_installed,
    })
  install_data(installed_repl, rename: 'ugly-repl', install_dir: get_option('bindir'), install_mode: 'rwxr-xr-x')
endif

if relay_ok
  test('repl', pyinst, args: [ugly_repl, '--strict', files('tour.txt')], env: test_env_base,
    suite: ['examples', 'jvm', 'clr', 'ghc'], depends: plugins + bindings + repl_depends)
  # Scripts: blocks of each language, what they print, where an error is.
  test('repl-script', pyinst, args: [files('check_script.py'), ugly_script, meson.current_source_dir()],
    env: test_env_base, suite: ['examples', 'jvm', 'clr', 'ghc'], depends: plugins + bindings + repl_depends)
  # --quiet shows only the results, and a blank line ends a Python block in a session.
  test('repl-quiet', pyinst, args: [files('check_quiet.py'), ugly_repl, files('quiet.txt')], env: test_env_base,
    suite: ['examples', 'jvm', 'clr'], depends: plugins + bindings)
endif
