# Pokopia Recomp 0.6.0 (build J: Jaguar) - Patch notes DRAFT

> Draft for the release page. Not yet in CHANGELOG.md. Images: the two before/after shots below are copied next to this file;
> for the release page use the evidence-branch links (that branch must never be deleted).
> Unmeasured Deck claims are marked "needs testing" on purpose: no honest before/after graph exists yet (see RELEASE-PREP-NOTES.md).

**Highlights**
- The 3D picture is correct again when the scene size is below 100% on Steam Deck, Legion Go S, 1440p and ultrawide screens.
- Leaving an area no longer freezes the game on a Poke Ball wipe when your frame rate is above 60.
- Lamp light no longer shows a ghost copy at 16:10 / 1440p.
- Your in-game clock is finally right.
- Four new one-click device presets: Steam Deck, Legion Go S, Laptop, Desktop PC.
- Steam Deck / Linux: a big round of anti-stutter work (needs testing, see below).

---

## Bug fixes

### Scene looked broken below 100% scene size (#163)
**What was wrong:** with Scene size under 100% (the FSR 3 / DLSS quality presets and dynamic resolution count too) on any screen that
is not exactly 1920x1080, the 3D world was drawn into the wrong part of the screen.
- 16:10 (Steam Deck, Legion Go S): the player and objects stood at the wrong height, floors (like the wooden planks by the Pokemon Center)
  were missing, and a blank band showed under the picture.
- 1440p and wider: only a corner of the screen showed the world.

**Now:** the world fills the frame. Left = before, right = after (16:10, scene size 75%):

![16:10 before and after](https://raw.githubusercontent.com/featureJosh/pokopia-recomp/evidence/aspect-16-10/docs/bugs/scene-viewport-163/ab_1610_75.jpg)

1440p, scene size 75%:

![1440p before and after](https://raw.githubusercontent.com/featureJosh/pokopia-recomp/evidence/aspect-16-10/docs/bugs/scene-viewport-163/ab_1440_75.jpg)

### Stuck on the Poke Ball wipe when leaving an area (#144)
**What was wrong:** with a frame limit above 60 fps (or unlimited), leaving an area could leave the Poke Ball wipe half open with
your controls locked.
**Now:** fixed. Frame limits above 60 and unlimited work normally again. (An earlier workaround that capped the game at 60 is gone.)

### Ghost lights at 16:10, 1440p and other sizes (#44)
**What was wrong:** lamp light and other glow effects showed up as a shifted glow or a second copy whenever the picture was not 1920x1080.
**Now:** lighting follows your render size.

### Wrong time of day in the game (#120)
**What was wrong:** the in-game clock was off by however long your PC or handheld had been switched on (a whole day ahead on a handheld
left on for days).
**Now:** the game shows your real local time. Heads up: times saved by older versions are treated as coming from a different clock,
like a console after its clock was reset.

### Placement outline missing (#120)
The dashed outline when placing items now shows.

### Crash on Pokedex pictures (NVIDIA) (#121)
Opening certain Pokedex pictures could crash the game with a "GPU lost" error. Fixed.

### Crash or freeze with an incomplete game dump (#128)
Some update dumps are missing the base game's files, so the game froze at start (exit code 4). Setup now combines the base game with the
update when both are in your dump, and otherwise tells you which files are missing and what to do.

### "Not enough memory" on start (error 1455)
If Windows' page file is off or too small the game used to crash silently. It now tells you what is wrong and how to turn the page file on.

### Wrong button on D-pad prompts (#95)
With Xbox or PlayStation icons, "press up" and "press left" showed the same picture. Each direction now lights its own arm.

### Smaller fixes
- Setup now checks that it can write to your game folder (Windows "Controlled folder access" and some antivirus block it) and tells
  you plainly instead of failing halfway.
- Rare GPU hang from nonsense draw instructions is prevented.
- When the GPU does get lost, the log now records what it was doing (helps bug reports).
- Fixed a rare stutter loop on Linux where shaders were being rebuilt in the background while you played.

---

## New

### Device presets (F1 > Graphics)
One pick sets view distance, texture sharpness, render scale and frame limit:

| Preset | Render scale | Frame limit |
|---|---|---|
| Steam Deck | 75% | 40 fps |
| Legion Go S | 80% | 60 fps |
| Laptop | 75% | 60 fps |
| Desktop PC | auto | your screen's refresh rate |

Change any value and it becomes Custom. 40 fps is now a choice in the frame limit list.

### Scene size works (#116)
The Scene size slider now does something: FSR 1, NIS, FSR 3 and DLSS can render the world smaller and scale it up. The F1 page says what is in
effect. (Needs more play-testing, particularly FSR 3 and DLSS.)

### F1 shows the real render resolution (#117)

### Link Play: Interact everywhere (experimental)
Outside Palette Town the game forces everyone into Spectator Mode. A new toggle on the Link Play page lets you interact in story areas like
you do in Palette Town. **Everyone in the room must have it on or off**, otherwise joining is refused with a message. Off by default.

### Steam Deck: cap to 30 (F1 > Display)
A "Cap FPS to 30 for Steam Deck" box. On the 90 Hz OLED a 40 fps limit ends up running at 30 (frame limits that divide the refresh rate look
smoother); pick 80 Hz in Steam's Performance menu to get a real 40. On by default only on a Deck; off everywhere else.

### Steam Deck and Linux: less stutter (needs testing)
We reworked several things that caused hitches. We have **not yet measured these on a Deck**, so treat them as "should help" and tell us:
- No more pause about once a second (texture reads no longer stall rendering).
- New objects no longer freeze the game while their shaders build; they pop in a frame or two later instead.
- Less work handed to the GPU per frame.
Every one of these has a setting to switch back; the changelog lists them.

---

## Known issues
- Steam Deck / Legion Go S: the stutter work above has not been measured on a real handheld yet.
- Link Play "Interact everywhere" is experimental.
- 4K (#119): some players crash at 4K in the Ditto jumping scene; not fixed yet.
- Launcher does not start under Proton/Linux (needs WebView2), so no update banner on handhelds.
