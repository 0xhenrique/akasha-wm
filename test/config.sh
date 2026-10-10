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

# numbers out of bounds are refused, not used: a scale of 1e20 aborted akasha
# (found by the fuzz test)
cat > "$XDG_CONFIG_HOME/akasha/config" <<'END'
output * scale 99999999999999999999
output * scale inf
output * scale nan
output * mode 0x0
output * mode 99999999999x720
output * mode 1280x720@0
output * position 2147483647,0
border 99999999999
repeat -5 600
repeat 25 x
END
ctl reload
expect_in_file "$COMPOSITOR_LOG" "config:10: cannot parse: repeat 25 x"
expect_eq "$(grep -c "config:[0-9]*: cannot parse: \(output\|border\|repeat\)" "$COMPOSITOR_LOG")" 10 \
	"bad numbers refused"
sleep 0.5
ctl list > /dev/null || fail "akasha is gone"
printf 'output * scale 1.5 mode 1280x720@60 position 0,0\nborder 3\nrepeat 30 500\n' \
	> "$XDG_CONFIG_HOME/akasha/config"
ctl reload
sleep 0.3
expect_eq "$(grep -c "config:[0-9]*: cannot parse: \(output\|border\|repeat\)" "$COMPOSITOR_LOG")" 10 \
	"good numbers refused"
