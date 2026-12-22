#!/bin/sh
set -eu
PREFIX="${PREFIX:-/Library}"
HAL_DST="${HAL_DST:-/Library/Audio/Plug-Ins/HAL}"
case "$PREFIX" in
/Library)
	DAEMON_DST_BIN="/Library/bin/us144mkii-daemon"
	DAEMON_LAUNCHD_DST="/Library/LaunchDaemons"
	;;
*)
	DAEMON_DST_BIN="${PREFIX}/bin/us144mkii-daemon"
	DAEMON_LAUNCHD_DST="${PREFIX}/Library/LaunchDaemons"
	;;
esac
SCRIPT_DIR="$(cd "$(dirname "$0")" && pwd)"
REPO="$(cd "$SCRIPT_DIR/../../.." && pwd)"
DAEMON_SRC="${REPO}/platform/macos/daemon/build/us144_daemon"
PLIST_DST="${DAEMON_LAUNCHD_DST}/org.us144mkii.daemon.plist"
HAL_SRC="${REPO}/platform/macos/plugin/hal_driver/build/US144MKII.driver"

install_path() {
	_mode="$1"
	shift
	case "$_mode" in
	mkdir)
		_dst="$1"
		if mkdir -p "$_dst" 2>/dev/null; then
			return 0
		fi
		sudo mkdir -p "$_dst"
		;;
	install_bin)
		_src="$1"
		_dst="$2"
		if install -m 755 "$_src" "$_dst" 2>/dev/null; then
			return 0
		fi
		sudo install -m 755 "$_src" "$_dst"
		;;
	install_plist)
		_src="$1"
		_dst="$2"
		if install -m 644 "$_src" "$_dst" 2>/dev/null; then
			return 0
		fi
		sudo install -m 644 "$_src" "$_dst"
		;;
	copy_driver)
		_src="$1"
		_dst="$2"
		if cp -R "$_src" "$_dst/" 2>/dev/null; then
			return 0
		fi
		sudo cp -R "$_src" "$_dst/"
		;;
	rm_driver)
		_dst="$1"
		if rm -rf "$_dst" 2>/dev/null; then
			return 0
		fi
		sudo rm -rf "$_dst"
		;;
	esac
}

echo "Installing US-144 MKII macOS components"
echo "  PREFIX=$PREFIX"
echo "  HAL_DST=$HAL_DST"

if [ ! -f "$DAEMON_SRC" ]; then
	echo "Daemon binary missing; building..."
	make -C "${REPO}/platform/macos/daemon"
fi

mkdir -p "$DAEMON_LAUNCHD_DST" "$(dirname "$DAEMON_DST_BIN")" 2>/dev/null || \
	sudo mkdir -p "$DAEMON_LAUNCHD_DST" "$(dirname "$DAEMON_DST_BIN")"

if [ -f "$DAEMON_SRC" ]; then
	_tmp_plist="$(mktemp)"
	sed "s|/usr/local/bin/us144mkii-daemon|${DAEMON_DST_BIN}|g" \
		"$SCRIPT_DIR/org.us144mkii.daemon.plist" > "$_tmp_plist"
	install_path install_bin "$DAEMON_SRC" "$DAEMON_DST_BIN"
	install_path install_plist "$_tmp_plist" "$PLIST_DST"
	rm -f "$_tmp_plist"
	# The daemon runs as _coreaudiod (see the plist), so it must be able to
	# write its logs, including ones left root-owned by an earlier install.
	if [ "$(id -u)" -eq 0 ]; then
		for _log in /var/log/us144mkii-daemon.log /var/log/us144mkii-daemon.err; do
			touch "$_log"
			chown _coreaudiod:staff "$_log"
			chmod 644 "$_log"
		done
	fi
else
	echo "error: $DAEMON_SRC still missing after build" >&2
	exit 1
fi

if [ "$(uname -s)" = "Darwin" ]; then
    MIDI_SRC="$REPO/platform/macos/daemon/build/us144_midi_bridge"
    MIDI_DST="${PREFIX}/bin/us144mkii-midi"
    if [ "$PREFIX" = /Library ]; then AGENT_DST=/Library/LaunchAgents; else AGENT_DST="${PREFIX}/Library/LaunchAgents"; fi
    install_path install_bin "$MIDI_SRC" "$MIDI_DST"
    install_path mkdir "$AGENT_DST"
    _tmp_agent="$(mktemp)"
    sed "s|/Library/bin/us144mkii-midi|${MIDI_DST}|g" "$SCRIPT_DIR/org.us144mkii.midi.plist" > "$_tmp_agent"
    install_path install_plist "$_tmp_agent" "$AGENT_DST/org.us144mkii.midi.plist"
    rm -f "$_tmp_agent"
	if [ ! -d "$HAL_SRC" ]; then
		echo "Building Core Audio HAL driver..."
		make -C "${REPO}/platform/macos/plugin" hal-driver
	fi
	if [ -d "$HAL_SRC" ]; then
		echo "Installing HAL bundle to $HAL_DST ..."
		install_path mkdir "$HAL_DST"
		install_path rm_driver "${HAL_DST}/US144MKII.driver"
		install_path copy_driver "$HAL_SRC" "$HAL_DST"
        if [ "$(id -u)" -eq 0 ]; then chown -R root:wheel "${HAL_DST}/US144MKII.driver"; fi
		echo "HAL installed: ${HAL_DST}/US144MKII.driver"
	else
		echo "warning: $HAL_SRC not found; HAL not installed" >&2
	fi
else
	echo "Skipping HAL install (not macOS)."
fi

echo ""
echo "Installed:"
echo "  daemon:     $DAEMON_DST_BIN"
echo "  launchd:    $PLIST_DST"
if [ "$(uname -s)" = Darwin ]; then
    echo "  MIDI:       $MIDI_DST"
    echo "  MIDI login: $AGENT_DST/org.us144mkii.midi.plist"
fi
if [ -d "${HAL_DST}/US144MKII.driver" ]; then
	echo "  HAL driver: ${HAL_DST}/US144MKII.driver"
fi
echo ""
echo "Plug-and-play (typical):"
echo "  1. Plug in US-122MKII / US-144 / US-144MKII"
echo "  2. sudo env PREFIX=\"$PREFIX\" \"$SCRIPT_DIR/activate.sh\""
echo "  3. Open DAW → audio: TASCAM US-122MKII (or connected model); MIDI: Tascam US Series MIDI (48000 Hz default)"
echo ""
echo "Unload daemon:"
echo "  sudo launchctl bootout system/org.us144mkii.daemon"
echo ""
if [ -x "$SCRIPT_DIR/verify-install.sh" ]; then
	echo "Install verification:"
	PREFIX="$PREFIX" HAL_DST="$HAL_DST" "$SCRIPT_DIR/verify-install.sh" --files-only
fi
