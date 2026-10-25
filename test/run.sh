#!/bin/sh
# run.sh NAME [OUTPUTS]: runs test NAME.sh inside a headless akasha
name=$1
src=$(cd "$(dirname "$0")" && pwd)
tmp=$(mktemp -d "${TMPDIR:-/tmp}/akasha-test-$name.XXXXXX")
[ -n "$KEEP" ] || trap 'rm -rf "$tmp"' EXIT

mkdir -p "$tmp/config/akasha"
[ -f "$src/$name.config" ] && cp "$src/$name.config" "$tmp/config/akasha/config"
# NAME.env: environment for akasha and so for everything it starts
[ -f "$src/$name.env" ] && . "$src/$name.env"
if [ -z "$XDG_RUNTIME_DIR" ]; then
	export XDG_RUNTIME_DIR="$tmp/run"
	mkdir -m 700 "$XDG_RUNTIME_DIR"
fi
unset DISPLAY WAYLAND_DISPLAY AKASHA_SOCKET
export XDG_CONFIG_HOME="$tmp/config"
# the shelf writes images here, never in the real ~/.cache; fontconfig keeps
# its cache (rebuilding it takes the overlay seconds)
real_cache=${XDG_CACHE_HOME:-$HOME/.cache}
mkdir -p "$tmp/cache"
[ -d "$real_cache/fontconfig" ] && ln -s "$real_cache/fontconfig" "$tmp/cache/fontconfig"
export XDG_CACHE_HOME="$tmp/cache"
export WLR_BACKENDS=headless WLR_RENDERER=pixman WLR_HEADLESS_OUTPUTS="${2:-1}"
# $tmp/bin first: tests put fake commands there (pactl...)
mkdir -p "$tmp/bin"
export PATH="$tmp/bin:$TESTDIR:$BUILD:$PATH"
export TEST_TMP="$tmp" TEST_SRC="$src" COMPOSITOR_LOG="$tmp/compositor.log"

cat > "$tmp/driver.sh" <<DRIVER
. "$src/lib.sh"
( . "$src/$name.sh" ) > "$tmp/client.log" 2>&1
echo \$? > "$tmp/status"
"$BUILD/akashactl" quit
DRIVER

timeout 120 "$BUILD/akasha" $AKASHA_ARGS -s "sh $tmp/driver.sh" > "$tmp/compositor.log" 2>&1
code=$?
status=$(cat "$tmp/status" 2>/dev/null || echo "none")

fail=""
[ "$status" = 77 ] && { cat "$tmp/client.log"; exit 77; }
[ "$status" = 0 ] || fail="test script status $status"
[ $code = 0 ] || fail="${fail:+$fail; }akasha exited with $code"
grep -qE "AddressSanitizer|runtime error:|LeakSanitizer" "$tmp/compositor.log" &&
	fail="${fail:+$fail; }sanitizer report"
if [ -n "$fail" ]; then
	echo "FAILED: $fail"
	echo "--- client log"; cat "$tmp/client.log"
	echo "--- compositor log (tail)"; tail -40 "$tmp/compositor.log"
	exit 1
fi
exit 0
