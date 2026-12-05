#!/bin/sh
# The window bar while the pointer resizes a window, in the headless compositor (needs `make build/pacland-test
# build/testclient` and grim). During a drag the icon and the title must not be drawn again or stretched: they are cropped
# when the window gets narrower, the color shows around them when it gets wider, and the close button just moves. When the
# drag ends the title is cut again for the real width. Each case compares the pixels of a screenshot with those of another.
#     tests/bardrag.sh
# Exit status 0: every case gave what was expected; 77: grim or a build is missing, nothing was run.

cd "$(dirname "$0")/.." || exit 2
for need in build/pacland-test build/testclient; do
    [ -x "$need" ] || { echo "skipped: $need is not built (make $need)"; exit 77; }
done
command -v grim > /dev/null || { echo "skipped: grim (a screenshot tool for Wayland) is not installed"; exit 77; }

. tests/headless.sh

CLIENT=
trap 'stop; [ -n "$CLIENT" ] && kill "$CLIENT" 2>/dev/null; rm -rf "$RUN"' EXIT

BW=2        # the border of a window, and the height of its bar: the defaults (BAR_BASE_HEIGHT, theme_border_width)
BH=28
TITLE=$(printf "word%03d " $(seq 1 28))                       # longer than the bar, at any width it gets here

# crop X Y W H NAME: a screenshot of that part of the screen; the pixels without the header are in NAME.raw.
crop() {
    XDG_RUNTIME_DIR=$RUN WAYLAND_DISPLAY=wayland-0 grim -g "$1,$2 $3x$4" -t ppm "$RUN/$5.ppm"
    tail -c +$(( $(head -n3 "$RUN/$5.ppm" | wc -c) + 1 )) "$RUN/$5.ppm" > "$RUN/$5.raw"
    echo "$3 $4" > "$RUN/$5.size"
}
# cols SRC FROM COUNT NAME: some columns of every row of a crop, as NAME.raw.
cols() {
    set -- "$1" "$2" "$3" "$4" $(cut -d' ' -f1 "$RUN/$1.size") $(cut -d' ' -f2 "$RUN/$1.size")
    : > "$RUN/$4.raw"
    r=0
    while [ $r -lt $6 ]; do
        dd if="$RUN/$1.raw" iflag=skip_bytes,count_bytes skip=$(( (r * $5 + $2) * 3 )) count=$(( $3 * 3 )) bs=4096 2> /dev/null >> "$RUN/$4.raw"
        r=$((r + 1))
    done
}
same() { cmp -s "$RUN/$1.raw" "$RUN/$2.raw"; }
# colors NAME: how many different colors a crop has.
colors() { od -An -tx1 -w3 -v "$RUN/$1.raw" | sort -u | wc -l; }
# box: "X Y W H" of the first window, from the test driver.
box() {
    before=$(grep -c '^end' "$RUN/out" 2>/dev/null)
    echo dump >&3
    i=0
    while [ "$(grep -c '^end' "$RUN/out" 2>/dev/null)" = "$before" ]; do
        i=$((i + 1)); [ $i -gt 20 ] && { echo "0 0 0 0"; return; }
        sleep 0.1
    done
    grep '^view' "$RUN/out" | tail -1 | sed 's/.*box=\([0-9-]*\),\([0-9-]*\) \([0-9]*\)x\([0-9]*\).*/\1 \2 \3 \4/'
}
mode() {
    before=$(grep -c '^end' "$RUN/out" 2>/dev/null)
    echo dump >&3
    i=0
    while [ "$(grep -c '^end' "$RUN/out" 2>/dev/null)" = "$before" ]; do
        i=$((i + 1)); [ $i -gt 20 ] && { echo "?"; return; }
        sleep 0.1
    done
    grep '^mode' "$RUN/out" | tail -1 | cut -d' ' -f2
}
# drag_to X Y: the pointer to there in small steps (a drag is many motions, not one).
drag_to() {
    for k in 1 2 3 4 5 6; do
        cmd "motion $(( px + ($1 - px) * k / 6 )) $(( py + ($2 - py) * k / 6 ))"; sleep 0.05
    done
    px=$1; py=$2
}

