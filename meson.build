project(
	'akasha',
	'c',
	version: '0.1.0',
	license: 'GPL-3.0-or-later',
	meson_version: '>=1.3',
	default_options: [
		'c_std=c11',
		'warning_level=2',
		'buildtype=debugoptimized',
		'force_fallback_for=wlroots-0.20',
		'wlroots:examples=false',
		'wlroots:default_library=static',
		'seatd:default_library=static',
		'libliftoff:default_library=static',
	],
)

add_project_arguments(
	[
		'-D_POSIX_C_SOURCE=200809L',
		'-DWLR_USE_UNSTABLE',
		'-Wno-unused-parameter',
		'-Wno-missing-field-initializers',
	],
	language: 'c',
)

wlroots = dependency(
	'wlroots-0.20',
	version: ['>=0.20.0', '<0.21.0'],
	fallback: 'wlroots',
)
wayland_server = dependency('wayland-server')
xkbcommon = dependency('xkbcommon')
deps = [wlroots, wayland_server, xkbcommon]

have_xwayland = wlroots.get_variable('have_xwayland', default_value: 'false') == 'true'
if have_xwayland
	add_project_arguments('-DXWAYLAND', language: 'c')
	deps += dependency('xcb')
endif
summary('xwayland', have_xwayland, bool_yn: true)

# touchpad/mouse settings, when wlroots has its libinput backend
have_libinput = wlroots.get_variable('have_libinput_backend', default_value: 'false') == 'true'
if have_libinput
	add_project_arguments('-DLIBINPUT', language: 'c')
	deps += dependency('libinput')
endif
summary('libinput', have_libinput, bool_yn: true)

wayland_scanner = find_program('wayland-scanner', native: true)
wl_protocol_dir = dependency('wayland-protocols').get_variable('pkgdatadir')

layer_shell_xml = 'protocol/wlr-layer-shell-unstable-v1.xml'
xdg_shell_xml = wl_protocol_dir / 'stable/xdg-shell/xdg-shell.xml'

layer_shell_server_h = custom_target('layer-shell-server-header',
	input: layer_shell_xml,
	output: 'wlr-layer-shell-unstable-v1-protocol.h',
	command: [wayland_scanner, 'server-header', '@INPUT@', '@OUTPUT@'],
)
output_power_server_h = custom_target('output-power-server-header',
	input: 'protocol/wlr-output-power-management-unstable-v1.xml',
	output: 'wlr-output-power-management-unstable-v1-protocol.h',
	command: [wayland_scanner, 'server-header', '@INPUT@', '@OUTPUT@'],
)

client_protocol_src = []
ext_data_control_xml = wl_protocol_dir / 'staging/ext-data-control/ext-data-control-v1.xml'
foreach name, xml : {
	'wlr-layer-shell-unstable-v1': layer_shell_xml,
	'xdg-shell': xdg_shell_xml,
	'ext-data-control-v1': ext_data_control_xml,
	'ext-foreign-toplevel-list-v1': wl_protocol_dir / 'staging/ext-foreign-toplevel-list/ext-foreign-toplevel-list-v1.xml',
	'ext-image-capture-source-v1': wl_protocol_dir / 'staging/ext-image-capture-source/ext-image-capture-source-v1.xml',
	'ext-image-copy-capture-v1': wl_protocol_dir / 'staging/ext-image-copy-capture/ext-image-copy-capture-v1.xml',
}
	client_protocol_src += custom_target(name + '-client-header',
		input: xml,
		output: name + '-client-protocol.h',
		command: [wayland_scanner, 'client-header', '@INPUT@', '@OUTPUT@'],
	)
	client_protocol_src += custom_target(name + '-code',
		input: xml,
		output: name + '-protocol.c',
		command: [wayland_scanner, 'private-code', '@INPUT@', '@OUTPUT@'],
	)
endforeach

xwayland_src = have_xwayland ? ['src/xwayland.c'] : []

akasha_exe = executable(
	'akasha',
	[
		'src/actions.c',
		'src/config.c',
		'src/config-file.c',
		'src/config-watch.c',
		'src/constraint.c',
		'src/input.c',
		'src/ipc.c',
		'src/layer.c',
		'src/fade.c',
		'src/main.c',
		'src/output.c',
		'src/pane.c',
		'src/run.c',
		'src/session.c',
		'src/sandbox.c',
		'src/toplevels.c',
		'src/supervise.c',
		'src/switcher.c',
		'src/wallpaper.c',
		'src/view.c',
		'src/xdg.c',
	] + xwayland_src + [layer_shell_server_h, output_power_server_h],
	dependencies: deps,
	install: true,
)

akashactl_exe = executable('akashactl', 'src/akashactl.c', install: true)

wayland_client = dependency('wayland-client')

# SVG icons in the launcher, and the other picture formats (gdk-pixbuf comes
# with librsvg); without them, PNG only
rsvg = dependency('librsvg-2.0', required: false)
pixbuf = dependency('gdk-pixbuf-2.0', required: false)
have_rsvg = rsvg.found() and pixbuf.found()
summary('svg icons', have_rsvg, bool_yn: true)

overlay_exe = executable(
	'akasha-overlay',
	['src/overlay.c', 'src/overlay-shelf.c', 'src/overlay-switcher.c', 'src/overlay-apps.c', 'src/overlay-icons.c', 'src/overlay-theme.c', 'src/overlay-status.c', 'src/status.c'] + client_protocol_src,
	c_args: have_rsvg ? ['-DHAVE_RSVG'] : [],
	dependencies: [
		wayland_client,
		dependency('wayland-cursor'),
		dependency('cairo'),
		dependency('pangocairo'),
		dependency('dl', required: false),
		meson.get_compiler('c').find_library('m', required: false),
		xkbcommon,
	] + (have_rsvg ? [rsvg, pixbuf] : []),
	install: true,
)

configure_file(
	input: 'data/akasha.desktop.in',
	output: 'akasha.desktop',
	configuration: { 'bindir': get_option('prefix') / get_option('bindir') },
	install_dir: get_option('datadir') / 'wayland-sessions',
)
install_data('data/akasha-portals.conf', install_dir: get_option('datadir') / 'xdg-desktop-portal')
install_data('data/akasha-session', install_dir: get_option('bindir'), install_mode: 'rwxr-xr-x')

subdir('test')
