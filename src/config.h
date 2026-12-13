#define DEFAULT_MODKEY WLR_MODIFIER_LOGO

const float bgcolor[4] = { 0.07f, 0.07f, 0.09f, 1.0f };

/* Started with akasha, looked up next to the akasha binary first. Use NULL to disable */
const char *const overlay = "akasha-overlay";

/* Only load the EGL driver of the GPU in use */
const bool restrict_egl_vendor = true;

/* once at startup, after the overlay */
const char *const autostart[] = {
	NULL,
};

const int border_width = 2;
const float border_color[4] = { 0.22f, 0.42f, 0.80f, 1.0f };

const int repeat_rate = 25;
const int repeat_delay = 600;

/* fade on buffer switches and the overlay (`fade on 120` in the config) */
const bool default_fade = false;
const int default_fade_ms = 120;
/* with fade on, the overlay also slides this far (`slide down 48`); off by default */
const int default_slide_px = 48;

/* draws the `wallpaper` config line (swaybg -i PATH -m MODE -c BACKGROUND) */
const char *const wallpaper_command = "swaybg";
/* the overlay shows the wallpaper (any background-layer client) instead of
 * the buffers: `wallpaper behind-overlay on|off` */
const bool default_wallpaper_behind_overlay = true;

/* the overlay's shelf: all its items together, in MiB (`shelf budget MB`) */
const int default_shelf_budget_mb = 64;

/* MOD+Return when neither the config (`terminal CMD`), $TERMINAL nor
 * xdg-terminal-exec say: the first of these on PATH */
const char *const terminals[] = {
	"foot", "alacritty", "kitty", "wezterm", "ghostty", "xfce4-terminal", "konsole",
	"gnome-terminal", "xterm", NULL,
};

const struct keybinding keys[] = {
	/* modifiers                keysym           function          argument */
	/* $TERMINAL, xdg-terminal-exec, else the first of `terminals` installed */
	{ MOD,                      XKB_KEY_Return,  terminal,         { 0 } },
	/* hold MOD: Tab cycles, a popup lists the buffers, release switches */
	{ MOD,                      XKB_KEY_Tab,     switcher,         { 0 } },
	{ MOD | WLR_MODIFIER_SHIFT, XKB_KEY_Tab,     switcher,         { .s = "back" } },
	{ MOD,                      XKB_KEY_n,       buffer_next,      { 0 } },
	{ MOD,                      XKB_KEY_p,       buffer_prev,      { 0 } },
	{ MOD,                      XKB_KEY_q,       buffer_kill,      { 0 } },
	{ MOD,                      XKB_KEY_f,       buffer_fullscreen, { 0 } },
	{ MOD,                      XKB_KEY_b,       buffer_list_log,  { 0 } },
	{ MOD | WLR_MODIFIER_SHIFT, XKB_KEY_Q,       quit,             { 0 } },
	{ MOD | WLR_MODIFIER_SHIFT, XKB_KEY_X,       overlay_toggle,   { .s = "commands" } },
	{ MOD,                      XKB_KEY_3,       split_right,      { 0 } },
	{ MOD,                      XKB_KEY_2,       split_below,      { 0 } },
	{ MOD,                      XKB_KEY_0,       pane_close,       { 0 } },
	{ MOD,                      XKB_KEY_1,       pane_only,        { 0 } },
	{ MOD,                      XKB_KEY_o,       pane_next,        { 0 } },
	{ MOD,                      XKB_KEY_s,       pane_swap,        { 0 } },
	{ MOD,                      XKB_KEY_bracketright, pane_grow,   { 0 } },
	{ MOD,                      XKB_KEY_bracketleft,  pane_shrink, { 0 } },
	{ MOD,                      XKB_KEY_z,       layout_undo,      { 0 } },
	{ MOD | WLR_MODIFIER_SHIFT, XKB_KEY_Z,       layout_redo,      { 0 } },
	{ MOD,                      XKB_KEY_h,       focus_left,       { 0 } },
	{ MOD,                      XKB_KEY_j,       focus_down,       { 0 } },
	{ MOD,                      XKB_KEY_k,       focus_up,         { 0 } },
	{ MOD,                      XKB_KEY_l,       focus_right,      { 0 } },
};

/* More default keys, in config file syntax. Volume through pactl, which
 * PulseAudio and PipeWire (pipewire-pulse) both answer; held keys repeat,
 * and they work on the lock screen. */
const char *const default_binds[] = {
	"bind --locked --repeat XF86AudioRaiseVolume spawn pactl set-sink-volume @DEFAULT_SINK@ +5%",
	"bind --locked --repeat XF86AudioLowerVolume spawn pactl set-sink-volume @DEFAULT_SINK@ -5%",
	"bind --locked XF86AudioMute spawn pactl set-sink-mute @DEFAULT_SINK@ toggle",
	"bind --locked XF86AudioMicMute spawn pactl set-source-mute @DEFAULT_SOURCE@ toggle",
	NULL,
};

/* The overlay's status line, in config file syntax without "status"; any
 * status line in the config replaces all of these */
const char *const status_slots[] = {
	"left cpu",
	"left ram",
	"left gpu",
	"left disk /",
	"left bat",
	"right time %H:%M   %a %d %b",
	NULL,
};
