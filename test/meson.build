test_protocol_xml = {
	'virtual-keyboard-unstable-v1': meson.project_source_root() / 'protocol/virtual-keyboard-unstable-v1.xml',
	'wlr-virtual-pointer-unstable-v1': meson.project_source_root() / 'protocol/wlr-virtual-pointer-unstable-v1.xml',
	'wlr-output-management-unstable-v1': meson.project_source_root() / 'protocol/wlr-output-management-unstable-v1.xml',
	'wlr-output-power-management-unstable-v1': meson.project_source_root() / 'protocol/wlr-output-power-management-unstable-v1.xml',
	'ext-session-lock-v1': wl_protocol_dir / 'staging/ext-session-lock/ext-session-lock-v1.xml',
	'pointer-constraints-unstable-v1': wl_protocol_dir / 'unstable/pointer-constraints/pointer-constraints-unstable-v1.xml',
	'relative-pointer-unstable-v1': wl_protocol_dir / 'unstable/relative-pointer/relative-pointer-unstable-v1.xml',
	'xdg-decoration-unstable-v1': wl_protocol_dir / 'unstable/xdg-decoration/xdg-decoration-unstable-v1.xml',
	'xdg-activation-v1': wl_protocol_dir / 'staging/xdg-activation/xdg-activation-v1.xml',
	'idle-inhibit-unstable-v1': wl_protocol_dir / 'unstable/idle-inhibit/idle-inhibit-unstable-v1.xml',
	'ext-idle-notify-v1': wl_protocol_dir / 'staging/ext-idle-notify/ext-idle-notify-v1.xml',
	'security-context-v1': wl_protocol_dir / 'staging/security-context/security-context-v1.xml',
	'wlr-foreign-toplevel-management-unstable-v1': meson.project_source_root() / 'protocol/wlr-foreign-toplevel-management-unstable-v1.xml',
}
test_protocol_src = []
foreach name, xml : test_protocol_xml
	test_protocol_src += custom_target(name + '-test-client-header',
		input: xml,
		output: name + '-client-protocol.h',
		command: [wayland_scanner, 'client-header', '@INPUT@', '@OUTPUT@'],
	)
	test_protocol_src += custom_target(name + '-test-code',
		input: xml,
		output: name + '-protocol.c',
		command: [wayland_scanner, 'private-code', '@INPUT@', '@OUTPUT@'],
	)
endforeach

test_clients = {
	'akasha-test-window': [['clients/window.c'], []],
	'akasha-test-vkbd': [['clients/vkbd.c'], [xkbcommon]],
	'akasha-test-vptr': [['clients/vptr.c'], []],
	'akasha-test-locker': [['clients/locker.c'], []],
	'akasha-test-clip': [['clients/clip.c'], []],
	'akasha-test-outputs': [['clients/outputs.c'], []],
	'akasha-test-ipc': [['clients/ipc.c'], []],
	'akasha-test-power': [['clients/power.c'], []],
	'akasha-test-layer': [['clients/layer.c'], []],
	'akasha-test-idle': [['clients/idle.c'], []],
	'akasha-test-capture': [['clients/capture.c'], []],
	'akasha-test-fuzz': [['clients/fuzz.c'], []],
	'akasha-test-sandbox': [['clients/sandbox.c'], []],
	'akasha-test-taskbar': [['clients/taskbar.c'], []],
	'akasha-test-status': [['clients/status.c', '../src/status.c'], [dependency('dl', required: false)]],
}
if have_xwayland
	test_clients += { 'akasha-test-x11window': [['clients/x11window.c'], [dependency('xcb')]] }
endif

test_deps = [akasha_exe, akashactl_exe, overlay_exe]
foreach name, spec : test_clients
	test_deps += executable(name,
		spec[0] + client_protocol_src + test_protocol_src,
		dependencies: [wayland_client] + spec[1],
		build_by_default: false,
	)
endforeach

test_env = {
	'BUILD': meson.project_build_root(),
	'TESTDIR': meson.current_build_dir(),
	'HAVE_XWAYLAND': have_xwayland.to_string(),
}
runner = find_program('run.sh')
foreach t : ['ipc', 'buffers', 'xwayland', 'panes', 'overlay', 'dnd', 'shelf', 'lock', 'outputs', 'supervise', 'xwayland-eager', 'constraints', 'names', 'decorations', 'lockdrag', 'popups', 'input', 'power', 'layers', 'fullscreen', 'launch', 'suspended', 'idle', 'unplug', 'reparent', 'dialogs', 'config', 'release', 'shelfhang', 'kill', 'cursor', 'layerpopups', 'rules', 'mx', 'chords', 'winner', 'registers', 'otherpane', 'ibuffer', 'dedicated', 'launcher', 'status', 'shelfsearch', 'shelflock', 'capture', 'overlayhang', 'fuzz', 'sandbox', 'hostgone', 'slots', 'shelfscroll', 'shelfimage', 'move', 'fade', 'volume', 'unbind', 'hotreload', 'shelfbudget', 'wallpaper', 'backdrop', 'switcher', 'terminal', 'icons', 'theme', 'thumbs', 'taskbar', 'keycodes']
	test(t, runner,
		args: [t] + ({'outputs': ['3'], 'power': ['2'], 'backdrop': ['2']}.get(t, [])),
		env: test_env,
		depends: test_deps,
		timeout: 150,
		is_parallel: false,
		suite: 'akasha',
	)
endforeach
