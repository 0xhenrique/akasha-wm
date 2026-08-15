fail() {
	echo "FAIL: $*"
	exit 1
}

ctl() {
	akashactl "$@"
}

# wait_until COMMAND [TENTHS_OF_SECOND]
wait_until() {
	t=${2:-80}
	while [ "$t" -gt 0 ]; do
		eval "$1" > /dev/null 2>&1 && return 0
		sleep 0.1
		t=$((t - 1))
	done
	fail "timed out waiting for: $1"
}

state_of() {
	ctl list | awk -F '\t' -v n="$1" '$1 == n { print $2 }'
}

expect_state() {
	wait_until "[ \"\$(state_of '$1')\" = '$2' ]"
}

expect_gone() {
	wait_until "[ -z \"\$(state_of '$1')\" ]"
}

buffer_count() {
	ctl list | wc -l
}

expect_eq() {
	[ "$1" = "$2" ] || fail "${3:-value}: expected '$2', got '$1'"
}

expect_in_file() {
	wait_until "grep -q -- '$2' '$1'" "${3:-80}"
}

window() {
	akasha-test-window "$@" &
}

pointer_start() {
	rm -f "$TEST_TMP/vptr.fifo"
	mkfifo "$TEST_TMP/vptr.fifo"
	akasha-test-vptr < "$TEST_TMP/vptr.fifo" &
	exec 3> "$TEST_TMP/vptr.fifo"
}

pointer() {
	echo "$*" >&3
	sleep 0.2
}

keys() {
	akasha-test-vkbd "$@" || fail "vkbd $*"
}
