#!/bin/sh
# Build the standalone simulation with the C++ toolchain and system libraries.
set -eu

output=tmp/native-game
usage() { printf '%s\n' 'Usage: native/build.sh [--output DIRECTORY]'; }
case $# in
    0) ;;
    1) case "$1" in
           -h|--help) usage; exit 0 ;;
           --output=?*) output=${1#--output=} ;;
           *) usage >&2; exit 2 ;;
       esac ;;
    2) if [ "$1" != --output ] || [ -z "$2" ]; then
           usage >&2
           exit 2
       fi
       output=$2 ;;
    *) usage >&2; exit 2 ;;
esac

native=$(CDPATH='' cd -- "$(dirname -- "$0")" && pwd)
mkdir -p -- "$output"
output=$(CDPATH='' cd -- "$output" && pwd)
stage=$(mktemp -d "$output/.build.XXXXXX")
trap 'rm -rf -- "$stage"' EXIT
trap 'exit 1' HUP INT TERM

compile() {
    "${CXX:-clang++}" -std=c++17 -O3 -Wall -Wextra -Werror \
        -fno-fast-math -ffp-contract=off -I "$native/../core/native_kernels" "$@"
}

set --
for source in "$native"/src/*.cpp; do
    if [ "$source" = "$native/src/main.cpp" ]; then continue; fi
    name=${source##*/}
    object="$stage/${name%.cpp}.o"
    compile -c "$source" -o "$object"
    set -- "$@" "$object"
done
"${AR:-ar}" rcs "$stage/libcoc-world.a" "$@"

set --
if [ "$(uname -s)" != Darwin ]; then set -- -lcrypto; fi
compile -c "$native/src/main.cpp" -o "$stage/main.o"
"${CXX:-clang++}" "$stage/main.o" "$stage/libcoc-world.a" -lz "$@" -o "$stage/coc-native"
mv -- "$stage/libcoc-world.a" "$stage/coc-native" "$output/"
