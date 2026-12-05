#!/bin/bash
# How much CPU a compositor uses for the same scripted work, headless on the pixman renderer at 1280x720: six windows of
# tests/testclient (four on workspace 1, two on workspace 2), then a few phases of STEPS steps each: a tiled window resized,
# workspaces switched, a floating window moved and resized. The CPU time of the compositor process is read from /proc.
# Not part of `make headless`: it measures, it does not check. Compares pacland with sway when sway is installed.
#     tests/bench.sh [-n STEPS] [-r RUNS] [-g] [pacland] [sway] [hyprland] [hyprland-noanim]
#                                                       (default: 200 steps, 3 runs, pacland and sway if installed)
# hyprland (animations as they come) and hyprland-noanim only run with -g: its headless backend does not work without a seat and
# draws with the GPU anyway, and its numbers changed from one run to another there.
# -g: instead of headless, each compositor runs as a window in the session you are in (the wayland backend, the GLES2
# renderer: the GPU), and the use of the NVIDIA GPU is sampled once a second with `nvidia-smi pmon` (the compositor's own
# share) and `nvidia-smi` (the whole GPU, which includes the session that hosts it, the same for every compositor). A window
# appears on your screen for each run. Use -n 800 or more (20 s a phase): one sample a second is a coarse clock.
# What the numbers are not: a GPU, a real screen, real programs, or the frame rate. The tiled resize is not the same work in the two:
# pacland has no keyboard resize of tiled windows, so the pointer drags the gap between two tiles (1 px a step); sway gets
# `resize grow width 10px`. CPU time has a resolution of 10 ms. Needs: build/pacland-test and build/testclient (`make
# build/pacland-test build/testclient`); sway and swaymsg for sway. Exit status 77: nothing to run.

cd "$(dirname "$0")/.." || exit 2
STEPS=200; RUNS=3; WHO=; GPU=0
while [ $# -gt 0 ]; do
    case $1 in
        -n) STEPS=$2; shift 2 ;;
        -r) RUNS=$2; shift 2 ;;
        -g) GPU=1; shift ;;
        pacland|sway|hyprland|hyprland-noanim) WHO="$WHO $1"; shift ;;
        *) echo "usage: tests/bench.sh [-n STEPS] [-r RUNS] [-g] [pacland] [sway] [hyprland] [hyprland-noanim]"; exit 2 ;;
    esac
done
for need in build/pacland-test build/testclient; do
    [ -x "$need" ] || { echo "skipped: $need is not built (make $need)"; exit 77; }
done
[ -n "$WHO" ] || { WHO=pacland; command -v sway > /dev/null && command -v swaymsg > /dev/null && WHO="pacland sway"; }
case $WHO in *hyprland*) [ $GPU = 1 ] || { echo "hyprland needs -g (it is not run headless)"; exit 2; }; command -v Hyprland > /dev/null && command -v hyprctl > /dev/null || { echo "skipped: Hyprland is not installed"; exit 77; } ;; esac
case $WHO in *sway*) command -v sway > /dev/null && command -v swaymsg > /dev/null || { echo "skipped: sway is not installed"; exit 77; } ;; esac

if [ $GPU = 1 ]; then
    command -v nvidia-smi > /dev/null || { echo "skipped: -g needs nvidia-smi"; exit 77; }
    [ -n "$WAYLAND_DISPLAY" ] || { echo "skipped: -g runs in a Wayland session, and there is none"; exit 77; }
fi

PAUSE=0.02      # between two steps, so that a frame can be drawn

