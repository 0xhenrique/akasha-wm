keys key:Shift_L
sleep 0.3

# A menu opened at the bottom-right corner must flip back onto the output.
akasha-test-window -a menu -p > "$TEST_TMP/menu.log" &
expect_state menu current
expect_in_file "$TEST_TMP/menu.log" "^popup "
grep -q "^popup .* inside" "$TEST_TMP/menu.log" ||
	fail "popup off-screen: $(grep '^popup ' "$TEST_TMP/menu.log")"

# Same in the right-hand pane, whose window does not start at x = 0.
ctl split-right
ctl focus-right
akasha-test-window -a menu2 -p > "$TEST_TMP/menu2.log" &
expect_state menu2 current
expect_in_file "$TEST_TMP/menu2.log" "^popup "
grep -q "^popup .* inside" "$TEST_TMP/menu2.log" ||
	fail "popup off-screen in the right pane: $(grep '^popup ' "$TEST_TMP/menu2.log")"
