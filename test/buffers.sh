window -a dup
expect_state dup current
window -a dup
expect_state 'dup<2>' current
window -n
expect_state 'buffer #1' current
window -a fixed -f 200x100
expect_state fixed current

window -a withdialog -d
expect_state withdialog current
sleep 0.5
expect_eq "$(buffer_count | tr -d ' ')" 5 "dialog must not become a buffer"

ctl close 'dup<2>'
expect_gone 'dup<2>'
window -a dup
expect_state 'dup<2>' current
