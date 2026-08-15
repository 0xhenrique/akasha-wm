[ "$HAVE_XWAYLAND" = true ] || exit 77
expect_in_file "$COMPOSITOR_LOG" "Xwayland ready" 150
akasha-test-x11window -c MyApp &
expect_state myapp current 150
