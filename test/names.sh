keys key:Shift_L
sleep 0.3
title_of() {
	ctl list | awk -F '\t' -v n="$1" '$1 == n { print $3 }'
}
ctl subscribe > "$TEST_TMP/events" &
sleep 0.3

# Reverse-DNS app ids are shortened and every name is lowercase
window -a org.gnome.Nautilus -t Home
expect_state nautilus current
expect_eq "$(title_of nautilus)" Home "title in list"
window -a Alacritty -t "shell" -u "vim notes.txt"
expect_state alacritty current
expect_in_file "$TEST_TMP/events" "title	alacritty	vim notes.txt"
expect_eq "$(title_of alacritty)" "vim notes.txt" "title after change"
window -n -t "untitled thing"
expect_state 'buffer #1' current

# rename-buffer
ctl rename nautilus "my files" || fail "rename by name"
wait_until '[ -n "$(state_of "my files")" ]'
expect_gone nautilus
expect_in_file "$TEST_TMP/events" "renamed	nautilus	my files"
ctl rename alacritty "my files" 2> "$TEST_TMP/err" && fail "duplicate name accepted"
grep -q "name taken" "$TEST_TMP/err" || fail "duplicate name error text"
ctl rename scratch || fail "rename current buffer"
expect_state scratch current
ctl rename "" || fail "rename back to automatic"
expect_state 'buffer #1' current
ctl rename nope newname 2> /dev/null && fail "renaming a missing buffer succeeded"
# control characters and broken UTF-8 are refused (found by fuzzing); UTF-8 is fine
ctl rename "$(printf 'a\001b')" 2> /dev/null && fail "control character accepted"
ctl rename "$(printf 'a\377b')" 2> /dev/null && fail "invalid UTF-8 accepted"
ctl rename "$(printf 'a\355\240\200')" 2> /dev/null && fail "UTF-16 surrogate accepted"
ctl rename "ação ✓" || fail "UTF-8 name refused"
expect_state "ação ✓" current
ctl rename "" || fail "rename back to automatic"

# The overlay matches window titles, and C-r renames the selected buffer
keys key:Super_L
sleep 0.6
keys type:Home key:Return
expect_state "my files" current

keys key:Super_L
sleep 0.6
keys type:alacritty down:Control_L key:r key:u up:Control_L type:editor key:Return
wait_until '[ -n "$(state_of editor)" ]'
keys key:Escape
expect_gone alacritty
