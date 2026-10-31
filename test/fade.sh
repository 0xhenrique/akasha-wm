# fade on MS: a buffer switch fades the new buffer in over the old one's last
# frame; the overlay fades in and out.
keys key:Shift_L
sleep 0.3
expect_eq "$(grep -c "cannot parse: fade" "$COMPOSITOR_LOG")" 2 "bad fade lines"
window -a one
expect_state one current
window -a two
expect_state two current
# a new buffer replaces one in the pane: it fades in too
ctl fades | grep -q "^in two	" || fail "two not fading in when opened"
wait_until '[ -z "$(ctl fades)" ]'

ctl switch one
fades=$(ctl fades)
echo "$fades" | grep -q "^under two	1.00	[1-9][0-9]*$" || fail "no last frame of two: $fades"
echo "$fades" | grep -q "^in one	0\.[0-9]*	[1-9][0-9]*$" || fail "one not fading in: $fades"
# the new buffer takes the keyboard and pointer at once
expect_state one current
sleep 0.3
alpha=$(ctl fades | sed -n "s/^in one	\([^	]*\)	.*/\1/p")
[ "${alpha%.*}" = 0 ] && [ "${alpha#0.}" -gt 0 ] || fail "one's opacity: $alpha"
wait_until '[ -z "$(ctl fades)" ]'

# closed while fading in: the fade goes with it
ctl switch two
ctl close two
expect_gone two
wait_until '[ -z "$(ctl fades)" ]'
expect_state one current

# the overlay
keys key:Super_L
wait_until 'ctl fades | grep -q "^in overlay	"'
sleep 0.6 # the overlay ready for keys, as in the other tests
keys key:Escape
wait_until 'ctl fades | grep -q "^out overlay	.*	[1-9][0-9]*$"'
ctl fades | grep -q "^in overlay" && fail "still fading in after closing"
wait_until '[ -z "$(ctl fades)" ]'

# off on reload: nothing fades any more
window -a three
expect_state three current
printf 'fade off\n' > "$XDG_CONFIG_HOME/akasha/config"
ctl reload
ctl switch one
expect_eq "$(ctl fades)" "" "fades with fade off"
keys key:Super_L
sleep 0.4
expect_eq "$(ctl fades)" "" "overlay fades with fade off"
keys key:Escape
true
