keys key:Shift_L
sleep 0.3
akasha-test-window -a target -r > "$TEST_TMP/target.log" &
expect_state target current
akasha-test-window -a source -s > "$TEST_TMP/source.log" &
expect_state source current

akasha-test-clip set "hello kill ring" &
sleep 0.5
akasha-test-clip set "second copy" &
sleep 0.5

# Shelve a file by dropping it on the overlay mid-drag
pointer_start
pointer abs 640 360
pointer press
expect_in_file "$TEST_TMP/source.log" "drag started"
keys key:Super_L
sleep 0.6
pointer abs 1000 400
pointer release
expect_in_file "$TEST_TMP/source.log" "source: finished"

# Shelf is now: file, "second copy", "hello kill ring". Copy the last one back
keys key:Right key:Down key:Down key:Return
wait_until '[ "$(akasha-test-clip get)" = "hello kill ring" ]'

# Drag the shelved file out into another buffer
ctl switch target
keys key:Super_L
sleep 0.6
# the first shelf row, below the preview of the selected buffer
pointer abs 1000 500
pointer press
pointer abs 1000 544
pointer abs 640 360
pointer release
expect_in_file "$TEST_TMP/target.log" "DROPPED file:///tmp/akasha-test.txt"
exec 3>&-
