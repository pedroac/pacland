#!/bin/sh
# The pen and the pointer focus, in the headless compositor (needs `make build/pacland-test build/tabletclient
# build/testclient`).
#
# The pen moves the pointer, so the client under it must get the pointer enter and motion, and no leave, while
# the pen is over it. A client that starts a stroke only for a canvas the pointer has entered stops drawing
# otherwise: Krita does (KisShortcutMatcher::actionsSuppressed() is "suppressAllActions || !cursorEntered",
# and cursorEntered is set by QEvent::Enter and cleared by QEvent::Leave), which is why the pen would not draw
# until the mouse brought the cursor back. tests/tabletclient.c reads the tablet events as Qt's Wayland plugin
# does and prints "draw"/"no-draw" for each tablet press, "pointer-enter"/"pointer-leave", and "violation" for
# a tablet event that arrives with no proximity surface (the one Qt drops with "Can't send tablet event with
# no proximity surface, ignoring").
#     tests/tablet.sh
# Exit status 0: every case gave what was expected; 77: a build is missing, nothing was run.

cd "$(dirname "$0")/.." || exit 2
for need in build/pacland-test build/tabletclient build/testclient; do
    [ -x "$need" ] || { echo "skipped: $need is not built (make $need)"; exit 77; }
done

. tests/headless.sh

CLIENT= OTHER=
trap 'stop; [ -n "$CLIENT" ] && kill "$CLIENT" 2>/dev/null; [ -n "$OTHER" ] && kill "$OTHER" 2>/dev/null; rm -rf "$RUN"' EXIT

# run "config" OTHER "commands": a compositor with that configuration, a tabletclient window (and, with
# OTHER=1, a plain testclient before it), then the commands. In them, @X @Y are the middle of the
# tabletclient window on the screen and @NX @NY the same point in tablet coordinates (0 to 1). Sets $log.
run() {
    cfg=$1 other=$2 cmds=$3
    [ -n "$CLIENT" ] && kill "$CLIENT" 2>/dev/null; CLIENT=
    [ -n "$OTHER" ] && kill "$OTHER" 2>/dev/null; OTHER=
    start "$cfg"
    if [ "$other" = 1 ]; then
        XDG_RUNTIME_DIR=$RUN WAYLAND_DISPLAY=wayland-0 build/testclient -t other -a other -c 205020 > /dev/null 2>&1 &
        OTHER=$!
        sleep 0.8
    fi
    XDG_RUNTIME_DIR=$RUN WAYLAND_DISPLAY=wayland-0 build/tabletclient -c 3060a0 $ARGS > "$RUN/client" 2>&1 &
    CLIENT=$!
    i=0
    while ! grep -q '^ready' "$RUN/client" 2>/dev/null; do
        i=$((i+1)); [ $i -gt 60 ] && { echo "FAIL the tablet client did not start:"; cat "$RUN/client"; fails=$((fails+1)); return 1; }
        sleep 0.1
    done
    before=$(grep -c '^end' "$RUN/out" 2>/dev/null)
    echo dump >&3
    i=0
    while [ "$(grep -c '^end' "$RUN/out" 2>/dev/null)" = "$before" ]; do
        i=$((i+1)); [ $i -gt 20 ] && break; sleep 0.1
    done
    set -- $(grep '^view "tabletclient"' "$RUN/out" | sed 's/.*box=\([0-9-]*\),\([0-9-]*\) \([0-9]*\)x\([0-9]*\).*/\1 \2 \3 \4/')
    cx=$(( $1 + $3 / 2 )); cy=$(( $2 + $4 / 2 ))
    set -- $(grep '^output' "$RUN/out" | sed 's/.* \([0-9-]*\),\([0-9-]*\) \([0-9]*\)x\([0-9]*\) usable.*/\1 \2 \3 \4/')
    nx=$(awk -v c=$cx -v o=$1 -v w=$3 'BEGIN{printf "%.4f", (c-o)/w}')
    ny=$(awk -v c=$cy -v o=$2 -v h=$4 'BEGIN{printf "%.4f", (c-o)/h}')
    printf '%s\n' "$cmds" | while IFS= read -r line; do
        [ -z "$line" ] && continue
        cmd "$(echo "$line" | sed "s/@NX/$nx/g; s/@NY/$ny/g; s/@X/$cx/g; s/@Y/$cy/g")"
        sleep 0.15
    done
    sleep 0.3
    log=$(cat "$RUN/client")
}

# count PATTERN: how many lines of the last run match.
count() { printf '%s\n' "$log" | grep -c "$1"; }

DRAW='motion @X @Y
tablet proximity in @NX @NY
tablet axis @NX @NY 0.4
tablet tip down @NX @NY
tablet axis @NX @NY 0.6
tablet tip up @NX @NY'

# The mouse was over the window, then the pen draws: the pen must not send the client a pointer leave.
run "" 0 "$DRAW"
expect "the pen draws after the mouse was over the window" 1 "$(count '^draw$')"
expect "no pointer leave while the pen is over the window" 0 "$(count 'pointer-leave')"
expect "no tablet event without a proximity surface" 0 "$(count 'violation')"
expect "the stroke is carried by the tablet protocol" 1 "$(count '^ev down$')"

# Two strokes in a row: the second must draw too.
run "" 0 "$DRAW
tablet axis @NX @NY 0.4
tablet tip down @NX @NY
tablet tip up @NX @NY"
expect "both strokes draw" 2 "$(count '^draw$')"
expect "no pointer leave between strokes" 0 "$(count 'pointer-leave')"

# The mouse is over another window when the pen arrives: the client under the pen must get the pointer enter.
run "" 1 'motion 5 5
tablet proximity in @NX @NY
tablet axis @NX @NY 0.4
tablet tip down @NX @NY
tablet tip up @NX @NY'
expect "the pen draws when it comes from another window" 1 "$(count '^draw$')"
expect "the client under the pen gets the pointer enter" 1 "$(count '^pointer-enter$')"

# A workspace change and back, then the pen draws.
run 'bind = F1 workspace 2
bind = F2 workspace 1' 0 'motion @X @Y
tablet proximity in @NX @NY
tablet axis @NX @NY 0.4
key F1
key F2
tablet axis @NX @NY 0.4
tablet tip down @NX @NY
tablet tip up @NX @NY'
expect "the pen draws after a workspace change" 1 "$(count '^draw$')"
expect "no tablet event without a proximity surface after the change" 0 "$(count 'violation')"

# A drag that the pen starts (Qt starts it with the serial of the tip: a layer dragged in Krita's list): lifting
# the pen must drop it, and the next stroke must draw.
ARGS=-d run "" 0 'motion @X @Y
tablet proximity in @NX @NY
tablet axis @NX @NY 0.4
tablet tip down @NX @NY
tablet axis @NX @NY 0.6
tablet tip up @NX @NY
tablet axis @NX @NY 0.4
tablet tip down @NX @NY
tablet tip up @NX @NY'
ARGS=
expect "the pen starts a drag" 1 "$(count '^drag-start$')"
expect "lifting the pen ends the drag" 1 "$(count '^drag-end$')"
expect "the pen draws after the drag" 2 "$(count '^draw$')"

exit $([ "$fails" -eq 0 ] && echo 0 || echo 1)
