# Launcher icons from the icon theme (gtk-3.0's theme, what it inherits,
# hicolor; PNG and SVG) and names in the locale's language (LANG=pt_BR).
apps="$TEST_TMP/data/applications"
icons="$TEST_TMP/sys/icons"
mkdir -p "$apps" "$icons/hicolor/48x48/apps" "$icons/hicolor/scalable/apps" \
	"$icons/Testy/32x32/apps" "$XDG_CONFIG_HOME/gtk-3.0"
png() { echo iVBORw0KGgoAAAANSUhEUgAAAAEAAAABCAYAAAAfFcSJAAAADUlEQVR42mNkYPhfDwAChwGA60e6kgAAAABJRU5ErkJggg== | base64 -d > "$1"; }
svg() { echo '<svg xmlns="http://www.w3.org/2000/svg" width="16" height="16"><rect width="16" height="16" fill="red"/></svg>' > "$1"; }

cat > "$icons/hicolor/index.theme" <<END
[Icon Theme]
Name=Hicolor
Directories=48x48/apps,scalable/apps

[48x48/apps]
Size=48
Type=Threshold

[scalable/apps]
Size=128
MinSize=8
MaxSize=512
Type=Scalable
END
cat > "$icons/Testy/index.theme" <<END
[Icon Theme]
Name=Testy
Inherits=hicolor
Directories=32x32/apps

[32x32/apps]
Size=32
Type=Fixed
END
printf '[Settings]\ngtk-icon-theme-name = Testy\n' > "$XDG_CONFIG_HOME/gtk-3.0/settings.ini"
svg "$icons/hicolor/scalable/apps/gadget.svg"
png "$icons/hicolor/48x48/apps/widget.png"
png "$icons/Testy/32x32/apps/widget.png"
png "$icons/hicolor/48x48/apps/myapp.png"
png "$TEST_TMP/plain.png"

cat > "$apps/gadget.desktop" <<END
[Desktop Entry]
Type=Application
Name=Gadget Viewer
Name[pt_BR]=Visualizador de Gadgets
Name[pt]=Visor de Gadgets
Name[de]=Gadget-Betrachter
Comment=Looks at gadgets
Comment[pt]=Olha gadgets
Icon=gadget
Exec=akasha-test-window -a gadget
END
cat > "$apps/widget.desktop" <<END
[Desktop Entry]
Type=Application
Name=Widget
Name[pt]=Componente
Icon=widget
Exec=akasha-test-window -a widget
END
cat > "$apps/plain.desktop" <<END
[Desktop Entry]
Type=Application
Name=Plain
Icon=$TEST_TMP/plain.png
Exec=akasha-test-window -a plain
END

keys key:Shift_L
sleep 0.3
window -a myapp
expect_state myapp current

overlay() {
	keys key:Super_L
	sleep 0.6
	keys "type:$1"
	sleep 0.3
}

# pt_BR beats pt; the untranslated name matches too
overlay visualizador
keys key:Return
expect_state gadget current
overlay "gadget viewer"
keys key:Escape
# pt when there's no pt_BR
overlay componente
keys key:Return
expect_state widget current

# icons: SVG in hicolor's scalable dir, the user's theme before hicolor, a path
overlay g
keys key:Escape
expect_in_file "$COMPOSITOR_LOG" "akasha-overlay: icon gadget: $icons/hicolor/scalable/apps/gadget.svg"
expect_in_file "$COMPOSITOR_LOG" "akasha-overlay: icon widget: $icons/Testy/32x32/apps/widget.png"
overlay plain
keys key:Return
expect_state plain current
expect_in_file "$COMPOSITOR_LOG" "akasha-overlay: icon $TEST_TMP/plain.png: $TEST_TMP/plain.png"
# a buffer with no app: its app id as the icon name
expect_in_file "$COMPOSITOR_LOG" "akasha-overlay: icon myapp: $icons/hicolor/48x48/apps/myapp.png"
grep "cannot read" "$COMPOSITOR_LOG" && fail "an icon didn't load"

# the switcher popup has them too
keys down:Super_L key:Tab key:Tab wait:0.6 up:Super_L
expect_in_file "$COMPOSITOR_LOG" "akasha-overlay: switcher:"
grep "cannot read" "$COMPOSITOR_LOG" && fail "an icon didn't load"
true
