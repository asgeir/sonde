# The tour run's image (design 0076): the sonde-dev image, with an X server, a window
# manager and the tools the user agent acts through. tests/tour-run/run.py builds sonde-dev
# first, then this, and runs it with no network and no capabilities.

FROM sonde-dev

USER root
RUN apt-get update && apt-get install -y --no-install-recommends \
        xvfb openbox xdotool xterm x11-utils x11-xserver-utils xfonts-base imagemagick \
        libgl1-mesa-dri libegl1 libglx-mesa0 \
    && rm -rf /var/lib/apt/lists/*
USER app

# The tour folder is mounted at sonde/examples/tour, so that its ../../build is the build.
RUN ln -s /home/app/build /home/app/sonde/build
COPY --chown=app:app tests/tour-run/desktop.sh tests/tour-run/terminal.sh /home/app/
RUN chmod +x /home/app/terminal.sh

ENV QT_QPA_PLATFORM=xcb DISPLAY=:99 SONDE_LOCAL= \
    PATH="/home/app/build:${PATH}"
CMD ["sh", "/home/app/desktop.sh"]
