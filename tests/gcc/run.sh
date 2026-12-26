#!/bin/sh
# The gcc image's command (tests/gcc/Dockerfile): configures /build from the checkout at /src,
# optimised, builds everything, and with "test" (the default) runs the unit tests.
set -e
what=${1:-test}
case $what in
    build|test) ;;
    *) echo "usage: sonde-gcc [build|test]" >&2; exit 2 ;;
esac
gcc --version | head -n 1
cmake -S /src -B /build -G Ninja -DCMAKE_BUILD_TYPE=RelWithDebInfo
cmake --build /build
if [ "$what" = test ]; then
    ulimit -c 0 # some tests crash a program on purpose
    ctest --test-dir /build -j "$(nproc)" --output-on-failure
fi
