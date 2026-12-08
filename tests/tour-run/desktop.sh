#!/bin/sh
# The tour run's desktop (design 0076): an X server, Openbox, and a terminal that stands
# for the one the user types in. run.py waits until the terminal's window is mapped.
set -e
Xvfb :99 -screen 0 1280x800x24 -nolisten tcp &
until xdpyinfo >/dev/null 2>&1; do sleep 0.1; done
xsetroot -solid '#3c4650'
openbox &
# Windows mapped before the window manager runs aren't managed: wait for it.
until xprop -root _NET_SUPPORTING_WM_CHECK 2>/dev/null | grep -q 'window id'; do sleep 0.1; done
xterm -title terminal -fa 'DejaVu Sans Mono' -fs 10 -geometry 110x8+0+640 \
    -e sh -c 'echo "(the terminal you type to your agent in)"; exec sleep infinity' &
wait
