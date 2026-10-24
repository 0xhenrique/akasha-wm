# An image on the shelf goes out as a file too (text/uri-list), written to the
# cache: web pages take dropped and pasted files, not bare image/png bytes.
keys key:Shift_L
sleep 0.3
akasha-test-window -a target -r > "$TEST_TMP/target.log" &
expect_state target current
akasha-test-clip mime image/png "fake png bytes" &
sleep 0.5
dir="$XDG_CACHE_HOME/akasha/shelf/$WAYLAND_DISPLAY"

# copied back from the shelf: the image, and a file of it
keys key:Super_L
sleep 0.6
keys key:Right key:Return
wait_until 'akasha-test-clip mimes | grep -qx text/uri-list'
akasha-test-clip mimes | grep -qx image/png || fail "image/png not offered"
expect_eq "$(akasha-test-clip get image/png)" "fake png bytes" "image data"
uri=$(akasha-test-clip get text/uri-list | tr -d '\r')
file=${uri#file://}
case "$file" in
"$dir"/image-*.png) ;;
*) fail "uri: $uri" ;;
esac
expect_eq "$(cat "$file")" "fake png bytes" "file contents"
expect_eq "$(stat -c %a "$file")" 600 "file mode"

# dragged out into a target that takes only text/uri-list
pointer_start
keys key:Super_L
sleep 0.6
pointer abs 1000 216
pointer press
pointer abs 1000 260
pointer abs 640 360
pointer release
expect_in_file "$TEST_TMP/target.log" "DROPPED file://$dir/image-"
exec 3>&-

# text items don't get a file
akasha-test-clip set "plain text" &
sleep 0.5
keys key:Super_L
sleep 0.6
keys key:Right key:Return
wait_until '[ "$(akasha-test-clip get)" = "plain text" ]'
akasha-test-clip mimes | grep -qx text/uri-list && fail "text offered as a file"
expect_eq "$(ls "$dir" | wc -l)" 1 "files in the cache"

# the shelf emptied: the file goes too
ctl shelf-clear
wait_until "[ ! -e '$file' ]"
true
