#!/bin/sh
# Quick install sanity check (run on macOS after make install-macos).
set -eu
PREFIX="${PREFIX:-/Library}"
HAL_DST="${HAL_DST:-/Library/Audio/Plug-Ins/HAL}"
SCRIPT_DIR="$(cd "$(dirname "$0")" && pwd)"
REPO="$(cd "$SCRIPT_DIR/../../.." && pwd)"
FAIL=0
FILES_ONLY=0
case "${1:-}" in
    --files-only) FILES_ONLY=1 ;;
    "") ;;
    *) echo "Usage: $0 [--files-only]" >&2; exit 1 ;;
esac

check() {
	if eval "$2"; then
		printf 'ok  %s\n' "$1"
	else
		printf 'FAIL %s\n' "$1"
		FAIL=1
	fi
}

check "MIDI bridge binary" "[ -x '${PREFIX}/bin/us144mkii-midi' ]"
check "MIDI LaunchAgent" "[ -f '/Library/LaunchAgents/org.us144mkii.midi.plist' ] || [ -f '${PREFIX}/Library/LaunchAgents/org.us144mkii.midi.plist' ]"
check "HAL driver bundle" "[ -d '${HAL_DST}/US144MKII.driver' ]"
check "launchd plist" "[ -f '${PREFIX}/Library/LaunchDaemons/org.us144mkii.daemon.plist' ] || [ -f '/Library/LaunchDaemons/org.us144mkii.daemon.plist' ]"
check "daemon binary" "[ -x '${PREFIX}/bin/us144mkii-daemon' ] || [ -x '/Library/bin/us144mkii-daemon' ]"

if [ "$FILES_ONLY" -eq 1 ]; then exit "$FAIL"; fi

if command -v launchctl >/dev/null 2>&1; then
	if launchctl print "system/org.us144mkii.daemon" >/dev/null 2>&1; then
		printf 'ok  launchd job loaded (system)\n'
	else
		printf 'warn launchd job not loaded — bootstrap org.us144mkii.daemon.plist\n'
	fi
fi

SHM_MON="${REPO}/platform/macos/daemon/build/shm_monitor"
	if [ -x "$SHM_MON" ]; then
	if "$SHM_MON" --check >/dev/null 2>&1; then
		printf 'ok  shm /us144mkii_audio (capture frames advancing)\n'
	else
		printf 'FAIL shared memory inaccessible or capture is not advancing\n'
		FAIL=1
	fi
fi

exit "$FAIL"
