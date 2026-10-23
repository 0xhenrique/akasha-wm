# The shelf scrolls when it holds more than fits: mouse wheel, dragging the
# scrollbar's thumb, and the keys keeping the selection in view.
keys key:Shift_L
sleep 0.3
window -a target
expect_state target current
for i in 1 2 3 4 5 6 7 8 9 10 11 12 13 14 15; do
	akasha-test-clip set "item $i" &
	sleep 0.3
done
sleep 0.3

pointer_start
open_overlay() {
	keys key:Super_L
	sleep 0.6
}

# 11 rows fit at 1280x720: three wheel clicks down, the first row is item 12
open_overlay
pointer abs 1000 300
pointer "wheel 3"
pointer abs 1000 216
pointer press
pointer release
wait_until '[ "$(akasha-test-clip get)" = "item 12" ]'

# up again past the top stays at the top
open_overlay
pointer abs 1000 300
pointer "wheel 2"
pointer "wheel -5"
pointer abs 1000 216
pointer press
pointer release
wait_until '[ "$(akasha-test-clip get)" = "item 15" ]'

# the thumb dragged to the bottom: the last 11 items, item 11 first
open_overlay
pointer abs 1213 210
pointer press
pointer abs 1213 400
pointer abs 1213 700
pointer release
pointer abs 1000 216
pointer press
pointer release
wait_until '[ "$(akasha-test-clip get)" = "item 11" ]'

# a click on the track below the thumb pages down
open_overlay
pointer abs 1213 600
pointer press
pointer release
pointer abs 1000 216
pointer press
pointer release
wait_until '[ "$(akasha-test-clip get)" = "item 11" ]'

# the wheel over the buffer list leaves the shelf alone
open_overlay
pointer abs 300 300
pointer "wheel 3"
pointer abs 1000 216
pointer press
pointer release
wait_until '[ "$(akasha-test-clip get)" = "item 15" ]'

# keys: down to an item below the fold, scrolled into view
open_overlay
keys key:Right
for i in 1 2 3 4 5 6 7 8 9 10 11 12; do
	keys key:Down
done
keys key:Return
wait_until '[ "$(akasha-test-clip get)" = "item 3" ]'
exec 3>&-
grep -q "overlay .*restarting" "$COMPOSITOR_LOG" && fail "the overlay died"
true
