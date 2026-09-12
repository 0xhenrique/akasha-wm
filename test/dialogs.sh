# Dialogs bigger than their pane stay on the output.
pointer_start
window -a base
expect_state base current
ctl split-right

# left pane (0..640): centered it would start at x=-180
akasha-test-window -v -a big -d -S 1000x600 > "$TEST_TMP/big" &
expect_state big current
sleep 0.5
pointer abs 900 400
expect_in_file "$TEST_TMP/big" "^enter dialog 900 340$"
ctl close big
expect_gone big

# right pane (640..1280), taller than the output: right edge and top kept
ctl pane-next
akasha-test-window -v -a tall -d -S 1000x800 > "$TEST_TMP/tall" &
expect_state tall current
sleep 0.5
pointer abs 290 400
expect_in_file "$TEST_TMP/tall" "^enter dialog 10 400$"

# a dialog that fits is still centered on its pane
ctl close tall
expect_gone tall
akasha-test-window -v -a small -d -S 200x100 > "$TEST_TMP/small" &
expect_state small current
sleep 0.5
pointer abs 900 400
expect_in_file "$TEST_TMP/small" "^enter dialog 40 90$"
