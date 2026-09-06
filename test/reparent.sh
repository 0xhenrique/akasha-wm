# A buffer that gets a parent after mapping becomes a dialog and leaves its pane.
ctl subscribe > "$TEST_TMP/events" &
window -a other
expect_state other current
ctl split-right
ctl pane-next
akasha-test-window -a main -L > "$TEST_TMP/main" &
expect_state late current
expect_state main hidden
# focus elsewhere when it happens (the dialog gets its parent a second after mapping)
ctl pane-next
expect_state other current
expect_in_file "$TEST_TMP/main" "^parented$"
expect_gone late
# its pane goes to the next hidden buffer, the dialog's own, which takes focus
expect_state main current
expect_state other visible
expect_eq "$(buffer_count)" 2 "buffers"
expect_in_file "$TEST_TMP/events" "^closed	late$"
expect_in_file "$COMPOSITOR_LOG" "buffer late became a dialog"

# the pane really is free again: switching around doesn't bring the dialog back
ctl pane-next
expect_state other current
ctl switch main
expect_state main current
ctl toggle
ctl toggle
expect_eq "$(buffer_count)" 2 "buffers after switching"
expect_state other visible
