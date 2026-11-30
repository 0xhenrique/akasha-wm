# MOD+Return: the config's `terminal`, else $TERMINAL, else xdg-terminal-exec,
# else the first of config.h's list on PATH. run-or-raise APP_ID CMD.
log="$TEST_TMP/terms"
# fake terminals: they log how they were called and open a window
fake() {
	cat > "$TEST_TMP/bin/$1" <<END
#!/bin/sh
echo "$1 \$*" >> "$log"
exec akasha-test-window -a $1
END
	chmod +x "$TEST_TMP/bin/$1"
}
last() { tail -n 1 "$log" 2>/dev/null; }

keys key:Shift_L
sleep 0.3

# $TERMINAL isn't installed: xdg-terminal-exec, commands right after it
fake xdg-terminal-exec
keys down:Super_L key:Return up:Super_L
expect_in_file "$log" "^xdg-terminal-exec $"
expect_state xdg-terminal-exec current
ctl terminal htop -d 5
wait_until '[ "$(last)" = "xdg-terminal-exec htop -d 5" ]'

# nothing but the list: its first one (foot, faked first on PATH)
rm "$TEST_TMP/bin/xdg-terminal-exec"
fake foot
ctl terminal top
wait_until '[ "$(last)" = "foot top" ]'

# $TERMINAL once it's there, with its arguments; unknown ones get -e
fake akasha-fake-term
keys down:Super_L key:Return up:Super_L
wait_until '[ "$(last)" = "akasha-fake-term --from-env" ]'
ctl terminal vi notes
wait_until '[ "$(last)" = "akasha-fake-term --from-env -e vi notes" ]'

# the config's line wins; xfce4-terminal takes -x
fake xfce4-terminal
echo "terminal xfce4-terminal --hide-menubar" > "$XDG_CONFIG_HOME/akasha/config"
ctl reload
ctl terminal top
wait_until '[ "$(last)" = "xfce4-terminal --hide-menubar -x top" ]'
expect_eq "$(ctl actions | awk -F '\t' '$1 == "terminal" { print $2 }')" "Super+Return" "terminal keys"
echo "terminal" > "$XDG_CONFIG_HOME/akasha/config"
ctl reload 2>/dev/null && fail "an empty terminal line was taken"
echo "" > "$XDG_CONFIG_HOME/akasha/config"
ctl reload

# the launcher runs Terminal=true apps in it
mkdir -p "$TEST_TMP/data/applications"
cat > "$TEST_TMP/data/applications/monitor.desktop" <<END
[Desktop Entry]
Type=Application
Name=Process Monitor
Exec=htop --tree %F
Terminal=true
END
keys key:Super_L
sleep 0.6
keys type:monitor key:Return
wait_until '[ "$(last)" = "akasha-fake-term --from-env -e htop --tree" ]'

# run-or-raise: starts it, then raises it instead of starting another
ctl run-or-raise gadget akasha-test-window -a gadget
expect_state gadget current
ctl switch foot
expect_state foot current
ctl run-or-raise gadget akasha-test-window -a gadget
expect_state gadget current
sleep 0.5
expect_eq "$(ctl list | cut -f1 | grep -c '^gadget')" 1 "gadgets after raising"

# several: the most recent first, then round them all (globs, commas, case)
ctl spawn akasha-test-window -a gadget
expect_state 'gadget<2>' current
ctl switch foot
ctl run-or-raise 'GADG*' true
expect_state 'gadget<2>' current
ctl run-or-raise 'nothing,gadget' true
expect_state gadget current
ctl run-or-raise gadget true
expect_state 'gadget<2>' current
# alone and current: stays
ctl kill gadget
expect_gone gadget
ctl run-or-raise gadget false
expect_state 'gadget<2>' current

# no buffer and no command: an error
ctl run-or-raise nope 2>/dev/null && fail "run-or-raise without a command succeeded"
ctl run-or-raise 2>/dev/null && fail "run-or-raise without an app id succeeded"
true
