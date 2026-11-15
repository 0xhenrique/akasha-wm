# wallpaper behind-overlay (on by default): while the overlay is open, the
# background-layer surfaces of its output are raised under it, over the
# buffers; the other outputs keep theirs where they were.
backdrop() { ctl wallpaper | cut -f4-6 | tr '\t' ' '; }
overlay_output() { ctl layers | awk -F '\t' '$1 == "akasha-overlay" && $4 == "mapped" { print $3 }'; }
keys key:Shift_L
akasha-test-window -a base > "$TEST_TMP/base" &
expect_state base current
akasha-test-layer -l background -o HEADLESS-1 -s 30 -z 0 > "$TEST_TMP/bg1" &
bg1=$!
akasha-test-layer -l background -o HEADLESS-2 -s 30 -z 0 > "$TEST_TMP/bg2" &
bg2=$!
wait_until '[ "$(ctl layers | grep -c "background	HEADLESS-.	mapped$")" = 2 ]'
expect_eq "$(backdrop)" "on - 0" "closed overlay"

keys key:Super_L
wait_until '[ -n "$(overlay_output)" ]'
out=$(overlay_output)
wait_until "[ \"\$(backdrop)\" = 'on $out 1' ]"
keys key:Escape
wait_until '[ "$(backdrop)" = "on - 0" ]'
# the window was left alone
expect_state base current

# off: nothing raised
printf 'wallpaper behind-overlay off\n' > "$XDG_CONFIG_HOME/akasha/config"
ctl reload || fail "reload"
keys key:Super_L
wait_until '[ -n "$(overlay_output)" ]'
sleep 0.3
expect_eq "$(backdrop)" "off - 0" "off, overlay open"
# turned on while it's open: raised at once
printf 'wallpaper behind-overlay on\n' > "$XDG_CONFIG_HOME/akasha/config"
ctl reload || fail "reload"
wait_until "[ \"\$(backdrop)\" = 'on $out 1' ]"
keys key:Escape
wait_until '[ "$(backdrop)" = "on - 0" ]'

# a background surface that goes while raised
keys key:Super_L
wait_until "[ \"\$(backdrop)\" = 'on $out 1' ]"
[ "$out" = HEADLESS-1 ] && kill $bg1 || kill $bg2
wait_until "[ \"\$(backdrop)\" = 'on $out 0' ]"
keys key:Escape
wait_until '[ "$(backdrop)" = "on - 0" ]'

printf 'wallpaper behind-overlay maybe\n' > "$XDG_CONFIG_HOME/akasha/config"
ctl reload 2>/dev/null && fail "behind-overlay maybe accepted"
true
