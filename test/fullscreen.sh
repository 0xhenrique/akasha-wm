# Fullscreen covers the whole output, bars included; leaving the buffer ends it.
last() { tail -n 1 "$1"; }
akasha-test-layer -s 30 > "$TEST_TMP/bar" &
expect_in_file "$TEST_TMP/bar" "^configure 1280 30$"

akasha-test-window -v -a a > "$TEST_TMP/a" &
expect_state a current
expect_in_file "$TEST_TMP/a" "^configure 1280 690"
# fullscreen is the only window state there is, so apps hide minimize/maximize
expect_in_file "$TEST_TMP/a" "^wm-caps fullscreen$"

# the action toggles it
ctl fullscreen
expect_in_file "$TEST_TMP/a" "^configure 1280 720 fullscreen"
ctl fullscreen
wait_until "[ \"\$(last '$TEST_TMP/a')\" = 'configure 1280 690 activated' ]"

# inside a split it covers the other pane too; focusing that pane ends it
ctl split-right
wait_until "[ \"\$(last '$TEST_TMP/a')\" = 'configure 640 690 activated' ]"
ctl fullscreen
wait_until "[ \"\$(last '$TEST_TMP/a')\" = 'configure 1280 720 fullscreen activated' ]"
ctl pane-next
wait_until "[ \"\$(last '$TEST_TMP/a')\" = 'configure 640 690' ]"

# switching the buffer away ends it
ctl pane-next
ctl pane-only
ctl fullscreen
wait_until "[ \"\$(last '$TEST_TMP/a')\" = 'configure 1280 720 fullscreen activated' ]"
window -a b
expect_state b current
expect_state a hidden
# hidden, so suspended and not resized until shown again
wait_until "[ \"\$(last '$TEST_TMP/a')\" = 'configure 1280 720 suspended' ]"

# clients can ask, before mapping (mpv --fs) and after
akasha-test-window -v -a c -F before > "$TEST_TMP/c" &
expect_state c current
expect_in_file "$TEST_TMP/c" "^configure 1280 720 fullscreen"
akasha-test-window -v -a d -F toggle > "$TEST_TMP/d" &
expect_state d current
expect_in_file "$TEST_TMP/d" "^configure 1280 720 fullscreen"
wait_until "[ \"\$(last '$TEST_TMP/d')\" = 'configure 1280 690 activated' ]"

# with a single pane, pane-next keeps it
ctl fullscreen
wait_until "[ \"\$(last '$TEST_TMP/d')\" = 'configure 1280 720 fullscreen activated' ]"
ctl pane-next
sleep 0.3
expect_eq "$(last "$TEST_TMP/d")" "configure 1280 720 fullscreen activated" "pane-next with one pane ended fullscreen"

# the pointer reaches the fullscreen buffer, even where the bar is underneath
# (y 20: under the window while it still has its old height, centered)
ctl fullscreen
wait_until "[ \"\$(last '$TEST_TMP/d')\" = 'configure 1280 690 activated' ]"
pointer_start
pointer abs 600 20
entered=$(grep -c "^enter main" "$TEST_TMP/d")
ctl fullscreen
wait_until '[ "$(grep -c "^enter main" "$TEST_TMP/d")" -gt "$entered" ]'

[ "$HAVE_XWAYLAND" = true ] || exit 0
akasha-test-x11window -c Fs -F > "$TEST_TMP/x" &
expect_state fs current 150
( expect_in_file "$TEST_TMP/x" "^configure 1280 720$" 150 ) ||
	fail "X11 window not made fullscreen, got: $(tr '\n' ' ' < "$TEST_TMP/x")"
