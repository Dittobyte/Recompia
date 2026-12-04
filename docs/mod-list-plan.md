# Plan: the launcher reads the mod list from the Modtopia repository

Draft. Nothing here is built yet. This file is the plan we work through together; it is removed when the work lands.

The list side is planned in the Modtopia draft PR "Plan: the mod list moves into this repository" (`hub/PLAN.md` there).

## Why

The project that hosts the mod hub today is being archived. The launcher's Mods page (Browse, Install, the opt-in auto-update) and its
Achievements page read everything from that hub's hosts, fixed in the code:

| Where | Constant | Address today |
|---|---|---|
| `mods_catalog.rs` | `CATALOG_URL` | `https://pokopia-native.vercel.app/mods/catalog.json` |
| `mods_catalog.rs` | `HUB_SITE` (mod pages, the only list links that open; achievement pictures) | `https://pokopia-native.vercel.app/` |
| `mods_catalog.rs` | `DOWNLOAD_HOST` (the only server installs come from) | `https://downloads.pokopia-native.workers.dev/` |
| `achievements.rs` | `STATS_HOST` (everyone's counts) | `https://achievements.pokopia-native.workers.dev/` |

When those hosts go, Browse shows the last list it kept, and Install, updates, pictures and counts stop working.

## The end state

- The list is `hub/catalog.json` in the Modtopia repository, read from
  `https://raw.githubusercontent.com/Dittobyte/modtopia/main/hub/catalog.json`. Same schema 1, so `parse` stays as it is.
- Every download is a GitHub release asset, `https://github.com/<owner>/<repo>/releases/download/<tag>/<file>`, pinned by size and SHA-256
  in the list. A mod's `page` is its release page on GitHub.
- The launcher carries a copy of the list from its build, so Browse works on the first start offline too.
- `hub-additions.json` goes away: mods we want listed get an entry in the Modtopia list instead.

## Changes, file by file

### `mods_catalog.rs`

- `CATALOG_URL` → the raw.githubusercontent.com address above.
- `HUB_SITE` / `hub_link`: a list link opens when it is `https://github.com/` (a repo, a release page). `open.rs` already allows GitHub
  links, so `hub_link` becomes that one rule.
- `DOWNLOAD_HOST` goes. `download_ok` takes a URL of the form `https://github.com/<owner>/<repo>/releases/download/<tag>/<file>` where
  `<file>` is the entry's `file`, with the checks it has today (plain `.pkmod` name, 64 hex SHA-256, size > 0, no `@ \ " space`).
- `download_agent`: every download follows GitHub's one redirect to its file host; size and SHA-256 are what make it the file meant (as the
  additions do today).
- Trust: today the hub's team checks mods by hand before they're listed. From now on the list is changed by reviewed PRs in the Modtopia
  repo, and the launcher still pins each file by its SHA-256. The module doc comment says so.
- Built-in copy: `carried/catalog.json`, taken from the Modtopia repo when the launcher is built (a step in the build script, or committed
  and refreshed by a PR per release). `load` falls back to it after the cache file, so "The mod list could not be loaded" shows only when the built-in copy cannot be read either.
- An entry's optional `platforms` (new in the list): a mod with code for other platforms only is left out, as additions are today.

### `mods_additions.rs`, `carried/hub-additions.json`

- Each addition becomes an entry in the Modtopia list (its download is already a GitHub release asset).
- Then the module, the file and the `is_addition` check in `download_ok` are removed.

### `mods_update.rs`, `mods_install.rs`

- No logic change: they take downloads through `download_ok`. The test fixtures that build entries on `DOWNLOAD_HOST` move to GitHub
  release addresses; the "foreign host is refused" test stays.

### `achievements.rs`

- Pictures: `picture_ok` reads them from `https://raw.githubusercontent.com/Dittobyte/modtopia/main/catalog/community-achievements/images/`
  (`.png`; `.webp` stays allowed).
- `STATS_HOST` → our own counting service (address once it is deployed, Modtopia plan step 5).
- `stats_url_ok` / `picture_ok` tests move to the new addresses, with the same refusals (http, look-alike hosts, `@`, query strings).

### `mods_carried.rs` (our Community Achievements build)

- Our carried build becomes a release in the Modtopia repo and the list's entry. The "our build wins while the hub's is not newer" rule
  is no longer needed once there is one list; the carried copy stays only as the built-in package for a first install offline, if we keep that.

### Launcher text (every language)

- Strings naming "the mod hub" or its site (Browse's footer, the submit link, the Achievements page note): check each still says the
  right thing. The submit link points to the Modtopia repo's `hub/README.md`.

### `PRIVACY.md`

- The hosts the launcher contacts for mods and achievements: replace the old ones with GitHub and our counting service.

## Players on older launchers

They read the old list and only download from the old download server. After the old hosts go: Browse shows the last list it kept,
Install and updates are off, counts and pictures are gone. The launcher update with this change fixes all of it. The release notes say
"Mods: the mod list and downloads now come from the Modtopia repository on GitHub."

## Steps, in order

- [ ] 1. Modtopia: `hub/catalog.json` exists and builds (its plan steps 1-2). Nothing changes here yet.
- [ ] 2. Launcher reads the new list address; downloads allowed from GitHub release assets (old download server still allowed while the
      list still points at it, so one launcher release works across the move)
- [ ] 3. Built-in copy of the list in the launcher build
- [ ] 4. Additions folded into the Modtopia list; `mods_additions.rs` removed
- [ ] 5. Achievements: pictures and counts from the new addresses (after Modtopia plan steps 5-6)
- [ ] 6. Old addresses removed from the code, the tests and `PRIVACY.md`; this file removed

## Open questions

- Built-in list copy: committed and refreshed by PR, or fetched by the build script (the build then needs the network)?
- Keep the old download server allowed for one release (step 2), or move every entry to GitHub releases first and switch in one go?
- Do we still need a "checked by hand" note in Browse (today's wording), and who reviews list PRs?
