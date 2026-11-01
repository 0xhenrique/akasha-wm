keys key:Shift_L
sleep 0.3
grep -q "config:7: cannot parse: this line is bogus" "$COMPOSITOR_LOG" || fail "bad line not reported"

akasha-test-outputs list > "$TEST_TMP/out1"
grep -q "^HEADLESS-2 enabled=1 pos=1280,0 scale=2$" "$TEST_TMP/out1" || fail "HEADLESS-2 config: $(cat "$TEST_TMP/out1")"
grep -q "^HEADLESS-3 enabled=0" "$TEST_TMP/out1" || fail "HEADLESS-3 should start disabled"

window -a base
expect_state base current
keys down:Alt_L down:Shift_L key:t up:Shift_L up:Alt_L
expect_state bound current

ctl pane-next
expect_eq "$(ctl list | grep -c current)" 0 "focus moved to the other output's empty pane"

expect_eq "$(akasha-test-outputs enable HEADLESS-3 0 720)" succeeded "enable through output management"
akasha-test-outputs list | grep -q "^HEADLESS-3 enabled=1 pos=0,720" || fail "HEADLESS-3 not enabled"

# without its bad line: a reload with errors would change nothing
sed -i "/this line is bogus/d" "$XDG_CONFIG_HOME/akasha/config"
ctl reload
expect_in_file "$COMPOSITOR_LOG" "configuration reloaded"

# absurd values from clients are refused (wlr-randr --scale 1e6)
expect_eq "$(akasha-test-outputs enable HEADLESS-3 0 720 100000)" failed "huge scale"
expect_eq "$(akasha-test-outputs enable HEADLESS-3 2000000 720)" failed "far position"
expect_eq "$(akasha-test-outputs enable HEADLESS-3 0 720 2)" succeeded "scale 2"
akasha-test-outputs list | grep -q "^HEADLESS-3 enabled=1 pos=0,720 scale=2$" || fail "scale 2 not applied"
