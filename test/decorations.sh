keys key:Shift_L
sleep 0.3

# Killed client: the toplevel goes before its decoration (objects are torn
# down in id order), which used to leave a listener in the freed view.
window -a deco -D
pid=$!
expect_state deco current
kill -9 $pid
expect_gone deco

# Toplevel destroyed before its decoration on purpose (protocol error)
akasha-test-window -a orphan -D -o > "$TEST_TMP/orphan.log" 2>&1 &
expect_state orphan current
expect_in_file "$TEST_TMP/orphan.log" "orphaned"
expect_gone orphan

# A well-behaved decorated window still works
window -a deco2 -D
expect_state deco2 current
ctl close deco2
expect_gone deco2
ctl list > /dev/null || fail "akasha is gone"
