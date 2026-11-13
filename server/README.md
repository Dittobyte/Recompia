# Pokopia Recomp dedicated server: Linux service

A systemd service that runs Pokopia Recomp as a dedicated Link Play host (the game's `[pkp] server` mode) on a Linux machine with no
screen, starts it again whenever it ends, and restarts it when it freezes. What the server does, its keys and its log are described in
the game's [docs/server.md](../docs/server.md).

The game runs through Wine (or a Proton launcher) with `NXRT_GFX_HEADLESS=1`: no window, no monitor. It still needs a Vulkan driver.

## Files

| File | What it is |
|---|---|
| `install.sh` | installs the service, the watchdog timer and the scripts (run as root) |
| `run-server.sh` | starts the game as a server in the game folder, from `server.env` |
| `check-health.sh` | restarts the service when the game's health file is stale |
| `server.env.example` | the settings: save folder, name, log, health file, relay, how to start Wine |
| `systemd/pokopia-server.service` | the server; restarts on every exit |
| `systemd/pokopia-server-watchdog.service`, `.timer` | runs `check-health.sh` every minute |

## Install

1. Install the game on the machine as a player would: the release, Set up done, your own game files.
2. Copy a save with Link Play unlocked into a folder of its own, such as `/srv/pokopia/save`. The server gives that copy a player id of
   its own at its first start, so the save's owner can still visit it.
3. Install the service:

   ```sh
   sudo ./install.sh --user pokopia --game-dir /srv/pokopia/game
   ```

4. Edit `/opt/pokopia-server/server.env`: the save folder, the room name, the log, the health file, the relay.
5. Start it, and start it at every boot:

   ```sh
   sudo systemctl enable --now pokopia-server.service pokopia-server-watchdog.timer
   ```

## Watch it

```sh
journalctl -u pokopia-server -f          # the service starting and ending, with exit codes
tail -f /srv/pokopia/server.log          # joins, refusals, leaves, session changes, stats
cat /srv/pokopia/server-health.txt       # state, players, seconds not hosting
```

Exit code 3 means it was not hosting for `server_stuck_minutes`, 4 that the game stopped running frames; both are restarted, as is a
crash. The watchdog restarts a game whose health file is older than `POKOPIA_HEALTH_STALE_S` seconds.

## Update

Update the game folder as a player would, then `sudo systemctl restart pokopia-server`. Running `install.sh` again replaces the scripts
and the units and keeps `server.env`.

## Remove

```sh
sudo systemctl disable --now pokopia-server.service pokopia-server-watchdog.timer
sudo rm /etc/systemd/system/pokopia-server.service /etc/systemd/system/pokopia-server-watchdog.service /etc/systemd/system/pokopia-server-watchdog.timer
sudo systemctl daemon-reload
```
