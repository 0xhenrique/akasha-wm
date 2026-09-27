# The overlay list as ibuffer: C-SPC marks, C-k closes, C-S-k kill!s.
keys key:Shift_L
sleep 0.3
window -a keep
expect_state keep current
window -a one
expect_state one current
window -a two
expect_state two current
window -a three
expect_state three current

# C-k closes the selected buffer; the overlay stays open
keys key:Super_L
sleep 0.6
keys type:one down:Control_L key:k up:Control_L
expect_gone one
ctl layers | grep -q "^akasha-overlay	overlay	.*	mapped$" || fail "overlay closed after C-k"

# marks, then C-k closes all of them
keys down:Control_L key:u up:Control_L type:two down:Control_L key:space up:Control_L
keys down:Control_L key:u up:Control_L type:three down:Control_L key:space up:Control_L
keys down:Control_L key:u up:Control_L type:keep
keys down:Control_L key:k up:Control_L
expect_gone two
expect_gone three
sleep 0.3
expect_state keep current
keys key:Escape

# C-S-k: kill! for an app that ignores being asked
window -a hung -T
expect_state hung current
keys key:Super_L
sleep 0.6
keys type:hung down:Control_L key:k up:Control_L
sleep 1
expect_state hung current
keys down:Control_L down:Shift_L key:k up:Shift_L up:Control_L
expect_gone hung
expect_in_file "$COMPOSITOR_LOG" "kill! hung: SIGTERM to pid"
keys key:Escape
