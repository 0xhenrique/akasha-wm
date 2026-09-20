# layout-undo / layout-redo, like Emacs' winner-mode.
last() { grep "^configure" "$1" | tail -n 1 | cut -d' ' -f1-3; }
keys key:Shift_L
sleep 0.3
window -a a
expect_state a current
window -a b
expect_state b current
akasha-test-window -v -a c > "$TEST_TMP/c" &
expect_state c current

ctl split-right
ctl split-below
wait_until "[ \"\$(last '$TEST_TMP/c')\" = 'configure 640 360' ]"
expect_state a visible
expect_state b visible

# pane-only, undone with MOD+z, redone
ctl pane-only
wait_until "[ \"\$(last '$TEST_TMP/c')\" = 'configure 1280 720' ]"
keys down:Super_L key:z up:Super_L
wait_until "[ \"\$(last '$TEST_TMP/c')\" = 'configure 640 360' ]"
expect_state c current
expect_state a visible
expect_state b visible
ctl layout-redo
wait_until "[ \"\$(last '$TEST_TMP/c')\" = 'configure 1280 720' ]"
expect_state a hidden
ctl layout-undo
wait_until "[ \"\$(last '$TEST_TMP/c')\" = 'configure 640 360' ]"

# a run of resizes is undone at once
ctl pane-grow
ctl pane-grow
ctl pane-grow
wait_until "[ \"\$(last '$TEST_TMP/c')\" = 'configure 640 468' ]"
ctl layout-undo
wait_until "[ \"\$(last '$TEST_TMP/c')\" = 'configure 640 360' ]"

# a buffer closed since is left out
ctl pane-only
wait_until "[ \"\$(last '$TEST_TMP/c')\" = 'configure 1280 720' ]"
ctl close a
expect_gone a
ctl layout-undo
wait_until "[ \"\$(last '$TEST_TMP/c')\" = 'configure 640 360' ]"
expect_state b visible
expect_eq "$(buffer_count)" 2 "buffers after undo"

# back to the start, and no further
for i in 1 2 3 4 5 6; do ctl layout-undo; done
wait_until "[ \"\$(last '$TEST_TMP/c')\" = 'configure 1280 720' ]"
expect_in_file "$COMPOSITOR_LOG" "no further layout undo"
expect_state b hidden
