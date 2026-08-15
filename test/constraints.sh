keys key:Shift_L
sleep 0.3
pointer_start
pointer abs 640 360

akasha-test-window -a game -l > "$TEST_TMP/game.log" &
expect_state game current
expect_in_file "$TEST_TMP/game.log" "constraint: activated"
before=$(grep -c "^motion" "$TEST_TMP/game.log")
pointer move 15 10
pointer move 15 10
pointer abs 100 100
expect_in_file "$TEST_TMP/game.log" "^relative 15 10"
expect_eq "$(grep -c "^motion" "$TEST_TMP/game.log")" "$before" "locked pointer must not move"

# Losing focus releases the lock then getting it back re-applies it
window -a other
expect_state other current
expect_in_file "$TEST_TMP/game.log" "constraint: deactivated"
ctl switch game
wait_until '[ "$(grep -c "constraint: activated" "$TEST_TMP/game.log")" = 2 ]'

ctl close game
akasha-test-window -a box -c 200x150 > "$TEST_TMP/box.log" &
expect_state box current
expect_in_file "$TEST_TMP/box.log" "constraint: activated"
pointer abs 50 50
pointer move 600 600
pointer move 600 600
last=$(grep "^motion" "$TEST_TMP/box.log" | tail -1)
x=$(echo "$last" | cut -d' ' -f2)
y=$(echo "$last" | cut -d' ' -f3)
[ "$x" -lt 200 ] && [ "$y" -lt 150 ] || fail "confined pointer escaped: $last"
exec 3>&-
