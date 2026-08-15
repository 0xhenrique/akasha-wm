keys key:Shift_L
sleep 0.3
window -a one
expect_state one current
window -a two
expect_state two current
window -a three
expect_state three current

keys key:Super_L
sleep 0.6
keys type:two key:Return
expect_state two current

# Tap, Enter: the previous buffer is preselected
keys key:Super_L
sleep 0.6
keys key:Return
expect_state three current

# Nothing matches: Enter runs the query
keys key:Super_L
sleep 0.6
keys "type:akasha-test-window -a launched" key:Return
expect_state launched current

keys key:Super_L
sleep 0.6
keys type:one key:Escape
sleep 0.5
expect_state launched current

ctl overlay
sleep 0.6
keys type:one key:Return
expect_state one current
