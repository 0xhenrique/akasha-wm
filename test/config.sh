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

# a binding spelled with the real modifier replaces the default MOD one
window -a base
expect_state base current
keys down:Alt_L key:3 up:Alt_L
expect_in_file "$TEST_TMP/over" "^over$"
expect_state base current
# and unbinding it that way frees the key (MOD+2 would split)
keys down:Alt_L key:2 up:Alt_L
sleep 0.3
expect_state base current
