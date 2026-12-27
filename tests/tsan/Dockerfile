# syntax=docker/dockerfile:1
# Qt 6.8 built with ThreadSanitizer, for Sonde's weekly TSan run (design 0032). Built and
# published by .github/workflows/tsan-image.yml as ghcr.io/asgeir/sonde-tsan-qt; used by
# tests/tsan/run.py, which mounts a Sonde checkout and builds and tests it in the image.
#
# Only qtbase, qtshadertools (qtdeclarative needs its qsb) and qtdeclarative, trimmed of
# what Sonde doesn't use and of libraries that start threads TSan can't see (GLib, D-Bus,
# Mesa). Qt's own tools are instrumented too, and run while Qt builds: their reports are
# Qt's, so the build ignores them (report_bugs=0).
#
# Building this needs vm.mmap_rnd_bits=28 or lower on the Docker host, as running TSan
# programs does (see tests/tsan/run.py).

ARG QT_VERSION=6.8.5

FROM debian:trixie AS toolchain
RUN apt-get update && apt-get install -y --no-install-recommends \
        clang libclang-rt-19-dev llvm cmake ninja-build python3 git ca-certificates curl xz-utils \
        libfontconfig-dev libfreetype-dev libicu-dev \
        fontconfig fonts-dejavu-core \
    && rm -rf /var/lib/apt/lists/*
ENV CC=clang CXX=clang++ LANG=C.UTF-8

FROM toolchain AS qtbase
ARG QT_VERSION
ARG QTBASE_SHA256=fc95010e94d8b1ec342eda9281fd278d5f096cf9ad8f1a0adfba9575438b0abc
ARG JOBS=4
# Fetches a module's source tarball, checks it, and unpacks it into /src/<module>.
COPY <<'EOF' /usr/local/bin/qt-source
#!/bin/sh
set -eu
module=$1 version=$2 sha=$3
url="https://download.qt.io/archive/qt/${version%.*}/$version/submodules/$module-everywhere-opensource-src-$version.tar.xz"
curl -fsSL --retry 3 -o /tmp/$module.tar.xz "$url"
echo "$sha  /tmp/$module.tar.xz" | sha256sum -c -
mkdir -p /src/$module
tar xJf /tmp/$module.tar.xz -C /src/$module --strip-components=1
rm /tmp/$module.tar.xz
EOF
RUN chmod +x /usr/local/bin/qt-source
ENV TSAN_OPTIONS=report_bugs=0
RUN qt-source qtbase "$QT_VERSION" "$QTBASE_SHA256" \
    && mkdir /build && cd /build \
    && /src/qtbase/configure -prefix /opt/qt -release -sanitize thread \
        -nomake tests -nomake examples \
        -no-opengl -no-xcb -no-dbus -no-glib -no-openssl -no-feature-sql \
        -qt-zlib -qt-libpng -qt-libjpeg -qt-pcre -qt-harfbuzz -qt-doubleconversion \
        -- -DCMAKE_C_FLAGS=-gline-tables-only -DCMAKE_CXX_FLAGS=-gline-tables-only \
    && cmake --build . --parallel "$JOBS" && cmake --install . \
    && cd / && rm -rf /build /src

FROM qtbase AS qtdeclarative
ARG QT_VERSION
ARG QTSHADERTOOLS_SHA256=6efd0f6a1049530923a95e3c420c185ff7e487b814d672115726b29570750f24
ARG QTDECLARATIVE_SHA256=7173e8d620a5d4da9c9a3f42a8795bea883b2d2841092925d9e8bd5d6a187461
ARG JOBS=4
RUN for m in qtshadertools:$QTSHADERTOOLS_SHA256 qtdeclarative:$QTDECLARATIVE_SHA256; do \
        module=${m%%:*}; qt-source "$module" "$QT_VERSION" "${m#*:}" \
        && mkdir /build && cd /build \
        && /opt/qt/bin/qt-configure-module /src/$module \
        && cmake --build . --parallel "$JOBS" && cmake --install . \
        && cd / && rm -rf /build /src || exit 1; \
    done

FROM toolchain
ARG QT_VERSION
COPY --from=qtdeclarative /opt/qt /opt/qt
# ccache, in this stage rather than the toolchain's, so that adding it didn't build Qt again
# (design 0162): CI keeps its directory between runs.
RUN apt-get update && apt-get install -y --no-install-recommends ccache \
    && rm -rf /var/lib/apt/lists/*
LABEL org.opencontainers.image.source="https://github.com/asgeir/sonde" \
      org.opencontainers.image.description="Qt ${QT_VERSION} (qtbase, qtdeclarative) built with ThreadSanitizer, for Sonde's CI" \
      org.qt-project.version="${QT_VERSION}"
# No Mesa: Qt Quick draws with its software renderer, on the offscreen platform.
# QT_ENABLE_REGEXP_JIT=0: PCRE2's JIT scans a subject with vector loads that read past its
# end, by design and within the page. On arm64 those loads are C code TSan instruments, so
# every QRegularExpression match near freed memory is a "heap-use-after-free" that isn't one.
# PCRE2's interpreter matches the same way without them, and avoids a suppression.
ENV CMAKE_PREFIX_PATH=/opt/qt PATH=/opt/qt/bin:$PATH \
    QT_QPA_PLATFORM=offscreen QT_QUICK_BACKEND=software QT_ENABLE_REGEXP_JIT=0
