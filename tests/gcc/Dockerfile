# CI's gcc job on your own machine: Sonde built with a newer GCC than Debian's and Ubuntu's,
# and optimised (RelWithDebInfo), as an application's release build has it. GCC finds some of
# its warnings only while it optimises, and each new GCC has new ones, true and false; Sonde's
# build makes them errors, so a false one would stop a user's build. The other Linux jobs
# build with GCC 13 and 14, without optimisation.
#
#   docker build -t sonde-gcc tests/gcc
#   docker run --rm -v "$PWD":/src:ro -v sonde-gcc-build:/build sonde-gcc
#
# The volume keeps the build between runs. Run it from the checkout's root.
# `docker run ... sonde-gcc build` only builds; without it, the unit tests run too.
#
# Fedora has a new GCC months before the others: for the next one, take the next Fedora here.

FROM fedora:44

# procps-ng: a test compares with ps
RUN dnf install -y --setopt=install_weak_deps=False \
        gcc-c++ cmake ninja-build git-core python3 procps-ng gdb dejavu-sans-fonts \
        qt6-qtbase-devel qt6-qtbase-private-devel \
        qt6-qtdeclarative-devel qt6-qtdeclarative-private-devel \
        qt6-qtshadertools-devel qt6-qtsvg-devel \
    && dnf clean all

# Fedora's Qt logs to the systemd journal where stderr is no terminal, and turns debug
# messages off: the tests read both from stderr.
ENV LANG=C.UTF-8 \
    QT_QPA_PLATFORM=offscreen \
    QT_FORCE_STDERR_LOGGING=1 \
    QT_LOGGING_RULES=default.debug=true

COPY run.sh /usr/local/bin/sonde-gcc
ENTRYPOINT ["/usr/local/bin/sonde-gcc"]
CMD ["test"]
