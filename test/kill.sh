# kill! ends the app behind a buffer: SIGTERM, then SIGKILL if it hangs on.
keys key:Shift_L
sleep 0.3

window -a plain
expect_state plain current
ctl kill! || fail "kill! focused"
expect_gone plain
expect_in_file "$COMPOSITOR_LOG" "kill! plain: SIGTERM to pid"

# a hung app ignores the polite kill and SIGTERM, not SIGKILL
window -a hung -T
expect_state hung current
window -a other
expect_state other current
ctl kill hung || fail "kill by name"
sleep 1
expect_state hung hidden
ctl kill! hung || fail "kill! by name"
sleep 1.5
expect_state hung hidden
expect_state other current
expect_in_file "$COMPOSITOR_LOG" "ignored SIGTERM; sending SIGKILL" 40
expect_gone hung

# leaves akasha itself alone when there's nothing to kill
ctl kill! nosuch || fail "kill! of a missing buffer"
expect_state other current

[ "$HAVE_XWAYLAND" = true ] || exit 0
akasha-test-x11window -c XApp &
expect_state xapp current 150
ctl kill! || fail "kill! X11"
expect_gone xapp
expect_in_file "$COMPOSITOR_LOG" "kill! xapp: SIGTERM to pid"
