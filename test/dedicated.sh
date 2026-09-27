# Dedicated panes keep their buffer (Emacs' dedicated windows).
keys key:Shift_L
sleep 0.3
window -a a
expect_state a current
window -a b
expect_state b current
window -a c
expect_state c current
ctl split-right
expect_state b visible

keys down:Super_L key:x up:Super_L key:d
expect_in_file "$COMPOSITOR_LOG" "pane dedicated to c"

# switching from it shows the buffer in the other pane
ctl switch a
expect_state a current
expect_state c visible
expect_state b hidden

# n/p and new windows too
ctl pane-next
expect_state c current
ctl next
expect_state b current
expect_state c visible
ctl pane-next
expect_state c current
window -a d
expect_state d current
expect_state c visible

# swapping carries it along with the buffer
ctl pane-next
expect_state c current
ctl pane-swap
expect_state c current
ctl switch a
expect_state a current
expect_state c visible

# closing its buffer closes the pane
ctl close c
expect_gone c
sleep 0.3
expect_eq "$(ctl list | grep -c visible)" 0 "a pane left over"
expect_state a current

# alone and dedicated: nowhere to put another buffer
ctl pane-dedicate
expect_in_file "$COMPOSITOR_LOG" "pane dedicated to a"
ctl switch b
expect_in_file "$COMPOSITOR_LOG" "every pane is dedicated; b stays hidden"
expect_state a current
ctl pane-dedicate
expect_in_file "$COMPOSITOR_LOG" "pane no longer dedicated to a"
ctl switch b
expect_state b current
