[ "$HAVE_XWAYLAND" = true ] || exit 77
akasha-test-x11window -c Warmup &
warmup=$!
expect_in_file "$COMPOSITOR_LOG" "Xwayland ready" 150
sleep 0.5
kill "$warmup"
expect_gone warmup

akasha-test-x11window -c MyApp &
expect_state myapp current 150
akasha-test-x11window -c MyApp -d &
expect_state 'myapp<2>' current 150
sleep 0.8
expect_eq "$(buffer_count | tr -d ' ')" 2 "transient X11 window must not become a buffer"
ctl close myapp
expect_gone myapp

# _NET_ACTIVE_WINDOW from a window in another pane moves the pane focus too
ctl split-right
ctl pane-next
akasha-test-x11window -c Act -A 2 > "$TEST_TMP/act" &
expect_state act current 150
ctl pane-next
expect_state 'myapp<2>' current
expect_in_file "$TEST_TMP/act" "^activate sent$"
expect_state act current
expect_state 'myapp<2>' visible
