# The unbind action (M-x, akashactl): keys go to apps again, until a reload.
keys key:Shift_L
sleep 0.3
akasha-test-window -a a -k > "$TEST_TMP/a" &
expect_state a current

ctl unbind && fail "unbind with no keys"
ctl unbind "Super+" && fail "unbind of a bad key"
ctl unbind "Super+" 2>&1 | grep -q "cannot parse keys" || fail "the error isn't given back"

# a default key
ctl unbind MOD+3
keys down:Super_L key:3 up:Super_L
expect_in_file "$TEST_TMP/a" "^key 4 pressed$"
ctl actions | grep -q "^split-right	Super+x 3$" || fail "keys left: $(ctl actions | grep split-right)"
# the action itself still works
window -a b
expect_state b current
ctl split-right
expect_state a visible

# from M-x, spelled differently
keys down:Super_L down:Shift_L key:x up:Shift_L up:Super_L
sleep 0.6
keys "type:unbind Super+o" key:Return
expect_in_file "$COMPOSITOR_LOG" "Super+o unbound until the next reload"
ctl actions | grep -q "^pane-next	$" || fail "pane-next keys: $(ctl actions | grep pane-next)"
expect_state b current

# a prefix: the whole sequence goes, its first key reaches the app
ctl pane-only
ctl switch a
expect_state a current
ctl unbind MOD+x
keys down:Super_L key:x up:Super_L key:3
expect_in_file "$TEST_TMP/a" "^key 45 pressed$"
sleep 0.3
expect_state b hidden

# a reload brings them back
ctl reload
keys down:Super_L key:3 up:Super_L
expect_state b visible
