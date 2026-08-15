ctl subscribe > "$TEST_TMP/events" &
sleep 0.3
window -a alpha
expect_state alpha current
window -a beta
expect_state beta current
expect_eq "$(ctl list | cut -f1 | tr '\n' ' ')" "beta alpha " "list order"

ctl switch alpha || fail "switch alpha"
expect_state alpha current
ctl switch nope 2> "$TEST_TMP/err" && fail "switch to missing buffer succeeded"
grep -q "no such buffer" "$TEST_TMP/err" || fail "missing-buffer error text"
ctl bogus 2> /dev/null && fail "unknown command succeeded"
ctl spawn 2> /dev/null && fail "spawn without command succeeded"

ctl toggle
expect_state beta current
ctl close beta
expect_gone beta
expect_state alpha current

ctl spawn "akasha-test-window -a gamma"
expect_state gamma current

expect_in_file "$TEST_TMP/events" "closed	beta"
expect_eq "$(head -6 "$TEST_TMP/events" | tr '\t' ' ' | tr '\n' '|')" \
	"opened alpha|focused alpha|opened beta|focused beta|focused alpha|focused beta|" "events"

# A client that hangs up before reading its reply: the write must fail with
# EPIPE instead of killing akasha with SIGPIPE.
akasha-test-ipc list || fail "akasha-test-ipc list"
akasha-test-ipc subscribe || fail "akasha-test-ipc subscribe"
ctl spawn "akasha-test-window -a delta"
expect_state delta current
ctl list > /dev/null || fail "akasha died writing to a closed IPC socket"
