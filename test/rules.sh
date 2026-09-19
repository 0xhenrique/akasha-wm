# Window rules: float and background, by app id or title.
keys key:Shift_L
sleep 0.3
expect_eq "$(grep -c "cannot parse: rule" "$COMPOSITOR_LOG")" 3 "bad rule lines"

window -a main
expect_state main current

# float: a dialog of the current buffer, sized like one from the start
akasha-test-window -v -a splash > "$TEST_TMP/splash" &
expect_in_file "$COMPOSITOR_LOG" "new floating window on buffer main"
expect_in_file "$TEST_TMP/splash" "^configure 0 0"
expect_eq "$(buffer_count)" 1 "buffers with a floating window"
expect_state main current

# by title, with spaces
window -a player -t "Picture in picture"
wait_until '[ "$(grep -c "new floating window on buffer main" "$COMPOSITOR_LOG")" -eq 2 ]'
expect_eq "$(buffer_count)" 1 "buffers with two floating windows"

# background: opens behind the current buffer even right after launching it
window -a quietly
expect_state quietly new
expect_state main current

# when their buffer closes, they move over the next one
ctl close main
expect_gone main
expect_state quietly current
wait_until '[ "$(grep -c "new floating window on buffer quietly" "$COMPOSITOR_LOG")" -eq 2 ]'

# with no buffer left, one becomes a buffer and the other floats over it
ctl close quietly
expect_gone quietly
expect_in_file "$COMPOSITOR_LOG" "new buffer: \(splash\|player\)"
expect_eq "$(buffer_count)" 1 "buffers after the last one closed"
