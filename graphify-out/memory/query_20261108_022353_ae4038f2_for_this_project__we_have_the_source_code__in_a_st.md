---
type: "query"
date: "2026-11-08T02:23:53.780258+00:00"
question: "For this project, we have the source code, in a static recomp state, correct? That means if we put a bit more effort we could be making QoL changes to the game, no? Correct me if I'm wrong, and then we can just ship the code/mod we have for the client along with the recomp. Without actually shipping the game\n\nClarification: Source code is not in repo, we don't ship it, we have the tools for the static recomp that's the project, but we have the decompiled version in the work folders."
contributor: "graphify"
outcome: "useful"
source_nodes: ["nx_site_midhook()", "hook_add_mid()", "exefs", "romfs"]
---

# Q: For this project, we have the source code, in a static recomp state, correct? That means if we put a bit more effort we could be making QoL changes to the game, no? Correct me if I'm wrong, and then we can just ship the code/mod we have for the client along with the recomp. Without actually shipping the game

Clarification: Source code is not in repo, we don't ship it, we have the tools for the static recomp that's the project, but we have the decompiled version in the work folders.

## Answer

Expanded from original query via vocab: [recomp, static, source, generated, runtime, game, romfs, exefs, hook, midhook, patch, assets]. The tracked repo contains the static recompiler, native runtime, launcher and game-specific hooks, not the original game source. Local work/lift contains generated low-level C++ marked do-not-edit and work/ghidra contains the RE project. QoL changes are feasible and already exist: recomp/games/pkp/main.sites declares sites and runtime/games/pkp implements behavior such as high-FPS tween correction and Link Play permission changes. Use decompilation to understand behavior, then implement durable mods in tracked sites/patches and runtime hooks rather than editing work/lift output. The normal release model can ship original mod code with the recomp/runtime; game-build/CMakeLists.txt says pkp.exe is linked on the player PC from their own dump. Do not ship work, dumps, exefs/romfs, lifted game code/libraries, saves or caches. Game-derived mod content can still raise legal issues even without shipping the full game.

## Outcome

- Signal: useful

## Source Nodes

- nx_site_midhook()
- hook_add_mid()
- exefs
- romfs