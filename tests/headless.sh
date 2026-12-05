# Shared by the scripts that run the headless compositor (keyhelp.sh, magnify.sh, bardrag.sh, tablet.sh, popup.sh, env.sh): `. tests/headless.sh` from the pacland
# folder. start "config lines" runs a compositor with them (no bar, no launcher); cmd sends a command to the test driver
# (tests/driver.c); layout says the layout of the first output; expect "what" want got counts a failure.

# A Wayland socket path is limited to about 100 bytes, so the runtime directory must be short.
RUN=$(mktemp -d /tmp/pk.XXXXXX) || exit 2
chmod 700 "$RUN"
PID=
fails=0
trap 'stop; rm -rf "$RUN"' EXIT

stop() {
    # A sanitizer build of the compositor (make build/pacland-test with -fsanitize) says what it found in its log.
    if [ -n "$PID" ] && grep -qE "AddressSanitizer|runtime error" "$RUN/err" 2> /dev/null; then
        echo "FAIL the compositor reported:"; grep -E "AddressSanitizer|runtime error" "$RUN/err" | head -3
        fails=$((fails + 1))
    fi
    exec 3>&- 2>/dev/null
    [ -n "$PID" ] && kill "$PID" 2>/dev/null && wait "$PID" 2>/dev/null
    PID=
}

# start "config lines": a compositor with that configuration, no bar, no launcher.
start() {
    stop
    rm -f "$RUN/in" "$RUN/out" "$RUN/err"
    mkfifo "$RUN/in"
    printf 'bar = none\nlauncher = none\nmod_opens_launcher = false\n%s\n' "$1" > "$RUN/c.conf"
    # No session bus: the compositor's notifications (notify-send) must not reach the real desktop.
    DBUS_SESSION_BUS_ADDRESS=unix:path=$RUN/none XDG_RUNTIME_DIR=$RUN XDG_CONFIG_HOME=$RUN/xdg WLR_BACKENDS=headless WLR_RENDERER=pixman \
        build/pacland-test -c "$RUN/c.conf" < "$RUN/in" > "$RUN/out" 2> "$RUN/err" &
    PID=$!
    exec 3> "$RUN/in"
    n=0
    while [ "$(layout)" = "?" ]; do                     # until it answers
        n=$((n + 1)); [ $n -gt 40 ] && { echo "the compositor did not start:"; cat "$RUN/err"; exit 2; }
        sleep 0.25
    done
}

cmd() { echo "$*" >&3; }

# The layout of the first output now: tile, floating or monocle ("?" if it does not answer).
layout() {
    before=$(grep -c '^end' "$RUN/out" 2>/dev/null)
    echo dump >&3 2>/dev/null
    i=0
    while [ "$(grep -c '^end' "$RUN/out" 2>/dev/null)" = "$before" ]; do
        i=$((i + 1)); [ $i -gt 20 ] && { echo "?"; return; }
        sleep 0.1
    done
    grep '^output' "$RUN/out" | tail -1 | sed 's/.*layout=//'
}

# hold KEY SECONDS: a key down, held, and up.
hold() { cmd "raw $1 down"; sleep "$2"; cmd "raw $1 up"; sleep 0.1; }

# expect "what" want got
expect() {
    if [ "$2" = "$3" ]; then echo "ok   $1"; else echo "FAIL $1: wanted $2, got $3"; fails=$((fails + 1)); fi
}

