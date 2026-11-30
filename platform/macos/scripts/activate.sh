#!/bin/sh
# Activate already-built, already-installed components. Run as administrator.
set -eu
PREFIX="${PREFIX:-/Library}"
if [ "$(id -u)" -ne 0 ]; then echo "Run this activation script with sudo." >&2; exit 1; fi
if [ "$PREFIX" = /Library ]; then PLISTS=/Library; else PLISTS="$PREFIX/Library"; fi
bootstrap_service() {
    # bootout can return while the previous process is still being reaped.
    attempt=0
    while ! launchctl bootstrap "$1" "$2"; do
        attempt=$((attempt + 1))
        if [ "$attempt" -ge 10 ]; then return 1; fi
        sleep 1
    done
}
launchctl bootout system/org.us144mkii.daemon 2>/dev/null || true
bootstrap_service system "$PLISTS/LaunchDaemons/org.us144mkii.daemon.plist"
CONSOLE_UID="$(stat -f %u /dev/console)"
if [ "$CONSOLE_UID" -ge 500 ]; then
    launchctl bootout "gui/$CONSOLE_UID/org.us144mkii.midi" 2>/dev/null || true
    bootstrap_service "gui/$CONSOLE_UID" "$PLISTS/LaunchAgents/org.us144mkii.midi.plist"
fi
# The HAL bundle is discovered on service restart.
killall coreaudiod
