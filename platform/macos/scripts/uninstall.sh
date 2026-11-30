#!/bin/sh
set -eu
PREFIX="${PREFIX:-/Library}"
HAL_DST="${HAL_DST:-/Library/Audio/Plug-Ins/HAL}"
if [ "$PREFIX" = /Library ]; then PLISTS=/Library; else PLISTS="$PREFIX/Library"; fi
DAEMON_DST="$PLISTS/LaunchDaemons"
CONSOLE_UID="$(stat -f %u /dev/console)"
launchctl bootout "gui/$CONSOLE_UID/org.us144mkii.midi" 2>/dev/null || true
rm -f "$PLISTS/LaunchAgents/org.us144mkii.midi.plist" "${PREFIX}/bin/us144mkii-midi" 2>/dev/null || \
    sudo rm -f "$PLISTS/LaunchAgents/org.us144mkii.midi.plist" "${PREFIX}/bin/us144mkii-midi"

echo "Removing US-144 MKII macOS components (PREFIX=$PREFIX HAL_DST=$HAL_DST)"

if [ -f "${DAEMON_DST}/org.us144mkii.daemon.plist" ]; then
	launchctl bootout "system/org.us144mkii.daemon" 2>/dev/null || true
	launchctl bootout "gui/$(id -u)/org.us144mkii.daemon" 2>/dev/null || true
	launchctl unload -w "${DAEMON_DST}/org.us144mkii.daemon.plist" 2>/dev/null || true
	rm -f "${DAEMON_DST}/org.us144mkii.daemon.plist" 2>/dev/null || \
		sudo rm -f "${DAEMON_DST}/org.us144mkii.daemon.plist"
fi

rm -f "${PREFIX}/bin/us144mkii-daemon" 2>/dev/null || sudo rm -f "${PREFIX}/bin/us144mkii-daemon"

if [ -d "${HAL_DST}/US144MKII.driver" ]; then
	rm -rf "${HAL_DST}/US144MKII.driver" 2>/dev/null || sudo rm -rf "${HAL_DST}/US144MKII.driver"
fi
rm -f "${HAL_DST}/US144Driver" 2>/dev/null || sudo rm -f "${HAL_DST}/US144Driver" 2>/dev/null || true
rm -f "${PREFIX}/Library/Audio/Plug-Ins/HAL/US144Driver" 2>/dev/null || true

echo "Uninstall complete. Optional: sudo killall coreaudiod"
