keys key:Shift_L
sleep 0.3
akasha-test-window -a target -r > "$TEST_TMP/target.log" &
expect_state target current
akasha-test-window -a source -s > "$TEST_TMP/source.log" &
expect_state source current

pointer_start
pointer abs 640 360
pointer press
expect_in_file "$TEST_TMP/source.log" "drag started"

keys key:Super_L
sleep 0.6
keys type:target key:Return
expect_state target current
pointer abs 645 365
pointer release
expect_in_file "$TEST_TMP/target.log" "DROPPED file:///tmp/akasha-test.txt"

# The keyboard works normally once the drag is over.
keys key:Super_L
sleep 0.6
keys type:source key:Return
expect_state source current
exec 3>&-
