# The shelf's memory: big items live in cache files, mapped; a budget
# (shelf budget 3, in MiB) drops the oldest items.
keys key:Shift_L
sleep 0.3
expect_eq "$(grep -c "cannot parse: shelf" "$COMPOSITOR_LOG")" 2 "bad shelf lines"
dir="$XDG_CACHE_HOME/akasha/shelf/$WAYLAND_DISPLAY"
items() { ls "$dir" 2>/dev/null | grep -c "^item-"; }
# processes mapping a shelf file: only test processes can see this path
mapped() { grep -l "$dir/item-" /proc/[0-9]*/maps 2>/dev/null | wc -l; }

# a small copy stays in memory
akasha-test-clip set "small" &
sleep 0.5
expect_eq "$(items)" 0 "files for a small item"

# a big one goes to a file, which the overlay maps
akasha-test-clip big 2000000 &
wait_until '[ "$(items)" = 1 ]'
first=$(ls "$dir" | grep "^item-")
expect_eq "$(stat -c %s "$dir/$first")" 2000000 "file size"
expect_eq "$(stat -c %a "$dir/$first")" 600 "file mode"
wait_until '[ "$(mapped)" -ge 1 ]'

# pasted back from the shelf, whole
keys key:Super_L
sleep 0.6
keys key:Right key:Return
wait_until '[ "$(akasha-test-clip get | wc -c)" = 2000001 ]'

# another: 4 MB is past the budget, the oldest items go (the small one too)
akasha-test-clip big 2000001 &
wait_until '[ ! -e "$dir/$first" ]'
expect_eq "$(items)" 1 "files after the budget"
keys key:Super_L
sleep 0.6
keys key:Right key:Down key:Return
sleep 0.5
# one item left: Down stayed on it
expect_eq "$(akasha-test-clip get | wc -c)" 2000002 "the item kept"

# emptied: the files go
ctl shelf-clear
wait_until '[ "$(items)" = 0 ]'