# run_one NAME: one run of the workload; prints "NAME PHASE CPU_SECONDS" for each phase.
run_one() {
    local who=$1 RUN PID= CLIENTS=() SW SIG
    RUN=$(mktemp -d /tmp/pb.XXXXXX) || return 2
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
    ticks() { awk '{print $14 + $15}' "/proc/$PID/stat"; }
    # the socket of the compositor: the only one in its own directory, or the new one beside the session's
    sock() {
        if [ $GPU = 1 ]; then ls "$HOST_RT" | grep '^wayland-' | grep -v lock | grep -vxF -e "$BEFORE" | head -1
        else ls "$RUN"/wayland-* 2> /dev/null | grep -v lock | head -1 | xargs -r basename; fi
    }
    spawn() { WAYLAND_DISPLAY=$(sock) build/testclient -t "window $1" -a "app$1" -c "$2" > /dev/null 2>&1 & CLIENTS+=($!); sleep 0.4; }

    case $who in
    pacland)
        mkfifo "$RUN/in"
        printf 'bar = none\nlauncher = none\nmod_opens_launcher = false\nwindow_bars = true\nbars_always = true\ngap = 6\nbind = F1 workspace 1\nbind = F2 workspace 2\nbind = F5 float\nbind = F3 resize right\nbind = F4 resize left\nbind = F6 move right\nbind = F7 move left\n' > "$RUN/c.conf"
        env $BACKEND build/pacland-test -c "$RUN/c.conf" < "$RUN/in" > "$RUN/out" 2> "$RUN/err" & PID=$!
        exec 3> "$RUN/in"
        k() { echo "key $1" >&3; }
        ws() { k "f$1"; }; grow() { k f3; }; shrink() { k f4; }; flt() { k f5; }; mvr() { k f6; }; mvl() { k f7; }
        ;;
    sway)
        printf 'default_border normal\nfont pango:monospace 10\n' > "$RUN/c.conf"
        env $BACKEND sway -c "$RUN/c.conf" > "$RUN/out" 2> "$RUN/err" & PID=$!
        ;;
    hyprland|hyprland-noanim)
        printf 'misc {\n disable_hyprland_logo = true\n disable_splash_rendering = true\n}\n' > "$RUN/c.conf"
        [ "$who" = hyprland-noanim ] && printf 'animations {\n enabled = false\n}\n' >> "$RUN/c.conf"
        env WAYLAND_DISPLAY=$HOST_WL AQ_BACKENDS=wayland Hyprland -c "$RUN/c.conf" > "$RUN/out" 2> "$RUN/err" & PID=$!
        ;;
    esac
    for i in $(seq 60); do [ -n "$(sock)" ] && break; sleep 0.25; done
    [ -n "$(sock)" ] || { echo "$who did not start:" >&2; tail -5 "$RUN/err" >&2; return 2; }
    if [ "$who" = sway ]; then
        sleep 1
        SW="$XDG_RUNTIME_DIR/sway-ipc.$(id -u).$PID.sock"
        m() { swaymsg -s "$SW" "$1" > /dev/null; }
        ws() { m "workspace $1"; }; grow() { m "resize grow width 10px"; }; shrink() { m "resize shrink width 10px"; }
        flt() { m "floating toggle"; }; mvr() { m "move right 10px"; }; mvl() { m "move left 10px"; }
    fi
    case $who in hyprland*)
        sleep 1
        # its instance is named by a hash, a time and a random number, not by its process: `hyprctl instances` says which is ours
        SIG=$(hyprctl instances -j | tr -d ' \n' | sed 's/},{/}\n{/g' | grep "\"pid\":$PID," | sed 's/.*"instance":"\([^"]*\)".*/\1/')
        [ -n "$SIG" ] || { echo "hyprland: its instance was not found" >&2; return 2; }
        export HYPRLAND_INSTANCE_SIGNATURE=$SIG
        m() { hyprctl dispatch "$@" > /dev/null; }
        ws() { m workspace "$1"; }; grow() { m resizeactive 10 0; }; shrink() { m resizeactive -10 0; }
        flt() { m togglefloating; }; mvr() { m moveactive 10 0; }; mvl() { m moveactive -10 0; }
        ;;
    esac
    [ -d "/proc/$PID" ] || { echo "$who died" >&2; return 2; }

    spawn 1 3060a0; spawn 2 a03060; spawn 3 60a030; spawn 4 a0a030
    ws 2; sleep 0.3; spawn 5 30a0a0; spawn 6 a030a0; ws 1; sleep 1
    case $who in hyprland*)     # its commands must have reached it: the six windows are there, two of them on workspace 2
        [ "$(hyprctl clients -j | grep -c '"class"')" = 6 ] || { echo "hyprland: the windows are not there (its commands do not reach it)" >&2; return 2; } ;;
    esac

    local OUT=
    case $who in
    pacland) echo dump >&3; sleep 0.5; OUT=$(grep '^output' "$RUN/out" | tail -1 | sed 's/^output [0-9]* [^ ]* [0-9,-]* \([0-9]*x[0-9]*\).*/\1/') ;;
    sway) OUT=$(swaymsg -s "$SW" -t get_outputs -r | tr -d ' \n' | grep -o '"current_mode":{"width":[0-9]*,"height":[0-9]*' | head -1 | sed 's/.*"width":\([0-9]*\),"height":\([0-9]*\)/\1x\2/') ;;
    hyprland*) OUT=$(hyprctl monitors -j | tr -d ' \n' | grep -o '"width":[0-9]*,"height":[0-9]*' | grep -v '"width":0' | head -1 | sed 's/"width":\([0-9]*\),"height":\([0-9]*\)/\1x\2/') ;;
    esac
    echo "$who|output|size|$OUT"

    phase() {       # NAME FUNCTION: prints "WHO|PHASE|METRIC|VALUE"
        local t0 t1 smp1= smp2=
        if [ $GPU = 1 ]; then
            nvidia-smi pmon -s u -d 1 -o T > "$RUN/pmon" 2> /dev/null & smp1=$!
            nvidia-smi --query-gpu=utilization.gpu --format=csv,noheader,nounits -l 1 > "$RUN/gpu" 2> /dev/null & smp2=$!
        fi
        t0=$(ticks); $2; t1=$(ticks)
        awk -v w="$who" -v p="$1" -v a="$t0" -v b="$t1" 'BEGIN { printf "%s|%s|cpu|%.2f\n", w, p, (b - a) / 100 }'
        if [ $GPU = 1 ]; then
            kill $smp1 $smp2 2> /dev/null; wait $smp1 $smp2 2> /dev/null
            # the share of the compositor (sm %) over the seconds sampled: a second without a line for it is 0
            awk -v w="$who" -v p="$1" -v pid="$PID" '$1 ~ /^[0-9]+:[0-9]+:[0-9]+$/ { t[$1] = 1; if ($3 == pid && $5 ~ /^[0-9]+$/) sum += $5 }
                END { n = 0; for (k in t) n++; printf "%s|%s|gpu (this compositor)|%.1f\n", w, p, n ? sum / n : 0 }' "$RUN/pmon"
            awk -v w="$who" -v p="$1" '$1 ~ /^[0-9]+$/ { sum += $1; n++ } END { printf "%s|%s|gpu (whole, with the host)|%.1f\n", w, p, n ? sum / n : 0 }' "$RUN/gpu"
        fi
    }
    local h=$((STEPS / 2))
    idle() { sleep 3; }
    resize_tiled() {
        if [ "$who" = pacland ]; then
            echo "motion 640 200" >&3; sleep 0.2; echo "button left down" >&3; sleep 0.2
            for i in $(seq $h); do echo "motion $((640 + i % 100)) 200" >&3; sleep $PAUSE; done
            for i in $(seq $h); do echo "motion $((640 + (h - i) % 100)) 200" >&3; sleep $PAUSE; done
            echo "button left up" >&3; sleep 0.2
            return
        fi
        for i in $(seq $h); do grow; sleep $PAUSE; done
        for i in $(seq $h); do shrink; sleep $PAUSE; done
    }
    switch_ws() { for i in $(seq $h); do ws 2; sleep $PAUSE; ws 1; sleep $PAUSE; done; }
    floating() {        # back and forth, so that the window stays on the screen: a window moved out of sight costs nothing
        flt; sleep 0.3
        for i in $(seq $h); do mvr; sleep $PAUSE; mvl; sleep $PAUSE; done
        for i in $(seq $h); do grow; sleep $PAUSE; shrink; sleep $PAUSE; done
        flt; sleep 0.3
    }
    phase "idle (3 s)" idle
    phase "tiled resize" resize_tiled
    phase "workspace switch" switch_ws
    phase "floating move+size" floating
}

