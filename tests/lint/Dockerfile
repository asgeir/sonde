# CI's lint job on your own machine: Sonde built with clang 23 on Linux, then clang-tidy 23
# (design 0104). It catches what a Mac's pre-push doesn't: Linux-only code (#if Q_OS_LINUX)
# compiled by clang with Sonde's warnings, and the checks clang-tidy 23 has that an older
# one lacks. Against the newest Qt 6.12, as CI's lint job: with Debian's Qt 6.8, clang-tidy's
# analyzer reports a leak inside qobjectdefs.h's invokeMethod that CI never sees.
#
#   docker build -t sonde-lint tests/lint
#   docker run --rm -v "$PWD":/src:ro -v sonde-lint-build:/build sonde-lint
#
# The volume keeps the build and clang-tidy's cache of clean files between runs. Run it
# from the checkout's root. `docker run ... sonde-lint build` only builds.

FROM debian:trixie

ARG LLVM_VERSION=23
# QT_LATEST in .github/workflows/ci.yml; aqtinstall installs it, as install-qt-action does there.
ARG QT_SERIES=6.12
ARG AQTINSTALL_VERSION=3.3.0
# apt.llvm.org's signing key, checked against the fingerprint the site publishes, as CI does.
ARG LLVM_KEY_FINGERPRINT=6084F3CF814B57C1CF12EFD515CF4D18AF4F7421

RUN apt-get update && apt-get install -y --no-install-recommends \
        cmake ninja-build git ca-certificates wget gnupg python3 python3-venv \
        libgl-dev libegl-dev libxkbcommon-dev libfontconfig-dev libdbus-1-dev libglib2.0-dev \
    && rm -rf /var/lib/apt/lists/*

RUN set -e; \
    python3 -m venv /opt/aqt; \
    /opt/aqt/bin/pip install --quiet "aqtinstall==$AQTINSTALL_VERSION"; \
    case $(uname -m) in \
        aarch64) host=linux_arm64; arch=linux_gcc_arm64 ;; \
        *) host=linux; arch=linux_gcc_64 ;; \
    esac; \
    version=$(/opt/aqt/bin/aqt list-qt "$host" desktop --spec "$QT_SERIES" --latest-version); \
    /opt/aqt/bin/aqt install-qt --outputdir /opt/qt "$host" desktop "$version" "$arch"; \
    ln -s /opt/qt/"$version"/*/ /opt/qt/current; \
    test -f /opt/qt/current/lib/cmake/Qt6/Qt6Config.cmake; \
    rm -rf /opt/aqt /root/.cache

RUN set -e; \
    key=/tmp/llvm-snapshot.gpg.key; \
    wget -qO "$key" https://apt.llvm.org/llvm-snapshot.gpg.key; \
    keys=$(gpg --show-keys --with-colons "$key" | grep -c '^pub:'); \
    fingerprint=$(gpg --show-keys --with-colons "$key" | awk -F: '$1 == "fpr" { print $10; exit }'); \
    if [ "$keys" != 1 ] || [ "$fingerprint" != "$LLVM_KEY_FINGERPRINT" ]; then \
        echo "apt.llvm.org's key is not the one expected ($keys key(s), $fingerprint)"; exit 1; \
    fi; \
    gpg --dearmor < "$key" > /usr/share/keyrings/apt.llvm.org.gpg; \
    rm "$key"; \
    echo "deb [signed-by=/usr/share/keyrings/apt.llvm.org.gpg] http://apt.llvm.org/trixie/ llvm-toolchain-trixie-$LLVM_VERSION main" \
        > /etc/apt/sources.list.d/llvm.list; \
    apt-get update; \
    apt-get install -y --no-install-recommends "clang-$LLVM_VERSION" "clang-tidy-$LLVM_VERSION"; \
    rm -rf /var/lib/apt/lists/*

ENV LLVM_VERSION=$LLVM_VERSION \
    CC=clang-$LLVM_VERSION \
    CXX=clang++-$LLVM_VERSION \
    CMAKE_PREFIX_PATH=/opt/qt/current \
    LANG=C.UTF-8 \
    QT_QPA_PLATFORM=offscreen

COPY run.sh /usr/local/bin/sonde-lint
ENTRYPOINT ["/usr/local/bin/sonde-lint"]
CMD ["lint"]
