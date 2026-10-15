# A nested akasha whose host display goes away (the X server or compositor it
# runs in quits or crashes) exits cleanly. It used to abort on a wlroots
# assertion: the backend was destroyed with akasha's listeners still on it.
# Here the host is a second headless akasha, killed outright.
env -u WAYLAND_DISPLAY -u AKASHA_SOCKET -u DISPLAY WLR_BACKENDS=headless \
	akasha > "$TEST_TMP/host.log" 2>&1 &
host=$!
expect_in_file "$TEST_TMP/host.log" "running on" || fail "host didn't start: $(cat "$TEST_TMP/host.log")"
sock=$(sed -n 's/^akasha: running on WAYLAND_DISPLAY=\([^ ]*\) .*/\1/p' "$TEST_TMP/host.log")

# no WLR_BACKENDS: as in real use, wlroots picks the backend itself and ties
# its lifetime to the host display
env -u AKASHA_SOCKET -u DISPLAY -u WLR_BACKENDS WAYLAND_DISPLAY="$sock" \
	akasha > "$TEST_TMP/nested.log" 2>&1 &
nested=$!
expect_in_file "$TEST_TMP/nested.log" "running on" || fail "nested didn't start: $(cat "$TEST_TMP/nested.log")"
sleep 0.5

kill -KILL "$host"
wait "$nested"
status=$?
grep -q "backend gone" "$TEST_TMP/nested.log" || fail "no backend-gone message: $(tail -5 "$TEST_TMP/nested.log")"
grep -E "Assertion|AddressSanitizer|runtime error:|LeakSanitizer" "$TEST_TMP/nested.log" &&
	fail "nested akasha crashed"
expect_eq "$status" 0 "nested exit status"
