# The Lua binding for one Lua version (binding_lua_version, set by
# ../meson.build); the 5.3 and 5.4 directories hold the same file.

lua_binding = shared_module('ugly',
  '../../lua.c',
  name_prefix: '',
  c_args: '-DUGLY_BINDING',
  dependencies: [ugly_dep, binding_lua_dep.partial_dependency(compile_args: true, includes: true)],
  install: true,
  # <prefix>/lib/lua/<version>: on Lua's default cpath when the prefix is
  # /usr/local or /usr. (pkg-config's INSTALL_CMOD is the system's, outside
  # the prefix.)
  install_dir: get_option('prefix') / 'lib' / 'lua' / binding_lua_version,
  install_rpath: ugly_install_rpath,
)
binding_dirs += { 'lua' + binding_lua_version: meson.current_build_dir() }
bindings += lua_binding
