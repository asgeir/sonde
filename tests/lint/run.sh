#!/bin/sh
# The lint image's command (tests/lint/Dockerfile): configures /build from the checkout at
# /src with clang, builds, and with "lint" (the default) runs clang-tidy as CI's lint job does.
set -e
what=${1:-lint}
case $what in
    build|lint) ;;
    *) echo "usage: sonde-lint [build|lint]" >&2; exit 2 ;;
esac
cmake -S /src -B /build -G Ninja -DCMAKE_BUILD_TYPE=Debug \
    -DSONDE_CLANG_TIDY="/usr/bin/clang-tidy-$LLVM_VERSION" \
    -DSONDE_RUN_CLANG_TIDY="/usr/bin/run-clang-tidy-$LLVM_VERSION"
cmake --build /build
if [ "$what" = lint ]; then
    cmake --build /build --target clang-tidy
fi
