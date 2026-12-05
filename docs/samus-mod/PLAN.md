# Playable Samus: mod plan

Private Shipwright mod that makes Samus a playable character in Ocarina of Time.

- Branch: `mod/playable-samus`, cut from `develop` at `5b388a253`. Local only, no push remote yet.
- Assets: the user's own Samus model and textures, as a Fast64 Blender project. No animations or sounds yet.
- Scope: a full Samus moveset (arm cannon, morph ball, and more), built in stages on top of a cosmetic swap.

## Ground rules

- Vanilla behavior in `soh/src/` doesn't change. The only edits allowed there are new `GameInteractor_Should(VB_*, ...)` call sites or `GameInteractor_Execute*` hook calls. Each VB is named after the vanilla behavior it guards and inserted alphabetically into `GIVanillaBehavior.h` with a `result`/`args` doc comment.
- All mod logic lives in `soh/soh/Enhancements/ExtraModes/PlayableSamus/` and registers through `RegisterShipInitFunc` with `COND_HOOK` / `COND_VB_SHOULD`.
- The mod has one master CVar: `CVAR_ENHANCEMENT("PlayableSamus.Enabled")`. With it off, the game is vanilla Shipwright. Every hook is gated on that CVar.
- No Samus binary assets go in the repo. The user's Fast64 export is packed into their own `mods/samus.o2r`. The code refers to Samus resources by path and falls back to Link when they are missing.
- No Samus models, sprites or audio are taken from Nintendo's Metroid games. Everything comes from the user.
- `libultraship` and `torch` stay untouched. Anything that needs a change there is noted as upstream work.
- Formatting: clang-format 14 via `./run-clang-format.sh` and `./scripts/check-whitespace.sh` before each commit.
- Saves stay backward compatible. Any Samus save data goes in a new `SaveManager` section that loads with defaults when it's missing.

## What already exists (survey)

| Need | Existing mechanism | Where |
| --- | --- | --- |
| Replace Link's skeleton | `SkeletonPatcher`, run on `OnLinkSkeletonInit`, `OnLinkEquipmentChange` and `OnAssetAltChange`. It already swaps Link's skeleton per tunic (`gLinkAdultGoronTunicSkel`, etc.) and checks the alt-asset version (`alt/` prefix) first. | `soh/soh/resource/type/Skeleton.cpp`, `soh/soh/Enhancements/cosmetics/CustomSkeletons.cpp` |
| Replace individual limb DLs (hands, held items, sheath) | `VB_PLAYER_OVERRIDE_LIMB_DRAW` and `VB_PLAYER_OVERRIDE_LIMB_DRAW_PAUSE`, args `limbIndex` and `Gfx** dList`. Custom equipment uses them with an `IsCustom`/alt-exists fallback chain. | `soh/src/code/z_player_lib.c`, `soh/soh/Enhancements/customequipment.cpp` |
| Model-group changes (item held, age) | `OnPlayerSetModels(player, modelGroup)`, which nothing subscribes to yet | `z_player_lib.c:654` |
| Mod archives | `.o2r`/`.otr` files in `mods/` are loaded in priority order. The alt-asset toggle swaps vanilla paths for their `alt/` versions. | `soh/soh/Enhancements/mod_menu.cpp` |
| Per-frame player logic | `OnPlayerUpdate` | `z_player.c:12324` |
| Intercepting the player state machine | `VB_EXECUTE_PLAYER_ACTION_FUNC(player, input)`. Arrow Cycle and assignable tunics/boots use it to eat or redirect input. | `ArrowCycle.cpp`, `AssignableTunicsAndBoots.cpp` |
| Custom item use, custom move | Roc's Feather: `VB_CHANGE_HELD_ITEM_AND_USE_ITEM` sets `*should = false`, then calls the exported `func_80838940` with a custom Link animation from `soh/assets/custom`. | `randomizer/RocsFeather.cpp` |
| Custom actors (projectiles, effects) | `ActorDB::Instance->AddEntry(ActorDBInit{...})` with our own Init/Update/Draw | `ExtraModes/IvanCoop.cpp`, `soh/soh/ActorDB.cpp` |
| Movement tuning | `VB_PLAYER_MODIFY_RUN_SPEED`, `VB_PLAYER_LIMIT_JUMP_SPEED`, `VB_CRAWL`, `VB_CRAWL_SPEED_*`, `VB_RECIEVE_FALL_DAMAGE`, etc. | `z_player.c` (86 VB sites) |

Gaps that will probably need new VB call sites (one per vanilla behavior, added when the milestone needs it):

- The whole-skeleton draw in `Player_DrawImpl` (`SkelAnime_DrawFlexLod`, `z_player_lib.c:1096`), so morph ball can draw a ball instead of the body.
- The arrow/seed projectile spawn in `z_player.c`, so the arm cannon can spawn its own projectile instead of `EN_ARROW`.
- `Player_PlayVoiceSfx` (`z_player.c:1728`), so Link's voice clips can be muted or replaced.
- `Player_SetupAction` is non-static but has no header declaration. Calling it from C++ needs an `extern` declaration in our file. That's a header-only change, not a behavior change.

