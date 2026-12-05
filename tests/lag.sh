#!/bin/bash
# How long from a command until the change is on the screen, headless on the pixman renderer at 1280x720: a workspace
# switch between two workspaces that each show one window of a different color, and the time until a screenshot
# (grim) of the middle pixel shows the new color. The screenshot takes time too (the "floor", measured on a screen that
# does not change), so the numbers say more about the difference between compositors than about the lag itself.
#     tests/lag.sh [-r RUNS] [-g] [pacland] [sway] [hyprland]  (default: 40 runs, pacland and sway if installed)
# -g: each compositor runs as a window in the session you are in (the wayland backend, the GLES2 renderer: the GPU) instead of
# headless; hyprland only runs this way. A window appears on your screen for each run. The screenshot is taken from the
# compositor that is being measured, not from the session that hosts it.
# What it is not: the lag from the mouse or the keyboard to the light of a real screen (that needs a camera), a real
# output (no scan-out, no vertical sync), a GPU. Needs build/pacland-test and build/testclient, and grim. Exit status 77: nothing to run.

cd "$(dirname "$0")/.." || exit 2
RUNS=40; WHO=; GPU=0
while [ $# -gt 0 ]; do
    case $1 in
        -r) RUNS=$2; shift 2 ;;
        -g) GPU=1; shift ;;
        pacland|sway|hyprland) WHO="$WHO $1"; shift ;;
        *) echo "usage: tests/lag.sh [-r RUNS] [-g] [pacland] [sway] [hyprland]"; exit 2 ;;
    esac
done
for need in build/pacland-test build/testclient; do
    [ -x "$need" ] || { echo "skipped: $need is not built (make $need)"; exit 77; }
done
command -v grim > /dev/null || { echo "skipped: grim is not installed"; exit 77; }
case $WHO in *hyprland*) [ $GPU = 1 ] || { echo "hyprland needs -g (it is not run headless)"; exit 2; }; command -v Hyprland > /dev/null && command -v hyprctl > /dev/null || { echo "skipped: Hyprland is not installed"; exit 77; } ;; esac
[ $GPU = 0 ] || [ -n "$WAYLAND_DISPLAY" ] || { echo "skipped: -g runs in a Wayland session, and there is none"; exit 77; }
[ -n "$WHO" ] || { WHO=pacland; command -v sway > /dev/null && command -v swaymsg > /dev/null && WHO="pacland sway"; }

now_us() { echo $(( $(date +%s%N) / 1000 )); }

