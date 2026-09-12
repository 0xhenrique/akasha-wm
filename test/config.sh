# Config syntax: comments after values.
keys key:Shift_L
sleep 0.3
expect_eq "$(grep -c "cannot parse" "$COMPOSITOR_LOG")" 1 "lines rejected"
grep -q "config:9: cannot parse: this line is bogus # still reported" "$COMPOSITOR_LOG" ||
	fail "bad line not reported: $(grep "cannot parse" "$COMPOSITOR_LOG")"

# a # inside a word stays
keys down:Alt_L key:u up:Alt_L
expect_in_file "$TEST_TMP/hash" "^a#b$"
keys down:Alt_L key:i up:Alt_L
expect_in_file "$TEST_TMP/kept" "^kept$"
