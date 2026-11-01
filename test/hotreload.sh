# Hot reload: the config is watched; a config with errors keeps the old one.
keys key:Shift_L
sleep 0.3
dir="$XDG_CONFIG_HOME/akasha"
reloads() { grep -c "config changed, reloading" "$COMPOSITOR_LOG"; }
akasha-test-window -a a -k > "$TEST_TMP/a" &
expect_state a current

# at startup a bad line is skipped and shown in the overlay
expect_eq "$(ctl config-errors)" "$dir/config:2: cannot parse: not a setting" "startup errors"
expect_in_file "$COMPOSITOR_LOG" "akasha-overlay: bottom: Config: 1 bad line, skipped: $dir/config:2: cannot parse: not a setting"

# an editor's way: a new file renamed over the old one
printf 'bind MOD+u spawn echo u > "$TEST_TMP/u"\n' > "$dir/config.tmp"
mv "$dir/config.tmp" "$dir/config"
expect_in_file "$COMPOSITOR_LOG" "config changed, reloading"
expect_eq "$(ctl config-errors)" "" "errors after a good config"
keys down:Super_L key:u up:Super_L
expect_in_file "$TEST_TMP/u" "^u$"

# written in place
printf 'bind MOD+u spawn echo v > "$TEST_TMP/v"\n' > "$dir/config"
wait_until '[ "$(reloads)" = 2 ]'
keys down:Super_L key:u up:Super_L
expect_in_file "$TEST_TMP/v" "^v$"

# a bad line: nothing changes, the overlay says so, akashactl reload fails
printf 'bind MOD+u spawn echo w > "$TEST_TMP/w"\nbogus line\n' > "$dir/config"
expect_in_file "$COMPOSITOR_LOG" "config has errors: old settings kept"
expect_eq "$(ctl config-errors)" "rejected
$dir/config:2: cannot parse: bogus line" "errors of a bad config"
expect_in_file "$COMPOSITOR_LOG" "akasha-overlay: bottom: Config: 1 bad line, old settings kept: $dir/config:2: cannot parse: bogus line"
rm -f "$TEST_TMP/v"
keys down:Super_L key:u up:Super_L
expect_in_file "$TEST_TMP/v" "^v$"
[ -e "$TEST_TMP/w" ] && fail "the bad config's binding ran"
ctl reload 2>/dev/null && fail "reload of a bad config succeeded"
ctl reload 2>&1 | grep -q "config not reloaded, 1 bad line (old settings kept): $dir/config:2" ||
	fail "reload error: $(ctl reload 2>&1)"

# fixed: applied, errors gone
n=$(reloads)
printf 'bind MOD+u spawn echo w > "$TEST_TMP/w"\n' > "$dir/config"
wait_until '[ -z "$(ctl config-errors)" ]'
keys down:Super_L key:u up:Super_L
expect_in_file "$TEST_TMP/w" "^w$"

# the same content again, or another file in the directory: no reload
n=$(reloads)
printf 'bind MOD+u spawn echo w > "$TEST_TMP/w"\n' > "$dir/config"
touch "$dir/other"
sleep 0.6
expect_eq "$(reloads)" "$n" "reloads of an unchanged config"

# the directory removed and made again
rm -r "$dir"
# gone: the defaults
wait_until '[ "$(reloads)" -gt "$n" ]'
n=$(reloads)
mkdir "$dir"
printf 'bind MOD+u spawn echo x > "$TEST_TMP/x"\n' > "$dir/config"
wait_until '[ "$(reloads)" -gt "$n" ]'
keys down:Super_L key:u up:Super_L
expect_in_file "$TEST_TMP/x" "^x$"
