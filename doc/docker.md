# The Docker image

One image with every language built: Lua, Python, JavaScript, Perl, Java,
C# and Haskell, each able to use the others. It's the quickest way to try
UGLY, and the only built form of it: releases are otherwise source
tarballs, because the Python and Perl plugins are tied to the exact
interpreter they're built against.

```sh
docker run --rm -it ghcr.io/patrickleboutillier/ugly    # a shell in /opt/ugly
```

## What's in it

Ubuntu 24.04, with UGLY built from source, its test suite run while the
image was built (all but the two tests that need Lua 5.3, which isn't
there), and installed in `/usr/local`.

| Language | Version | Run with |
|---|---|---|
| Python | 3.12 | `python3` |
| Lua | 5.4 | `lua5.4` |
| Perl | 5.38 | `perl` |
| JavaScript | QuickJS 2026-06-04 | `qjs` |
| Java | OpenJDK 21 | `java`, `javac` |
| C# | .NET 10 SDK | `dotnet` |
| Haskell | GHC 9.4 | `ghc` |
| C | GCC 13 | `cc` |

HAProxy 2.8 is there too, for [examples/haproxy/](../examples/haproxy/).
Valgrind isn't. The image is 2.9 GB, most of it the JDK, the .NET SDK and
GHC.

## Tags

