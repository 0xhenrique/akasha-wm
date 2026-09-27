# Installed apps in the overlay: Enter starts one or switches to it, S-Enter starts another.
apps="$TEST_TMP/data/applications"
sys="$TEST_TMP/sys/applications"
mkdir -p "$apps/sub" "$sys"
cat > "$apps/gadget.desktop" <<END
[Desktop Entry]
Type=Application
Name=Gadget Viewer
Comment=Looks at gadgets
Exec=akasha-test-window -a gadget %U

[Desktop Action other]
Exec=akasha-test-window -a action
END
# id sub-tool; its windows are found by StartupWMClass
cat > "$apps/sub/tool.desktop" <<END
[Desktop Entry]
Type=Application
Name=Toolbox
Exec=akasha-test-window -a toolwin
StartupWMClass=toolwin
END
cat > "$apps/nodisplay.desktop" <<END
[Desktop Entry]
Type=Application
Name=Gizmo
NoDisplay=true
Exec=akasha-test-window -a gizmo
END
cat > "$apps/tryexec.desktop" <<END
[Desktop Entry]
Type=Application
Name=Gizmo Two
TryExec=/nonexistent/program
Exec=akasha-test-window -a gizmo2
END
cat > "$apps/runner.desktop" <<END
[Desktop Entry]
Type=Application
Name=akasha-test-window
Exec=akasha-test-window -a fromapp
END
# the same id further down XDG_DATA_DIRS is hidden by the one above
cat > "$sys/gadget.desktop" <<END
[Desktop Entry]
Type=Application
Name=Gadget Viewer
Exec=akasha-test-window -a wrong
END
cat > "$sys/widget.desktop" <<END
[Desktop Entry]
Type=Application
Name=Widget
Exec=akasha-test-window -a widget
END

keys key:Shift_L
sleep 0.3
window -a keep
expect_state keep current

overlay() {
	keys key:Super_L
	sleep 0.6
	keys "type:$1"
	sleep 0.2
}

# not running: Enter starts it (field codes dropped)
overlay gad
keys key:Return
expect_state gadget current

# running: Enter switches to its buffer ("viewer" matches only the app)
ctl switch keep
expect_state keep current
overlay viewer
keys key:Return
expect_state gadget current
expect_eq "$(buffer_count)" 2 "buffers after switching to a running app"

# S-Enter: another window anyway
overlay viewer
keys down:Shift_L key:Return up:Shift_L
expect_state 'gadget<2>' current

# a subdirectory's app, found running by StartupWMClass
overlay toolb
keys key:Return
expect_state toolwin current
ctl switch keep
overlay toolb
keys key:Return
expect_state toolwin current
expect_eq "$(buffer_count)" 4 "buffers after switching to toolbox"

# XDG_DATA_DIRS too
overlay widg
keys key:Return
expect_state widget current

# the last row runs the query as a command
overlay akasha-test-window
keys key:Up key:Return
expect_state test-window current
overlay akasha-test-window
keys key:Return
expect_state fromapp current

# NoDisplay and a missing TryExec: not listed, so Enter runs "gizmo" (no such command)
overlay gizmo
keys key:Return
sleep 1
expect_eq "$(ctl list | cut -f1 | grep -c '^gizmo\|^wrong\|^action')" 0 "hidden apps started"
