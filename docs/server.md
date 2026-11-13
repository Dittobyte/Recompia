# Dedicated server

The game can run as a Link Play host with nobody at it: it loads its save, walks into the world, opens Link Play at the house PC, picks
**Invite Others to Visit**, answers **No** to the Link Code question and keeps that room open in Palette Town. When the session ends (a
drop, a relay restart, an error message), it backs out of the menus and hosts again. It writes a log of its own for everything a host
sees: who tries to join, who is refused and why, who leaves, and a stats line.

It is part of every release and off by default. Players never need it: it is for whoever runs an always-open room for others.

**On this page**

- [What you need](#what-you-need)
- [Turn it on](#turn-it-on)
- [Keys](#keys)
- [Its own player id](#its-own-player-id)
- [Run it with no screen](#run-it-with-no-screen)
- [The log](#the-log)
- [The health file and restarts](#the-health-file-and-restarts)
- [What it does not do](#what-it-does-not-do)

## What you need

- **A normal install**: the release, Set up done, your own game files, like any player.
- **A save of its own.** Copy a save into a separate save folder for the server (never point it at the save you play on). The save must
  have Link Play unlocked, and its player should stand in their house in front of the PC (or set `server_pc_spot`, below).
- **The same release and the same gameplay mods as its visitors**, like any Link Play host.

## Turn it on

In `pkp.ini` next to the game:

```ini
[pkp]
server = true

[fs]
save_dir = server-save
```

Each key can also be set from the environment, which wins over the ini: `NXRT_PKP_SERVER=1`, `NXRT_PKP_SERVER_NAME=...`,
`NXRT_FS_SAVE_DIR=...`, and so on.

For a room on the internet, set Link Play to Internet as a player would (`[net] internet = 1`, and `relay = host:port` for a relay of your
own; the [multiplayer page](multiplayer/README.md) has the details). Without it the room is open on the local network only.

## Keys

All in the `[pkp]` section. They have no row in the game's Settings screen or the launcher: a server is set up in its ini.

| Key | Default | What it does |
|---|---|---|
| `server` | `false` | The dedicated server. |
| `server_name` | `Recompia Official Server` | The host name visitors see in **Visit a Friend** (at most 32 bytes). It is the name field every player already sends, so every release reads it. |
| `server_log` | `server.log` | The server's own log file. Empty: only `pkp.log`. |
| `server_health_file` | `server-health.txt` | A small file rewritten every 10 seconds, for a watchdog. Empty: none. |
| `server_stats_s` | `60` | A stats line in the log every so many seconds (0: none). |
| `server_stuck_minutes` | `10` | Not hosting for this long, the game ends with exit code 3 so its supervisor starts it again. |
| `server_pc_spot` | empty | Where to stand to use the house PC, `x z heading`. Empty: the save already stands there. |

Relative paths are relative to the game folder. The server also needs the menu pointer's detection of the game's menus, so leave
`menu_mouse` and `menu_in_game` on (their defaults).

To find `server_pc_spot`, start the server once: its log prints where the player stands when the world shows, in exactly that form. Walk
the player to the PC in a normal game, save, and use that save, or copy the printed line from a start where the player stood there.

## Its own player id

Every save has a player id, and a host refuses a visitor with its own id (the game's error 9005). A save copied from yours would have
your id, and you could not visit your own server.

So at its first start the server gives its save copy a new player id of its own, in every place the save stores it, and writes that id
to `server-identity.txt` in its save folder. Later starts keep it. A save copied over the server's later gets a new id again. The log
says which id it had and which it has now. Before changing anything it keeps a copy of the save in `uuid-backup` in the save folder.

## Run it with no screen

The game needs no monitor and no window. `NXRT_GFX_HEADLESS=1` (or `[gfx] headless = true`) renders offscreen. The server never moves
the PC's mouse or keyboard: it presses buttons on a controller of its own, the way a player would.

**Windows** (PowerShell, in the game folder):

```powershell
$env:NXRT_GFX_HEADLESS = "1"
$env:NXRT_PKP_SERVER = "1"
$env:NXRT_FS_SAVE_DIR = "C:\pokopia-server\save"
.\pkp.exe
```

**Linux** (through Wine or Proton, in the game folder):

```sh
NXRT_GFX_HEADLESS=1 NXRT_PKP_SERVER=1 NXRT_FS_SAVE_DIR="$HOME/pokopia-server/save" wine pkp.exe
```

The [`server/`](../server/README.md) folder at the top of the repository has a systemd service for Linux that runs it this way, restarts
it when it ends and watches the health file.

## The log

`server.log` gets one line per event, with the time in UTC:

```
2026-11-13T18:20:04Z  dedicated server starting
2026-11-13T18:20:04Z  identity: player UUID 1b2c...-... -> 7e41...-... (first start)
2026-11-13T18:20:04Z  host name "Recompia Official Server"
2026-11-13T18:21:10Z  state boot -> open_pc (at the PC)
2026-11-13T18:21:31Z  session online host (0x03)
2026-11-13T18:21:31Z  state wait_host -> hosting (the host bit is set)
2026-11-13T18:21:32Z  link: relay room open
2026-11-13T18:25:02Z  link: join attempt node 1 "Visitor" from relay visitor 3
2026-11-13T18:25:03Z  link: joined node 1 "Visitor" from relay visitor 3
2026-11-13T18:30:00Z  stats: hosting, players 1, 60.0 game frames/s, cpu 85% (of one core), memory 3900 MB resident 4100 MB private, ...
2026-11-13T18:41:44Z  link: left node 1 "Visitor" from relay visitor 3
```

- `state` lines: each step of getting to hosting (`boot`, `walk`, `face`, `open_pc`, `link`, `wait_host`, `hosting`, `back_out`).
- `session` lines: the game's own Link Play state, each time it changes.
- `link` lines: join attempts, joins, refusals with the reason (wrong version, other mods, full, ...), removals by the game (such as
  error 9005), leaves, and the relay room opening, being refused or losing its link.
- `stats` lines: players, the game's frame rate, CPU and memory use, game traffic in and out (datagrams and bytes) and refused joins.
- `watchdog` lines: why it ended itself, just before it does.

`pkp.log` has the same lines under the `server` tag, with everything else the game logs.

## The health file and restarts

`server-health.txt` is replaced every 10 seconds while the game runs:

```
time 1794680000
state hosting
hosting 1
session 3
players 1
relay_room 1
not_hosting_s 0
frames 123456
```

The server ends itself so that whatever runs it can start it again:

- exit code **3**: it has not been hosting for `server_stuck_minutes` (stuck in a menu it does not know, an error it cannot leave).
  The same when it hosts through a relay that has not listed its room for that long (a relay closes a room after its age limit): the
  next start opens a new one.
- exit code **4**: the game stopped running frames for two minutes (a hang).

A crash ends it with another non-zero code. A health file older than a minute means the process is frozen past what it can notice itself;
the systemd watchdog in [`server/`](../server/README.md) restarts it then.

## What it does not do

- It does not walk around, play or talk to anyone. Its player stands where the save left it, next to the PC, and nothing in the game
  removes an idle host from its own session.
- It does not change anything visitors send or receive: it is a normal host, and any player on the same release can visit it.
- It does not pick the Link Code: its room has none, so anyone on the same release and mods can join.
