# A hung overlay (stopped here) is killed and restarted; a live one never is,
# and plain subscribers never see the pings.
keys key:Shift_L
sleep 0.3
window -a base
expect_state base current
akashactl subscribe > "$TEST_TMP/events" &
sub=$!

# alive: answers its pings (a silent one would be killed 15s in at the latest)
sleep 17
grep -q "overlay not responding" "$COMPOSITOR_LOG" && fail "a live overlay was killed"
grep -q "^ping" "$TEST_TMP/events" && fail "a subscriber got pings"

# open, then frozen: it keeps the keyboard until it's killed
keys key:Super_L
sleep 0.6
pid=$(pgrep -P "$AKASHA_PID" -x akasha-overlay)
[ -n "$pid" ] || fail "no overlay process"
kill -STOP "$pid"
expect_in_file "$COMPOSITOR_LOG" "overlay not responding for 10s; killing it" 200
expect_in_file "$COMPOSITOR_LOG" "overlay killed by signal 9; restarting" 50
wait_until '[ -n "$(pgrep -P "$AKASHA_PID" -x akasha-overlay)" ] && [ "$(pgrep -P "$AKASHA_PID" -x akasha-overlay)" != "$pid" ]' 50
sleep 1

# the keys are back with the buffer, and the new overlay works
keys key:Super_L
sleep 0.6
keys type:base key:Return
sleep 0.3
ctl layers | grep -q "^akasha-overlay	overlay	.*	mapped$" && fail "new overlay didn't take Enter"
kill "$sub"
