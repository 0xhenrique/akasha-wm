# wallpaper behind-overlay (on by default): while the overlay is open, the
# background-layer surfaces of its output are raised under it, over the
# buffers; the other outputs keep theirs where they were. An output with no
# wallpaper gets no backdrop: the buffers stay behind the overlay.
backdrop() { ctl wallpaper | cut -f4-7 | tr '\t' ' '; }
overlay_output() { ctl layers | awk -F '\t' '$1 == "akasha-overlay" && $4 == "mapped" { print $3 }'; }
# what the overlay last drew with: the background-wallpaper colour or not
drawn() { grep "akasha-overlay: over the wallpaper:" "$COMPOSITOR_LOG" | tail -n 1 | cut -d' ' -f5; }
keys key:Shift_L
akasha-test-window -a base > "$TEST_TMP/base" &
expect_state base current

# no wallpaper: no backdrop, and the overlay draws its plain background
expect_eq "$(backdrop)" "on - 0 no" "no wallpaper"
keys key:Super_L
wait_until '[ -n "$(overlay_output)" ]'
out=$(overlay_output)
sleep 0.3
expect_eq "$(backdrop)" "on - 0 no" "no wallpaper, overlay open"
expect_eq "$(drawn)" "no" "overlay colour without a wallpaper"
keys key:Escape
wait_until '[ -z "$(overlay_output)" ]'

akasha-test-layer -l background -o HEADLESS-1 -s 30 -z 0 > "$TEST_TMP/bg1" &
bg1=$!
akasha-test-layer -l background -o HEADLESS-2 -s 30 -z 0 > "$TEST_TMP/bg2" &
bg2=$!
wait_until '[ "$(ctl layers | grep -c "background	HEADLESS-.	mapped$")" = 2 ]'
expect_eq "$(backdrop)" "on - 0 yes" "closed overlay"

keys key:Super_L
wait_until "[ \"\$(backdrop)\" = 'on $out 1 yes' ]"
expect_eq "$(drawn)" "yes" "overlay colour over the wallpaper"
keys key:Escape
wait_until '[ "$(backdrop)" = "on - 0 yes" ]'
# the window was left alone
expect_state base current

# off: nothing raised
printf 'wallpaper behind-overlay off\n' > "$XDG_CONFIG_HOME/akasha/config"
ctl reload || fail "reload"
keys key:Super_L
wait_until '[ -n "$(overlay_output)" ]'
sleep 0.3
expect_eq "$(backdrop)" "off - 0 no" "off, overlay open"
expect_eq "$(drawn)" "no" "overlay colour with behind-overlay off"
# turned on while it's open: raised at once
printf 'wallpaper behind-overlay on\n' > "$XDG_CONFIG_HOME/akasha/config"
ctl reload || fail "reload"
wait_until "[ \"\$(backdrop)\" = 'on $out 1 yes' ]"
keys key:Escape
wait_until '[ "$(backdrop)" = "on - 0 yes" ]'

# the wallpaper goes while raised: the backdrop goes with it; one coming
# while the overlay is open brings it back
keys key:Super_L
wait_until "[ \"\$(backdrop)\" = 'on $out 1 yes' ]"
[ "$out" = HEADLESS-1 ] && kill $bg1 || kill $bg2
wait_until "[ \"\$(backdrop)\" = 'on - 0 no' ]"
akasha-test-layer -l background -o "$out" -s 30 -z 0 > "$TEST_TMP/bg3" &
wait_until "[ \"\$(backdrop)\" = 'on $out 1 yes' ]"
keys key:Escape
wait_until '[ "$(backdrop)" = "on - 0 yes" ]'

printf 'wallpaper behind-overlay maybe\n' > "$XDG_CONFIG_HOME/akasha/config"
ctl reload 2>/dev/null && fail "behind-overlay maybe accepted"
true
