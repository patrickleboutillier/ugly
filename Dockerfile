# UGLY with every language, built and tested: a place to try it.
#
#   docker build -t ugly .
#   docker run --rm -it ugly                       # a shell; start in docker/hello/
#   docker run --rm -it -v "$PWD":/work -w /work ugly python3 script.py
#
# doc/docker.md is the guide to it.
#
# The packages are the ones CI installs (.github/workflows/ci.yml), with the
# JDK and the .NET SDK from Ubuntu instead of the runners' own. The image
# keeps the build tree, in /opt/ugly/build, and points each language at it:
# nothing is installed (TODO.md, "Install layout"). Building it downloads
# QuickJS and music-diatonic, checksummed (subprojects/*.wrap).

FROM ubuntu:24.04

LABEL org.opencontainers.image.source=https://github.com/patrickleboutillier/ugly \
      org.opencontainers.image.description="UGLY with every language, built and tested" \
      org.opencontainers.image.licenses=Apache-2.0

RUN apt-get update \
 && DEBIAN_FRONTEND=noninteractive apt-get install -y --no-install-recommends \
      ca-certificates meson ninja-build gcc g++ libc6-dev pkg-config \
      liblua5.4-dev lua5.4 python3-dev perl libperl-dev \
      openjdk-21-jdk-headless dotnet-sdk-10.0 ghc haproxy \
 && rm -rf /var/lib/apt/lists/*

ENV DOTNET_CLI_TELEMETRY_OPTOUT=1 DOTNET_NOLOGO=1

WORKDIR /opt/ugly
COPY . .

# Every language is required: a missing one fails the build, as do the tests.
RUN meson setup build \
      -Dlua=enabled -Dpython=enabled -Djs=enabled -Dperl5=enabled -Djava=enabled \
      -Ddotnet=enabled -Dhaskell=enabled \
 && meson compile -C build \
 && meson test -C build --print-errorlogs \
 && ln -s /opt/ugly/build/subprojects/quickjs-*/qjs /usr/local/bin/qjs

# What each language needs to find UGLY in the build tree:
#   the plugins                      UGLY_PLUGIN_PATH
#   Python's ugly, Lua's, Perl's     PYTHONPATH, LUA_CPATH, PERL5LIB
#   Java's ugly.jar, libugly_jni.so  CLASSPATH, LD_LIBRARY_PATH (the JVM's java.library.path)
#   .NET's libugly.so.2              LD_LIBRARY_PATH (Ugly.dll is a project's reference)
#   Haskell's package                GHC_PACKAGE_PATH (the trailing colon keeps GHC's own)
# qjs imports its binding by path: /opt/ugly/build/plugins/js/binding/ugly.so.
# Each module path ends with the current directory ("."), so that a module
# beside your program is found when another language imports it: an
# embedded Python or Perl doesn't look there (Lua's default path, and the
# class path, do).
ENV B=/opt/ugly/build/plugins
ENV UGLY_PLUGIN_PATH=$B/lua:$B/python:$B/js:$B/perl5:$B/java:$B/dotnet:$B/haskell \
    PYTHONPATH=$B/python/binding:. \
    PYTHONDONTWRITEBYTECODE=1 \
    LUA_CPATH="$B/lua/binding/5.4/?.so;;" \
    PERL5LIB=/opt/ugly/plugins/perl5/binding/lib:$B/perl5/binding:. \
    CLASSPATH=$B/java/ugly.jar:. \
    UGLY_JS_PATH=. \
    UGLY_DOTNET_PATH=. \
    UGLY_HASKELL_PATH=. \
    LD_LIBRARY_PATH=/opt/ugly/build/src:$B/java/binding \
    GHC_PACKAGE_PATH=$B/haskell/package.db:

# The hello programs run in that environment, and print what they say they do.
RUN docker/check.sh

CMD ["bash"]