`ghcr.io/patrickleboutillier/ugly` is published with each release, tagged
with its version (`2.13.0`) and `latest`. 2.8.0 was the first. Master isn't
published: to try it, [build the image](#building-it) from a clone.

## The hello programs

[docker/hello/](../docker/hello/) has a short program in each language,
using two of the others:

```sh
cd docker/hello
python3 hello.py                # Python using Lua and Perl
lua5.4 hello.lua                # Lua using Python and JavaScript
perl hello.pl                   # Perl using Python and Java
qjs hello.js                    # JavaScript using Python and Lua
java Hello.java                 # Java using Python and Lua
dotnet run --project dotnet     # C# using Python and Lua
ghc -dynamic -threaded -package ugly Hello.hs && ./Hello    # Haskell using Python
```

Each prints what its comments say it does: the image's build runs them all
and compares their output ([docker/check.sh](../docker/check.sh)).

## The relay

All seven languages in one call: Python to Lua to JS to Perl to Java to C#
to Haskell and back to Python, each leg calling the next itself
([examples/relay/](../examples/relay/), shown in the
[README](../README.md#all-seven-at-once-the-relay)). The build tree has it
with its legs compiled (it uses the installed UGLY):

```sh
docker run --rm ghcr.io/patrickleboutillier/ugly python3 build/examples/relay/relay.py
```

## The REPL

One prompt for the four interpreted languages (Python, Lua, JS, Perl),
with the last result shared by all of them, and Java, .NET and Haskell
libraries a call away (`ugly.module("haskell", "Primes").primes` is a
lazy list that comes with it) ([examples/repl/](../examples/repl/), shown in the
[README](../README.md#one-prompt-for-the-scripting-languages-the-repl)). Run it with a
terminal:

```sh
docker run --rm -it ghcr.io/patrickleboutillier/ugly ugly-repl
```

Or run the tour, a session:
`ugly-repl examples/repl/tour.txt`. (Before 2.11 it was
`build/examples/repl/ugly-repl`.)

`ugly` runs a script of blocks, each in its own language
([scripts.md](scripts.md); `ugly tools/words.ugly`; a script of yours can start with
`#!/usr/local/bin/ugly` or `#!/usr/bin/env ugly`).

The image's shell has the bash builtin within reach ([bash.md](bash.md)):
`enable -f ug.so ug`, then `ug -n -m java.lang.Math java max 3 9`.

## Your own programs

Mount your directory and work there:

```sh
docker run --rm -it -v "$PWD":/work -w /work ghcr.io/patrickleboutillier/ugly
docker run --rm -v "$PWD":/work -w /work ghcr.io/patrickleboutillier/ugly python3 script.py
```

A module beside your program is found by every language, through its usual
search: `greet.py` is `ugly.module("python", "greet")` from Lua, `Greet.pm`
is `ugly.module("perl5", "Greet")`, `greet.js` is `ugly.module("js",
"greet")`, and a C# assembly or a Haskell module library in the directory
is found the same way. The image puts `.` on each language's path, so this
is the directory you run in (`-w`).

The 2.8.0 image predates that: a Python or Perl module beside your program
isn't found when another language imports it. Give it the paths the
2.8.1 to 2.10 images have:

```sh
docker run --rm -it -v "$PWD":/work -w /work \
  -e PYTHONPATH=/opt/ugly/build/plugins/python/binding:. \
  -e PERL5LIB=/opt/ugly/plugins/perl5/binding/lib:/opt/ugly/build/plugins/perl5/binding:. \
  -e UGLY_JS_PATH=. -e UGLY_DOTNET_PATH=. -e UGLY_HASKELL_PATH=. \
  ghcr.io/patrickleboutillier/ugly:2.8.0
```

What each language needs beyond that:

- **Python, Lua, Perl**: nothing. `import ugly`, `require "ugly"`, `use
  Ugly`.
- **JavaScript**: `qjs` imports its binding by file name:
  `import * as ugly from "/usr/local/lib/ugly/js/ugly.so"` (before 2.11,
  `/opt/ugly/build/plugins/js/binding/ugly.so`).
- **Java**: `ugly.jar` and `.` are the class path, so `java Main.java` or
  `javac Main.java && java Main` both work.
- **C#**: a project references `Ugly.dll` by its path, as
  [docker/hello/dotnet/hello.csproj](../docker/hello/dotnet/hello.csproj)
  does:

  ```xml
  <Reference Include="Ugly">
    <HintPath>/usr/local/lib/ugly/plugins/Ugly.dll</HintPath>
  </Reference>
  ```

  C# reached from another language is a class library on the module path
  (the current directory, or `ugly.configure("dotnet", path=[...])`); a
  NuGet package is a `dotnet publish` away
  ([Using a NuGet package](languages/dotnet.md#using-a-nuget-package)).
- **Haskell**: `ghc -dynamic -threaded -package ugly Main.hs`; the package
  is found through `GHC_PACKAGE_PATH`.
- **C**: `cc main.c $(pkg-config --cflags --libs ugly)`.

The container runs as root, so what it writes in your directory (`bin/`,
`obj/`, a compiled program) belongs to root. To keep it yours, run as
yourself, with a home the tools can write to:

```sh
docker run --rm -it --user "$(id -u):$(id -g)" -e HOME=/tmp -v "$PWD":/work -w /work ghcr.io/patrickleboutillier/ugly
```

## Building on it

The image is a base like any other:

```dockerfile
FROM ghcr.io/patrickleboutillier/ugly:2.13.0
WORKDIR /app
COPY . .
CMD ["python3", "app.py"]
```

## How it finds UGLY

UGLY is installed in `/usr/local` (`meson install`, with `--libdir=lib`,
[install.md](install.md)), so Python's `ugly`, Lua's, Perl's, the plugins,
libugly, `qjs`, `ugly-repl` and `ugly` are where their languages and the shell
look. The environment adds what isn't found by default, and the current
directory:

| Variable | Points | At |
|---|---|---|
| `CLASSPATH` | Java | `/usr/local/lib/ugly/plugins/ugly.jar` (its native library is beside it), then `.` |
| `GHC_PACKAGE_PATH` | GHC | the `ugly` package, then GHC's own |
| `PYTHONPATH`, `PERL5LIB` | Python, Perl | `.` |
| `UGLY_JS_PATH`, `UGLY_DOTNET_PATH`, `UGLY_HASKELL_PATH` | the JS, .NET and Haskell plugins | `.` |

The [Dockerfile](../Dockerfile) sets them. Each language's guide in
[languages/](languages/) says what the same thing takes outside the image.
Images before 2.11 installed nothing, and pointed each language at the
build tree instead.

The source is in `/opt/ugly` and the build tree in `/opt/ugly/build`, so
it's a whole development tree as well: `meson compile -C build` and `meson
test -C build` work in `/opt/ugly` (`meson install -C build` puts the
result in `/usr/local`).

## Building it

From a clone, at the top:

```sh
docker build -t ugly .
docker run --rm -it ugly
```

It takes about two minutes once the packages are downloaded. The build
downloads QuickJS and music-diatonic (Hackage), each checked against the
checksum in `subprojects/*.wrap`. It fails if any language doesn't build,
if a test fails, or if a hello program, the relay, the REPL, a script or
a C host, run against the install, prints
something other than what [docker/check.sh](../docker/check.sh) expects,
so an image that builds is one where all of this works.

## How it's built and published

[.github/workflows/docker.yml](../.github/workflows/docker.yml) builds the
image for every pull request and push to master that CI runs on (all but
documentation): the image is the test of `meson install`. Pushing a release tag `vX.Y.Z`
builds it from that tag and pushes it as `X.Y.Z` and `latest`;
`gh workflow run docker.yml` is a dry run, built and not pushed. The
release steps are in [history.md](history.md).
