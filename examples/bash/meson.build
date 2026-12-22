# The bash builtin ug (ug_builtin.c): bash calls into any language, built
# when bash's headers for loadable builtins are installed (Debian and
# Ubuntu: bash-builtins, whose bash.pc names them). Installed as
# <libdir>/bash/ug.so: bash looks for `enable -f ug.so ug` along
# BASH_LOADABLES_PATH, which has /usr/local/lib/bash and /usr/lib/bash by
# default. Its test runs test.sh, which checks the builtin's output.
bash_dep = dependency('bash', required: false)
bash_exe = find_program('bash', required: false)
if bash_dep.found() and bash_exe.found()
  ugly_bash = shared_module('ug', 'ug_builtin.c', 'bash_plugin.c',
    name_prefix: '', name_suffix: 'so',
    install: true, install_dir: get_option('libdir') / 'bash', install_rpath: ugly_install_rpath,
    include_directories: include_directories(bash_dep.get_variable(pkgconfig: 'loadablesdir')),
    dependencies: [bash_dep, ugly_dep])
  bash_langs = ['python', 'lua', 'perl5', 'js']
  bash_ok = true
  foreach l : bash_langs
    bash_ok = bash_ok and test_plugins.contains(l)
  endforeach
  if bash_ok
    test('bash-builtin', bash_exe, args: [files('test.sh'), ugly_bash],
      env: test_env_base, suite: ['examples', 'bash'] + (test_plugins.contains('java') ? ['jvm'] : []),
      depends: plugins)
  endif
endif
