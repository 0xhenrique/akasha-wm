# Typing in the shelf (→ or C-s) searches it: labels, and the whole text of text items.
keys key:Shift_L
sleep 0.3
window -a keep
expect_state keep current

long="gamma three
$(printf '%080d' 0) needle"
akasha-test-clip set "alpha one" &
sleep 0.5
akasha-test-clip set "beta two" &
sleep 0.5
akasha-test-clip set "$long" &
sleep 0.5

overlay_open() {
	ctl layers | grep -q "^akasha-overlay	overlay	.*	mapped$"
}

keys key:Super_L
sleep 0.6
keys down:Control_L key:s up:Control_L type:beta key:Return
wait_until '[ "$(akasha-test-clip get)" = "beta two" ]'

# past the label: only the text has it
keys key:Super_L
sleep 0.6
keys key:Right type:needle key:Return
wait_until '[ "$(akasha-test-clip get)" = "$long" ]'

# no match: Enter does nothing; Backspace widens the search again
keys key:Super_L
sleep 0.6
keys down:Control_L key:s up:Control_L type:alpz key:Return
sleep 0.3
overlay_open || fail "Enter on no match closed the overlay"
keys key:BackSpace key:Return
wait_until '[ "$(akasha-test-clip get)" = "alpha one" ]'

# Del removes the item found
keys key:Super_L
sleep 0.6
keys down:Control_L key:s up:Control_L type:alpha key:Delete
keys down:Control_L key:u up:Control_L type:alpha key:Return
sleep 0.3
overlay_open || fail "the removed item was still there"
# ← goes back to the buffers and forgets the search
keys key:Left type:keep key:Return
sleep 0.3
overlay_open && fail "overlay still open after switching"
expect_state keep current
