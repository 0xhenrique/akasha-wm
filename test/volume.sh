# Volume keys by default (pactl), repeating while held, also while locked.
keys key:Shift_L
sleep 0.3
expect_eq "$(grep -c "cannot parse" "$COMPOSITOR_LOG")" 2 "bad bind lines"
cat > "$TEST_TMP/bin/pactl" <<'END'
#!/bin/sh
echo "$*" >> "$TEST_TMP/pactl"
END
chmod +x "$TEST_TMP/bin/pactl"
akasha-test-window -a base -k > "$TEST_TMP/base" &
expect_state base current
count() { grep -c -- "$1" "$TEST_TMP/pactl" 2>/dev/null || echo 0; }

keys key:XF86AudioRaiseVolume
wait_until '[ "$(count "^set-sink-volume @DEFAULT_SINK@ +5%$")" = 1 ]'
keys key:XF86AudioMute
wait_until '[ "$(count "^set-sink-mute @DEFAULT_SINK@ toggle$")" = 1 ]'
keys key:XF86AudioMicMute
wait_until '[ "$(count "^set-source-mute @DEFAULT_SOURCE@ toggle$")" = 1 ]'
# the app saw none of them
grep -q "^key 11[345] \|^key 248 " "$TEST_TMP/base" && fail "a volume key reached the window"

# held: after the repeat delay (600 ms), 25 a second; stops on release
keys down:XF86AudioLowerVolume wait:1.2 up:XF86AudioLowerVolume
sleep 0.5
n=$(count "^set-sink-volume @DEFAULT_SINK@ -5%$")
[ "$n" -ge 5 ] || fail "held for 1.2s, lowered $n times"
sleep 0.5
expect_eq "$(count "^set-sink-volume @DEFAULT_SINK@ -5%$")" "$n" "lowered after the release"
# mute doesn't repeat
keys down:XF86AudioMute wait:1.2 up:XF86AudioMute
sleep 0.3
expect_eq "$(count "^set-sink-mute")" 2 "mute held"
# another key stops the repeat
keys down:XF86AudioRaiseVolume wait:0.9 key:a wait:0.6 up:XF86AudioRaiseVolume
sleep 0.3
n=$(count "^set-sink-volume @DEFAULT_SINK@ +5%$")
[ "$n" -ge 3 ] && [ "$n" -le 12 ] || fail "raise with a key in between: $n"

# while locked: --locked bindings run, others don't
akasha-test-locker 3 > "$TEST_TMP/lock.log" &
expect_in_file "$TEST_TMP/lock.log" "^locked"
keys key:XF86AudioRaiseVolume key:XF86AudioPlay
wait_until '[ "$(count "^set-sink-volume @DEFAULT_SINK@ +5%$")" = $((n + 1)) ]'
expect_in_file "$TEST_TMP/lock.log" "unlocked" 60
[ -e "$TEST_TMP/play" ] && fail "a plain binding ran while locked"
keys key:XF86AudioPlay
expect_in_file "$TEST_TMP/play" "^play$"

# --repeat shown nowhere special: M-x lists the keys
ctl actions | grep "^spawn	" | grep -q "XF86AudioRaiseVolume" || fail "actions: $(ctl actions | grep '^spawn')"
