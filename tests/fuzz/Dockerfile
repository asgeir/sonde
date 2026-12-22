# Builds Sonde's libFuzzer targets with clang, AddressSanitizer and
# UndefinedBehaviorSanitizer. Used by tests/fuzz/run.py.

FROM debian:trixie

RUN apt-get update && apt-get install -y --no-install-recommends \
        cmake ninja-build clang libclang-rt-dev llvm qt6-base-dev \
    && rm -rf /var/lib/apt/lists/*

RUN useradd --create-home --uid 1000 fuzz
USER fuzz
WORKDIR /home/fuzz
ENV LANG=C.UTF-8 QT_QPA_PLATFORM=offscreen ASAN_SYMBOLIZER_PATH=/usr/bin/llvm-symbolizer

COPY --chown=fuzz:fuzz . /home/fuzz/sonde
RUN CC=clang CXX=clang++ cmake -S sonde -B build -G Ninja -DCMAKE_BUILD_TYPE=RelWithDebInfo \
        -DSONDE_BUILD_FUZZERS=ON -DSONDE_BUILD_GUI=OFF -DSONDE_BUILD_BRIDGE=OFF \
        -DSONDE_BUILD_EXAMPLES=OFF -DSONDE_BUILD_TESTS=OFF -DSONDE_BUILD_CLI=OFF \
    && cmake --build build
