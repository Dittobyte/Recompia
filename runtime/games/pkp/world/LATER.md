# World server: later (after the prototype works)

The world server is a prototype. It is built to be fully functional; the items below are optional polish and security, kept
here and in the draft PR that adds this file, to build once the prototype has proven itself. Nothing that exists today is removed
for this list.

## Security
- Password challenge instead of sending the password in plain text.
- A per-player secret issued at first join, so a known player UUID alone cannot join as that player.
- Packet signing or encryption.
- Server-side sanity checks on player input (position jumps, impossible actions). The prototype trusts clients.

## Network
- Relay for servers behind routers (the prototype needs a forwarded UDP port, default 47620).
- Congestion control and a larger send window in the transport.
- Pacing for big transfers (join snapshot, area data) so a home upload link does not stall.
- Entity stream tuning: interest filtering by distance, tighter quantization.

## Feel
- Client-side prediction for own actions (the prototype waits one round trip for every result by design).
- Better interpolation/extrapolation of other players and creatures.
- Rejoining a server in the same launch (the prototype returns to the title; a restart is needed to join again).

## Robustness
- Stress test of on-touch memory commit with a GPU over long sessions.
- Server crash recovery beyond the last autosave.
