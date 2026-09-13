# Bound keys: the client sees neither the press nor the release.
akasha-test-vkbd wait:60 &
sleep 0.3
akasha-test-window -k -a left > "$TEST_TMP/left" &
expect_state left current
ctl split-right
ctl pane-next
akasha-test-window -k -a right > "$TEST_TMP/right" &
expect_state right current
expect_in_file "$TEST_TMP/right" "^kbd-enter"

# a binding that stays on the same window (MOD+b logs the buffer list)
keys down:Alt_L key:b up:Alt_L
expect_in_file "$TEST_TMP/right" "^key 56 released$"
grep -q "^key 48 " "$TEST_TMP/right" && fail "bound key reached the client: $(grep '^key' "$TEST_TMP/right")"

# one that moves focus while held (MOD+o): the next window doesn't get the key either
keys down:Alt_L down:o up:o up:Alt_L
expect_state left current
expect_in_file "$TEST_TMP/left" "^key 56 released$"
expect_eq "$(grep '^kbd-enter' "$TEST_TMP/left" | tail -n 1)" "kbd-enter 56" "keys held on enter"
grep -q "^key 24 " "$TEST_TMP/left" && fail "bound key reached the next client: $(grep '^key' "$TEST_TMP/left")"
grep -q "^key 24 " "$TEST_TMP/right" && fail "bound key reached the client: $(grep '^key' "$TEST_TMP/right")"

# keys that aren't bound still arrive whole
keys key:x
expect_in_file "$TEST_TMP/left" "^key 45 released$"
