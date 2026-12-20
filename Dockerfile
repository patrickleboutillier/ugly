# UGLY with every language, built and tested: a place to try it.
#
#   docker build -t ugly .
#   docker run --rm -it ugly                       # a shell; start in docker/hello/
#   docker run --rm -it -v "$PWD":/work -w /work ugly python3 script.py
#
# doc/docker.md is the guide to it.
#
# The packages are the ones CI installs (.github/workflows/ci.yml), with the
# JDK and the .NET SDK from Ubuntu instead of the runners' own. UGLY is
# installed in /usr/local (meson install, with libdir lib), where each
# language finds it, and the build tree stays in /opt/ugly/build, to work
# on UGLY itself. Building it downloads QuickJS and music-diatonic,
# checksummed (subprojects/*.wrap).

FROM ubuntu:24.04

LABEL org.opencontainers.image.source=https://github.com/patrickleboutillier/ugly \
      org.opencontainers.image.description="UGLY with every language, built and tested" \
      org.opencontainers.image.licenses=Apache-2.0

RUN apt-get update \
 && DEBIAN_FRONTEND=noninteractive apt-get install -y --no-install-recommends \
      ca-certificates meson ninja-build gcc g++ libc6-dev pkg-config \
      liblua5.4-dev lua5.4 python3-dev perl libperl-dev \
      openjdk-21-jdk-headless dotnet-sdk-10.0 ghc haproxy bash-builtins \
 && rm -rf /var/lib/apt/lists/*

ENV DOTNET_CLI_TELEMETRY_OPTOUT=1 DOTNET_NOLOGO=1

WORKDIR /opt/ugly
COPY . .

# Every language is required: a missing one fails the build, as do the tests.
RUN meson setup build --libdir=lib \
      -Dlua=enabled -Dpython=enabled -Djs=enabled -Dperl5=enabled -Djava=enabled \
      -Ddotnet=enabled -Dhaskell=enabled \
 && meson compile -C build \
 && meson test -C build --print-errorlogs \
 && meson install -C build \
 && ldconfig

# Installed in /usr/local, Python's ugly, Lua's, Perl's and the plugins are
# where their languages look (doc/install.md). What else a language needs:
#   Java's ugly.jar (libugly_jni.so is beside it)   CLASSPATH
#   Haskell's package    GHC_PACKAGE_PATH (the trailing colon keeps GHC's own)
# qjs imports its binding by path, /usr/local/lib/ugly/js/ugly.so, and a C#
# project references /usr/local/lib/ugly/plugins/Ugly.dll.
# Each module path ends with the current directory ("."), so that a module
# beside your program is found when another language imports it: an
# embedded Python or Perl doesn't look there (Lua's default path, and the
# class path, do).
ENV PYTHONPATH=. \
    PYTHONDONTWRITEBYTECODE=1 \
    PERL5LIB=. \
    CLASSPATH=/usr/local/lib/ugly/plugins/ugly.jar:. \
    UGLY_JS_PATH=. \
    UGLY_DOTNET_PATH=. \
    UGLY_HASKELL_PATH=. \
    GHC_PACKAGE_PATH=/usr/local/lib/ugly/haskell/package.db:

# The hello programs run in that environment, and print what they say they do.
RUN docker/check.sh

CMD ["bash"]
