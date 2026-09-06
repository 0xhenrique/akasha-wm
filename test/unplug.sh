# Monitors coming and going (headless-add / headless-remove).
expect_eq "$(akasha-test-outputs list | cut -d' ' -f1)" "HEADLESS-1" "outputs at start"
ctl headless-add EXTRA || fail "headless-add"
akasha-test-outputs list | grep -q "^EXTRA enabled=1" || fail "EXTRA not plugged: $(akasha-test-outputs list)"
ctl headless-add EXTRA 2> "$TEST_TMP/err" && fail "same name twice"
grep -q "name taken" "$TEST_TMP/err" || fail "error text: $(cat "$TEST_TMP/err")"
ctl headless-remove NOPE 2> "$TEST_TMP/err" && fail "removed a missing output"

window -a one
expect_state one current
ctl pane-next
window -a two
expect_state two current
expect_state one visible

# unplugging takes the panes with it; the buffer stays, hidden
ctl headless-remove EXTRA || fail "headless-remove"
akasha-test-outputs list | grep -q "^EXTRA" && fail "EXTRA still listed"
expect_state one current
expect_state two hidden

# bars on an output that goes away are closed, so they can come back with it
ctl headless-add EXTRA || fail "headless-add again"
akasha-test-layer -o EXTRA > "$TEST_TMP/bar-extra" &
akasha-test-layer -o HEADLESS-1 > "$TEST_TMP/bar-main" &
expect_in_file "$TEST_TMP/bar-extra" "^configure 1280 30$"
expect_in_file "$TEST_TMP/bar-main" "^configure 1280 30$"
ctl headless-remove EXTRA
expect_in_file "$TEST_TMP/bar-extra" "^closed$"
grep -q closed "$TEST_TMP/bar-main" && fail "the other output's bar was closed"

# the same when an output is disabled
ctl headless-add EXTRA
akasha-test-layer -o EXTRA > "$TEST_TMP/bar-extra2" &
expect_in_file "$TEST_TMP/bar-extra2" "^configure 1280 30$"
expect_eq "$(akasha-test-outputs disable EXTRA)" succeeded "disable EXTRA"
expect_in_file "$TEST_TMP/bar-extra2" "^closed$"
grep -q closed "$TEST_TMP/bar-main" && fail "the other output's bar was closed"

# panes come back with their output, showing the same buffers; focus stays put
expect_eq "$(akasha-test-outputs enable EXTRA 1280 0)" succeeded "enable EXTRA"
expect_state two visible
expect_state one current
ctl pane-next
expect_state two current
ctl split-right
ctl pane-next
akasha-test-window -v -a three > "$TEST_TMP/three" &
expect_state three current
expect_in_file "$TEST_TMP/three" "^configure 640 720"
ctl headless-remove EXTRA
expect_state one current
expect_state two hidden
expect_state three hidden
ctl headless-add EXTRA
expect_state two visible
expect_state three visible
expect_state one current
sleep 0.3
expect_eq "$(tail -n 1 "$TEST_TMP/three" | cut -d' ' -f1-3)" "configure 640 720" "three's pane size after replug"

# a buffer closed meanwhile is gone; one shown elsewhere stays there
ctl headless-remove EXTRA
ctl close three
expect_gone three
ctl switch two
expect_state two current
ctl headless-add EXTRA
sleep 0.3
expect_state two current
expect_state one hidden

# with no outputs left, the first one back takes the focus again
ctl headless-remove EXTRA
ctl headless-remove HEADLESS-1
sleep 0.2
expect_eq "$(ctl list | grep -c -e current -e visible)" 0 "buffers shown without outputs"
ctl headless-add HEADLESS-1
expect_state two current