## Architecture

```
soh/soh/Enhancements/ExtraModes/PlayableSamus/
  PlayableSamus.h/.cpp   CVars, PlayableSamus_UsesSamusSkeleton(), skeleton refresh on toggle
  SamusModel.cpp         limb overrides (hands, sheath, LOD, pause screen, first-person arms)
  ArmCannon.cpp          beam button → aim → spawn projectile
  SamusBeam.h/.cpp       custom projectile actor (ActorDB entry, collider, damage type, draw)
  MorphBall.cpp          enter/exit, rolling movement, ball draw, bomb laying, forced exit on cutscenes
  SamusAudio.cpp         (later) voice suppression / SFX remap
```

- **One handler per shared VB.** `customequipment.cpp` already subscribes to `VB_PLAYER_OVERRIDE_LIMB_DRAW`, and hooks run in no fixed order. When Samus is on, our handler owns those limbs and custom equipment's swaps must not fight it. Decide this at Milestone 2: either have Samus take priority inside one handler, or have Samus suppress custom equipment.
- **Skeleton selection.** Add a Samus branch to `SkeletonPatcher::UpdateTunicSkeletons`, the same pattern as the tunic skeletons and in our own C++ layer, rather than a second `OnLinkSkeletonInit` subscriber racing it. Resolution order: `alt/objects/object_samus/gSamusAdultSkel`, then `objects/object_samus/gSamusAdultSkel`, then vanilla Link. Tunic variants (Varia = Goron, Gravity = Zora) come in later.
- **Rig contract.** The Samus mesh is rigged to Link's adult skeleton: the same 21 limbs, order and joint positions as `gLinkAdultSkel`, so every vanilla Link animation drives it. No custom animations are needed for Milestone 2.
- **Resources by path.** The code uses names like `objects/object_samus/gSamusArmCannonDL`, which exist only in the user's `mods/samus.o2r`. They're checked with `ResourceGetIsCustomByName` / `ResourceMgr_FileAltExists`, and the code falls back cleanly when the mod archive isn't installed.
- **State.** Runtime state (morph ball active, charge) lives in a struct in `PlayableSamus.cpp`. It's reset on `OnLoadGame`, `OnSceneInit` and the CVar toggle. Persistent state (missile count, energy tanks), if it's ever added, goes in a new SaveManager section.

## Milestones

### Milestone 0: baseline build
1. `git submodule update --init` (already done).
2. In this clone, set up a separate build dir. Don't reuse `C:\Users\mreve\Shipwright\build`:
   - `cmake -S . -B build/x64 -G "Visual Studio 17 2022" -T v143 -A x64`
   - `cmake --build build/x64 --target GenerateSohOtr`
   - `cmake --build build/x64`
3. First run: the user points the extractor at their own ROM to make `oot.o2r`.
4. Load a save, play for a bit, check the mod menu and alt-asset toggle. Record the commit and the build time.

**Done when:** vanilla `develop` runs from `build/x64` in this clone.

**Status: done (2026-12-04).** Debug build of `5b388a253`, 0 errors. The exe is written to `x64/Debug/` (gitignored), not `build/x64`. `soh.o2r` is built into `build/x64/soh/` and has to be copied next to the exe after every `GenerateSohOtr`. The user extracted `oot.o2r` from their ROM and confirmed vanilla play and the Samus smoke test (step 2 of Milestone 2) work.

### Milestone 1: scaffolding
- Add `soh/soh/Enhancements/ExtraModes/PlayableSamus/` with the `CVAR_ENHANCEMENT("PlayableSamus.Enabled")` toggle (macros in `PlayableSamus.h`) and a "Playable Samus" checkbox under Enhancements → Extra Modes.
- Add an empty `RegisterShipInitFunc` that registers nothing yet. CVar checkboxes call `ShipInit::Init(cvarName)` on change (`UIWidgets.cpp`), so it re-runs when the toggle changes.

**Done when:** the toggle exists, persists in config and does nothing.

