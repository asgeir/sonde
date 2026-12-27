#!/bin/sh
# Inside the TSan Qt image (design 0032), with a Sonde checkout at /sonde and the report
# directory at /out: builds Sonde with ThreadSanitizer in build-tsan/, the chaos test included,
# then runs the unit tests and the smoke test in both threading modes. tests/tsan/run.py starts
# this, and then the chaos test in a container of its own (design 0060). With SONDE_TSAN_TESTS
# set (run.py --tests), it runs only the unit tests whose names match that regular expression.
set -u
cd /sonde
export HOME=/tmp/home SONDE_BUILD_DIR=build-tsan SONDE_SMOKE_TIMEOUT=1800
mkdir -p "$HOME"

flags="-fsanitize=thread -O1 -fno-omit-frame-pointer"
# Through ccache when the image has it (design 0162), with its directory in the checkout,
# where CI keeps it between runs.
launcher=""
if command -v ccache > /dev/null; then
    export CCACHE_DIR=/sonde/build-tsan-ccache CCACHE_BASEDIR=/sonde CCACHE_MAXSIZE=2G
    launcher="-DCMAKE_C_COMPILER_LAUNCHER=ccache -DCMAKE_CXX_COMPILER_LAUNCHER=ccache"
    ccache --zero-stats > /dev/null
fi
# Qt's moc and qmlcachegen are instrumented too, and run during the build: their reports
# are Qt's, not Sonde's.
TSAN_OPTIONS=report_bugs=0 cmake -S . -B build-tsan -G Ninja -DCMAKE_BUILD_TYPE=Debug \
    -DCMAKE_C_FLAGS="$flags" -DCMAKE_CXX_FLAGS="$flags" \
    -DCMAKE_EXE_LINKER_FLAGS=-fsanitize=thread -DCMAKE_SHARED_LINKER_FLAGS=-fsanitize=thread \
    -DSONDE_TEST_TIMEOUT=600 -DSONDE_BUILD_CHAOS=ON $launcher || exit 1
TSAN_OPTIONS=report_bugs=0 cmake --build build-tsan || exit 1
if [ -n "$launcher" ]; then
    ccache --show-stats | grep -iE "hits|misses" | head -4
fi

# From here every process writes its reports to a file of its own, /out/tsan.<pid>,
# including the applications the smoke test starts, whose output nobody reads. tsan.supp
# holds the races in Qt itself that it reports (see there).
export TSAN_OPTIONS="log_path=/out/tsan:halt_on_error=0:second_deadlock_stack=1:history_size=4:suppressions=/sonde/tests/tsan/tsan.supp"
if [ -n "${SONDE_TSAN_TESTS:-}" ]; then
    # A pattern that matches nothing is a mistake, not a pass.
    QT_QPA_PLATFORM=offscreen ctest --test-dir build-tsan --output-on-failure --no-tests=error \
        -j "$(nproc)" -R "$SONDE_TSAN_TESTS"
    exit $?
fi
status=0
# Each runs even when an earlier one failed, so one run lists every race it finds.
# The two smoke tests side by side, as the pre-push hook runs them (design 0162).
for command in unit smoke-both; do
    python3 tools/check.py $command || status=1
done
exit $status
