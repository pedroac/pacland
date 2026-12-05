#!/bin/sh
# The screen magnifier in the headless compositor (needs `make build/pacland-test build/testclient build/redbox` and
# grim). A red window is shown, the screen is zoomed with the "magnify" action, and a screenshot says where the window
# is: at a zoom of Z with the pointer at the top left corner, its edges are Z times as far from that corner.
#     tests/magnify.sh
# Exit status 0: every case gave what was expected; 77: grim or a build is missing, nothing was run.

cd "$(dirname "$0")/.." || exit 2
for need in build/pacland-test build/testclient build/redbox; do
    [ -x "$need" ] || { echo "skipped: $need is not built (make $need)"; exit 77; }
done
command -v grim > /dev/null || { echo "skipped: grim (a screenshot tool for Wayland) is not installed"; exit 77; }

. tests/headless.sh

CLIENT=
trap 'stop; [ -n "$CLIENT" ] && kill "$CLIENT" 2>/dev/null; rm -rf "$RUN"' EXIT

# Where the red window is on the screen now: "LEFT TOP RIGHT BOTTOM".
red() {
    XDG_RUNTIME_DIR=$RUN WAYLAND_DISPLAY=wayland-0 grim -t ppm - 2> /dev/null | build/redbox
}

# near "what" WANTED GOT: whole pixels, a few of them off for the rounding of a scaled edge.
near() {
    d=$(( $2 - $3 )); [ $d -lt 0 ] && d=$(( -d ))
    if [ $d -le 3 ]; then echo "ok   $1"; else echo "FAIL $1: wanted about $2, got $3"; fails=$((fails + 1)); fi
}

# edge N "box": the Nth number of a box.
edge() { echo "$2" | cut -d' ' -f"$1"; }

BINDS='gap = 100
bind = F5 magnify in
bind = F6 magnify out
bind = F7 magnify off'

show() {
    start "$1
$BINDS"
    XDG_RUNTIME_DIR=$RUN WAYLAND_DISPLAY=wayland-0 build/testclient -c ff0000 > /dev/null 2>&1 &
    CLIENT=$!
    sleep 1.5
    cmd "motion 0 0"; sleep 0.3
}

show "magnifier_step = 0.5"
base=$(red)
[ "$base" = "none" ] && { echo "FAIL the red window is not on the screen"; exit 1; }
l=$(edge 1 "$base"); t=$(edge 2 "$base")
cmd "key f5"; sleep 0.5
b=$(red)
near "zoomed in once: 1.5 times the left edge" $(( l * 3 / 2 )) "$(edge 1 "$b")"
near "zoomed in once: 1.5 times the top edge" $(( t * 3 / 2 )) "$(edge 2 "$b")"
cmd "key f5"; sleep 0.5
b=$(red)
near "zoomed in twice: 2 times the left edge" $(( l * 2 )) "$(edge 1 "$b")"
near "zoomed in twice: 2 times the top edge" $(( t * 2 )) "$(edge 2 "$b")"

# The part shown follows the pointer: at the bottom right the right edge of the window is on the screen, at 2 times.
cmd "motion 1279 719"; sleep 0.5
b=$(red)
r=$(edge 3 "$base")
near "the pointer at the bottom right shows the right edge, at 2 times from the middle of what is shown" $(( (r - 640) * 2 )) "$(edge 3 "$b")"
cmd "motion 0 0"; sleep 0.5
b=$(red)
near "the pointer back at the corner: the left edge again" $(( l * 2 )) "$(edge 1 "$b")"

cmd "key f6"; sleep 0.5
b=$(red)
near "zoomed out once: 1.5 times" $(( l * 3 / 2 )) "$(edge 1 "$b")"
cmd "key f5"; cmd "key f5"; sleep 0.5; cmd "key f7"; sleep 0.5
expect "off from any zoom: as it was" "$base" "$(red)"
cmd "key f6"; sleep 0.5
expect "zoomed out when not zoomed: as it was" "$base" "$(red)"

# The limits and the step of the configuration.
show "magnifier_step = 1
magnifier_max = 3"
cmd "key f5"; sleep 0.4; cmd "key f5"; sleep 0.4; cmd "key f5"; sleep 0.4; cmd "key f5"; sleep 0.5
b=$(red)
near "the most it zooms is magnifier_max (3)" $(( l * 3 )) "$(edge 1 "$b")"

# Still the same compositor, and nothing went wrong in it.
expect "the compositor answers" "tile" "$(layout)"
if grep -qiE "cannot show|error" "$RUN/err"; then echo "FAIL the compositor said:"; grep -iE "cannot show|error" "$RUN/err"; fails=$((fails + 1)); else echo "ok   nothing was reported"; fi

[ $fails -eq 0 ] && echo "magnify: ok" || echo "magnify: $fails failed"
exit $fails