### Milestone 2: cosmetic Samus (adult)
1. **Asset export (done):** the user's Fast64 export is at `D:\SoH\Fas64 Exports\OOTSamus`. It's in SoH XML resource format: `objects/object_link_boy/gLinkAdultSkel` (Flex, 21 limbs, 18 DLs, matching Link's adult skeleton), plus limb, DL, vertex and texture resources. Two quirks:
   - Internal references are written `object_link_boy/...` with no `objects/` prefix, and the resource manager only resolves exact paths. A scratch script packs the skeleton at `alt/objects/object_link_boy/gLinkAdultSkel` and everything else at `object_link_boy/...`. That needs no file edits. The long-term fix is to set the Fast64 export path so references include `objects/`.
   - The XML limb importer loads every limb as LOD with an empty far DL, so the player is invisible at far LOD unless "Disable LOD" is on. Milestone 2 code should fall back to the near DL.
2. **Zero-code smoke test (done):** `mods/samus.o2r` with alt assets on replaces adult Link with Samus. The user confirmed it works. The archive has since been repacked so the skeleton lives at `objects/object_samus/gSamusAdultSkel` (`PLAYABLE_SAMUS_ADULT_SKEL_PATH`). It no longer replaces Link's skeleton, and the alt-asset toggle no longer matters.
3. **Code path (implemented):** `SkeletonPatcher::UpdateTunicSkeletons` uses the Samus skeleton for adult Link when the CVar is on. The Samus flag is bit 6 of `lastSkeletonId`, so toggling forces a refresh. `PlayableSamus.cpp` calls `UpdateCustomSkeletons()` when the toggle changes mid-game. If the Samus skeleton is missing, the existing fallback keeps vanilla Link.
4. **Limb overrides (implemented, `SamusModel.cpp`):** both handlers only act when the drawn skeleton is the Samus skeleton, so Link-fallback, child Link and other players stay vanilla.
   - `VB_PLAYER_OVERRIDE_LIMB_DRAW`: every limb draws Samus's own near DL. That fixes far LOD and the vanilla waist swap. The exception is the hands: one holding something other than the sword, a shield or nothing keeps its vanilla model (bow, hookshot, hammer, bottle, ocarina). The sword, shield and sheath are not drawn. User decision: hide them, with the arm cannon built into the right arm mesh.
   - `VB_PLAYER_OVERRIDE_LIMB_DRAW_PAUSE`: the hands, sheath and waist use Samus's own DLs on the equipment screen.
5. **First person (implemented):** when `unk_6AD` is 1 or 2, any limb vanilla draws (the FPS arms) is replaced by Samus's own limb, so aiming shows the cannon arm and no bow or hookshot model.
6. **Known limitations:** the sword trail effect still draws when swinging. "Disable Link's Sword Trail" hides it. If a custom equipment mod is also loaded, its hand and sheath DLs may override Samus's, because VB hooks have no fixed order.

**Done when:** adult Samus renders in gameplay, on the pause screen and in first person, with the Link fallback when the mod archive is missing.

**Status: done (2026-12-04).** The user tested it in-game and confirmed it looks right.

### Milestone 3: arm cannon (power beam)
User decisions (2026-12-04): always available rather than tied to the bow, with infinite ammo. Then: **B fires the beam instead of swinging the sword** (this replaced an earlier rebindable-button design). Charge beam deferred to Milestone 3b. This means bow-gated targets (eye switches and the like) can be hit before getting the bow. It also means Samus loses every sword-only interaction: cutting grass and bushes, sword-only switches, and bosses that need the sword (notably Ganon). Both were accepted. Open question 3 (keep the sword?) is answered: no.

Implemented, with no `soh/src` changes:
- **B button:** while the Samus skeleton is drawn and B holds a sword or nothing, a `VB_EXECUTE_PLAYER_ACTION_FUNC` handler clears `BTN_B` from the player's local input copy. That stops sword swings and spin attacks. Menus and text read the raw input and are unaffected. When B holds something else (the bow in shooting galleries, the fishing rod), vanilla B behavior is kept. Mashing out of grabs and swim strokes also accept A, so those still work.
- **Firing (`ArmCannon.cpp`):** `OnPlayerUpdate` reads the raw B press, only while the Samus skeleton is drawn, B isn't disabled and a sword or nothing is on B, with an 8-frame cooldown.
  - Firing is blocked while talking, dead, getting an item, carrying, hanging or climbing on a ledge, on a ladder, crawling, aiming an item, or in a blocking cutscene.
  - Aim: in C-Up look mode (`unk_6AD == 1`), the beam fires from the eye along the look direction. When locked on, it aims at the target's focus. Otherwise it fires straight ahead from the right hand.
- **Projectile (`SamusBeam.cpp`):** `En_Samus_Beam` is registered lazily in ActorDB (dynamic id) and uses `OBJECT_GAMEPLAY_KEEP`.
  - It flies straight at 40 units/frame for 20 frames.
  - Its swept quad AT collider uses `DMG_ARROW_NORMAL`, the same flags as a normal arrow, so eye switches, crystal switches and enemies react as they do to arrows.
  - It dies with a hit mark and sound on any AT hit or on a projectile line test against walls.
  - It's drawn as an orange `gEffSparklesDL` billboard (the seed-glow look) and fires with the arrow-shot sound.
- **Firing pose:** for 12 frames after each shot, the upper-body control limb, the head and the right shoulder, forearm and hand take frame 0 of `gPlayerAnim_link_hook_wait`, the hookshot aiming pose. This uses `AnimationContext_SetLoadFrame` plus `AnimationContext_SetCopyTrue` with a partial copy map, queued from `OnPlayerUpdate` after the player's own animation copies. The legs, waist and left arm keep their current animation. The pose stops early if Samus enters a state where she can't fire. Copying the arm alone left it about 45° to the right, because the pose relies on the torso twisting sideways. The upper limb carries that twist and the head copy keeps her facing forward.
- **Not done yet:** a beam-specific SFX, charge beam (3b) and missiles.

**Done when:** Samus can shoot, hit switches and kill enemies, and vanilla bow/slingshot still work when the mod is off.

**Status: done (2026-12-04).** The user tested the beam on B, the aiming and the hookshot-stance firing pose in-game and confirmed they work. Charge beam (3b), missiles and a beam SFX are still open.

### Milestone 3b: charge beam and missiles
User requests (2026-12-04): the charge beam uses the spin attack controls, with a spinning, pulsing particle at the front of the gun while charging. C-Left toggles missile mode for now. C-Left is dedicated to it (nothing else can be equipped there) and its button color is locked to red through the cosmetics editor. Missile ammo and power weren't settled with the user, so for now missiles were **infinite and explosive** at first (ammo was added later, see below).

Implemented, with no `soh/src` changes:
- **Charge (`ArmCannon.cpp`):** a B press still fires a normal shot right away. Holding B charges. After 8 frames the charge orb appears and the spin-attack charge sound plays (`func_800F4254`, level 1, then level 2 when full). At 40 frames it's full. Releasing B while fully charged fires a charged shot. Releasing early fires nothing extra. The firing pose holds while charging. The charge is dropped, without firing, as soon as Samus can't fire, and in missile mode. The quick spin (stick rotation plus B) isn't mapped.
- **Charge orb (`SamusChargeOrb.cpp`):** `En_Samus_Charge` is a separate ActorDB entry with no collider. It positions itself in Draw at the cannon tip, 12 units past the right hand along the forearm→hand direction. `bodyPartsPos` is written while the player draws, and the player draws before item actors, so the orb doesn't lag behind the arm. It grows with the charge, pulses and spins faster when full, turns from orange to yellow, and kills itself once the charge ends.
- **Shot types (`SamusBeam.cpp`):** `En_Samus_Beam` takes `SamusShotType` in `params`. Every shot now starts at the cannon tip (C-Up look mode still fires from the eye).
  - Power beam: unchanged, `DMG_ARROW_NORMAL`.
  - Charged beam: `DMG_SPIN_MASTER` (same damage class as a Master Sword spin), a bigger collider (25 vs 10 half-height), a bigger white-yellow sparkle and a bigger hit mark. Side effects of spin damage on specific enemies haven't been checked.
  - Missile: `DMG_EXPLOSIVE` and a red sparkle, with a 20-frame cooldown. A direct actor hit deals explosive damage and shows a bomb explosion (`EffectSsBomb2_SpawnLayered` plus `NA_SE_IT_BOMB_EXPLOSION`). A wall or floor hit switches to a 2-frame blast: an invisible 60-radius cylinder with `AT_TYPE_PLAYER` and `DMG_EXPLOSIVE`. That opens bombable walls (`BgBreakwall` accepts `DMG_EXPLOSIVE` on its AC quad) without hurting Samus, because the player's AC is `AC_TYPE_ENEMY`. A direct hit skips the blast so the target isn't damaged twice.
- **Missile toggle:** a raw C-Left press flips missile mode while the arm cannon is usable, C-Left isn't disabled and no message is open. It plays the camera zoom up/down sounds. Mode resets to the beam when the CVar is toggled.
- **Dedicated C-Left (`MissileButton.cpp`):** while the Samus skeleton is drawn, `OnPlayerUpdate` clears `equips.buttonItems[1]` and `cButtonSlots[0]`. The item stays in the inventory, and child Link's C-Left (a separate equip set) is untouched. A `VB_EQUIP_ITEM_TO_C_BUTTON` handler blocks C-Left equips in the pause menu with the error sound. `BTN_CLEFT` is also cleared from the player's input copy. The handler doesn't overlap with Item Unequip on the same VB: C-Left is always empty, so Item Unequip never matches it.
- **Red C-Left:** turning the mode on sets the cosmetics CVars `HUD.CLeftButton.Value` (255, 0, 0), `.Changed` and `.Locked`, and clears `.Rainbow`. The editor shows it as a locked custom color, so the group randomize/reset buttons skip it. A marker CVar records that the mod set it. Turning the mode off clears those cosmetics CVars, which **restores the default C-Left color, not a custom color the player had before**. The color isn't re-enforced every frame, so the per-row Reset or a manual edit in the editor still changes it until the mode is toggled again. The color applies whenever the CVar is on, child Link included, and also tints the ocarina C-Left note.
- **Round 2 fixes (2026-12-04, from user testing):**
  - *Shots from a stale spot (up to ~20 ft away) and the orb freezing when jumping off a ledge.* When the camera is over 160 units away, the player draws at LOD 1. Vanilla advances the body-part pointer only for limbs with a DL at the current LOD, and the XML importer leaves every `dLists[1]` null, so `bodyPartsPos` stopped updating. The far-LOD check also wrote every limb into `meleeWeaponInfo[2].base`. `SamusModel.cpp` now copies `dLists[0]` into `dLists[1]` for the Samus skeleton when the root limb is drawn. This probably affects every XML-imported custom player skeleton, so it may be worth fixing upstream in the importer.
  - *A shot fired with the arm lowered left from the lowered hand.* The aiming pose is queued in `OnPlayerUpdate` and drawn that frame, but the shot spawned before the draw. If the pose wasn't already active, the shot now waits one frame (`RequestShot` plus `sPendingShot`). Rapid fire and charged releases still fire at once.
  - *Muzzle flash:* every shot holds at the cannon tip for its first frame and is drawn 1.6× bigger there. It carries a glowing point light that starts big and settles to a steady glow that travels with the shot.
  - *Charge light:* the orb carries a glowing point light whose radius (60 to 200) and brightness flicker randomly every frame. It goes from orange to yellow when full.
  - *Impacts:* each shot type keeps its light for 10 frames after impact, fading out. A charged shot also adds a large hit mark, an `EffectSsBlast` ring, 12 sparkles and the light-arrow explosion sound. The missile blast collider now lives in the same impact window, still for 2 frames.
- **Missile model and trail (2026-12-05):** the user exported `object_missile` (Fast64, SoH XML) to `D:\SoH\Fas64 Exports\OOTSamus\alt\objects\object_missile`. Its internal refs already carry `objects/`, so the pack script copies it to `objects/object_missile/...` in `samus.o2r` (code constant `PLAYABLE_SAMUS_MISSILE_DL_PATH`). The model points along +Y, base at the origin, about 98 units long. It's drawn opaque at 0.2 scale (about 20 world units), turned to face the shot's yaw and pitch, with its tip at the actor position. Without the asset, missiles fall back to the red sparkle. Each flight frame spawns 3 grey dust puffs spread back from the tail over the last frame's path, plus one lit-arrow-style flame puff at the tail.
- **Samus SFX (2026-12-05):** the user supplied their own WAVs in `C:\Users\mreve\OneDrive\Music\Metroid SFX` (all 44.1 kHz stereo 16-bit). The pack script copies every WAV to `sounds/samus/` in `samus.o2r`; the WAVs aren't in git. OoT's audio engine can't play new SFX IDs without editing the SFX sequence, so `SamusAudio.cpp` is a small software mixer instead: WAVs are decoded with dr_wav on first use and resampled to 32 kHz, and `OTRAudio_Thread` (`OTRGlobals.cpp`) calls `SamusAudio_Mix` to add active voices to each audio buffer. Volume is master × SFX setting × 2.5 (0.7 was far too quiet next to vanilla SFX at the default 40% master). One voice is reserved for loops, which stop on their own if the game stops sustaining them (pause, focus loss). Every call falls back to the old vanilla sound when its WAV is missing.
  - Decision (user, 2026-12-05): keep the mixer. SoH's streamed audio only covers sequences (music and fanfares), and each takes over a sequence player, so it can't play overlapping SFX. Pointing vanilla SFX font entries at the WAVs was the alternative: it would bring positional audio, reverb and pausing with the game, but every borrowed SFX would change everywhere it's used.
  - Mapping: power beam `beam_shot`, charge `beam_charge_start` then `beam_charge_loop` (replaces the spin-charge sound), charged shot `beam_hyper_shot`, missile `ammo_missile_shot`, missile toggle `ammo_select`. Not used yet: damage, land, flips, low health, pickups, grapple loop, screw attack, power bomb, super missile and the other beams.
- **Remaining SFX and silenced Link (2026-12-05):** user request: add the rest of the Samus sounds and silence Link's normal sounds. A new `VB_PLAY_SFX` call site in `Audio_PlaySfxGeneral` (`code_800F7260.c`, args `sfxId`, `pos`) lets `SamusSounds.cpp` intercept any SFX while the Samus skeleton is drawn. IDs are compared with `SFX_FLAG` set, because flagged actor sounds arrive with it cleared. Sounds whose `pos` is the player's `projectedPos`:
  - All adult Link voice lines (`NA_SE_VO_LI_SWORD_N`..`ELECTRIC_SHOCK_LV`) are silenced. Damage, freeze, landing-damage, cutscene-damage and electric-shock voices play `samus_damage` instead, once at a time.
  - `NA_SE_PL_JUMP*` plays `samus_flip_start`, and `NA_SE_PL_LAND*` (including heavy boots and metal) plays `samus_land`.
  - `NA_SE_IT_HOOKSHOT_CHAIN` sustains `beam_grapple_loop` on its own loop channel. `HOOKSHOT_READY` and `HOOKSHOT_RECEIVE` are silenced.
  - System sounds: the low-HP alarm plays `samus_lowhealth` (once at a time, stopped as soon as health isn't critical), `NA_SE_SY_HP_RECOVER` plays `pickup_heal`, and `NA_SE_SY_GET_ITEM` plays `pickup_ammo`, except in a frame where the heal sound just played (recovery hearts trigger both).
  - The mixer now has one loop voice per `SamusLoop` channel (charge, grapple) plus 8 one-shot voices.
- **Hookshot as a particle chain (2026-12-05):** user request: replace the hookshot with a chain of light blue particles from the gun, purplish for the longshot. `SamusHookshot.cpp` uses the existing `VB_DRAW_HOOKSHOT_TIP` (hidden) and `VB_DRAW_HOOKSHOT_CHAIN` hooks. It draws sparkle billboards every 12 units from the cannon tip to the hook actor, twinkling and spinning, with a larger sparkle at the head. Nothing is drawn while the hook is under 20 units from the gun. The held hookshot model is replaced by Samus's hand (`RH_HOOKSHOT` added to `UsesSamusHand`). The collider logic inside `ArmsHook_Draw` still runs unchanged. `customequipment.cpp` also subscribes to both VBs, but only acts when custom hookshot assets are installed.
- **Unused SFX:** `samus_flip`, `samus_flip_slow`, `screwattack_*`, `ammo_powerbomb_shot`, `ammo_supermissile_shot` `beam_shot2`, `beam_shot3`, `beam_hyper_shot2`, and the ice, wave, plasma and spazer beams. Nothing in the mod matches them yet.
- **Missile ammo, counter and pickups (2026-12-05):** user request: an ammo counter on the C-Left button, the updated missile model reused for pickups, and missile and colorable health pickups that drop randomly from enemies. Amounts and chances weren't specified, so these are defaults to revisit:
  - *Ammo (`SamusMissiles.cpp`):* capacity 25. Stored in a new `playableSamus` save section (v1, key `missiles`); saves without it start full. Firing a missile spends one; at 0 the press plays the error sound and fires nothing. A pending missile that never fires (the cannon became unusable) is refunded.
  - *Counter (`MissileButton.cpp`):* the C-Left block in `Interface_DrawItemButtons` skips empty slots, so a new `VB_DRAW_C_BUTTON_ITEM` call site wraps each C-button block in `z_parameter.c` (args `play`, `button`). For C-Left with the Samus skeleton the handler skips the item icon and calls the vanilla `Interface_DrawAmmoCount`, which keeps the cosmetics positioning. It passes `ITEM_NONE` through the existing `VB_DRAW_AMMO_COUNT` / `VB_OVERRIDE_AMMO_COUNT` / `VB_COLOR_AMMO_GREEN` hooks, which turn it into the missile count, green when full.
  - *Missile model:* the re-export spans Y -28..98, so the projectile draws with its tip (Y 98) at the actor and the smoke trail starts at the 126-unit tail.
  - *Pickups (`SamusPickup.cpp`):* `En_Samus_Pickup` (ActorDB entry, `params` = `SamusPickupType`). It floats where it spawns (25 units above the enemy's position), bobbing and spinning, and is collected by walking into it after 10 frames. It lasts 400 frames, blinking for the last 60. Missile pickup: +5 missiles, `pickup_ammo` (via `NA_SE_SY_GET_ITEM`). Energy: small heals 1 heart with a purple shell, large heals 3 hearts with a yellow shell, through `Health_ChangeBy` (`pickup_heal`).
  - *Colorable energy:* the user exported `object_healthpickup`, which the pack script copies to `objects/object_healthpickup/`. Its outer shell material (`mat_gHealthPickupDL_health_layerOpaque`, greyscale metal × prim) sets its own prim color, so the loaded resource's `G_SETPRIMCOLOR` (second-to-last command) is patched into a call to segment 8. Each pickup points segment 8 at a 2-command DL with its color. The core keeps its authored color. (User correction, 2026-12-05: the shell is what gets tinted, not the core.)
  - *Drops:* an `OnEnemyDefeat` hook spawns a pickup 40% of the time while the Samus skeleton is drawn: only what Samus is missing. Missiles drop only when not full, energy only below max health, 50/50 when both are missing, 20% of energy drops large. Nothing drops when both are full.
- **Charge magnet and no hearts (2026-12-05):** user request: the charge beam's charge pulls in nearby pickups, and hearts no longer drop.
  - *Magnet:* while `ArmCannon_IsCharging()` (the charge orb is out), a Samus pickup within 250 units of the cannon tip flies to it, starting at 4 units/frame and speeding up by 1 per frame to 25. It's collected on reaching the tip. Once pulled it keeps following while the charge lasts, even out of range; releasing the charge leaves it floating where it is. Only Samus pickups are pulled, not vanilla collectibles.
  - *No hearts:* a new `VB_DROP_COLLECTIBLE` call site at the top of `func_8001F404` in `z_en_item00.c` (the drop-ID converter used by `Item_DropCollectible`, `Item_DropCollectible2` and `Item_DropCollectibleRandom`; arg: the requested drop id). Returning false cancels the drop. While the Samus skeleton is drawn, `ITEM00_HEART` is cancelled, so enemies, grass, pots and the low-health flexible drop give no hearts (the flexible drop then gives nothing, since its heart branch is chosen before magic and ammo). Fixed drops passed with `0x8000` skip the converter and aren't affected. Child Link still gets hearts.
- **Not done yet:** a mode indicator beyond the button color and sounds.

### Milestone 4: morph ball
User request (2026-12-05): add the morph ball (exported as `object_morphball`), with a trail from the central orange strip while moving, accurate Metroid Prime-style rolling, a quick but flashy transform, and rolling through crawlspaces that normally only child Link can use. Decision (user): **D-pad Down** toggles it.

- **Asset:** the export actually landed in `alt/objects/object_link_boy` as a one-limb `gLinkAdultSkel` with `gLinkAdultSkel_gSamusBall_mesh_layer_Opaque`, overwriting that folder's `armor2`, `beam` and `soft` materials and the `metal4`, `pommel` and `flare1` textures. The pack script uses the non-alt `objects/object_link_boy` for Samus, so her model is unaffected. It follows the ball DL's references and packs them under `objects/object_morphball/` with rewritten paths, with the root saved as `gMorphBallDL` (`PLAYABLE_SAMUS_MORPH_BALL_DL_PATH`). If a real `object_morphball` folder appears later, the script packs its unreferenced top-level DL instead. The model is centered on the origin, radius about 98, with the band (`soft`) in the YZ plane, so it rolls about its X axis.
- **State and control (`MorphBall.cpp`):** a `VB_EXECUTE_PLAYER_ACTION_FUNC` handler. A D-pad Down press morphs when Samus is on the ground and free: no blocking state flags (talking, item get, water, horse, carrying, ledges, ladders, first person, aiming, boomerang, jumping, damaged, crawling, ocarina, frozen, grabbed), no cs action, no sword swing, nothing held, no message and not in a cutscene. While morphed the vanilla action func is skipped and the handler runs the ball instead. Another press unmorphs if `BgCheck_EntityCheckCeiling` finds room for the adult ceiling height (56); otherwise the error sound plays. The ball unmorphs on its own (without resetting the action) for talking, death, item get, horse, water, item cutscenes, cutscenes, messages, freezing and enemy grabs. A voluntary unmorph puts Samus into the vanilla idle (`func_80853080`).
- **Collision:** a new `VB_PLAYER_USE_CRAWL_COLLISION` call site in `Player_ProcessSceneCollision` (`z_player.c`) makes the ball use child Link's crawling sizes (wall check radius 10, height 15, ceiling 30), so it fits crawlspaces. The visual radius is 12. Scene exits and voids still run, since they're in the collision and fall code, not the action func.
- **Physics:** camera-relative stick input accelerates a velocity toward up to 9 units/frame (0.8 per frame on the ground, 0.25 in the air). Without input it coasts (×0.97, −0.12). Slopes steeper than about 14° accelerate it downhill, walls bounce it off (restitution 0.4), and landings faster than 6 units/frame bounce (×0.35, `NA_SE_EV_BOMB_BOUND`). Speed is capped at 14. Morphing keeps the run speed. Speed and yaw are written to `linearVelocity`/`yaw`, so vanilla movement and collision move the actor. Outside changes to them (damage knockback, ledge stops) are adopted. `PLAYER_STATE3_MIDAIR` stays set so the vanilla fall handler doesn't switch to its falling action or auto-jump off ledges; edges flagged `FLOOR_PROPERTY_7` still stop the ball. Gravity is −1, terminal velocity −20. The facing turns toward the movement, so the camera follows.
- **Rolling:** the orientation is a quaternion. Each grounded frame it rotates about `up × displacement` by `distance / radius` (rolling without slipping). In the air it keeps spinning, decaying by 1% a frame. It starts facing Samus's yaw, so the band lines up with the direction she was facing.
- **Hiding Samus:** `PLAYER_STATE2_DISABLE_DRAW` is set while morphed. Body parts are pinned to the ball (feet at the bottom, head near the top), so the player collider shrinks to the ball and targeting, effects and focus follow it. The shadow switches to a circle (scale 14) and is restored on unmorph.
- **Ball actor (`MorphBallActor.cpp`):** `En_Samus_Morph_Ball` (ActorDB, item-action category) is spawned on morph and lingers 16 frames after, so the trail and flash can fade. It uses room -1, because room transitions killed it and left the ball invisible (user report, 2026-12-05). The morph logic also respawns it whenever it's missing while morphed. It draws the ball DL with the quaternion matrix, red fog flicker while invincible, and an orange point light (radius 70).
- **Trail:** an `EFFECT_BLURE2` ribbon (fire-arrow style colors, 12-frame fade, `TRAIL_TYPE_REST`) gets a camera-facing cross-section through the ball's center (half-width 0.45 × radius) each frame while the ball moves faster than 2 units/frame. Fix (user report, 2026-12-05: the trail randomly stretched far away): the simple blure draw (`drawMode` 1) joins every element and ignores `EffectBlure_AddSpace` breaks, so a break element's stale position was drawn. No breaks are added now; instead `EffectBlure_InitElements` clears the trail when the new point is over 40 units from the last one (after a pause or a warp).
- **Transform:** 5 frames each way. Morphing: Samus vanishes immediately and the ball scales from 0.3 to full with an overshoot, fading from white (white fog). Unmorphing: the ball swells to 1.25× while going white, then Samus appears. A burst plays as the ball forms and again as Samus reappears: a white hit-mark flash, a white/orange blast ring, 10 radial sparkles, and a point light from radius 300 fading over 8 frames. Sounds: `NA_SE_PL_CHANGE_ARMS` plus `NA_SE_IT_SWORD_REFLECT_MG` (the user's SFX folder has no morph sounds).
- The arm cannon (`CanFireBeam`) is disabled while morphed.
- **Bombs (`SamusBombs.cpp`):** user request (2026-12-05): bombs only in ball mode, dropped with B, drawn as a rapidly pulsing and spinning blue flare, and not equippable to buttons. Decisions (user): **infinite, but the bomb bag is needed**, at most 3 on screen; **own bombs never hurt Samus, and one exploding under the ball launches it** (bomb jump).
  - A raw B press while rolling (the arm cannon masks B on the player's input copy) spawns a vanilla `EnBom` at the ball, so bombable walls, boulders and Dodongos work unchanged. It's tagged through `home.rot.x`, gets a 24-frame fuse, and its explosion AT flags become `AT_ON | AT_TYPE_PLAYER | AT_TYPE_OTHER`, which the player's `AC_TYPE_ENEMY` collider ignores. Needs `ITEM_BOMB` in the inventory, a free slot (3 unexploded bombs) and a 6-frame cooldown.
  - New VB call sites in `z_en_bom.c`: `VB_DRAW_BOMB` around the vanilla model draw (the explosion collider still updates outside it) and `VB_SPAWN_BOMB_FUSE_EFFECTS` around the fuse sparks, dust and sound. Samus bombs skip both and draw two additive `gEffSparklesDL` billboards (light blue prim, blue env) spinning in opposite directions, pulsing faster as the fuse runs down. The explosion itself is vanilla.
  - Bomb jump: the first frame a Samus bomb is exploding, if the ball's center is within 40 units horizontally and from 10 below to 50 above it, the ball's vertical velocity becomes 9.5. Each bomb launches once.
  - `MissileButton.cpp` blocks equipping bombs to any C or D-pad button (error sound) and removes already equipped bombs while the Samus skeleton is active. Child Link keeps vanilla bombs. Bombs removed from buttons aren't put back when the mode is turned off.
- **Not done:** a rolling sound, staying morphed through loading zones (a new scene starts standing), wall-type loading zones while rolling, and knockback beyond adopting the vanilla speed. Whether every crawlspace's entrance lip fits the crawl sizes hasn't been tested.

### Milestone 5+: more moves (pick and order with the user)
Space jump (multi-jump, like Roc's Feather), screw attack, grapple beam (hookshot reskin), Varia/Gravity suits (Goron/Zora tunic skeleton variants), speed booster, child-age handling, Samus SFX and voice suppression.

## Test checklist (run after each milestone)

- [ ] The mod's CVar off: vanilla Link visuals and behavior, no hooks running (check against `develop`).
- [ ] CVar toggled mid-game: the model swaps immediately and no state is left over.
- [ ] Without `mods/samus.o2r`: no crash, Link renders.
- [ ] Alt assets toggled, plus other graphics mods enabled: correct priority, no texture corruption.
- [ ] Every tunic and boot, Iron Boots, swimming, diving.
- [ ] Every held item: sword, shields, bow, hookshot, hammer, bottles, ocarina, masks (child).
- [ ] Pause-screen Samus, first-person view, Z-targeting, cutscenes (Link appearing in cutscenes), item-get pose, death and game over.
- [ ] Child Link: whatever the open question below decides. At minimum, no crash when going back in time.
- [ ] Arm cannon: switches (eye, crystal, Deku Scrub), enemies, Gohma eye, reflected shots, no ammo issues.
- [ ] Morph ball: crawlspaces, doors, ledges, slopes, water, lava, voids, loading zones, cutscene interrupts, mid-roll damage, unmorph under low ceilings.
- [ ] Bombs: 3-bomb limit, no bomb bag, bombable walls, boulders, Dodongos, no self-damage, bomb jump, equip blocked, child Link bombs vanilla.
- [ ] Randomizer seed and Boss Rush, both with the mod on.
- [ ] An old save from before the mod loads. A save made with the mod loads with it off.
- [ ] Anchor/online: other players still see Link (out of scope, but nothing may crash).
- [ ] `./run-clang-format.sh` (clang-format 14) and `./scripts/check-whitespace.sh` clean.

## Open questions

1. **Asset pipeline (answered):** the mesh is rigged to Link's adult skeleton and exported as SoH XML resources. Link's animations drive it. Still open: re-export with `objects/`-prefixed paths and a far-LOD DL, or keep the packing workaround?
2. **Child age:** adult-only Samus with child Link left alone? A separate child model (young Samus)? Or Samus at both ages, scaling Link's child skeleton?
3. **Sword and shield:** keep Link's sword and shield (Samus with a sword), or replace B with the arm cannon? Replacing the sword has big progression risks: grass, switches, the Ganon fight, rando logic. My suggestion is to keep the sword at first.
4. **Controls:** dedicated bindings for beam and morph ball, or C-button items?
5. **Inventory and rando:** should Samus abilities be items that rando can shuffle, or always on? Rando integration multiplies the work.
6. **Audio:** mute Link's voice when Samus is on? Will Samus SFX come later?
7. **Distribution:** private only, or eventually a fork branch? Pushing needs a remote on your fork. I'll ask before setting one up.
