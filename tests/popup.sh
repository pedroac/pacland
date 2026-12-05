#!/bin/sh
# Popups (menus and tooltips), in the headless compositor (needs `make build/pacland-test build/popupclient`).
#
# A popup is a menu or a tooltip of a window: it sits at a place its client asks for, takes the pointer
# where it is drawn (a click on a menu item reaches the menu, not the window under it), and goes with
# its window when it moves or changes workspace. Outside it, the pointer belongs to the window
# again, so a menu that is not grabbed (as GIMP's tool menus are not) closes itself on the next click.
# tests/popupclient.c opens one and prints where it is and what the pointer does.
#     tests/popup.sh
# Exit status 0: every case gave what was expected; 77: a build is missing, nothing was run.

cd "$(dirname "$0")/.." || exit 2
for need in build/pacland-test build/popupclient; do
    [ -x "$need" ] || { echo "skipped: $need is not built (make $need)"; exit 77; }
done

. tests/headless.sh

CLIENT=
trap 'stop; [ -n "$CLIENT" ] && kill "$CLIENT" 2>/dev/null; rm -rf "$RUN"' EXIT

# wait_for PATTERN: until the client printed it (or it is too late).
wait_for() {
    i=0
    while ! grep -q "$1" "$RUN/client" 2>/dev/null; do
        i=$((i + 1)); [ $i -gt 60 ] && { echo "FAIL the client did not print $1:"; cat "$RUN/client"; fails=$((fails + 1)); return 1; }
        sleep 0.1
    done
}
# count PATTERN: how many lines of the client log match.
count() { grep -c "$1" "$RUN/client" 2>/dev/null; }
# last: the last line of the client log.
last() { tail -1 "$RUN/client" 2>/dev/null; }
# box: "X Y W H" of the popupclient window, from the test driver.
box() {
    before=$(grep -c '^end' "$RUN/out" 2>/dev/null)
    echo dump >&3
    i=0
    while [ "$(grep -c '^end' "$RUN/out" 2>/dev/null)" = "$before" ]; do
        i=$((i + 1)); [ $i -gt 20 ] && { echo "0 0 0 0"; return; }
        sleep 0.1
    done
    grep '^view "popupclient"' "$RUN/out" | tail -1 | sed 's/.*box=\([0-9-]*\),\([0-9-]*\) \([0-9]*\)x\([0-9]*\).*/\1 \2 \3 \4/'
}
# at X Y: the pointer there, and a moment for the client to hear about it.
at() { cmd "motion $1 $2"; sleep 0.3; }
# click X Y: a left click there.
click() { at "$1" "$2"; cmd "button left down"; sleep 0.15; cmd "button left up"; sleep 0.3; }

# The window has no border and no bar here, so a popup is on the screen at the window's box plus the
# place the client asked for (the popup-configure event).
start "mod = alt
border_width = 0
window_bars = false
bind = F5 float
bind = F6 move right
bind = F7 move down
bind = F8 workspace 2
bind = F9 workspace 1"
XDG_RUNTIME_DIR=$RUN WAYLAND_DISPLAY=wayland-0 build/popupclient > "$RUN/client" 2>&1 &
CLIENT=$!
wait_for '^popup-shown' || exit 1

set -- $(box); X=$1; Y=$2
set -- $(grep '^popup-configure' "$RUN/client" | tail -1)
CX=$2; CY=$3; PW=$4; PH=$5
PX=$((X + CX + PW / 2)); PY=$((Y + CY + PH / 2))
echo "window $X,$Y popup $((X + CX)),$((Y + CY)) ${PW}x$PH"
expect "the popup has the size its client asked for" "200 150" "$PW $PH"
expect "the popup is where its client asked for it" "100 101" "$CX $CY"

# 1. The popup is where its client asked for it, and takes the pointer where it is drawn.
at $PX $PY
expect "the pointer enters the popup" "pointer-enter popup" "$(last)"
at $((X + CX + PW + 100)) $((Y + CY + PH / 2))
expect "outside the popup the pointer enters the window" "pointer-enter toplevel" "$(last)"

# 2. A click on the popup reaches the popup, and does not dismiss it.
click $PX $PY
expect "a click on the popup reaches it" "pointer-button up on popup" "$(last)"
expect "the popup is still there after a click on it" 0 "$(count '^popup-done$')"

# 3. A click outside the popup reaches the window under it: a menu that does not grab closes itself.
click $((X + CX + PW + 100)) $((Y + CY + PH / 2))
expect "a click outside the popup reaches the window" "pointer-button up on toplevel" "$(last)"
expect "the popup is not dismissed by the compositor" 0 "$(count '^popup-done$')"

# 4. The popup goes with its window: float it, move it right and down, and it is at the new place.
cmd "key f5"; sleep 0.2
for i in 1 2 3 4; do cmd "key f6"; cmd "key f7"; done
sleep 0.4
set -- $(box); NX=$1; NY=$2
[ "$NX" -gt "$X" ] && [ "$NY" -gt "$Y" ] || { echo "FAIL the window did not move: $X,$Y to $NX,$NY"; fails=$((fails + 1)); }
NPX=$((NX + CX + PW / 2)); NPY=$((NY + CY + PH / 2))
at 5 5
at $PX $PY
expect "where the popup was, the pointer is on the window now" "pointer-enter toplevel" "$(last)"
at $NPX $NPY
expect "the popup went with its window" "pointer-enter popup" "$(last)"

# 5. It goes with the window to another workspace and comes back, at the same place.
cmd "key f8"; sleep 0.4
expect "on a hidden workspace the popup is gone" "pointer-leave popup" "$(last)"
cmd "key f9"; sleep 0.4
expect "back on its workspace the popup takes the pointer again" "pointer-enter popup" "$(last)"

# 6. A menu that opens below the pointer as it comes over the window (GIMP's tool menus do): the popup
#    opens below the pointer, and the pointer enters it when it moves down into it.
kill "$CLIENT" 2>/dev/null; CLIENT=
sleep 0.3
: > "$RUN/client"
XDG_RUNTIME_DIR=$RUN WAYLAND_DISPLAY=wayland-0 build/popupclient -H > "$RUN/client" 2>&1 &
CLIENT=$!
wait_for '^ready' || exit 1
set -- $(box); X=$1; Y=$2
at $((X + 300)) $((Y + 200))
wait_for '^popup-shown' || exit 1
set -- $(grep '^popup-configure' "$RUN/client" | tail -1)
PX=$((X + $2 + $4 / 2)); PY=$((Y + $3 + $5 / 2))
at $PX $PY
expect "the pointer enters the popup that opened below it" "pointer-enter popup" "$(last)"
click $PX $PY
expect "a click on the popup that opened below it reaches it" "pointer-button up on popup" "$(last)"

[ $fails -eq 0 ] && echo "popup: ok" || echo "popup: $fails failed"
exit $fails
