# 0.6.0 / build J release prep notes (for Josh, not public)

State: main = 2b811a3 (PR #170 merged). Tag v0.5.0 -> main = 29 merged PRs. Nothing committed, tagged or released by this prep.

## Before tonight
1. CHANGELOG.md `## Unreleased` is missing player-facing PRs: #124 presets, #129/#121 Pokedex crash, #130/#128 incomplete RomFS, #134 d-pad prompts,
   #132 write check, #133/#135 GPU safety/logs, #137 outline, #138 interact-everywhere, #139 F1 resolution, #140 scene_scale, #142 error 1455.
   PATCH-NOTES-DRAFT.md covers them; say the word and I fold it into CHANGELOG (I did not touch the release sections).
2. Release title: "0.6.0 (build J: Jaguar)". Version bump / tag is yours.
3. #170 still wants a Deck / Go S run; notes say the fix itself was PC-tested (16:10, 1440p, ultrawide, dynres).

## Performance graphs: none included, on purpose
- Deck: CP1 compare is not valid (base ran at its 40 cap, wave 1 at the snapped 30; hidden bench window). No measured Deck gain exists.
- PC (RX 9060 XT, headless, p0 script): rework did NOT improve and the slowest frames got worse. p99 frame time per segment, old build vs new:
  SPIN_A 31-32 -> 42-44 ms, WALK_NEW 32-35 -> 38-39, WALK_BACK 33-35 -> 37-41; frames over 33 ms in WALK_NEW 15-23 -> 35-39. Averages are the same (~58-69 fps).
  The PC p99 regression (AGENT0016 bisect) was never resolved. Decide: ship with it, or switch off the guilty option by default on Windows.
- Last real, player-measured number remains 0.5.0's "26 -> 53 fps on a Deck" (already released).

## Screenshots
- Used: #163 before/after (16:10, 1440p) from branch evidence/aspect-16-10 (never delete it). Other captured shots in that folder: 1080/ultrawide/dynres "after" only.
- None exist for #44 ghost lamps, #144 wipe, #120 placement outline: grab them if you want them before posting.
