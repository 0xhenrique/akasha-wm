# Mutation fuzzing of the config parser (reload) and the IPC commands, under
# the sanitizers. FUZZ_SEED and FUZZ_N pick another run; the client log says
# which case was last if something breaks.
seed=${FUZZ_SEED:-20261210}
n=${FUZZ_N:-1}
window -a one
expect_state one current
window -a two
expect_state two current

akasha-test-fuzz config "$seed" $((150 * n)) "$XDG_CONFIG_HOME/akasha/config" ||
	fail "config fuzzing, seed $seed"
: > "$XDG_CONFIG_HOME/akasha/config"
ctl reload
akasha-test-fuzz ipc "$seed" $((2000 * n)) || fail "ipc fuzzing, seed $seed"
ctl power on
ctl list > /dev/null || fail "akasha is gone"
