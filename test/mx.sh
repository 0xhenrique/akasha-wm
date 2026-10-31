# M-x: run any action by name from the overlay, with its keys shown.
keys key:Shift_L
sleep 0.3
ctl actions > "$TEST_TMP/actions" || fail "actions"
grep -q "^split-right	Super+3$" "$TEST_TMP/actions" || fail "split-right keys: $(grep split-right "$TEST_TMP/actions")"
grep -q "^overlay	Super+Shift+X$" "$TEST_TMP/actions" || fail "overlay keys"
grep -q "^reload	$" "$TEST_TMP/actions" || fail "an unbound action"

window -a one
expect_state one current
window -a two
expect_state two current

# MOD+Shift+x opens it; the first match runs
keys down:Super_L down:Shift_L key:x up:Shift_L up:Super_L
sleep 0.6
keys type:split-r key:Return
expect_state one visible
expect_state two current

# the rest of the query is the argument
ctl overlay commands
sleep 0.6
keys "type:spawn akasha-test-window -a three" key:Return
expect_state three current

# no match: nothing runs, the overlay stays
ctl overlay commands
sleep 0.6
keys type:nosuchthing key:Return
sleep 0.3
keys key:Escape
sleep 0.3
expect_state three current

# the plain overlay still switches buffers
keys key:Super_L
sleep 0.6
keys type:one key:Return
expect_state one current

# every default key runs a named action, so any of them can be bound elsewhere
for key in Return Tab n p q f b Shift+Q Shift+X 3 2 0 1 o s bracketright bracketleft z Shift+Z h j k l; do
	grep -q "	\(.*, \)*Super+$key\(, .*\)*$" "$TEST_TMP/actions" || fail "Super+$key has no named action"
done
grep -q "^buffer-list	Super+b$" "$TEST_TMP/actions" || fail "buffer-list: $(grep buffer-list "$TEST_TMP/actions")"
