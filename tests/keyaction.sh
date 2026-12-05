#!/bin/sh
# The "key" action (and so padbind = N key ...) in the headless compositor: a binding sends a key to the window that
# has the keyboard, with the modifiers its level needs. The window is wev (the Wayland event viewer; the test is
# skipped without it) and what it saw is read from its output. Needs `make build/pacland-test`. From the pacland folder:
#     tests/keyaction.sh
# Exit status 0: every case gave what was expected.

cd "$(dirname "$0")/.." || exit 2
[ -x build/pacland-test ] || { echo "build/pacland-test is not built: make build/pacland-test"; exit 2; }
command -v wev > /dev/null || { echo "skipped: wev is not installed"; exit 0; }

. tests/headless.sh

start "bind = F1 key ctrl+z
bind = F2 key bracketleft
bind = F3 key ctrl+shift+z
bind = F4 key a
bind = F5 key Escape"
XDG_RUNTIME_DIR=$RUN WAYLAND_DISPLAY=wayland-0 stdbuf -oL wev > "$RUN/wev.out" 2>&1 &
WEV=$!
sleep 1.5

# What wev saw after pressing F-key: the symbols of the key events, and the modifiers held at the time.
saw() { cmd "key $1"; sleep 0.5; }
saw f1; saw f2; saw f3; saw f4; saw f5
kill $WEV 2> /dev/null; wait $WEV 2> /dev/null

syms=$(grep -A1 "state: 1 (pressed)" "$RUN/wev.out" | grep -o "sym: [A-Za-z_0-9]*" | cut -d' ' -f2 | tr '\n' ' ')
expect "the keys that reached the window, in order" "z bracketleft Z a Escape " "$syms"
ctrl=$(grep -c "depressed: .*Control" "$RUN/wev.out")
expect "Control was held for ctrl+z and ctrl+shift+z" 2 "$ctrl"

[ "$fails" -eq 0 ] && echo "keyaction: ok"
exit "$fails"
