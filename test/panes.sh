window -a a
expect_state a current
window -a b
expect_state b current
window -a c
expect_state c current

ctl split-right
expect_state c current
expect_state b visible
expect_state a hidden

ctl split-below
expect_state a visible
expect_state c current

ctl focus-right
expect_state b current
ctl pane-swap
expect_state b current
ctl switch c
expect_state c current

ctl close
expect_gone c
expect_eq "$(ctl list | grep -c current)" 0 "pane with nothing left to show stays empty"
expect_state a visible
expect_state b visible

ctl pane-close
expect_eq "$(ctl list | grep -c current)" 1 "focus moves to a remaining pane"
ctl pane-only
expect_eq "$(ctl list | grep -c visible)" 0 "pane-only leaves one visible buffer"
ctl pane-close
expect_eq "$(ctl list | grep -c current)" 1 "closing the last pane is a no-op"
