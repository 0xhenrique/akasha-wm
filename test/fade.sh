# fade on MS: a buffer switch fades the new buffer in over the old one's last
# frame; the overlay fades in and out, sliding with `slide DIR [PX]`.
keys key:Shift_L
sleep 0.3
expect_eq "$(grep -c "cannot parse: fade" "$COMPOSITOR_LOG")" 2 "bad fade lines"
expect_eq "$(grep -c "cannot parse: slide" "$COMPOSITOR_LOG")" 2 "bad slide lines"
window -a one
expect_state one current
window -a two
expect_state two current
# a new buffer replaces one in the pane: it fades in too
ctl fades | grep -q "^in two	" || fail "two not fading in when opened"
wait_until '[ -z "$(ctl fades)" ]'

ctl switch one
fades=$(ctl fades)
echo "$fades" | grep -q "^under two	1.00	[1-9][0-9]*	0,0$" || fail "no last frame of two: $fades"
# buffers never slide
echo "$fades" | grep -q "^in one	0\.[0-9]*	[1-9][0-9]*	0,0$" || fail "one not fading in: $fades"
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

# offset of the overlay's fade KIND (in, out) as "X Y"
slid() {
	ctl fades | sed -n "s/^$1 overlay	.*	\(-*[0-9]*\),\(-*[0-9]*\)$/\1 \2/p"
}

# the overlay, `slide down 40`: comes down from 40 px up, goes back up
keys key:Super_L
wait_until 'ctl fades | grep -q "^in overlay	"'
sleep 0.3
set -- $(slid in)
[ "$1" = 0 ] && [ "$2" -lt 0 ] && [ "$2" -gt -40 ] || fail "overlay sliding in: $*"
wait_until '[ -z "$(ctl fades)" ]'
sleep 0.3 # the overlay ready for keys, as in the other tests
keys key:Escape
wait_until 'ctl fades | grep -q "^out overlay	.*	[1-9][0-9]*	0,-[0-9]*$"'
ctl fades | grep -q "^in overlay" && fail "still fading in after closing"
sleep 0.3
set -- $(slid out)
[ "$1" = 0 ] && [ "$2" -lt 0 ] && [ "$2" -gt -40 ] || fail "overlay sliding out: $*"
wait_until '[ -z "$(ctl fades)" ]'

# closed halfway in: it goes back out from where it was, not from the rest
keys key:Super_L
wait_until 'ctl fades | grep -q "^in overlay	"'
sleep 0.4
keys key:Escape
wait_until 'ctl fades | grep -q "^out overlay	"'
set -- $(slid out)
[ "$2" -lt -5 ] || fail "overlay closed mid-slide went back to its rest: $*"
wait_until '[ -z "$(ctl fades)" ]'

# a reload: slide right 30 comes in from the left; slide off only fades
cfg="$XDG_CONFIG_HOME/akasha/config"
printf 'fade on 800\nslide right 30\n' > "$cfg"
ctl reload
keys key:Super_L
wait_until 'ctl fades | grep -q "^in overlay	"'
sleep 0.3
set -- $(slid in)
[ "$1" -lt 0 ] && [ "$1" -gt -30 ] && [ "$2" = 0 ] || fail "overlay sliding right: $*"
wait_until '[ -z "$(ctl fades)" ]'
sleep 0.3
keys key:Escape
wait_until '[ -z "$(ctl fades)" ]'
printf 'fade on 800\nslide off\n' > "$cfg"
ctl reload
keys key:Super_L
wait_until 'ctl fades | grep -q "^in overlay	"'
expect_eq "$(slid in)" "0 0" "slide off"
wait_until '[ -z "$(ctl fades)" ]'
sleep 0.3
keys key:Escape
wait_until '[ -z "$(ctl fades)" ]'

# off on reload: nothing fades any more, nor slides
window -a three
expect_state three current
printf 'fade off\nslide down\n' > "$cfg"
ctl reload
ctl switch one
expect_eq "$(ctl fades)" "" "fades with fade off"
keys key:Super_L
sleep 0.4
expect_eq "$(ctl fades)" "" "overlay fades with fade off"
keys key:Escape
true
