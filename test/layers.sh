# Layer-shell exclusive zones: panes shrink around bars.
akasha-test-window -v -a full > "$TEST_TMP/win" &
expect_state full current
expect_in_file "$TEST_TMP/win" "^configure 1280 720"

akasha-test-layer -s 30 > "$TEST_TMP/top" &
top=$!
expect_in_file "$TEST_TMP/top" "^configure 1280 30$"
expect_in_file "$TEST_TMP/win" "^configure 1280 690"

# a second bar, at the bottom, stacks with the first
akasha-test-layer -e bottom -s 20 > "$TEST_TMP/bottom" &
bottom=$!
expect_in_file "$TEST_TMP/bottom" "^configure 1280 20$"
expect_in_file "$TEST_TMP/win" "^configure 1280 670"

# zone -1 (like akasha's overlay) and 0 take no space
akasha-test-layer -l overlay -s 50 -z -1 > "$TEST_TMP/over" &
over=$!
akasha-test-layer -l bottom -e left -s 40 -z 0 > "$TEST_TMP/side" &
side=$!
expect_in_file "$TEST_TMP/over" "^configure 1280 50$"
# the zone-0 bar sits between the two exclusive ones
expect_in_file "$TEST_TMP/side" "^configure 40 670$"
sleep 0.3
expect_eq "$(tail -n 1 "$TEST_TMP/win" | cut -d' ' -f1-3)" "configure 1280 670" "zones -1 and 0 took space"
kill $over $side

# splits share the usable area
ctl split-right
akasha-test-window -v -a second > "$TEST_TMP/second" &
expect_state second current
expect_in_file "$TEST_TMP/second" "^configure 640 670"

kill $top
expect_in_file "$TEST_TMP/second" "^configure 640 700"
kill $bottom
expect_in_file "$TEST_TMP/second" "^configure 640 720"
