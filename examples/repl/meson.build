# The REPL (repl.py): one prompt, four languages, the last result shared.
# Meson writes it as ugly-repl with the build tree's paths in it, so
# build/examples/repl/ugly-repl runs as it is. Its test runs tour.txt, a
# session through the four (with Java, .NET and Primes as libraries),
# stopping at the first error; repl-quiet runs quiet.txt with --quiet
# (check_quiet.py). Scripts are run by tools/ugly, where Primes.so is too.
if binding_dirs.has_key('python')
  ugly_repl = configure_file(input: 'repl.py', output: 'ugly-repl', configuration: {
      'PLUGIN_PATH': ':'.join(plugin_dirs),
      'PYTHON_BINDING': binding_dirs['python'],
      'HS_MODULES': hs_modules,
    })
endif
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
    suite: ['examples', 'jvm', 'clr', 'ghc'], depends: plugins + bindings + tools_depends)
  # --quiet shows only the results, and a blank line ends a Python block in a session.
  test('repl-quiet', pyinst, args: [files('check_quiet.py'), ugly_repl, files('quiet.txt')], env: test_env_base,
    suite: ['examples', 'jvm', 'clr'], depends: plugins + bindings)
endif
