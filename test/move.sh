# MOD+drag moves dialogs (and floating windows); they keep their offset.
pointer_start
akasha-test-window -v -a base -d -S 200x100 > "$TEST_TMP/base" &
expect_state base current
sleep 0.5
# centred: 540,310 to 740,410
pointer abs 600 350
expect_in_file "$TEST_TMP/base" "^enter dialog 60 40$"

# hold Super, drag by 100,100
drag() { # FROM_X FROM_Y TO_X TO_Y
	akasha-test-vkbd down:Super_L wait:2 up:Super_L &
	kbd=$!
	sleep 0.4
	pointer abs "$1" "$2"
	pointer press
	pointer abs $(( ($1 + $3) / 2 )) $(( ($2 + $4) / 2 ))
	pointer abs "$3" "$4"
	pointer release
	wait $kbd
}
# re-enters the dialog at X Y from the main window, and expects it at DX DY
expect_at() { # X Y DX DY
	pointer abs 20 20
	pointer abs "$1" "$2"
	expect_in_file "$TEST_TMP/base" "^enter dialog $3 $4$"
}
drag 600 350 700 450
expect_at 650 420 10 10
# the client never saw the button, and tapping Super after a drag isn't a tap
grep -q "^button" "$TEST_TMP/base" && fail "the dialog got the button"
ctl layers | grep -q "^akasha-overlay	overlay	.*	mapped$" && fail "the overlay opened"

# kept while another buffer is shown, and back
window -a other
expect_state other current
ctl switch base
expect_state base current
sleep 0.3
expect_at 650 420 10 10

# a split: the same offset from the centre of its (left) pane, 220,310
ctl split-right
sleep 0.3
expect_at 330 420 10 10
ctl pane-only
sleep 0.3

# dragged far off: kept on the output, its offset with it
drag 650 420 2650 2420
expect_at 1090 630 10 10
drag 1100 640 1000 540
expect_at 990 530 10 10

# without Super the click goes to the dialog, which stays
pointer abs 1000 540
pointer press
pointer release
expect_in_file "$TEST_TMP/base" "^button pressed$"
expect_at 990 530 10 10

# a window floated by a rule moves the same way (300x200, centred at 490,260)
ctl close base
expect_gone base
window -a under
expect_state under current
akasha-test-window -v -a floater -f 300x200 > "$TEST_TMP/floater" &
expect_in_file "$COMPOSITOR_LOG" "new floating window on buffer under"
sleep 0.5
drag 500 270 600 370
pointer abs 20 20
pointer abs 600 370
expect_in_file "$TEST_TMP/floater" "^enter main 10 10$"
exec 3>&-
