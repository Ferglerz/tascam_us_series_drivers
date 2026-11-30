#!/bin/sh
# Build in repo, install to system, load launchd, reload Core Audio.
#
# From repo root:  ./install-macos.sh
# Or:              ./platform/macos/scripts/bootstrap.sh [options]
#
# Options:
#   --install-only   Skip launchd bootstrap and coreaudiod restart
#   --no-rebuild     Skip clean rebuild (use existing build/*.driver, daemon/build/*)
#   -h, --help
set -eu
SCRIPT_DIR="$(cd "$(dirname "$0")" && pwd)"
REPO="$(cd "$SCRIPT_DIR/../../.." && pwd)"
PREFIX="${PREFIX:-/Library}"
HAL_DST="${HAL_DST:-/Library/Audio/Plug-Ins/HAL}"
case "$PREFIX" in
/Library)
	PLIST="/Library/LaunchDaemons/org.us144mkii.daemon.plist"
	;;
*)
	PLIST="${PREFIX}/Library/LaunchDaemons/org.us144mkii.daemon.plist"
	;;
esac
LOAD_DAEMON=1
REBUILD=1

for arg in "$@"; do
	case "$arg" in
	--install-only) LOAD_DAEMON=0 ;;
	--no-rebuild) REBUILD=0 ;;
	-h | --help)
		echo "Usage: $0 [--install-only] [--no-rebuild]"
		echo "  Builds in repo (clean rebuild by default), sudo-installs, loads launchd."
		echo "  Repo root shortcut: ./install-macos.sh"
		exit 0
		;;
	*)
		echo "Unknown option: $arg" >&2
		exit 1
		;;
	esac
done

if [ "$(uname -s)" != "Darwin" ]; then
	echo "bootstrap.sh is macOS only." >&2
	exit 1
fi

cd "$REPO"

if ! command -v pkg-config >/dev/null 2>&1 || ! pkg-config --exists libusb-1.0 2>/dev/null; then
	echo "error: libusb not found. Run: brew install libusb pkg-config" >&2
	exit 1
fi

echo "==> Building (no sudo)..."
if [ "$REBUILD" -eq 1 ]; then
	echo "    clean + full rebuild"
	make -C platform/macos/daemon clean
	make -C platform/macos/plugin clean
	rm -f build/test_core
fi
make test
make -C platform/macos/daemon
make -C platform/macos/plugin hal-driver
echo "    daemon: $REPO/platform/macos/daemon/build/us144_daemon"
echo "    HAL:    $REPO/platform/macos/plugin/hal_driver/build/US144MKII.driver"

echo "==> Installing to PREFIX=$PREFIX HAL_DST=$HAL_DST (sudo required)..."
if ! sudo -v; then
	echo "error: sudo failed — install not run." >&2
	exit 1
fi
sudo env PREFIX="$PREFIX" HAL_DST="$HAL_DST" "$SCRIPT_DIR/install.sh"

if [ "$LOAD_DAEMON" -eq 1 ]; then
    echo "==> Activate audio and MIDI services..."
    sudo env PREFIX="$PREFIX" "$SCRIPT_DIR/activate.sh"
fi

echo "==> Verify..."
if [ "$LOAD_DAEMON" -eq 1 ]; then
    PREFIX="$PREFIX" HAL_DST="$HAL_DST" "$SCRIPT_DIR/verify-install.sh"
else
    PREFIX="$PREFIX" HAL_DST="$HAL_DST" "$SCRIPT_DIR/verify-install.sh" --files-only
fi

echo ""
echo "Done."
echo "  Supported USB: TASCAM US-144 (0x800f), US-144MKII (0x8020), US-122MKII (0x8021)."
echo "  USB activity LED needs daemon + successful USB open (see /var/log/us144mkii-daemon.err)."
echo "  DAW: select TASCAM US-122MKII (or your connected TASCAM model) at 48000 Hz."
