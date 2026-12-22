# Installing UGLY

```sh
meson setup build                  # --prefix=/usr/local is the default
meson compile -C build
meson test -C build                # optional: needs no install
sudo meson install -C build
sudo ldconfig                      # so the loader finds the new libugly
```

Under `/usr/local` (or `/usr`) that's all: every language finds UGLY where
it looks by default. Under another prefix (`--prefix=$HOME/.local`, say),
`meson install` needs no root, and each language is told where to look
([below](#another-prefix)).

Debian and Ubuntu's `libdir` is `lib/x86_64-linux-gnu` (or your
architecture's). `--libdir=lib` gives shorter paths, which the
[Docker image](docker.md) uses; the paths below say `<libdir>` for either.

## What goes where

| What | Installed in | Found by |
|---|---|---|
| `libugly.so.2`, `ugly.pc` | `<libdir>`, `<libdir>/pkgconfig` | the dynamic loader (after `ldconfig`); `pkg-config ugly` |
| `ugly.h`, `ugly_plugin.h` | `<prefix>/include` | `pkg-config --cflags ugly` |
| the plugins (`ugly_<lang>.so`), with Java's `ugly.jar` and `libugly_jni.so`, .NET's `Ugly.dll` and `Ugly.runtimeconfig.json`, Haskell's libraries (`libugly_hs.so`, `libugly_rts.so`) | `<libdir>/ugly/plugins` | libugly itself, after `UGLY_PLUGIN_PATH` |
| Python's `ugly` | the site directory inside the prefix that this Python searches: `lib/python3.X/dist-packages` under `/usr/local` on Debian | `import ugly` |
| Lua's `ugly` | `<prefix>/lib/lua/5.4` (and `5.3`) | `require "ugly"` (Lua's default `package.cpath`) |
| Perl's `Ugly` | perl's site arch directory inside the prefix (`lib/x86_64-linux-gnu/perl/5.38.2` under `/usr/local`) | `use Ugly` |
| JS's `ugly.so` | `<libdir>/ugly/js/ugly.so` | its path: `import * as ugly from "<libdir>/ugly/js/ugly.so"` |
| `qjs` | `<prefix>/bin` | `PATH` |
| Haskell's package `ugly` | `<libdir>/ugly/haskell/package.db` | `-package-db` (or `GHC_PACKAGE_PATH`) |
| `ugly-repl` | `<prefix>/bin` | `PATH` |
| `ug.so`, the bash builtin (when bash's headers are there: `bash-builtins`) | `<libdir>/bash` | `enable -f ug.so ug`: bash's `BASH_LOADABLES_PATH`, which has `/usr/local/lib/bash` and `/usr/lib/bash` by default ([bash.md](bash.md)) |
| `Primes.so`, the Haskell library that comes with `ugly-repl` | `<libdir>/ugly/haskell/modules` | `ugly-repl` and `ugly` put it on Haskell's path |
| `ugly` (runs a script of blocks; a C program) | `<prefix>/bin` | `PATH`, or a script's first line |

Notes on some of them:

- **Java** needs only `ugly.jar` on the class path: `ugly.Foreign` loads
  `libugly_jni.so` from beside the jar (`-Dugly.library=<path>` names
  another, and `java.library.path` is the last resort):

  ```sh
  java -cp /usr/local/lib/x86_64-linux-gnu/ugly/plugins/ugly.jar:. Main.java
  ```

- **C#**: a project references `Ugly.dll` from the plugin directory, by
  its path ([languages/dotnet.md](languages/dotnet.md)). It finds
  `libugly.so.2` through the loader, so after `ldconfig`.
- **JS**: QuickJS's C API changes between releases, so the binding works
  only with the `qjs` of the release it was built with. Built from the
  QuickJS subproject (the usual case), that `qjs` is installed too, and
  ahead of another `qjs` on your `PATH` (a distribution's) under
  `/usr/local`. Built against a QuickJS found by pkg-config, use that
  release's `qjs`.
- **Haskell**: `ghc -dynamic -threaded -package-db <libdir>/ugly/haskell/package.db -package ugly Main.hs`.
- **C**: `cc main.c $(pkg-config --cflags --libs ugly)`.
- **ugly-repl** has the installed paths in it: the Python binding's
  directory, and the directory of `Primes.so`, which it puts on the
  Haskell plugin's module path (`ugly.module("haskell", "Primes")`).
- **ugly** runs a script of blocks (`ugly script.ugly`; [scripts.md](scripts.md) is
  its guide), with nothing to set up. A script's first line names it:
  `#!/usr/bin/ugly` with `--prefix=/usr`, `#!/usr/local/bin/ugly` with the
  default, or `#!/usr/bin/env ugly` for either. It is a C program that
  links libugly alone: a language is loaded only when a script has a
  block of it, so it needs no Python unless the script does.

Meson warns at setup that "Python files installed by Meson might not be
found by python interpreter": that's about its own default directory,
which UGLY doesn't use. `-Dpython.platlibdir=<dir>` names the directory
for Python's `ugly` yourself.

## Another prefix

Installed elsewhere, each language is pointed at its part, as a build tree
would be:

| Language | Set |
|---|---|
| Python | `PYTHONPATH=<prefix>/lib/python3.X/site-packages` |
| Lua | `LUA_CPATH='<prefix>/lib/lua/5.4/?.so;;'` |
| Perl | `PERL5LIB=<prefix>/lib/<arch>/perl/<version>` (`meson install` prints it) |
| Java | the class path only, as above |
| C#, C | `LD_LIBRARY_PATH=<libdir>` (C can link with `-Wl,-rpath,<libdir>` instead) |
| Haskell | `-package-db`, as above |
| JS, `ugly`, `ugly-repl` | `PATH=<prefix>/bin:$PATH`; JS imports the binding by its path, as above |

libugly looks for plugins in the plugin directory of the prefix it was
built for, so nothing else needs setting. The bindings have an rpath to
`<libdir>`, so their interpreters find libugly without `LD_LIBRARY_PATH`.

## Uninstalling

`sudo ninja -C build uninstall` removes what `meson install` installed,
except the Haskell package (`<libdir>/ugly/haskell/package.db` and
`import`), which an install script wrote.

## Updating a build tree from before 2.11

The QuickJS subproject's build file changed (it installs `qjs`), and a
subproject already unpacked keeps its old one until `meson subprojects
update --reset quickjs`.
