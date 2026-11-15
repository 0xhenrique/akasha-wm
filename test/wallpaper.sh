# The wallpaper line: akasha runs swaybg with it, again when it changes,
# never for a line it can't use (the old settings stay).
cfg="$XDG_CONFIG_HOME/akasha/config"
wp() { ctl wallpaper | cut -f1-3; }
expect_eq "$(wp)" "$(printf 'none\tfill\t0')" "no wallpaper by default"

cat > "$TEST_TMP/bin/swaybg" <<'END'
#!/bin/sh
echo "$$ $*" >> "$TEST_TMP/swaybg"
exec sleep 1000
END
chmod +x "$TEST_TMP/bin/swaybg"
img="$TEST_TMP/my pic.png"
: > "$img"
started() { grep -c . "$TEST_TMP/swaybg" 2>/dev/null || echo 0; }
pid_of() { wp | cut -f3; }

# a path with spaces, a desktop's name for the mode, the background colour
printf 'wallpaper %s cover\n' "$img" > "$cfg"
ctl reload || fail "reload"
wait_until '[ "$(started)" = 1 ]'
expect_eq "$(cut -d' ' -f2- "$TEST_TMP/swaybg")" "-i $img -m fill -c #121217" "swaybg arguments"
expect_eq "$(wp | cut -f1-2)" "$(printf '%s\tfill' "$img")" "wallpaper"
first=$(pid_of)
expect_eq "$first" "$(cut -d' ' -f1 "$TEST_TMP/swaybg")" "pid"

# reloaded unchanged: left running
ctl reload || fail "reload"
sleep 0.3
expect_eq "$(started)" 1 "restarted for nothing"

# another mode: the old one goes, a new one starts
printf 'wallpaper %s tile\n' "$img" > "$cfg"
ctl reload || fail "reload"
wait_until '[ "$(started)" = 2 ]'
wait_until "! kill -0 $first"
expect_in_file "$TEST_TMP/swaybg" " -m tile -c "
second=$(pid_of)
[ "$second" != "$first" ] || fail "same pid"

# so does another background colour
printf 'wallpaper %s tile\nbackground #ff0000\n' "$img" > "$cfg"
ctl reload || fail "reload"
wait_until '[ "$(started)" = 3 ]'
expect_in_file "$TEST_TMP/swaybg" " -m tile -c #ff0000$"
third=$(pid_of)

# lines it can't use: nothing changes, and the error says why
printf 'wallpaper %s/missing.png\n' "$TEST_TMP" > "$cfg"
ctl reload 2>/dev/null && fail "a missing image was accepted"
expect_in_file "$COMPOSITOR_LOG" "cannot parse: wallpaper .*missing.png (No such file or directory)"
printf 'wallpaper pics/a.png fill\n' > "$cfg"
ctl reload 2>/dev/null && fail "a relative path was accepted"
expect_in_file "$COMPOSITOR_LOG" "cannot parse: wallpaper pics/a.png fill (the image needs a full path)"
expect_eq "$(pid_of)" "$third" "swaybg after bad lines"
expect_eq "$(started)" 3 "started for bad lines"

# it died: said so, not restarted until the next reload
kill "$third"
expect_in_file "$COMPOSITOR_LOG" "wallpaper: swaybg killed by signal 15"
wait_until '[ "$(pid_of)" = 0 ]'
printf 'wallpaper %s tile\nbackground #ff0000\n' "$img" > "$cfg"
ctl reload || fail "reload"
wait_until '[ "$(started)" = 4 ]'
fourth=$(pid_of)

# none: stopped
printf 'wallpaper none\n' > "$cfg"
ctl reload || fail "reload"
wait_until "! kill -0 $fourth"
expect_eq "$(wp)" "$(printf 'none\tfill\t0')" "after none"

# swaybg not installed
rm "$TEST_TMP/bin/swaybg"
if ! command -v swaybg > /dev/null; then
	printf 'wallpaper %s\n' "$img" > "$cfg"
	ctl reload 2>/dev/null && fail "accepted without swaybg"
	expect_in_file "$COMPOSITOR_LOG" "cannot parse: wallpaper .* (swaybg isn.t installed)"
fi
true
