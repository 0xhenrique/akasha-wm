keys key:Shift_L
sleep 0.3
window -a base
expect_state base current

akasha-test-locker 3 > "$TEST_TMP/lock1.log" &
expect_in_file "$TEST_TMP/lock1.log" "^locked"
keys down:Super_L key:Return up:Super_L
keys down:Control_L down:Alt_L key:BackSpace up:Alt_L up:Control_L
sleep 0.8
[ -z "$(state_of spawned)" ] || fail "binding ran while locked"
ctl list > /dev/null || fail "emergency exit worked while locked"
expect_in_file "$TEST_TMP/lock1.log" "unlocked" 60
keys down:Super_L key:Return up:Super_L
expect_state spawned current

# A locker that dies without unlocking leaves the session locked
akasha-test-locker 0 > "$TEST_TMP/lock2.log"
grep -q "exiting without unlock" "$TEST_TMP/lock2.log" || fail "locker 0"
keys down:Super_L key:Return up:Super_L
sleep 0.8
expect_eq "$(ctl list | grep -c '^spawned')" 1 "binding ran while left locked"

# Another locker can take over and unlock
akasha-test-locker 1 > "$TEST_TMP/lock3.log"
grep -q "unlocked" "$TEST_TMP/lock3.log" || fail "recovery locker"
keys down:Super_L key:Return up:Super_L
expect_state 'spawned<2>' current
