keys key:Shift_L
sleep 0.3
akasha-test-window -a target > "$TEST_TMP/target.log" &
expect_state target current
akasha-test-window -a source -s > "$TEST_TMP/source.log" &
expect_state source current

pointer_start
pointer abs 640 360
pointer press
expect_in_file "$TEST_TMP/source.log" "drag started"

# The overlay holds the keyboard mid-drag (as in dnd.sh) when the session locks.
keys key:Super_L
sleep 0.6
akasha-test-locker 4 > "$TEST_TMP/lock1.log" &
expect_in_file "$TEST_TMP/lock1.log" "^locked"
expect_in_file "$TEST_TMP/source.log" "source: cancelled"
pointer release
sleep 0.3
# Typed while locked: must reach the locker, never the overlay underneath.
keys type:target key:Return
expect_in_file "$TEST_TMP/lock1.log" "^key "
sleep 0.3
[ "$(state_of target)" = current ] && fail "keys typed while locked reached the overlay"
expect_in_file "$TEST_TMP/lock1.log" "unlocked" 80
# After unlocking the overlay has the keyboard again.
keys key:Escape
sleep 0.4
expect_state source current

# Without the overlay: the lock must take the keyboard from the dragging app.
pointer abs 640 360
pointer press
wait_until "[ \$(grep -c 'drag started' '$TEST_TMP/source.log') -ge 2 ]"
akasha-test-locker 3 > "$TEST_TMP/lock2.log" &
expect_in_file "$TEST_TMP/lock2.log" "^locked"
pointer release
sleep 0.3
keys type:x
expect_in_file "$TEST_TMP/lock2.log" "^key "
expect_in_file "$TEST_TMP/lock2.log" "unlocked" 60
exec 3>&-
