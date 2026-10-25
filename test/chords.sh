# Key sequences from the config (MOD+x 3): no defaults, no which-key strip.
ctl subscribe > "$TEST_TMP/events" &
keys key:Shift_L
sleep 0.3
expect_eq "$(grep -c "cannot parse" "$COMPOSITOR_LOG")" 2 "bad bind lines"
# none of the old defaults
for action in kill pane-dedicate layout-save other-pane; do
	ctl actions | grep "^$action	" | grep -q "Super+x" && fail "$action still has a default sequence"
done

window -a a
expect_state a current
akasha-test-window -a b -k > "$TEST_TMP/b" &
expect_state b current

# a sequence bound in the config
keys down:Super_L key:x up:Super_L key:3
expect_state a visible
expect_state b current
expect_in_file "$TEST_TMP/events" "^chord	Super+x	"
grep "^chord	Super+x	" "$TEST_TMP/events" | grep -q "	3	split-right" || fail "event lacks 3 split-right"
expect_in_file "$TEST_TMP/events" "^chord-end$"
# neither key of the sequence reached the window
grep -q "^key 45 " "$TEST_TMP/b" && fail "x reached the window"
grep -q "^key 4 " "$TEST_TMP/b" && fail "3 reached the window"

# a key that leads nowhere ends it; the overlay shows nothing meanwhile
keys down:Super_L key:x up:Super_L
sleep 0.8
ctl layers | grep -q "^akasha-hint" && fail "a which-key strip"
keys key:z
expect_in_file "$COMPOSITOR_LOG" "Super+x z is undefined"
grep -q "^key 44 " "$TEST_TMP/b" && fail "z reached the window"

# nested prefixes and repeated modifiers
keys down:Super_L key:x up:Super_L key:r key:w
expect_in_file "$TEST_TMP/rw" "^w$"
grep "^chord	Super+x	" "$TEST_TMP/events" | grep -q "	r	+prefix" || fail "event lacks r +prefix"
expect_in_file "$TEST_TMP/events" "^chord	Super+x r	w	spawn echo w"
keys down:Super_L key:c key:c up:Super_L
expect_in_file "$TEST_TMP/cc" "^cc$"

# unbinding a sequence
keys down:Super_L key:x up:Super_L key:1
sleep 0.3
expect_state a visible

# a key named like an action, written as xkb names it
keys down:Super_L key:x up:Super_L key:Next
sleep 0.3
expect_eq "$(grep -c "is undefined" "$COMPOSITOR_LOG")" 1 "Next as a key"

# tapping the modifier gives up, without opening the overlay
keys down:Super_L key:x up:Super_L key:Super_L
expect_in_file "$TEST_TMP/events" "^chord-end$"
sleep 0.3
ctl layers | grep -q "^akasha-overlay" && fail "the tap opened the overlay"
keys key:3
sleep 0.3
grep -q "^key 4 pressed" "$TEST_TMP/b" || fail "3 after giving up didn't reach the window"

# M-x shows sequences next to single keys
ctl actions | grep -q "^split-right	Super+3, Super+x 3$" || fail "keys in actions: $(ctl actions | grep split-right)"
