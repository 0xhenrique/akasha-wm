# The cursor theme from the config is used and exported to apps.
keys key:Shift_L
sleep 0.3
expect_eq "$XCURSOR_THEME $XCURSOR_SIZE" "test-theme 32" "driver environment"
keys down:Super_L key:e up:Super_L
expect_in_file "$TEST_TMP/env" "^test-theme 32$"

# with the cursor over a window, so the old theme is in use when it changes
window -a a
expect_state a current
pointer_start
pointer move 50 50

# a reload switches theme and size
printf '%s\n' 'cursor other-theme' 'bind MOD+e spawn echo "$XCURSOR_THEME $XCURSOR_SIZE" > "$TEST_TMP/env"' \
	> "$XDG_CONFIG_HOME/akasha/config"
ctl reload
expect_in_file "$COMPOSITOR_LOG" "cursor theme: other-theme, size 24"
keys down:Super_L key:e up:Super_L
expect_in_file "$TEST_TMP/env" "^other-theme 24$"
pointer move 30 30

# no cursor line: back to what akasha was started with (none here)
printf '%s\n' 'bind MOD+e spawn echo "[$XCURSOR_THEME] $XCURSOR_SIZE" > "$TEST_TMP/env"' \
	> "$XDG_CONFIG_HOME/akasha/config"
ctl reload
expect_in_file "$COMPOSITOR_LOG" "cursor theme: default, size 24"
keys down:Super_L key:e up:Super_L
expect_in_file "$TEST_TMP/env" "^\[\] 24$"

# bad lines are rejected
printf '%s\n' 'cursor' 'cursor x 0' 'cursor x big' > "$XDG_CONFIG_HOME/akasha/config"
ctl reload
sleep 0.3
expect_eq "$(grep -c "cannot parse: cursor" "$COMPOSITOR_LOG")" 3 "bad cursor lines"
