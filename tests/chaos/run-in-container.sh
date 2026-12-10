#!/bin/sh
# Runs sonde_chaos_tests for each seed, in each threading mode, inside its container.
#
#   run-in-container.sh STEPS MODES SEED...
#
# MODES is "0", "1" or "0 1" (SONDE_THREADED). A SEED of "random" draws one.
# Exits with status 1 if any run failed.
# SONDE_CHAOS_BIN names the program, if it isn't this image's own build (the TSan image's
# container mounts the build it made; design 0060).
steps="$1"; modes="$2"; shift 2
bin="${SONDE_CHAOS_BIN:-/home/chaos/build/tests/chaos/sonde_chaos_tests}"
mkdir -p /tmp/runtime && chmod 700 /tmp/runtime
export XDG_RUNTIME_DIR=/tmp/runtime HOME=/tmp/home
mkdir -p "$HOME"
failed=0

# Reads backtrace_symbols_fd() lines, "file(+0xOFFSET) [0xADDRESS]", and adds the function
# and line addr2line finds at the offset, for the program's own frames: it has debug
# information, and the system's libraries don't, so addr2line would only guess at those.
symbolize() {
    while IFS= read -r line; do
        file=$(printf '%s\n' "$line" | sed -n 's/^\([^(]*\)(+\(0x[0-9a-f]*\)).*/\1/p')
        offset=$(printf '%s\n' "$line" | sed -n 's/^\([^(]*\)(+\(0x[0-9a-f]*\)).*/\2/p')
        if [ -n "$offset" ] && [ "$file" = "$bin" ]; then
            printf '%s  %s\n' "$line" "$(addr2line -Cfpi -e "$file" "$offset" 2>/dev/null | tr '\n' ' ')"
        else
            printf '%s\n' "$line"
        fi
    done
}
for mode in $modes; do
    for seed in "$@"; do
        if [ "$seed" = random ]; then
            seed=$(od -An -N6 -tu8 /dev/urandom | tr -d ' ')
        fi
        # Qt's own warnings go to a file, and are shown only for a run that failed.
        SONDE_THREADED=$mode timeout 600 "$bin" \
            --seed "$seed" --steps "$steps" 2>/tmp/stderr.log || {
            status=$?
            echo "seed $seed (SONDE_THREADED=$mode) failed with status $status; the end of its stderr:"
            if grep -q "^sonde_chaos_tests crashed with a signal" /tmp/stderr.log; then
                # A crash's backtrace (main.cpp): Qt's warnings before it, then each frame
                # with its function and line where the binary has them.
                sed -n '/^sonde_chaos_tests crashed with a signal/,$!p' /tmp/stderr.log | tail -n 20
                sed -n '/^sonde_chaos_tests crashed with a signal/,$p' /tmp/stderr.log | symbolize
            else
                tail -n 60 /tmp/stderr.log
            fi
            failed=1
        }
    done
done
exit $failed
