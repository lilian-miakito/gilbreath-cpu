# Sourced by the CPU build and by the independent upstream oracle build.
: "${CC:=cc}" "${CXX:=c++}" "${AR:=ar}" "${JOBS:=8}" "${CPU_FLAGS:=-march=native}"

extract_primesieve() {
    if command -v sha256sum >/dev/null 2>&1; then
        sha256sum -c vendor/SHA256SUMS
    else
        shasum -a 256 -c vendor/SHA256SUMS
    fi
    mkdir -p "$1"
    tar -xzf vendor/primesieve-12.18.tar.gz -C "$1" \
        primesieve-12.18/src primesieve-12.18/include
}

compile_primesieve() {
    libroot=$1/primesieve-12.18
    objdir=$1/obj
    mkdir -p "$objdir"
    export libroot objdir CXX CPU_FLAGS
    find "$libroot/src" -maxdepth 1 -name '*.cpp' -print0 |
        xargs -0 -n1 -P "$JOBS" sh -ec '
            f=$1
            name=${f##*/}
            "$CXX" -std=c++17 -O3 -DNDEBUG $CPU_FLAGS -I"$libroot/include" -I"$libroot/src" \
                -c "$f" -o "$objdir/${name%.cpp}.o"
        ' _
    "$AR" rcs "$1/libprimesieve.a" "$objdir"/*.o
}

build_verifier() {
    extract_primesieve "$1"
    cp -R vendor/cpu-sieve/. "$1/primesieve-12.18/"
    cp "$2" "$1/primesieve-12.18/src/cpu_profile.hpp"
    compile_primesieve "$1"
    "$CC" -std=gnu11 -O3 $CPU_FLAGS -c src/replay.c -o "$1/replay.o"
    "$CXX" -std=c++17 -O3 $CPU_FLAGS -pthread -I"$libroot/include" -I"$libroot/src" \
        src/main.cpp "$1/replay.o" "$1/libprimesieve.a" -lm -o "$1/gilbreath-cpu"
}
