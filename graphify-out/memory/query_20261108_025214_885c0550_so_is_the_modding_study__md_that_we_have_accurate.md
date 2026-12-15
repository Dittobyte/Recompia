---
type: "query"
date: "2026-11-08T02:52:14.447709+00:00"
question: "So is the modding study .md that we have accurate to your idea?"
contributor: "graphify"
outcome: "useful"
source_nodes: ["nx_site_midhook()", "nx_site_inline()", "nx_hook_entry()", "fs_romfs.cpp", "lift()"]
---

# Q: So is the modding study .md that we have accurate to your idea?

## Answer

Expanded from original query via vocab: [midhook, entryhook, inline, dynimm, hook, romfs, mod, mods, patch, runtime, lift, sites]. MODDING-STUDY.md is accurate in its central architecture: use Ghidra/lifted output for research, ship durable original sites/patches/runtime handlers, rebuild game-derived code from each player dump, and treat data mods separately. It needs corrections before becoming an implementation spec. Hooks are not literal equivalents of every arbitrary instruction rewrite; synchronous same-thread execution does not eliminate shared-state races; disabled sites still incur atomic/dispatch overhead and code-layout effects, so hot sites require measurement. Returning 1 requires correct guest return register/sp/callee-saved state. Jump-momentum Link Play authority and per-client setting behavior are unverified. RomFS mod layering replaces whole RomFS files, not members inside LD_C0_R.BIN, so the hairstyle case needs archive-aware overlay or local delta support. Only simple text instruction patches directly map to patch sites. A future DLL loader needs a versioned C ABI and safe lifetime. Recommended first step: built-in configurable jump momentum, off by default and offline-validated; defer generic loader and every-function hooks.

## Outcome

- Signal: useful

## Source Nodes

- nx_site_midhook()
- nx_site_inline()
- nx_hook_entry()
- fs_romfs.cpp
- lift()