start "mod = alt
window_bars = true
bars_always = true
bind = F5 layout floating"
XDG_RUNTIME_DIR=$RUN WAYLAND_DISPLAY=wayland-0 build/testclient -t "$TITLE" -a testclient -c 3060a0 -s 800x400 > /dev/null 2>&1 &
CLIENT=$!
sleep 1.5
cmd "key f5"; sleep 0.5
cmd "motion 5 5"; sleep 0.3

set -- $(box); X=$1; Y=$2; W=$3; H=$4
[ "$W" -gt 600 ] || { echo "FAIL the window is not floating and wide: $X,$Y ${W}x$H"; exit 1; }
BX=$((X + BW)); BY=$((Y + BW)); BWIDTH=$((W - 2 * BW))          # the bar
RY=$((BY + 4)); RH=$((BH - 8))                                  # rows inside the bar, away from its edges
LEAD=$((BWIDTH - BH))                                           # the room of the icon and title

# 1. Before: the whole room of the title, and the close button, at the full width.
crop $BX $RY $LEAD $RH full0
crop $((BX + BWIDTH - BH)) $RY $BH $RH close0
cols full0 $((LEAD - 400 - 120)) 120 probe
[ "$(colors probe)" -gt 1 ] || { echo "FAIL there is no title where the test looks: it cannot tell anything"; exit 1; }

# 2. Narrower, the drag still going: what of the title is still shown is the same pixels as before (cropped, not drawn
#    again with an ellipsis, not stretched), and the close button is as it was, at the new end.
px=$((X + W - 20)); py=$((Y + H - 20))
cmd "motion $px $py"; sleep 0.3
cmd "button right down alt"; sleep 0.2
drag_to $((px - 400)) $py; sleep 0.5
expect "the drag is going on (resize mode)" 2 "$(mode)"
set -- $(box); NW=$3; D=$((W - NW))
[ $D -ge 300 ] || { echo "FAIL the window did not get narrower: $W to $NW"; exit 1; }
NLEAD=$((LEAD - D))                                             # the room of the title now
crop $BX $RY $NLEAD $RH during
cols during 0 $NLEAD during_all                                 # (the same, to compare with the same columns before)
cols full0 0 $NLEAD before_all
same before_all during_all && echo "ok   during the drag the icon and title are the same pixels as before (cropped)" || { echo "FAIL during the drag the icon and title changed (drawn again or stretched)"; fails=$((fails + 1)); }
crop $((BX + BWIDTH - D - BH)) $RY $BH $RH close1
same close0 close1 && echo "ok   the close button is the same pixels at the new end" || { echo "FAIL the close button changed or is not at the new end"; fails=$((fails + 1)); }
cmd "button right up alt"; sleep 0.6
expect "the drag is over" 0 "$(mode)"

# 3. The drag ended: the title is cut for the width it has now, with an ellipsis where it was cropped.
crop $BX $RY $NLEAD $RH after
same during after && { echo "FAIL after the drag the title was not cut again"; fails=$((fails + 1)); } || echo "ok   after the drag the title is cut for the new width"

# 4. Wider, the drag going: the room that is new shows the bar's color and nothing else; at the end the title uses it.
px=$((X + NW - 20)); py=$((Y + H - 20))
cmd "motion $px $py"; sleep 0.3
cmd "button right down alt"; sleep 0.2
drag_to $((px + 400)) $py; sleep 0.5
set -- $(box); W2=$3
[ $W2 -gt $((NW + 300)) ] || { echo "FAIL the window did not get wider: $NW to $W2"; exit 1; }
crop $((BX + NLEAD + 10)) $RY $((W2 - NW - 2 * BH)) $RH room
expect "during the drag the room that is new is one color" 1 "$(colors room)"
cmd "button right up alt"; sleep 0.6
expect "the drag is over" 0 "$(mode)"
crop $((BX + NLEAD + 10)) $RY $((W2 - NW - 2 * BH)) $RH room2
[ "$(colors room2)" -gt 1 ] && echo "ok   after the drag the title uses the room" || { echo "FAIL after the drag the title does not use the new room"; fails=$((fails + 1)); }

[ $fails -eq 0 ] && echo "bardrag: ok" || echo "bardrag: $fails failed"
exit $fails
