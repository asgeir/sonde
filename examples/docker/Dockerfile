# A development container for a Qt application with Sonde embedded.
#
# It builds Sonde, its tests and the demo applications against the Qt that
# Debian 13 packages (6.8, Sonde's minimum version), runs the unit tests, and
# starts the acme-orders demo with the MCP server on a local socket. See
# docs/guide/containers.md for how to connect an agent to it.
#
#   docker build -f examples/docker/Dockerfile -t sonde-dev .
#   docker run -d --name acme --label sonde.app=acme-orders sonde-dev
#   claude mcp add acme -- docker exec -i acme sonde-bridge --wait acme-orders-mcp

FROM debian:trixie

RUN apt-get update && apt-get install -y --no-install-recommends \
        cmake ninja-build g++ git ca-certificates \
        qt6-base-dev qt6-declarative-dev libgtest-dev \
        qml6-module-qtquick qml6-module-qtquick-window qml6-module-qtquick-controls \
        qml6-module-qtquick-layouts qml6-module-qtquick-templates \
        fontconfig fonts-dejavu-core \
    && rm -rf /var/lib/apt/lists/*

# Run as an ordinary user. Sonde's local socket only accepts connections from
# the user running the application, so `docker exec` (which defaults to this
# user) can reach it.
RUN useradd --create-home --uid 1000 app
USER app
WORKDIR /home/app

COPY --chown=app:app . /home/app/sonde
# What to build, and whether to build and run the unit tests. By default, only
# the bridge and the two demos below; Sonde's weekly run builds everything and
# runs the tests, with --build-arg TARGETS=all --build-arg TESTS=ON.
ARG TARGETS="sonde-bridge acme-orders sonde-widgets-demo"
ARG TESTS=OFF
RUN cmake -S sonde -B build -G Ninja -DCMAKE_BUILD_TYPE=Debug -DSONDE_BUILD_TESTS=$TESTS \
    && cmake --build build --target $TARGETS \
    && if [ "$TESTS" = ON ]; then \
           QT_QPA_PLATFORM=offscreen ctest --test-dir build --output-on-failure; fi

ENV LANG=C.UTF-8 \
    PATH="/home/app/build/tools/bridge:/home/app/build/examples/acme-orders:/home/app/build/examples/widgets:${PATH}" \
    QT_QPA_PLATFORM=offscreen \
    SONDE_LOCAL=acme-orders-mcp

CMD ["acme-orders"]
