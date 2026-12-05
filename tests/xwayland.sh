#!/bin/sh
# X11 programs in the headless compositor (needs `make build/pacland-test build/xclient` and Xwayland; skipped when X11 support is
# compiled out). tests/xclient.c opens red windows; what the compositor made of them is read from the test driver's dump.
# Run it from the pacland folder:
#     tests/xwayland.sh
# Exit status 0: every case gave what was expected.

cd "$(dirname "$0")/.." || exit 2
[ -x build/pacland-test ] || { echo "build/pacland-test is not built: make build/pacland-test"; exit 2; }
[ -x build/xclient ] || { echo "build/xclient is not built: make build/xclient"; exit 2; }
command -v Xwayland > /dev/null || { echo "skipped: Xwayland is not installed"; exit 0; }
grep -q "Xwayland is running" build/pacland-test || { echo "skipped: built with XWAYLAND=0"; exit 0; }

. tests/headless.sh

# The windows of the dump now, one line each.
views() {
    before=$(grep -c '^end' "$RUN/out" 2>/dev/null)
    echo dump >&3
    i=0
    while [ "$(grep -c '^end' "$RUN/out")" = "$before" ]; do
        i=$((i + 1)); [ $i -gt 20 ] && break
        sleep 0.1
    done
    awk '/^output/ { v = "" } /^view/ { v = v $0 "\n" } /^end/ { last = v } END { printf "%s", last }' "$RUN/out"
}

# wait_views N: until N windows are shown (Xwayland is started by the first client, which takes a moment).
wait_views() {
    i=0
    while [ "$(views | grep -c '^view')" != "$1" ]; do
        i=$((i + 1)); [ $i -gt 40 ] && return
        sleep 0.25
    done
}

# One program at a time: two that connect while Xwayland is starting can lose their windows (wlroots and Xwayland, sway too).
start "startup = build/xclient -t 'X one' -c one > $RUN/one.log
startup = sleep 2; build/xclient -o 100,100 -s 50x50 -t menu > /dev/null
startup = sleep 3; build/xclient -t 'X two' -c two > $RUN/two.log"
wait_views 1
v=$(views)
expect "an X11 window is a window" 1 "$(echo "$v" | grep -c '^view "X one"')"
expect "it has the focus" 1 "$(echo "$v" | grep -c 'focused')"
expect "it is tiled" 0 "$(echo "$v" | grep -c 'floating')"
# the content is told where it is: inside the box of the window, which it fills but for the frame
box=$(echo "$v" | sed -n 's/.*box=\([0-9-]*\),\([0-9-]*\) \([0-9]*\)x\([0-9]*\).*/\1 \2 \3 \4/p')
conf=$(tail -1 "$RUN/one.log")
ok=$(echo "$box $conf" | awk '{ print ($6 >= $1 && $7 >= $2 && $8 < $3 && $8 > $3 - 40 && $9 < $4 && $9 > $4 - 80) ? "yes" : "no" }')
expect "it is told its place and size ($box / $conf)" yes "$ok"

# the menu (override-redirect) is shown but is not a window; the second program is
wait_views 2
sleep 0.5
v=$(views)
expect "a menu that manages itself is not a window" 2 "$(echo "$v" | grep -c '^view')"
expect "a second X11 window" 1 "$(echo "$v" | grep -c '^view "X two"')"
expect "the new one has the focus" 1 "$(echo "$v" | grep '^view "X two"' | grep -c focused)"
n=$(echo "$v" | sed -n 's/.*box=\([0-9-]*,[0-9-]* [0-9]*x[0-9]*\).*/\1/p' | sort -u | wc -l)
expect "they have boxes of their own" 2 "$n"

# a window that closes goes
pkill -f '^build/xclient -t X two'
wait_views 1
expect "a closed window is gone" 1 "$(views | grep -c '^view')"
expect "the other one has the focus again" 1 "$(views | grep '^view "X one"' | grep -c focused)"

stop
[ "$fails" -eq 0 ] && echo "xwayland: ok" || { echo "xwayland: $fails failed"; exit 1; }
