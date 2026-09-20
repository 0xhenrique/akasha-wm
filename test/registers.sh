# Layout registers: MOD+x r w KEY saves the panes, MOD+x r j KEY puts them back.
last() { grep "^configure" "$1" | tail -n 1 | cut -d' ' -f1-3; }
ctl subscribe > "$TEST_TMP/events" &
keys key:Shift_L
sleep 0.3
window -a a
expect_state a current
window -a b
expect_state b current
akasha-test-window -v -a c > "$TEST_TMP/c" &
expect_state c current
ctl split-right
wait_until "[ \"\$(last '$TEST_TMP/c')\" = 'configure 640 720' ]"

keys down:Super_L key:x up:Super_L key:r key:w
expect_in_file "$TEST_TMP/events" "^chord	Save layout to register:$"
keys key:a
expect_in_file "$COMPOSITOR_LOG" "layout saved to register a"
expect_in_file "$TEST_TMP/events" "^chord-end$"

ctl pane-only
ctl split-below
wait_until "[ \"\$(last '$TEST_TMP/c')\" = 'configure 1280 360' ]"
expect_state b visible

keys down:Super_L key:x up:Super_L key:r key:j key:a
wait_until "[ \"\$(last '$TEST_TMP/c')\" = 'configure 640 720' ]"
expect_state b visible
expect_state c current
expect_in_file "$COMPOSITOR_LOG" "layout loaded from register a"

# loading is a layout change like any other
ctl layout-undo
wait_until "[ \"\$(last '$TEST_TMP/c')\" = 'configure 1280 360' ]"

# by argument, from akashactl
ctl layout-save q
ctl pane-only
wait_until "[ \"\$(last '$TEST_TMP/c')\" = 'configure 1280 720' ]"
ctl layout-load q
wait_until "[ \"\$(last '$TEST_TMP/c')\" = 'configure 1280 360' ]"
ctl layout-load z
expect_in_file "$COMPOSITOR_LOG" "register z is empty"
ctl layout-save ab
expect_in_file "$COMPOSITOR_LOG" 'a register is one printable character, not "ab"'

# Escape gives up on naming one
keys down:Super_L key:x up:Super_L key:r key:j key:Escape
sleep 0.3
expect_eq "$(grep -c "layout loaded" "$COMPOSITOR_LOG")" 2 "loads after Escape"

# a buffer closed since leaves its pane to a hidden one
ctl close b
expect_gone b
ctl layout-load a
wait_until "[ \"\$(last '$TEST_TMP/c')\" = 'configure 640 720' ]"
expect_state a visible
