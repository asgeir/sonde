# The chaos test's image (design 0029): Sonde built with SONDE_BUILD_CHAOS against Debian's
# Qt 6.8. Used by tests/chaos/run.py, which runs each container locked down and disposable.
#
#   SANITIZER=none     a plain build (every CI run)
#   SANITIZER=address  AddressSanitizer and UndefinedBehaviorSanitizer (nightly)
#
# ThreadSanitizer runs in the TSan workflow's image, against a Qt built with it
# (tests/tsan/run.py, design 0060).

FROM debian:trixie

RUN apt-get update && apt-get install -y --no-install-recommends \
        cmake ninja-build g++ ca-certificates \
        qt6-base-dev qt6-declarative-dev \
        qml6-module-qtquick qml6-module-qtquick-window qml6-module-qtqml-workerscript \
        fontconfig fonts-dejavu-core \
    && rm -rf /var/lib/apt/lists/*

RUN useradd --create-home --uid 1000 chaos
USER chaos
WORKDIR /home/chaos

ARG SANITIZER=none
COPY --chown=chaos:chaos . /home/chaos/sonde
RUN case "$SANITIZER" in \
        address) flags="-fsanitize=address,undefined -fno-omit-frame-pointer -fno-sanitize-recover=undefined" ;; \
        *) flags="" ;; \
    esac \
    && cmake -S sonde -B build -G Ninja -DCMAKE_BUILD_TYPE=RelWithDebInfo \
        -DSONDE_BUILD_CHAOS=ON -DSONDE_BUILD_TESTS=OFF -DSONDE_BUILD_EXAMPLES=OFF \
        -DSONDE_BUILD_BRIDGE=OFF -DSONDE_INSTALL=OFF \
        -DCMAKE_CXX_FLAGS="$flags" -DCMAKE_EXE_LINKER_FLAGS="$flags" \
    && cmake --build build --target sonde_chaos_tests \
    && cp sonde/tests/chaos/run-in-container.sh /home/chaos/run-in-container.sh

# The marker sonde_chaos_tests checks: without it, it refuses to run.
ENV LANG=C.UTF-8 QT_QPA_PLATFORM=offscreen SONDE_CHAOS_CONTAINER=1 SONDE_CHAOS_OUT=/out \
    ASAN_OPTIONS=detect_leaks=0:abort_on_error=1 UBSAN_OPTIONS=print_stacktrace=1 \
    QT_NO_GLIB=1
ENTRYPOINT ["sh", "/home/chaos/run-in-container.sh"]
