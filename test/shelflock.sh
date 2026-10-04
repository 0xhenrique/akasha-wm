# Locking empties the shelf (copied passwords don't outlive the lock), unless
# "shelf keep-on-lock"; shelf-clear does it by hand.
keys key:Shift_L
sleep 0.3
window -a keep
expect_state keep current

copy() {
	akasha-test-clip set "$1" &
	sleep 0.5
}
lock() {
	akasha-test-locker 1 > "$TEST_TMP/lock.log"
	grep -q unlocked "$TEST_TMP/lock.log" || fail "locker"
}
# copies the second shelf item back, or the first if it's alone
second_item() {
	keys key:Super_L
	sleep 0.6
	keys key:Right key:Down key:Return
	sleep 0.3
}

copy "secret"
copy "other"
lock
expect_in_file "$COMPOSITOR_LOG" "shelf cleared"
copy "after"
second_item
wait_until '[ "$(akasha-test-clip get)" = "after" ]'

echo "shelf keep-on-lock" > "$XDG_CONFIG_HOME/akasha/config"
ctl reload
copy "kept"
lock
second_item
wait_until '[ "$(akasha-test-clip get)" = "after" ]'

ctl shelf-clear
copy "last"
second_item
wait_until '[ "$(akasha-test-clip get)" = "last" ]'

echo "shelf sometimes" > "$XDG_CONFIG_HOME/akasha/config"
ctl reload
expect_in_file "$COMPOSITOR_LOG" "shelf sometimes"
