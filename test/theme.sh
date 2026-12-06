# overlay KEY VALUE lines: the overlay's fonts, colours and icon theme.
theme() { grep "akasha-overlay: theme:" "$COMPOSITOR_LOG" | tail -n 1; }
config="$XDG_CONFIG_HOME/akasha/config"

wait_until '[ -n "$(theme)" ]'
expect_eq "$(theme)" "akasha-overlay: theme: font Monospace 12, background 0.06 0.13 0.19 0.50, over the wallpaper 0.35, selection 1.00 0.00 0.00 1.00" "theme from the config"
expect_eq "$(ctl overlay-theme | tr '\t' '=' | tr '\n' ';')" "font=Monospace 12;background=#10203080;selection=#ff0000;" "overlay-theme"

# a reload: later lines win, the rest back to the defaults
cat > "$config" <<END
overlay font Sans 20
overlay font Iosevka Term 14
END
ctl reload
wait_until '[ "$(theme)" = "akasha-overlay: theme: font Iosevka Term 14, background 0.05 0.05 0.07 0.94, over the wallpaper 0.65, selection 0.22 0.42 0.80 0.90" ]'


# background-wallpaper set too: as given
printf 'overlay background #000000ff\noverlay background-wallpaper #00000020\n' > "$config"
ctl reload
wait_until 'theme | grep -q "background 0.00 0.00 0.00 1.00, over the wallpaper 0.13,"'

# a family without a size
echo "overlay font DejaVu Sans" > "$config"
ctl reload
wait_until '[ "$(theme | cut -d, -f1)" = "akasha-overlay: theme: font DejaVu Sans 16" ]'

# bad lines are refused, the old settings stay
for bad in "overlay background red" "overlay background #12345" "overlay text #1234567g" \
		"overlay font Sans 100" "overlay font Sans 5" "overlay sparkles #ffffff" "overlay text" \
		"overlay icon-theme ../elsewhere" "overlay"; do
	echo "$bad" > "$config"
	ctl reload 2>/dev/null && fail "taken: $bad"
done
expect_eq "$(ctl overlay-theme)" "font	DejaVu Sans" "after bad lines"

# icon-theme picks the theme the icons come from
icons="$TEST_TMP/sys/icons"
mkdir -p "$icons/Other/48x48/apps" "$icons/hicolor/48x48/apps" "$TEST_TMP/data/applications"
for t in Other hicolor; do
	printf '[Icon Theme]\nName=%s\nDirectories=48x48/apps\n\n[48x48/apps]\nSize=48\n' $t > "$icons/$t/index.theme"
	echo iVBORw0KGgoAAAANSUhEUgAAAAEAAAABCAYAAAAfFcSJAAAADUlEQVR42mNkYPhfDwAChwGA60e6kgAAAABJRU5ErkJggg== |
		base64 -d > "$icons/$t/48x48/apps/thing.png"
done
printf '[Desktop Entry]\nType=Application\nName=Thing\nIcon=thing\nExec=true\n' > "$TEST_TMP/data/applications/thing.desktop"
keys key:Shift_L
sleep 0.3
open() { keys key:Super_L; sleep 0.6; keys type:thing; sleep 0.4; keys key:Escape; sleep 0.3; }
open
expect_in_file "$COMPOSITOR_LOG" "akasha-overlay: icon thing: $icons/hicolor/48x48/apps/thing.png"
echo "overlay icon-theme Other" > "$config"
ctl reload
open
expect_in_file "$COMPOSITOR_LOG" "akasha-overlay: icon thing: $icons/Other/48x48/apps/thing.png"
true
