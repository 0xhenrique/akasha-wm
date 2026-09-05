# Idle inhibitors count only while their window can be seen.
akasha-test-window -I -a video &
video=$!
expect_state video current
akasha-test-idle 800 > "$TEST_TMP/idle" &
sleep 1.6
grep -q '^idle$' "$TEST_TMP/idle" && fail "went idle under a visible inhibiting window"

# hidden behind another buffer: no longer counts
window -a other
expect_state other current
expect_in_file "$TEST_TMP/idle" "^idle$"

# visible again in a split: counts, and idle clients hear they resumed
ctl split-right
expect_state video visible
expect_in_file "$TEST_TMP/idle" "^resumed$"
sleep 1.6
expect_eq "$(grep -c '^idle$' "$TEST_TMP/idle")" 1 "went idle again under a visible inhibitor"

# the window going away takes its inhibitor along
kill $video
expect_gone video
( wait_until "[ \$(grep -c '^idle\$' '$TEST_TMP/idle') = 2 ]" ) ||
	fail "no idle after the inhibitor left: $(tr '\n' ' ' < "$TEST_TMP/idle")"
