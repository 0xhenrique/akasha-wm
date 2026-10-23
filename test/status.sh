# The overlay's status line, read from fake /proc and /sys trees.
r1="$TEST_TMP/r1" r2="$TEST_TMP/r2"
mkdir -p "$r1/proc" "$r1/sys/class/drm/card0/device" "$r1/sys/class/drm/card0-DP-1" \
	"$r1/sys/class/power_supply/BAT0" "$r1/sys/class/power_supply/AC" "$r2/proc"
echo "cpu  100 0 100 800 0 0 0 0" > "$r1/proc/stat"
echo "cpu  250 0 150 900 0 0 0 0" > "$r2/proc/stat"
printf 'MemTotal:       16777216 kB\nMemFree:         1000000 kB\nMemAvailable:    4194304 kB\n' \
	> "$r1/proc/meminfo"
echo 37 > "$r1/sys/class/drm/card0/device/gpu_busy_percent"
echo 81 > "$r1/sys/class/power_supply/BAT0/capacity"
echo Charging > "$r1/sys/class/power_supply/BAT0/status"

out=$(akasha-test-status "$r1" "$r2" | sed 's/Disk [0-9.]*G free/Disk N free/')
# no CPU use yet after a single sample: left out like the others
expect_eq "$(echo "$out" | sed -n 1p)" "RAM 12.0/16.0G    GPU 37%    Disk N free    BAT 81%+" "first line"
# 300 jiffies, 100 of them idle; nothing else in that tree
expect_eq "$(echo "$out" | sed -n 2p)" "CPU 66%    Disk N free" "second line"

# single slots: disk of another path is labelled with it, time with a format
out=$(akasha-test-status -slot disk /proc "$r1" | sed 's/[0-9.]*G free/N free/')
expect_eq "$out" "/proc N free" "disk /proc"
expect_eq "$(akasha-test-status -slot disk /nowhere "$r1")" "(none)" "missing disk"
expect_eq "$(akasha-test-status -slot time 'at %%' "$r1")" "at %" "time format"
expect_eq "$(akasha-test-status -slot bat "" "$r2")" "(none)" "no battery"
expect_eq "$(akasha-test-status -slot nope "" "$r1")" "(none)" "unknown slot"

# the overlay draws it without trouble
keys key:Super_L
sleep 2.5
ctl layers | grep -q "^akasha-overlay	overlay	.*	mapped$" || fail "overlay not shown"
keys key:Escape
