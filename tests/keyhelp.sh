#!/bin/sh
# Slow, bounce and sticky keys in the headless compositor (needs `make build/pacland-test`). Keys are injected through
# the test driver and what a binding did is read from the layout of the output. Run it from the pacland folder:
#     tests/keyhelp.sh
# The compositor is started once for each case and killed after it. Exit status 0: every case gave what was expected.

cd "$(dirname "$0")/.." || exit 2
[ -x build/pacland-test ] || { echo "build/pacland-test is not built: make build/pacland-test"; exit 2; }

. tests/headless.sh

BINDS='bind = shift+F layout floating
bind = F1 layout floating
bind = F2 layout tile
bind = shift+F2 layout tile'

# ---- sticky keys ----
start "sticky_keys = false
$BINDS"
cmd "raw Shift_L down"; cmd "raw Shift_L up"; sleep 0.1; cmd "key f"; sleep 0.2
expect "off: a tapped Shift is not held for the next key" tile "$(layout)"
cmd "key shift+f"; sleep 0.2
expect "off: Shift held with the key is a shortcut" floating "$(layout)"

start "sticky_keys = true
$BINDS"
cmd "raw Shift_L down"; cmd "raw Shift_L up"; sleep 0.1; cmd "key f"; sleep 0.2
expect "a tapped Shift is held for the next key" floating "$(layout)"
cmd "key f2"; sleep 0.2
expect "(F2 puts it back)" tile "$(layout)"
cmd "key f"; sleep 0.2
expect "it was let go after that one key" tile "$(layout)"
cmd "key shift+f"; sleep 0.2; cmd "key f2"; sleep 0.2; cmd "key f"; sleep 0.2
expect "Shift held in a chord does not stay" tile "$(layout)"

cmd "raw Shift_L down"; cmd "raw Shift_L up"; cmd "raw Shift_L down"; cmd "raw Shift_L up"; sleep 0.1
cmd "key f"; sleep 0.2
expect "tapped twice: locked" floating "$(layout)"
cmd "key f2"; sleep 0.2
expect "a locked Shift is in the modifiers of the next binding (Shift+F2)" tile "$(layout)"
cmd "key f"; sleep 0.2
expect "a locked Shift stays for every key" floating "$(layout)"
cmd "key f2"; sleep 0.2; cmd "raw Shift_L down"; cmd "raw Shift_L up"; sleep 0.1; cmd "key f"; sleep 0.2
expect "tapped a third time: let go" tile "$(layout)"

# ---- slow keys ----
start "slow_keys = 300
$BINDS"
cmd "key f1"; sleep 0.5
expect "a key let go at once is ignored" tile "$(layout)"
hold F1 0.15
expect "a key held less than the time is ignored" tile "$(layout)"
hold F1 0.6
expect "a key held long enough counts" floating "$(layout)"
hold F2 0.6
expect "(and so does the next)" tile "$(layout)"

# ---- bounce keys ----
start "$BINDS"
cmd "key f1"; cmd "key f2"; cmd "key f1"; sleep 0.3
expect "off: a key pressed again at once counts" floating "$(layout)"
start "bounce_keys = 400
$BINDS"
cmd "key f1"; sleep 0.1; cmd "key f2"; sleep 0.1; cmd "key f1"; sleep 0.3
expect "a key pressed again within the time is ignored" tile "$(layout)"
cmd "key f2"; sleep 0.1; cmd "key f2"; sleep 0.1
sleep 0.6; cmd "key f1"; sleep 0.3
expect "pressed again after the time it counts" floating "$(layout)"

# ---- all together, and the configuration given a bad value ----
start "sticky_keys = true
slow_keys = 200
bounce_keys = 100
$BINDS"
hold Shift_L 0.3; sleep 0.1; hold f 0.3
expect "sticky and slow keys together" floating "$(layout)"
start "slow_keys = 99999
bounce_keys = -3
sticky_keys = maybe
$BINDS"
cmd "key f1"; sleep 0.3
expect "a bad value leaves the keys as they were" floating "$(layout)"

[ $fails -eq 0 ] && echo "keyhelp: ok" || echo "keyhelp: $fails failed"
exit $fails
