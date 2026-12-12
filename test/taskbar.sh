# wlr-foreign-toplevel-management: what bars (waybar, polybar...) list, and
# windows focused, made fullscreen and closed from the bar.
bar() { akasha-test-taskbar | awk -F '\t' -v id="$1" '$1 == id { print $2 "\t" $3 "\t" $4 }'; }
expect_bar() { wait_until "[ \"\$(bar '$1')\" = '$2' ]"; }
keys key:Shift_L
sleep 0.3
window -a alpha -t "Alpha window"
expect_state alpha current
window -a beta -t "Beta window"
expect_state beta current
output=$(akasha-test-taskbar | awk -F '\t' '$1 == "beta" { print $4 }')
case "$output" in
HEADLESS-*) ;;
*) fail "beta on output '$output'" ;;
esac

# the shown one is focused and on the output, the hidden one on none
expect_bar beta "Beta window	activated	$output"
expect_bar alpha "Alpha window	-	-"

# clicking it in the bar shows it
akasha-test-taskbar activate alpha
expect_state alpha current
expect_bar alpha "Alpha window	activated	$output"
expect_bar beta "Beta window	-	-"

# fullscreen from the bar, and back
akasha-test-taskbar fullscreen alpha
expect_bar alpha "Alpha window	activated,fullscreen	$output"
akasha-test-taskbar unfullscreen alpha
expect_bar alpha "Alpha window	activated	$output"
ctl fullscreen
expect_bar alpha "Alpha window	activated,fullscreen	$output"
ctl fullscreen
expect_bar alpha "Alpha window	activated	$output"

# two panes: both on the output, only the focused one activated
ctl split-right
ctl other-pane
ctl next
wait_until '[ "$(bar alpha | cut -f3)" = "$output" ] && [ "$(bar beta | cut -f3)" = "$output" ]'
wait_until '[ "$(akasha-test-taskbar | grep -c "	activated	")" = 1 ]'
ctl pane-only

# closing from the bar, and a closed window leaves the bar
akasha-test-taskbar close beta
expect_gone beta
wait_until '[ -z "$(bar beta)" ]'
expect_bar alpha "Alpha window	activated	$output"
