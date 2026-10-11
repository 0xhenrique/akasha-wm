# security-context-v1: a client connecting through a sandbox's socket (as
# Flatpak apps do) doesn't see privileged protocols; ordinary ones it does.
host=$(akasha-test-sandbox list)
box=$(akasha-test-sandbox sandboxed "$TEST_TMP/sandbox.sock")
[ -n "$box" ] || fail "no globals through the sandbox"
for g in zwlr_layer_shell_v1 ext_session_lock_manager_v1 zwlr_data_control_manager_v1 \
		ext_data_control_manager_v1 ext_image_copy_capture_manager_v1 \
		ext_output_image_capture_source_manager_v1 ext_foreign_toplevel_list_v1 \
		ext_foreign_toplevel_image_capture_source_manager_v1 zwlr_gamma_control_manager_v1 \
		zwlr_output_manager_v1 zwlr_output_power_manager_v1 zwp_virtual_keyboard_manager_v1 \
		zwlr_virtual_pointer_manager_v1 ext_idle_notifier_v1 wp_security_context_manager_v1; do
	echo "$host" | grep -qx "$g" || fail "$g missing for normal clients"
	echo "$box" | grep -qx "$g" && fail "$g offered to a sandboxed client"
done
for g in wl_compositor wl_shm wl_seat xdg_wm_base wl_data_device_manager \
		xdg_activation_v1 zxdg_decoration_manager_v1 wp_fractional_scale_manager_v1; do
	echo "$box" | grep -qx "$g" || fail "$g missing for a sandboxed client"
done
expect_in_file "$COMPOSITOR_LOG" "sandbox akasha-test for org.example.Test (1): no privileged protocols"

# a sandboxed app still opens windows
akasha-test-sandbox sandboxed "$TEST_TMP/sandbox2.sock" 5 > /dev/null &
wait_until "[ -S '$TEST_TMP/sandbox2.sock' ]"
sleep 0.5
WAYLAND_DISPLAY="$TEST_TMP/sandbox2.sock" akasha-test-window -a boxed &
expect_state boxed current
