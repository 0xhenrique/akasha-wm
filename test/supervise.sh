keys key:Shift_L
sleep 0.3
window -a one
expect_state one current
window -a two
expect_state two current

overlay_pid() {
	pgrep -P "$AKASHA_PID" -x akasha-overlay
}
old=$(overlay_pid) || fail "overlay is not a child of akasha"
kill -9 "$old"
wait_until '[ -n "$(overlay_pid)" ] && [ "$(overlay_pid)" != "$old" ]' 60
grep -q "overlay killed by signal 9; restarting in 1s" "$COMPOSITOR_LOG" || fail "restart not logged"

sleep 0.5
keys key:Super_L
sleep 0.6
keys type:one key:Return
expect_state one current

# Programs akasha starts must not inherit its blocked signals
ctl spawn "sh -c 'echo \$\$ > $TEST_TMP/child.pid; exec sleep 30'"
wait_until "[ -s $TEST_TMP/child.pid ]"
expect_eq "$(awk '/^SigBlk/ { print $2 }' /proc/$(cat $TEST_TMP/child.pid)/status)" 0000000000000000 "spawned child blocked signals"
expect_eq "$(awk '/^SigBlk/ { print $2 }' /proc/$(overlay_pid)/status)" 0000000000000000 "overlay blocked signals"
kill "$(cat $TEST_TMP/child.pid)"
