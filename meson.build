# UGLY (Ultimate Glue LaYer)
#
#   meson setup build
#   meson compile -C build
#   meson test -C build                        # the conformance suite, pairwise tests and examples
#   meson test -C build --suite conformance-lua    # against one plugin
#   meson test -C build --setup valgrind       # everything under valgrind
#
# Tests need no install step: tests/meson.build points UGLY_PLUGIN_PATH and
# each language's module path at the build and source trees.

project('ugly', 'c',
  version: '2.13.0',
  license: 'Apache-2.0',
  meson_version: '>= 0.61',
  default_options: [
    'c_std=gnu11',
    'warning_level=1',
    'buildtype=debugoptimized',
  ],
)

cc = meson.get_compiler('c')

# The core in src/, plugins in plugins/<lang>/, the conformance suite in
# tests/. Plugins are installed to, and searched for in, ugly_plugin_dir
# (UGLY_PLUGIN_PATH overrides it at runtime). Each plugin's meson.build
# appends its target to 'plugins', its build directory to 'plugin_dirs', and
# its name to 'test_plugins' (the conformance suite runs against each). A
# plugin with a binding (plugins/<lang>/binding/) adds it to 'bindings' and
# 'binding_dirs'.
ugly_plugin_dir = get_option('prefix') / get_option('libdir') / 'ugly' / 'plugins'
# Installed, a binding is loaded by its language's interpreter, which hasn't
# loaded libugly: the rpath finds it under any prefix (the bindings' own
# directories are in doc/install.md).
ugly_install_rpath = get_option('prefix') / get_option('libdir')
plugins = []
plugin_dirs = []
test_plugins = ['mock']
bindings = []          # each language's binding (ugly module), and its build directory
binding_dirs = {}

subdir('src')
subdir('plugins/mock')
subdir('plugins/lua')
subdir('plugins/python')
subdir('plugins/js')
subdir('plugins/perl5')
subdir('plugins/java')
subdir('plugins/dotnet')
subdir('plugins/haskell')
subdir('tests')
subdir('tools')
subdir('examples')


# meson test --setup valgrind: every test under valgrind memcheck.
#
# A test fails, via valgrind's exit status, on any memory error (invalid
# reads/writes, uninitialised values) and on any definite, indirect or
# possible leak. "Still reachable" memory is allowed: a plugin may keep
# process-wide state that outlives every language handle (CPython is never
# finalized). The tests therefore delete everything they create.
#
# --keep-debuginfo keeps stack traces readable for plugins that have been
# dlclose()d. tests/valgrind.supp suppresses only CPython's live objects
# reported as "possibly lost" (Python is never finalized); see that file. The
# JVM can't run under valgrind (it uses SIGSEGV on purpose), so suite 'jvm'
# (anything that starts it) is left out; the Java plugin's checks are -Xcheck:jni
# (UGLY_JAVA_CHECK) and the JVM's own. The same goes for the CLR, suite 'clr'.
#
# GHC's RTS reserves 1 TB of address space at startup, and --track-origins
# doesn't get through that (a Haskell "main = print 1" doesn't finish), so
# suite 'ghc' (anything that starts the RTS) has its own setup, the same
# without origins: meson test --setup valgrindghc --suite ghc --no-suite jvm
# --no-suite clr (an explicit --suite overrides the setup's exclusions, and
# Haskell's pairs with Java and C# are in 'ghc' too). The RTS's scheduler
# synchronizes in ways helgrind doesn't model, so 'ghc' is left out of
# helgrind. Suite 'bash' (the bash builtin's test) is left out of all three:
# its script runs sed, mktemp and the like, which valgrind traces and which
# leak on their own, bash's parser leaks, and a subshell's CPython leaks the
# locks it replaces after a fork.
valgrind = find_program('valgrind', required: false)
if valgrind.found()
  # --trace-children: a test whose program ghc builds runs through env
  # (Meson 0.61's test() takes no custom target), and is checked past the exec.
  memcheck = [valgrind,
    '--trace-children=yes',
    '--error-exitcode=99',
    '--leak-check=full',
    '--errors-for-leak-kinds=definite,indirect,possible',
    '--num-callers=30',
    '--keep-debuginfo=yes',
    '--suppressions=' + (meson.project_source_root() / 'tests' / 'valgrind.supp'),
  ]
  # Valgrind runs one thread at a time: rt-race's readers spin, so it runs fewer rounds there.
  # And the attach tests' host doesn't finalize its Python: CPython 3.12's Py_FinalizeEx leaks blocks of its own.
  valgrind_env = {'UGLY_TEST_RACE_ROUNDS': '200', 'UGLY_TEST_KEEP_PYTHON': '1'}
  add_test_setup('valgrind',
    exe_wrapper: memcheck + ['--track-origins=yes'],
    exclude_suites: ['jvm', 'clr', 'ghc', 'haproxy', 'bash'],
    timeout_multiplier: 10,
    env: valgrind_env,
  )
  add_test_setup('valgrindghc',
    exe_wrapper: memcheck + ['--suppressions=' + (meson.project_source_root() / 'tests' / 'valgrind-ghc.supp')],
    exclude_suites: ['jvm', 'clr', 'haproxy', 'bash'],
    timeout_multiplier: 10,
    env: valgrind_env,
  )
  # Data races, on the threads group: meson test --setup helgrind threads-mock threads-lua ...
  add_test_setup('helgrind',
    exe_wrapper: [valgrind, '--tool=helgrind', '--error-exitcode=99', '--num-callers=30',
      '--suppressions=' + (meson.project_source_root() / 'tests' / 'helgrind.supp')],
    exclude_suites: ['jvm', 'clr', 'ghc', 'haproxy', 'bash'],
    timeout_multiplier: 10,
    env: valgrind_env,
  )
endif
