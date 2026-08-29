# New windows take the pane only while the user still waits for them.
window -a a
expect_state a current

# launched and waited for: takes the pane
ctl spawn "akasha-test-window -w 1.5 -a waited"
expect_state waited current

# typing more than a second after the launch: opens in the background, marked new
ctl spawn "akasha-test-window -w 2.5 -a late"
sleep 1.5
keys key:a
expect_state late new
expect_state waited current
expect_in_file "$COMPOSITOR_LOG" "buffer late opened in the background"
# it sits right behind the current buffer, and stops being new once seen
ctl toggle
expect_state late current
ctl toggle
expect_state waited current
expect_state late hidden

# typing within the first second doesn't count
ctl spawn "akasha-test-window -w 1.5 -a early"
keys key:a
expect_state early current

# nobody launched it: counted from when it appeared
keys key:a
sleep 1.5
window -a direct
expect_state direct current

# the launched app's own token is honored while the user still waits...
ctl spawn "akasha-test-window -A 2 -a activates > '$TEST_TMP/act'"
expect_state activates current
ctl switch early
expect_state early current
expect_in_file "$TEST_TMP/act" "^activated$"
expect_state activates current

# ...and not once they moved on
ctl spawn "akasha-test-window -A 2.5 -a ignored > '$TEST_TMP/ign'"
expect_state ignored current
sleep 1.2
ctl switch early
expect_state early current
expect_in_file "$TEST_TMP/ign" "^activated$"
sleep 0.3
expect_eq "$(state_of ignored)" hidden "activation after the user moved on"
