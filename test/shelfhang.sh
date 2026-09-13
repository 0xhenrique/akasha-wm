# The shelf's clipboard pipes don't block the overlay.
keys key:Shift_L
sleep 0.3
# a copy bigger than a pipe holds lands on the shelf
akasha-test-clip big 200000 &
sleep 1
# the overlay serves it from the shelf
keys key:Super_L
sleep 0.6
keys key:Right key:Return
wait_until '[ "$(akasha-test-clip get | wc -c)" = 200001 ]'

# an app that starts a paste and never reads it...
akasha-test-clip hold > "$TEST_TMP/hold" &
hold=$!
expect_in_file "$TEST_TMP/hold" "^holding$"
sleep 0.3
# ...doesn't stop the overlay from serving the next one
got=$(timeout 5 akasha-test-clip get | wc -c)
kill $hold
expect_eq "$got" 200001 "bytes pasted while another paste hangs"