ALL=$(mktemp /tmp/pb-all.XXXXXX)
trap 'rm -f "$ALL"' EXIT
for r in $(seq "$RUNS"); do
    for w in $WHO; do
        echo "run $r: $w" >&2
        ( run_one "$w" ) >> "$ALL" || { echo "FAIL $w"; exit 1; }
    done
done

UNIT="CPU seconds of the compositor"
[ $GPU = 1 ] && UNIT="CPU seconds of the compositor (and the GPU use in percent, sampled once a second)"
echo "$UNIT for $STEPS steps (median of $RUNS runs, and the range)"
printf '%-34s' ""; for w in $WHO; do printf '%-24s' "$w"; done; echo
printf '%-34s' "output"; for w in $WHO; do printf '%-24s' "$(grep -F "$w|output|size|" "$ALL" | head -1 | cut -d'|' -f4)"; done; echo
for p in "idle (3 s)" "tiled resize" "workspace switch" "floating move+size"; do
    for m in cpu "gpu (this compositor)" "gpu (whole, with the host)"; do
        [ "$m" != cpu ] && [ $GPU != 1 ] && continue
        label=$p; [ "$m" != cpu ] && label="  $m"
        printf '%-34s' "$label"
        for w in $WHO; do
            grep -F "$w|$p|$m|" "$ALL" | cut -d'|' -f4 | sort -n | awk '{ v[NR] = $1 } END { printf "%-24s", sprintf("%.2f (%.2f-%.2f)", v[int((NR + 1) / 2)], v[1], v[NR]) }'
        done
        echo
    done
done
