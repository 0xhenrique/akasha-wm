# Pointer settings: headless has no libinput devices, so this checks parsing.
# Lines 1-4 are valid, 5-8 are not.
for n in 1 2 3 4; do
	grep -q "config:$n: cannot parse" "$COMPOSITOR_LOG" && fail "valid input line $n rejected"
done
for n in 5 6 7 8; do
	grep -q "config:$n: cannot parse" "$COMPOSITOR_LOG" || fail "bad input line $n accepted"
done

# Pointers still work, and reload re-applies the settings without trouble.
window -a target
expect_state target current
sed -i 5,8d "$XDG_CONFIG_HOME/akasha/config" # a config with errors wouldn't reload
ctl reload || fail "reload"
expect_in_file "$COMPOSITOR_LOG" "configuration reloaded"
pointer_start
pointer abs 100 100
pointer press
pointer release
exec 3>&-
ctl list > /dev/null || fail "akasha is gone"
