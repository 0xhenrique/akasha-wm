# Bindings on a non-Latin layout: the same keys run them, through the
# keymap's other layouts. A Latin layout's own letters (German ö) don't.
ru() { AKASHA_VKBD_LAYOUT=us,ru akasha-test-vkbd "$@" || fail "vkbd $*"; }
de() { AKASHA_VKBD_LAYOUT=us,de akasha-test-vkbd "$@" || fail "vkbd $*"; }
keys key:Shift_L
sleep 0.3
window -a target -k > "$TEST_TMP/target.log"
expect_state target current

# us: as always
keys down:Super_L key:t up:Super_L
wait_until '[ -e "$TEST_TMP/t" ]'
rm "$TEST_TMP/t"

# ru on: the t key types е, and MOD+t still runs
ru group:1 down:Super_L key:t up:Super_L
wait_until '[ -e "$TEST_TMP/t" ]'
# and the second key of a sequence
ru group:1 down:Super_L key:x up:Super_L key:k
wait_until '[ -e "$TEST_TMP/sequence" ]'
# a key without MOD on ru still goes to the app (t is key 20)
ru group:1 key:t
expect_in_file "$TEST_TMP/target.log" "^key 20 pressed"

# de on: the ; key types ö, which is a letter of its own: no MOD+semicolon
de down:Super_L key:semicolon up:Super_L
wait_until '[ -e "$TEST_TMP/semicolon" ]'
rm "$TEST_TMP/semicolon"
de group:1 down:Super_L key:semicolon up:Super_L
sleep 0.5
[ -e "$TEST_TMP/semicolon" ] && fail "ö ran MOD+semicolon"

# locked: --locked bindings fall back too (m types ь on ru)
akasha-test-locker 2 > "$TEST_TMP/locker.log" &
expect_in_file "$TEST_TMP/locker.log" "^locked"
ru group:1 down:Super_L key:m up:Super_L
wait_until '[ -e "$TEST_TMP/locked" ]'
expect_in_file "$TEST_TMP/locker.log" "unlocked" 60
true
