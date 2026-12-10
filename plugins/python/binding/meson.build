# The Python binding: python.c again, as the extension module "ugly", for
# import ugly from a plain python3 process. Built as an extension module
# (no libpython link): its Python symbols come from the host interpreter
# (a second CPython in the process would be fatal).

# Installed in the site directory inside the prefix that this Python
# searches (site_dir.py), unless python.platlibdir names one.
python_site_dir = get_option('python.platlibdir')
if python_site_dir == ''
  python_site_dir = get_option('prefix') / run_command(pyinst, files('site_dir.py'), get_option('prefix'),
    check: true).stdout().strip()
endif

python_binding = pyinst.extension_module('ugly',
  '../python.c',
  c_args: '-DUGLY_BINDING',
  dependencies: [ugly_dep, pyinst.dependency(embed: false)],
  install: true,
  install_dir: python_site_dir,
  install_rpath: ugly_install_rpath,
)
binding_dirs += { 'python': meson.current_build_dir() }
bindings += python_binding
