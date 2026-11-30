#!/bin/sh
# Install US-144 / US-144MKII macOS driver (build + system install + launchd).
# Run from anywhere:  ./install-macos.sh
# Options passed through to bootstrap (e.g. --install-only, --no-rebuild).
set -eu
ROOT="$(cd "$(dirname "$0")" && pwd)"
exec "$ROOT/platform/macos/scripts/bootstrap.sh" "$@"
