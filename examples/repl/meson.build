# The REPL (repl.py): one prompt, seven languages, the last result shared.
# Meson writes it as ugly-repl with the build tree's paths in it, so
# build/examples/repl/ugly-repl runs as it is. Its test runs tour.txt, a
# session through all seven, stopping at the first error; repl-quiet runs
# quiet.txt with --quiet (check_quiet.py).
repl_conf = configuration_data({
  'PLUGIN_PATH': ':'.join(plugin_dirs),
  'PYTHON_BINDING': binding_dirs['python'],
  'GHC': test_plugins.contains('haskell') ? ghc.full_path() : 'ghc',
  'HS_PACKAGE_DB': test_plugins.contains('haskell') ? ugly_package_db : '',
})
ugly_repl = configure_file(input: 'repl.py', output: 'ugly-repl', configuration: repl_conf)

if relay_ok
  test('repl', pyinst, args: [ugly_repl, '--strict', files('tour.txt')], env: test_env_base,
    suite: ['examples', 'jvm', 'clr', 'ghc'],
    depends: plugins + bindings + (test_plugins.contains('haskell') ? ghc_module_depends : []))
  # --quiet shows only the results, and a blank line ends a Python block in a session.
  test('repl-quiet', pyinst, args: [files('check_quiet.py'), ugly_repl, files('quiet.txt')], env: test_env_base,
    suite: ['examples', 'jvm', 'clr', 'ghc'],
    depends: plugins + bindings + (test_plugins.contains('haskell') ? ghc_module_depends : []))
endif
