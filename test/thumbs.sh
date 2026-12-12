# Pictures on the shelf show a thumbnail, made once, when first shown.
thumbs() { grep -c "akasha-overlay: thumbnail" "$COMPOSITOR_LOG"; }
keys key:Shift_L
sleep 0.3
window -a target
expect_state target current
echo iVBORw0KGgoAAAANSUhEUgAAAAEAAAABCAYAAAAfFcSJAAAADUlEQVR42mNkYPhfDwAChwGA60e6kgAAAABJRU5ErkJggg== |
	base64 -d > "$TEST_TMP/dot.png"
akasha-test-clip set "some text" &
sleep 0.5
akasha-test-clip file image/png "$TEST_TMP/dot.png" &
sleep 0.5
akasha-test-clip mime image/jpeg "not a jpeg" &
sleep 0.5

# opening shows them: the PNG gets one, the broken picture none, text isn't tried
keys key:Super_L
sleep 1
expect_in_file "$COMPOSITOR_LOG" "akasha-overlay: thumbnail image/png .*: made"
expect_in_file "$COMPOSITOR_LOG" "akasha-overlay: thumbnail image/jpeg .*: cannot read"
expect_eq "$(thumbs)" 2 "thumbnails tried"
keys key:Escape
sleep 0.3

# not made again on the next opening
keys key:Super_L
sleep 1
keys key:Escape
expect_eq "$(thumbs)" 2 "thumbnails after opening again"

# removed with its item; copied back it's still the picture
keys key:Super_L
sleep 0.6
keys key:Right key:Down key:Return
wait_until 'akasha-test-clip mimes | grep -qx image/png'
akasha-test-clip get image/png > "$TEST_TMP/back.png" # (get adds a newline)
cmp -s -n "$(stat -c %s "$TEST_TMP/dot.png")" "$TEST_TMP/back.png" "$TEST_TMP/dot.png" || fail "the picture changed on the way back: $(od -c "$TEST_TMP/back.png" | head -3)"
ctl shelf-clear
sleep 0.3
true
