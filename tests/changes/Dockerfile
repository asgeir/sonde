# The image a whole-change run's commands run in (design 0127): Sonde's source at a past
# commit, built, where the agent's copy of the repository will be mounted. tests/changes/run.py
# builds it from `git archive` of the task's starting commit, one image per commit, and runs it
# with no network and no capabilities.
#
#   WORKSPACE  the absolute path of the agent's copy on the host, mounted at the same path,
#              so a path the agent's file tools give is the same path here. The source is built
#              there, in build/, which run.py mounts as a volume of its own for each run: Docker
#              fills a new volume with what the image has at its path.

FROM debian:trixie

RUN apt-get update && apt-get install -y --no-install-recommends \
        cmake ninja-build g++ git ca-certificates python3 python3-venv \
        qt6-base-dev qt6-declarative-dev libgtest-dev \
        qml6-module-qtquick qml6-module-qtquick-window qml6-module-qtquick-controls \
        qml6-module-qtquick-layouts qml6-module-qtquick-templates qml6-module-qtqml-workerscript \
        fontconfig fonts-dejavu-core \
    && rm -rf /var/lib/apt/lists/*

# The clang-format mise.toml pins, as check.py's format check and the pre-commit hook want it.
# No clang-tidy or Doxygen: check.py skips their steps when they aren't there.
ARG CLANG_FORMAT=23.1.5
RUN python3 -m venv /opt/tools \
    && /opt/tools/bin/pip install --quiet "clang-format==$CLANG_FORMAT" \
    && ln -s /opt/tools/bin/clang-format /usr/local/bin/clang-format

RUN useradd --create-home --uid 1000 app
USER app
WORKDIR /home/app
# The copy is the host's, owned by another user id; commits are the test agent's own.
RUN git config --global --add safe.directory '*' \
    && git config --global user.name "Sonde test agent" \
    && git config --global user.email "agent@sonde.invalid"

ARG WORKSPACE
COPY --chown=app:app src/ $WORKSPACE/
# Every source file gets the same old time, as run.py gives the agent's copy, so the build
# here is newer than all of them and only what the agent changes is built again.
RUN find "$WORKSPACE" -exec touch -h -d @946684800 {} + \
    && cmake -S "$WORKSPACE" -B "$WORKSPACE/build" -G Ninja -DCMAKE_BUILD_TYPE=Debug \
    && cmake --build "$WORKSPACE/build"

ENV LANG=C.UTF-8 QT_QPA_PLATFORM=offscreen
CMD ["sleep", "infinity"]
