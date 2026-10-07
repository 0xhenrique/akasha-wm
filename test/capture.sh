# Windows in ext-foreign-toplevel-list, and capturing one of them on its own,
# even hidden behind another buffer (window sharing, the overlay's preview).
keys key:Shift_L
sleep 0.3
window -a blue -t "Blue window"
expect_state blue current
window -a green -s -d
expect_state green current
expect_state blue hidden

out=$(akasha-test-capture)
id=$(ctl list | awk -F '\t' '$1 == "blue" { print $5 }')
[ -n "$id" ] || fail "no identifier in list"
echo "$out" | grep -qx "toplevel blue $id Blue window" || fail "blue not listed as $id: $out"
expect_eq "$(echo "$out" | grep -c '^toplevel green ')" 2 "green and its dialog listed"

cap=$(akasha-test-capture blue | tail -1)
case "$cap" in
"captured "*" ff303060") ;;
*) fail "hidden blue window: $cap" ;;
esac
cap=$(akasha-test-capture green | tail -1)
case "$cap" in
"captured "*" ff306030") ;;
*) fail "green window: $cap" ;;
esac
# again: the source made for the first capture is reused
cap=$(akasha-test-capture blue | tail -1)
case "$cap" in
"captured "*" ff303060") ;;
*) fail "blue window again: $cap" ;;
esac

# closed windows leave the list (and their capture source goes)
ctl close blue
expect_gone blue
akasha-test-capture | grep -q '^toplevel blue ' && fail "closed window still listed"
ctl list > /dev/null || fail "akasha is gone"

if [ "$HAVE_XWAYLAND" = true ]; then
	akasha-test-x11window -c Xcap &
	expect_state xcap current 150
	akasha-test-capture Xcap | grep -q '^captured ' || fail "X11 window not captured"
fi