# lag_one NAME: prints the floor and the lag of each run, in microseconds, as "floor N" and "lag N".
lag_one() {
    local who=$1 RUN PID= CLIENTS=() SW SIG
    RUN=$(mktemp -d /tmp/pl.XXXXXX) || return 2
    chmod 700 "$RUN"
    local HOST_RT=$XDG_RUNTIME_DIR HOST_WL=$WAYLAND_DISPLAY BEFORE BACKEND
    if [ $GPU = 1 ]; then
        BEFORE=$(ls "$HOST_RT" | grep '^wayland-' | grep -v lock)
        BACKEND="WAYLAND_DISPLAY=$HOST_WL WLR_BACKENDS=wayland WLR_RENDERER=gles2"
    else
        export XDG_RUNTIME_DIR=$RUN
        unset WAYLAND_DISPLAY
        BACKEND="WLR_BACKENDS=headless WLR_RENDERER=pixman"
    fi
    stop_all() {
        for c in "${CLIENTS[@]}"; do kill "$c" 2> /dev/null; done
        exec 3>&- 2> /dev/null
        case $who in hyprland*) HYPRLAND_INSTANCE_SIGNATURE=$SIG hyprctl dispatch exit > /dev/null 2>&1; sleep 1 ;; esac    # it leaves a crash report if it is killed
        [ -n "$PID" ] && kill "$PID" 2> /dev/null && sleep 0.3 && kill -9 "$PID" 2> /dev/null
        rm -rf "$RUN"
        return 0        # a process that is already gone must not make the run fail
    }
    trap stop_all RETURN
    sock() {
        if [ $GPU = 1 ]; then ls "$HOST_RT" | grep '^wayland-' | grep -v lock | grep -vxF -e "$BEFORE" | head -1
        else ls "$RUN"/wayland-* 2> /dev/null | grep -v lock | head -1 | xargs -r basename; fi
    }
    spawn() { WAYLAND_DISPLAY=$(sock) build/testclient -t "window $1" -a "app$1" -c "$2" > /dev/null 2>&1 & CLIENTS+=($!); sleep 0.5; }
    case $who in
    pacland)
        mkfifo "$RUN/in"
        printf 'bar = none\nlauncher = none\nmod_opens_launcher = false\nwindow_bars = true\nbars_always = true\nbind = F1 workspace 1\nbind = F2 workspace 2\n' > "$RUN/c.conf"
        env $BACKEND build/pacland-test -c "$RUN/c.conf" < "$RUN/in" > "$RUN/out" 2> "$RUN/err" & PID=$!
        exec 3> "$RUN/in"
        ws() { echo "key f$1" >&3; }
        ;;
    sway)
        printf 'default_border normal\nfont pango:monospace 10\n' > "$RUN/c.conf"
        env $BACKEND sway -c "$RUN/c.conf" > "$RUN/out" 2> "$RUN/err" & PID=$!
        ;;
    hyprland)
        printf 'misc {\n disable_hyprland_logo = true\n disable_splash_rendering = true\n}\n' > "$RUN/c.conf"
        env WAYLAND_DISPLAY=$HOST_WL AQ_BACKENDS=wayland Hyprland -c "$RUN/c.conf" > "$RUN/out" 2> "$RUN/err" & PID=$!
        ;;
    esac
    for i in $(seq 60); do [ -n "$(sock)" ] && break; sleep 0.25; done
    [ -n "$(sock)" ] || { echo "$who did not start:" >&2; tail -5 "$RUN/err" >&2; return 2; }
    if [ "$who" = sway ]; then
        sleep 1
        SW="$XDG_RUNTIME_DIR/sway-ipc.$(id -u).$PID.sock"
        ws() { swaymsg -s "$SW" "workspace $1" > /dev/null; }
    fi
    if [ "$who" = hyprland ]; then
        sleep 1
        SIG=$(hyprctl instances -j | tr -d ' \n' | sed 's/},{/}\n{/g' | grep "\"pid\":$PID," | sed 's/.*"instance":"\([^"]*\)".*/\1/')
        [ -n "$SIG" ] || { echo "hyprland: its instance was not found" >&2; return 2; }
        export HYPRLAND_INSTANCE_SIGNATURE=$SIG
        ws() { hyprctl dispatch workspace "$1" > /dev/null; }
    fi
    # Four pixels wide: with some formats a row of one pixel is not a multiple of 4 bytes, and grim refuses it. The bytes are
    # compared as they come (the order of the channels depends on the format), after learning what each workspace shows.
    px() { WAYLAND_DISPLAY=$(sock) grim -g "100,360 4x1" -t ppm - 2> /dev/null | tail -c 12 | od -An -tx1 | tr -d ' \n'; }

    spawn 1 3060a0; ws 2; sleep 0.5; spawn 2 a03060; ws 1; sleep 1
    local c1 c2
    c1=$(px); ws 2; sleep 0.5; c2=$(px); ws 1; sleep 0.5
    [ -n "$c1" ] && [ -n "$c2" ] && [ "$c1" != "$c2" ] || { echo "$who: grim cannot take a screenshot of it, or the two workspaces do not show two colors (some outputs give a format that grim refuses: with -g, pacland and hyprland did, an output of 695 pixels at 3 bytes a pixel is not a whole number of 4-byte words)" >&2; return 2; }
    [ "$(px)" = "$c1" ] || { echo "workspace 1 does not show its color again" >&2; return 2; }
    for i in $(seq 20); do t0=$(now_us); px > /dev/null; echo "floor $(( $(now_us) - t0 ))"; done
    for i in $(seq "$RUNS"); do
        for n in 2 1; do
            want=$c1; [ $n = 2 ] && want=$c2
            t0=$(now_us); ws $n
            while [ "$(px)" != "$want" ]; do [ $(( $(now_us) - t0 )) -gt 2000000 ] && { echo "no change in 2 s" >&2; return 2; }; done
            echo "lag $(( $(now_us) - t0 ))"
            sleep 0.2
        done
    done
}

ALL=$(mktemp /tmp/pl-all.XXXXXX)
trap 'rm -f "$ALL"' EXIT
for w in $WHO; do
    echo "running $w" >&2
    ( lag_one "$w" ) | sed "s/^/$w /" >> "$ALL" || { echo "FAIL $w"; exit 1; }
done

stat() {    # NAME KIND: median, 90th percentile and best, in ms
    grep "^$1 $2 " "$ALL" | cut -d' ' -f3 | sort -n | awk '{ v[NR] = $1 / 1000 } END { if (!NR) { print "-"; exit } printf "%.1f / %.1f / %.1f", v[int((NR + 1) / 2)], v[int(NR * 0.9 + 0.5)], v[1] }'
}
echo "workspace switch to the new color on a screenshot, in ms: median / 90th percentile / best of ${RUNS}x2"
for w in $WHO; do printf '%-9s lag %-26s  (screenshot floor %s)\n' "$w" "$(stat "$w" lag)" "$(stat "$w" floor)"; done
