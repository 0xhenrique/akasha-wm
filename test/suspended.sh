# Buffers nobody can see are told they're suspended (xdg-shell v6).
last() { tail -n 1 "$1"; }
suspended() { wait_until "last '$TEST_TMP/$1' | grep -q ' suspended'"; }
awake() { wait_until "! last '$TEST_TMP/$1' | grep -q ' suspended'"; }

akasha-test-window -v -a a > "$TEST_TMP/a" &
expect_state a current
awake a
akasha-test-window -v -a b > "$TEST_TMP/b" &
expect_state b current
suspended a
awake b

ctl toggle
expect_state a current
awake a
suspended b

# both visible in a split
ctl split-right
expect_state b visible
awake a
awake b

# behind a fullscreen buffer on the same output
ctl fullscreen
suspended b
awake a
ctl fullscreen
awake b

# screens off
ctl power off
suspended a
suspended b
ctl power on
awake a
awake b
