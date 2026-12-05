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
  PlayableSamus.h/.cpp   CVar, master toggle, shared state (morph ball active, charge level), ShipInit at the bottom
  SamusModel.cpp         skeleton swap + limb overrides (arm cannon, pause screen, first-person hand)
  ArmCannon.cpp          input → charge/fire, projectile actor registration
  SamusBeamActor.cpp     custom projectile actor (ActorDB entry, collider, damage type, draw)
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
- Activation: a dedicated button binding, or a C-item, through `VB_CHANGE_HELD_ITEM_AND_USE_ITEM` (the Roc's Feather pattern). It reuses bow/slingshot aiming so the camera and reticle come for free.
- Projectile: a `SamusBeam` actor registered via ActorDB, with its own collider. Its damage flags match something vanilla already reacts to (seed or arrow), so eye switches, crystal switches and enemies respond.
- New VB at the arrow-spawn site, if needed, to replace `EN_ARROW` with our actor.
- Charge beam: hold to charge, release for a bigger shot with a different damage type.
- Missiles (optional): spend arrows or a new counter.

**Done when:** Samus can shoot and charge, hit switches and kill enemies, and vanilla bow/slingshot still work when the mod is off.

### Milestone 4: morph ball
The hardest part. It needs its own design pass when the milestone starts.
- Enter and exit through a binding. Forced exit on: talking, item get, cutscene, door, scene transition, water/void, damage knockback where appropriate.
- While rolling: suppress the vanilla action func via `VB_EXECUTE_PLAYER_ACTION_FUNC`, run our own movement in `OnPlayerUpdate`, and shrink the collision cylinder so the ball fits crawlspaces. The `VB_CRAWL*` hooks show how crawling is gated.
- Draw: a new VB around the skeleton draw in `Player_DrawImpl`, so we draw the ball DL instead.
- Bombs: spawn vanilla `EN_BOM` without using bomb inventory, or use it. To be decided.

**Done when:** Samus can roll through crawlspaces, lay bombs and exit safely in every forced-exit case.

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
- [ ] Morph ball: crawlspaces, doors, ledges, water, lava, voids, loading zones, cutscene interrupts, mid-roll damage.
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
