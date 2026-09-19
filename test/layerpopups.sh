# Menus of bottom/background layer surfaces are drawn above buffers.
akasha-test-window -v -a win > "$TEST_TMP/win" &
expect_state win current
akasha-test-layer -l bottom -s 30 -p > "$TEST_TMP/bar" &
expect_in_file "$TEST_TMP/bar" "^popup 100 1 200 100$"
expect_in_file "$TEST_TMP/win" "^configure 1280 690"
sleep 0.3

pointer_start
pointer abs 600 10
expect_in_file "$TEST_TMP/bar" "^enter bar$"
entered=$(grep -c "^enter main" "$TEST_TMP/win")
# over the part of the menu that covers the window
pointer abs 150 80
expect_in_file "$TEST_TMP/bar" "^enter popup$"
expect_eq "$(grep -c "^enter main" "$TEST_TMP/win")" "$entered" "window entered under the menu"

# away from the menu, the window gets it
pointer abs 600 400
wait_until '[ "$(grep -c "^enter main" "$TEST_TMP/win")" -gt "$entered" ]'

# a top bar's menu (in its own tree, already above buffers) still works
akasha-test-layer -l top -e bottom -s 30 -p > "$TEST_TMP/top" &
expect_in_file "$TEST_TMP/top" "^popup "
