#!/bin/sh
# Where windows are, as pac-window-workspaces-v1 (version 3) says it: the box of each shown window, the one on top, and nothing for a window
# that is not on a workspace in view (needs `make build/pacland-test build/testclient`). Checked against the compositor's own list of
# windows (tests/driver.c: dump). A screen recorder uses it to find the window that is clicked.
#     tests/geometry.sh
# Exit status 0: every case gave what was expected; 77: a build is missing, nothing was run.

cd "$(dirname "$0")/.." || exit 2
for need in build/pacland-test build/testclient; do
    [ -x "$need" ] || { echo "skipped: $need is not built (make $need)"; exit 77; }
done

. tests/headless.sh

PIDS=
trap 'stop; [ -n "$PIDS" ] && kill $PIDS 2>/dev/null; rm -rf "$RUN"' EXIT

# dump_box TITLE: "X Y W H" of the window in the compositor's own list.
dump_box() {
    before=$(grep -c '^end' "$RUN/out" 2>/dev/null)
    echo dump >&3
    i=0
    while [ "$(grep -c '^end' "$RUN/out" 2>/dev/null)" = "$before" ]; do
        i=$((i + 1)); [ $i -gt 20 ] && { echo "0 0 0 0"; return; }
        sleep 0.1
    done
    grep "^view \"$1\"" "$RUN/out" | tail -1 | sed 's/.*box=\([0-9-]*\),\([0-9-]*\) \([0-9]*\)x\([0-9]*\).*/\1 \2 \3 \4/'
}
# asked: what the windows say of themselves, "geometry APP X Y W H STACK" lines.
asked() { XDG_RUNTIME_DIR=$RUN WAYLAND_DISPLAY=wayland-0 build/testclient -G 2>&1; }
# said APP: the "X Y W H" of the APP line.
said() { echo "$ASKED" | grep "^geometry $1 " | head -1 | cut -d' ' -f3-6; }
stack_of() { echo "$ASKED" | grep "^geometry $1 " | head -1 | cut -d' ' -f7; }

start "bind = F5 float"
export XDG_RUNTIME_DIR=$RUN WAYLAND_DISPLAY=wayland-0
build/testclient -t A -a a -c ff0000 > /dev/null 2>&1 & PIDS="$PIDS $!"
sleep 0.7
build/testclient -t B -a b -c 0000ff > /dev/null 2>&1 & PIDS="$PIDS $!"
sleep 0.7

ASKED=$(asked)
expect "a tiled window says its box" "$(dump_box A)" "$(said a)"
expect "the other one too" "$(dump_box B)" "$(said b)"
b_stack=$(stack_of b); a_stack=$(stack_of a)
[ "$a_stack" != "$b_stack" ] && echo "ok   the windows have places of their own in the stack" || { echo "FAIL the same place in the stack: $a_stack $b_stack"; fails=$((fails + 1)); }

# A floating window is above the tiled ones, and it is the one on top.
cmd "key F5"; sleep 0.5       # the focused one (b) floats
ASKED=$(asked)
expect "a floating window is on top" 0 "$(stack_of b)"
expect "the floating window says its box" "$(dump_box B)" "$(said b)"
expect "and the one it covers is below" 1 "$(stack_of a)"

# A window on a workspace that is not in view has no size.
build/testclient -W 2 > "$RUN/wl" 2>&1 & PIDS="$PIDS $!"
build/testclient -t C -a testclient -c 00ff00 > /dev/null 2>&1 & PIDS="$PIDS $!"
sleep 1.5
ASKED=$(asked)
expect "a window that is not in view has no size" "geometry testclient 0 0 0 0 0" "$(echo "$ASKED" | grep '^geometry testclient ')"

[ $fails -eq 0 ] && echo "all passed" || echo "$fails failed"
exit $((fails > 0))
