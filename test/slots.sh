# Configurable status slots: order and sides from the config, exec commands
# running all the time in the overlay, timeouts, reload.
keys key:Shift_L
sleep 0.3
expect_eq "$(grep -c "^akasha: .*cannot parse" "$COMPOSITOR_LOG")" 3 "status lines rejected"
ctl status-slots > "$TEST_TMP/slots" || fail "status-slots"
expect_eq "$(sed -n 1p "$TEST_TMP/slots")" "$(printf 'left\tcpu\t')" "first slot"
expect_eq "$(sed -n 2p "$TEST_TMP/slots" | cut -f1-3)" "$(printf 'left\texec\t300')" "exec slot"
expect_eq "$(sed -n 3p "$TEST_TMP/slots")" "$(printf 'right\texec\t300\tsleep 31.5')" "hanging slot"
expect_eq "$(sed -n 4p "$TEST_TMP/slots")" "$(printf 'right\ttime\t%%H')" "time slot"
expect_eq "$(wc -l < "$TEST_TMP/slots")" 4 "slot count"

# exec runs while the overlay is hidden, again and again
wait_until '[ "$(wc -l < "$TEST_TMP/runs")" -ge 3 ]' 50
# the last line, control characters made spaces, invalid UTF-8 replaced
expect_in_file "$COMPOSITOR_LOG" "status slot 1:  *bad"

# the overlay draws it all; CPU at once, from the sample taken at the start
# (then at each closing), not a moment later
keys key:Super_L
sleep 0.6
ctl layers | grep -q "^akasha-overlay	overlay	.*	mapped$" || fail "overlay not shown"
expect_in_file "$COMPOSITOR_LOG" "status on open: CPU [0-9]*%"
keys key:Escape
# closed and opened again: CPU at once again
sleep 0.5
keys key:Super_L
wait_until '[ "$(grep -c "status on open: CPU [0-9]*%" "$COMPOSITOR_LOG")" = 2 ]'
sleep 0.6
keys key:Escape

# a command that hangs is killed after 10s, with what it started
first=$(pgrep -o -f "sleep 31.5")
[ -n "$first" ] || fail "hanging command not running"
expect_in_file "$COMPOSITOR_LOG" "status command timed out: sleep 31.5" 130
wait_until "! kill -0 $first"

# a reload without status lines: the defaults, and the old commands stop
printf 'bind MOD+u spawn true\n' > "$XDG_CONFIG_HOME/akasha/config"
ctl reload
ctl status-slots > "$TEST_TMP/slots"
expect_eq "$(cut -f2 "$TEST_TMP/slots" | tr '\n' ' ')" "cpu ram gpu disk bat time " "default slots"
sleep 0.5
runs=$(wc -l < "$TEST_TMP/runs")
sleep 1
expect_eq "$(wc -l < "$TEST_TMP/runs")" "$runs" "runs after the reload"
wait_until '! pgrep -f "sleep 31.5"'

# status none: nothing at all
printf 'status none\n' > "$XDG_CONFIG_HOME/akasha/config"
ctl reload
expect_eq "$(ctl status-slots | wc -l)" 0 "status none"
keys key:Super_L
sleep 0.6
keys key:Escape
grep -q "overlay .*restarting" "$COMPOSITOR_LOG" && fail "the overlay died"
true
