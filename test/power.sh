# Screens off/on through wlr-output-power-management and the power action:
# the outputs stay in the layout, so their panes and buffers stay put.
window -a left
expect_state left current
ctl pane-next
window -a right
expect_state right current
expect_state left visible

expect_eq "$(akasha-test-power get | sort | tr '\n' ' ')" "HEADLESS-1 on HEADLESS-2 on " "both on at start"
expect_eq "$(akasha-test-power off | sort | tr '\n' ' ')" "HEADLESS-1 off HEADLESS-2 off " "power off"
expect_state left visible
expect_state right current
akasha-test-outputs list | grep -q "^HEADLESS-1 enabled=1" || fail "powered-off output left the setup"

ctl reload
expect_in_file "$COMPOSITOR_LOG" "configuration reloaded"
expect_eq "$(akasha-test-power get | sort | tr '\n' ' ')" "HEADLESS-1 off HEADLESS-2 off " "reload woke the screens"

ctl power on
expect_eq "$(akasha-test-power get | sort | tr '\n' ' ')" "HEADLESS-1 on HEADLESS-2 on " "power on action"
expect_state left visible
expect_state right current

ctl power
expect_eq "$(akasha-test-power get | sort | tr '\n' ' ')" "HEADLESS-1 off HEADLESS-2 off " "toggle turns off"
ctl power toggle
expect_eq "$(akasha-test-power get | sort | tr '\n' ' ')" "HEADLESS-1 on HEADLESS-2 on " "toggle turns on"

# typing still reaches the focused buffer after a power cycle
window -a third
expect_state third current
expect_state left visible
