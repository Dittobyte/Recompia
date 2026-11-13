#!/bin/sh
# Pokopia Recomp dedicated server: restarts the service when the game stopped rewriting its health file (it does every 10 s while it runs).
# A missing file is left alone for STARTUP_GRACE seconds after the service started (the game boots for a while before it writes one).
set -eu

SERVICE=${POKOPIA_SERVICE:-pokopia-server.service}
STALE=${POKOPIA_HEALTH_STALE_S:-90}
STARTUP_GRACE=${POKOPIA_STARTUP_GRACE_S:-600}
HEALTH=${POKOPIA_HEALTH_FILE:?set POKOPIA_HEALTH_FILE to the server_health_file path (absolute)}

systemctl is-active --quiet "$SERVICE" || exit 0
now=$(date +%s)

if [ ! -f "$HEALTH" ]; then
    started=$(date -d "$(systemctl show -p ActiveEnterTimestamp --value "$SERVICE")" +%s 2>/dev/null || echo "$now")
    if [ $((now - started)) -gt "$STARTUP_GRACE" ]; then
        echo "no health file $STARTUP_GRACE s after start: restarting $SERVICE"
        systemctl restart "$SERVICE"
    fi
    exit 0
fi

age=$((now - $(stat -c %Y "$HEALTH")))
if [ "$age" -gt "$STALE" ]; then
    echo "health file $age s old (limit $STALE s): restarting $SERVICE"
    systemctl restart "$SERVICE"
fi
