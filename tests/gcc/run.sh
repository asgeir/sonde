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
    status=0
    ctest --test-dir /build -j "$(nproc)" --output-on-failure || status=$?
    if [ "$status" != 0 ]; then
        # The stall tests crashed once, and failed on timing once, on CI only. Run them under
        # gdb, several times, with the machine busy, in both threading modes, and keep any
        # crash's backtrace: the log of a crash shows nothing else.
        stalls='Threading.AnOngoingStall*:FreezeTest.*'
        for busy in 1 2 3 4; do sh -c 'while :; do :; done' & done
        for round in 1 2 3 4 5; do
            for threaded in 0 1; do
                log=/build/stalls-$round-$threaded.log
                SONDE_THREADED=$threaded gdb -batch -q -ex run -ex 'thread apply all bt 40' \
                    --args /build/tests/sonde_core_tests --gtest_filter="$stalls" > "$log" 2>&1 || true
                if grep -q 'SIGSEGV\|SIGBUS\|SIGABRT' "$log"; then
                    echo "=== round $round, SONDE_THREADED=$threaded: a crash"
                    grep -A60 'received signal' "$log" | head -80
                fi
            done
        done
        kill $(jobs -p) 2>/dev/null || true
    fi
    exit $status
fi
