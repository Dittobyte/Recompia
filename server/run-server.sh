#!/bin/sh
# Pokopia Recomp dedicated server: starts the game as a server in the current folder (the game folder), with no window. The settings come
# from server.env (the systemd unit's EnvironmentFile, or exported by hand); see docs/server.md for the keys.
set -eu

: "${POKOPIA_SAVE_DIR:?set POKOPIA_SAVE_DIR to the server's own save folder (a copy, never a save you play on)}"
WINE_CMD=${WINE_CMD:-wine}

export NXRT_PKP_SERVER=1
export NXRT_GFX_HEADLESS=1
export NXRT_FS_SAVE_DIR="$POKOPIA_SAVE_DIR"
[ -n "${POKOPIA_SERVER_NAME:-}" ] && export NXRT_PKP_SERVER_NAME="$POKOPIA_SERVER_NAME"
[ -n "${POKOPIA_SERVER_LOG:-}" ] && export NXRT_PKP_SERVER_LOG="$POKOPIA_SERVER_LOG"
[ -n "${POKOPIA_HEALTH_FILE:-}" ] && export NXRT_PKP_SERVER_HEALTH_FILE="$POKOPIA_HEALTH_FILE"
[ -n "${POKOPIA_RELAY:-}" ] && export NXRT_NET_INTERNET=1 NXRT_NET_RELAY="$POKOPIA_RELAY"

# A fresh health file each start, so the watchdog never acts on the previous run's.
[ -n "${POKOPIA_HEALTH_FILE:-}" ] && rm -f "$POKOPIA_HEALTH_FILE"

# exec: systemd sees the game's own exit code (3 stuck, 4 frozen).
# shellcheck disable=SC2086
exec $WINE_CMD ./pkp.exe
