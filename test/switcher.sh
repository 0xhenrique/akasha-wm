# MOD+Tab: hold MOD, Tab cycles through a popup of the buffers, release switches.
keys key:Shift_L
sleep 0.3
window -a one
expect_state one current
window -a two
expect_state two current
window -a three
expect_state three current

popup() { ctl layers | awk -F '\t' '$1 == "akasha-switcher" && $4 == "mapped"' | grep -q .; }
trace() { grep "akasha-overlay: switcher:" "$COMPOSITOR_LOG" | tail -n 1; }

# a quick tap: the previous buffer, no popup
keys down:Super_L key:Tab up:Super_L
expect_state two current
sleep 0.3
popup && fail "popup shown for a quick MOD+Tab"
grep -q "akasha-overlay: switcher:" "$COMPOSITOR_LOG" && fail "the overlay drew a popup for a quick MOD+Tab"

# held: the popup lists the buffers, most recent first; nothing switches until MOD goes
keys down:Super_L key:Tab key:Tab wait:1.5 up:Super_L & kpid=$!
wait_until popup
expect_in_file "$COMPOSITOR_LOG" "akasha-overlay: switcher: two three \[one\]"
expect_state two current
wait $kpid
expect_state one current
wait_until "! popup"

# Shift+Tab goes back (to the least recently used); Tab wraps around
keys down:Super_L down:Shift_L key:Tab up:Shift_L up:Super_L
expect_state three current
keys down:Super_L key:Tab key:Tab key:Tab up:Super_L
expect_state three current

# arrows move it too; Return switches with MOD still held
keys down:Super_L key:Tab key:Right key:Right key:Left wait:0.5 up:Super_L & kpid=$!
sleep 1
expect_eq "$(trace)" "akasha-overlay: switcher: three one [two]" "after the arrows"
wait $kpid
expect_state two current
keys down:Super_L key:Tab key:Return wait:0.5 up:Super_L
expect_state three current

# Escape gives up, keeping the current buffer
keys down:Super_L key:Tab key:Tab key:Escape up:Super_L
sleep 0.3
expect_state three current
popup && fail "popup left up after Escape"

# other keys while it's up reach no app
akasha-test-window -k -a typing > "$TEST_TMP/typing" &
expect_state typing current
expect_in_file "$TEST_TMP/typing" "^kbd-enter"
keys down:Super_L key:Tab key:a up:Super_L
expect_state three current
grep -q "^key 30 " "$TEST_TMP/typing" && fail "a key typed in the switcher reached the app"

# another binding gives up on it and runs (MOD+b logs the buffer list)
keys down:Super_L key:Tab key:Tab key:b up:Super_L
expect_in_file "$COMPOSITOR_LOG" "buffers (most recent first):"
expect_state three current

# a buffer opening while it's up joins the list (and takes the pane, as usual)
keys down:Super_L key:Tab wait:2 up:Super_L & kpid=$!
wait_until popup
window -a four
expect_in_file "$COMPOSITOR_LOG" "akasha-overlay: switcher:.* four"
wait $kpid
expect_state typing current

# from akashactl (no modifier to hold) it switches at once; four opened in front
ctl switcher
expect_state four current
ctl switcher back
expect_state one current

# a binding without a modifier does the same
cat > "$XDG_CONFIG_HOME/akasha/config" <<END
bind F5 switcher
END
ctl reload
keys key:F5
expect_state four current
expect_eq "$(ctl actions | awk -F '\t' '$1 == "switcher" { print $2 }')" "Super+Tab, Super+Shift+Tab, F5" "switcher keys"

# one buffer: nothing to switch to
for b in one two three typing; do ctl kill "$b"; expect_gone "$b"; done
keys down:Super_L key:Tab wait:0.4 up:Super_L
expect_state four current
popup && fail "popup with one buffer"
true
