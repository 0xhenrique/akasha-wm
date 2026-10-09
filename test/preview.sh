# The overlay captures the selected buffer for its preview: moving through the
# list, the window going away mid-preview, refreshes, X11 windows. The picture
# itself isn't checked here (see capture); the overlay must just carry on.
keys key:Shift_L
sleep 0.3
window -a one
expect_state one current
window -a two -s
expect_state two current
window -a three -d
expect_state three current

overlay_open() {
	ctl layers | grep -q "^akasha-overlay	overlay	.*	mapped$"
}

keys key:Super_L
sleep 0.6
keys key:Tab key:Tab key:Tab key:Up
sleep 2.5 # a refresh or two
# the previewed buffer (two, preselected again after Up) closes under it
keys key:Up
sleep 0.3
ctl close two
expect_gone two
sleep 0.5
overlay_open || fail "overlay closed when the previewed window went"
keys key:Tab key:Tab
sleep 0.3
# typing: an app or Run row selected, no preview
keys type:zzz
sleep 0.3
keys key:Escape
sleep 0.3

if [ "$HAVE_XWAYLAND" = true ]; then
	akasha-test-x11window -c Xprev &
	expect_state xprev current 150
	ctl switch one
	keys key:Super_L
	sleep 0.6
	keys type:xprev
	sleep 2.5
	keys key:Escape
fi

grep -q "overlay .*restarting" "$COMPOSITOR_LOG" && fail "the overlay died"
keys key:Super_L
sleep 0.6
overlay_open || fail "overlay gone"
keys key:Escape
