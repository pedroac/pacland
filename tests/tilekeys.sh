#!/bin/sh
# Moving and resizing a tiled window with the keyboard (the "move" and "resize" actions), in the headless compositor with
# three windows. Needs `make build/pacland-test build/testclient`. From the pacland folder:
#     tests/tilekeys.sh
# Exit status 0: every case gave what was expected.

cd "$(dirname "$0")/.." || exit 2
for need in build/pacland-test build/testclient; do
    [ -x "$need" ] || { echo "skipped: $need is not built (make $need)"; exit 77; }
done

. tests/headless.sh
CLIENTS=
trap 'stop; for p in $CLIENTS; do kill "$p" 2>/dev/null; done; rm -rf "$RUN"' EXIT

# xof TITLE / wof TITLE: the x and the width of that window, from the test driver.
dump() {
    before=$(grep -c '^end' "$RUN/out" 2>/dev/null)
    echo dump >&3
    i=0
    while [ "$(grep -c '^end' "$RUN/out" 2>/dev/null)" = "$before" ]; do
        i=$((i + 1)); [ $i -gt 20 ] && return
        sleep 0.1
    done
}
geom() { dump; grep "^view \"$1\"" "$RUN/out" | tail -1 | sed 's/.*box=\([0-9-]*\),\([0-9-]*\) \([0-9]*\)x\([0-9]*\).*/\1 \2 \3 \4/'; }
xof() { geom "$1" | cut -d' ' -f1; }
yof() { geom "$1" | cut -d' ' -f2; }
wof() { geom "$1" | cut -d' ' -f3; }
# order_y: the titles of the windows that are in the first column, from top to bottom
order_y() { dump; grep '^view' "$RUN/out" | tail -3 | sed 's/^view "\([^"]*\)".*box=\([0-9-]*\),\([0-9-]*\) .*/\2 \3 \1/' | awk '$1 == 0' | sort -k2 -n | cut -d' ' -f3 | tr '\n' ' '; }
# order: the titles from left to right
order() { dump; grep '^view' "$RUN/out" | sed 's/^view "\([^"]*\)".*box=\([0-9-]*\),.*/\2 \1/' | tail -3 | sort -n | cut -d' ' -f2 | tr '\n' ' '; }

start "gap = 0
bind = F1 move right
bind = F2 move left
bind = F3 move up
bind = F4 resize down
bind = F5 resize right
bind = F6 resize up
bind = F7 size-preset
bind = F8 float
size_presets = Small 640x360, Phone video 1080x1920, Square 1:1"
for t in A B C; do
    XDG_RUNTIME_DIR=$RUN WAYLAND_DISPLAY=wayland-0 build/testclient -t $t -a $t > /dev/null 2>&1 &
    CLIENTS="$CLIENTS $!"
    sleep 0.6
done
sleep 0.5

# The windows: A over C on the left, B on the right; C has the keyboard.
geo=$(geom C)
expect "C is at the bottom left" "0 360 640 360" "$geo"
hh() { geom "$1" | cut -d' ' -f4; }

cmd "key F5"; sleep 0.4
expect "resize right: the edge after C moves" 664 "$(wof C)"
cmd "key F4"; sleep 0.4
expect "resize down: C has nothing below, the edge above it moves down" 336 "$(hh C)"
cmd "key F6"; sleep 0.4
expect "resize up: the same edge moves back" 360 "$(hh C)"

cmd "key F3"; sleep 0.4
expect "move up: C swaps with A" "C A " "$(order_y)"
cmd "key F3"; sleep 0.4
expect "move up with nothing above changes nothing" "C A " "$(order_y)"

cmd "key F1"; sleep 0.4
expect "move right: C goes in beside B" "A C B " "$(order)"
cmd "key F1"; sleep 0.4
expect "move right again: C swaps with B" "A B C " "$(order)"
cmd "key F2"; sleep 0.4
expect "move left: C swaps back" "A C B " "$(order)"

# size-preset: nothing on a tiled window; a floating one steps through the list (the output is 1280x720).
before=$(geom C)
cmd "key F7"; sleep 0.4
expect "size-preset leaves a tiled window alone" "$before" "$(geom C)"
size() { geom "$1" | cut -d' ' -f3,4; }
cmd "key F8"; sleep 0.4
cmd "key F7"; sleep 0.4
expect "first preset" "640 360" "$(size C)"
cmd "key F7"; sleep 0.4
expect "second preset does not fit: smaller, same shape" "405 720" "$(size C)"
cmd "key F7"; sleep 0.4
expect "third preset, a ratio" "720 720" "$(size C)"
cmd "key F7"; sleep 0.4
expect "back to the first" "640 360" "$(size C)"

[ $fails -eq 0 ] && echo "tilekeys: ok" || echo "tilekeys: $fails failed"
exit $fails
