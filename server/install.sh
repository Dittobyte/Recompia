#!/bin/sh
# Pokopia Recomp dedicated server: installs the systemd service and its watchdog timer on Linux.
#   sudo ./install.sh --user <account> --game-dir <game folder> [--server-dir <folder for the scripts>]
# The game folder is a normal install (the release, Set up done, your own game files). The scripts and server.env go to --server-dir
# (default /opt/pokopia-server). Nothing is started: edit server.env, then `systemctl enable --now pokopia-server pokopia-server-watchdog.timer`.
set -eu

usage() { echo "usage: sudo $0 --user <account> --game-dir <game folder> [--server-dir <dir>]" >&2; exit 2; }

RUN_USER=
GAME_DIR=
SERVER_DIR=/opt/pokopia-server
while [ $# -gt 0 ]; do
    case "$1" in
        --user) RUN_USER=${2:-}; shift 2 ;;
        --game-dir) GAME_DIR=${2:-}; shift 2 ;;
        --server-dir) SERVER_DIR=${2:-}; shift 2 ;;
        *) usage ;;
    esac
done
[ -n "$RUN_USER" ] && [ -n "$GAME_DIR" ] || usage
[ "$(id -u)" -eq 0 ] || { echo "run it as root (sudo): it writes to /etc/systemd/system" >&2; exit 1; }
id "$RUN_USER" >/dev/null 2>&1 || { echo "no account $RUN_USER" >&2; exit 1; }
[ -f "$GAME_DIR/pkp.exe" ] || { echo "$GAME_DIR has no pkp.exe: point --game-dir at a game folder after Set up" >&2; exit 1; }
GAME_DIR=$(cd "$GAME_DIR" && pwd)

HERE=$(cd "$(dirname "$0")" && pwd)
install -d -m 755 "$SERVER_DIR"
install -m 755 "$HERE/run-server.sh" "$HERE/check-health.sh" "$SERVER_DIR/"
if [ -f "$SERVER_DIR/server.env" ]; then
    echo "keeping $SERVER_DIR/server.env"
else
    install -m 644 "$HERE/server.env.example" "$SERVER_DIR/server.env"
    echo "wrote $SERVER_DIR/server.env: set POKOPIA_SAVE_DIR and the paths in it"
fi

fill() {
    sed -e "s|@USER@|$RUN_USER|g" -e "s|@GAME_DIR@|$GAME_DIR|g" -e "s|@SERVER_DIR@|$SERVER_DIR|g" "$1" > "$2"
    chmod 644 "$2"
}
fill "$HERE/systemd/pokopia-server.service" /etc/systemd/system/pokopia-server.service
fill "$HERE/systemd/pokopia-server-watchdog.service" /etc/systemd/system/pokopia-server-watchdog.service
install -m 644 "$HERE/systemd/pokopia-server-watchdog.timer" /etc/systemd/system/pokopia-server-watchdog.timer
systemctl daemon-reload

echo "installed. Next:"
echo "  1. edit $SERVER_DIR/server.env (the save folder, the name, the relay)"
echo "  2. systemctl enable --now pokopia-server.service pokopia-server-watchdog.timer"
echo "  3. journalctl -u pokopia-server -f, and the server log named in server.env"
