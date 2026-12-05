# The menu of an empty workspace (empty_workspace_menu): started on an empty workspace, kept while moving between empty ones, closed on one with windows.
# Needs `make build/pacland-test build/testclient`; run from the pacland folder. testclient -Z (a layer surface) stands for the menu.
. tests/headless.sh
start "empty_workspace_menu = $PWD/build/testclient -Z
bind = F1 workspace 1
bind = F2 workspace 2
bind = F3 workspace 3"
menus() { pgrep -fc "^[^ ]*build/testclient -Z" ; }
export XDG_RUNTIME_DIR=$RUN
sleep 0.5
expect "no menu at start" 0 "$(menus)"
cmd "key F2"; cmd "key F3"; cmd "key F2"
expect "no menu right after quick switches (debounce)" 0 "$(menus)"
sleep 1
expect "menu on empty ws 2" 1 "$(menus)"
cmd "key F3"; sleep 1
expect "still one menu on empty ws 3" 1 "$(menus)"
cmd "key F1"; sleep 1
expect "menu stays on empty ws 1" 1 "$(menus)"
WAYLAND_DISPLAY=$(ls $RUN | grep '^wayland-[0-9]*$' | head -1) build/testclient > /dev/null 2>&1 &
C=$!
sleep 1
cmd "key F2"; sleep 1
expect "menu on empty ws 2 (after window on 1)" 1 "$(menus)"
cmd "key F1"; sleep 1
expect "menu closed on ws with window" 0 "$(menus)"
cmd "key F2"; sleep 1
expect "menu again" 1 "$(menus)"
# the last window closed: the menu opens; dismissed (it exits by itself): not again until a window was shown
cmd "key F1"; sleep 1
expect "menu closed on ws 1 (window)" 0 "$(menus)"
kill $C 2>/dev/null; sleep 0.7
expect "no menu right after the last window closed" 0 "$(menus)"
sleep 1.5
expect "menu after the last window closed" 1 "$(menus)"
pkill -f "^[^ ]*build/testclient -Z"; sleep 1
cmd "key F2"; sleep 1
expect "dismissed menu stays away on another empty ws" 0 "$(menus)"
WAYLAND_DISPLAY=$(ls $RUN | grep '^wayland-[0-9]*$' | head -1) build/testclient > /dev/null 2>&1 &
W=$!
sleep 1
cmd "key F1"; sleep 1
kill $W 2>/dev/null; sleep 2.2
expect "menu comes back after a window was shown" 1 "$(menus)"
# a window that opens while the menu is up closes it
WAYLAND_DISPLAY=$(ls $RUN | grep '^wayland-[0-9]*$' | head -1) build/testclient > /dev/null 2>&1 &
W=$!
sleep 1
expect "menu closed by a new window" 0 "$(menus)"
kill $W 2>/dev/null; sleep 2.2
# a menu that is slow to start, left before it has a surface: closed when it makes one, and not a dismissal
start "empty_workspace_menu = sleep 1; $PWD/build/testclient -Z
bind = F1 workspace 1
bind = F2 workspace 2"
sleep 0.3
WAYLAND_DISPLAY=$(ls $RUN | grep '^wayland-[0-9]*$' | head -1) build/testclient > /dev/null 2>&1 &
W=$!
sleep 0.4
cmd "key F2"; sleep 0.5
cmd "key F1"; sleep 1.5
expect "slow menu does not appear on the ws with a window" 0 "$(menus)"
cmd "key F2"; sleep 2
expect "slow menu on the empty ws again" 1 "$(menus)"
kill $W 2>/dev/null
echo "fails=$fails"; [ "$fails" = 0 ]
