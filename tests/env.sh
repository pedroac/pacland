#!/bin/sh
# The "env" settings in the headless compositor: what a program pacland starts is given, before and
# after a reload. Run from the pacland folder after `make build/pacland-test`:
#     tests/env.sh
# Exit status 0: every case gave what was expected.

cd "$(dirname "$0")/.." || exit 2
[ -x build/pacland-test ] || { echo "build/pacland-test is not built: make build/pacland-test"; exit 2; }

. tests/headless.sh

export PACLAND_T_OLD=session
unset QT_QPA_PLATFORM PACLAND_T_LIST
start 'env = PACLAND_T_NEW=$XDG_RUNTIME_DIR/s
env = PACLAND_T_OLD=conf
env = PACLAND_T_LIST=a:$PACLAND_T_LIST
env = QT_QPA_PLATFORM=xcb
bind = F1 exec echo "$PACLAND_T_NEW $PACLAND_T_OLD $PACLAND_T_LIST $QT_QPA_PLATFORM" > "$XDG_RUNTIME_DIR/seen"'

seen() { rm -f "$RUN/seen"; cmd "key f1"; sleep 0.5; cat "$RUN/seen" 2> /dev/null; }
expect "a program gets the variables, expanded, over ours and the session's" "$RUN/s conf a: xcb" "$(seen)"

# a reload: a removed line is undone and a list does not grow
sed -i '/^env = PACLAND_T_OLD=conf/d; /^env = QT_QPA/d' "$RUN/c.conf"
kill -HUP "$PID"; sleep 0.5
expect "after a reload" "$RUN/s session a: wayland" "$(seen)"

# askpass and ssh_agent: a chosen one is given, an "env" line wins over it
unset SSH_ASKPASS SSH_ASKPASS_REQUIRE SUDO_ASKPASS SSH_AUTH_SOCK
start 'askpass = /bin/true
ssh_agent = $XDG_RUNTIME_DIR/a
env = SUDO_ASKPASS=/bin/false
bind = F1 exec echo "$SSH_ASKPASS $SSH_ASKPASS_REQUIRE $SUDO_ASKPASS $SSH_AUTH_SOCK" > "$XDG_RUNTIME_DIR/seen"'
expect "askpass and ssh_agent" "/bin/true prefer /bin/false $RUN/a" "$(seen)"
sed -i 's/^askpass = .*/askpass = none/; s/^ssh_agent = .*/ssh_agent = none/' "$RUN/c.conf"
kill -HUP "$PID"; sleep 0.5
expect "turned off on reload" "  /bin/false " "$(seen)"

[ "$fails" -eq 0 ] && echo "env: ok"
exit "$fails"
