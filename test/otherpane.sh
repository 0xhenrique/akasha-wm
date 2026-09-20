# other-pane: a buffer in the next pane, like Emacs' switch-to-buffer-other-window.
keys key:Shift_L
sleep 0.3
window -a a
expect_state a current
window -a b
expect_state b current
window -a c
expect_state c current

# one pane: it splits, and the new pane gets the buffer and focus
ctl other-pane a
expect_state a current
expect_state c visible
expect_state b hidden

# two panes: the other one is reused
ctl pane-next
expect_state c current
ctl other-pane b
expect_state b current
expect_state c visible
expect_state a hidden

# already shown: its pane gets focus
ctl other-pane c
expect_state c current
expect_state b visible

# undone like any layout change
ctl layout-undo
expect_state a visible
expect_state c current

# MOD+x 4 b asks in the overlay
keys down:Super_L key:x up:Super_L key:4 key:b
sleep 0.6
keys type:b key:Return
expect_state b current
expect_state c visible

# and C-o from the plain overlay
keys key:Super_L
sleep 0.6
keys type:a down:Control_L key:o up:Control_L
expect_state a current
expect_state b visible
