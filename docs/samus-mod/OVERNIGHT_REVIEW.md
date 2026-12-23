# Overnight enemy work: review notes (2026-12-11)

Everything here is behind **Playable Samus + Tougher Enemies** unless marked *(Samus only)*. Nothing was run in game; every commit built clean. Each enemy's full numbers are in `PLAN.md`, and its row in `ENEMY_BALANCE.md` is marked "built".

## Commits, oldest first

| Commit | What |
|---|---|
| `c89ab0cc8` | Octoroks, Keese (3x flight, short rebound; your Keese speed slider cleared), Tektites, Wallmasters, Floormasters |
| `18a15d681` | Dodongos, Poes, Peahats, Leevers |
| `cfa3a8e3f` | Biri/Bari, Big Octo, Flare Dancers, Armos, Beamos |
| `1e3979395` | 19 small enemies: scrubs, Deku Babas, Skull Kid, Skulltulas, Stalchildren, Gohma larvae, Baby Dodongos, Guays, Bubbles, Stingers, Anubis, Arwing, Tailpasarans, Shaboms, Jabu tentacles, Shell Blades, Spikes, Freezards, Torch Slugs |
| `8f3de9344` | Gohma, King Dodongo, Barinade, Phantom Ganon, Volvagia, Morpha, Bongo Bongo, Twinrova |
| `6dd4c4e47` | Ganondorf (tennis speeds up to 18; fans of three below 20 health, side balls burst) and Ganon (shorter waits) |

## Bugs found and fixed: Samus couldn't beat these before

These fixes apply with Playable Samus on, **even with Tougher Enemies off**, because they're randomizer holes, not difficulty:

- **Big Octo** took 0 damage from every Samus shot (its table only lets the Kokiri Sword hurt it), which would block Jabu-Jabu. Back hits now deal beam damage.
- **Armos** bounced every beam from every side (its metal block cylinder catches the slingshot flag first). One side or back shot now kills it. Its front-guard rule had also never matched (enemy Armos spawn with params -1).
- **Freezards** ignored the Power Beam (the same slingshot-flag bounce). Beams now do sword damage.

Fixed under Tougher Enemies only:

- **Flare Dancers:** beams passed through the flaming body. Ice Beam, a charged shot or four quick Power Beam hits now douse it.
- **Anubis** never fired at Samus (it only answers sword swings). It now fires back when she shoots.
- **White Bubbles** never hurt (their touch only worked while knocked back). They now freeze her on touch.

## Calls the agents made that you may want to change

- **Mad Scrub:** "aimed at" means lock-on or first-person aim, not just facing.
- **Gohma:** uncharged shots chip 1 health every third hit instead of stunning. The stun needs a charged shot or missile.
- **King Dodongo:** missiles into his mouth during the inhale now count like bombs (new).
- **Morpha:** the nucleus only takes 3 hits per grapple pull. With no Grapple Beam it's vanilla, so the no-Hookshot trick still works.
- **Skullwalltulas** die when they land after falling on her: no Samus pickup drop and no `OnEnemyDefeat`.
- **Skull Kid** fires 9 needles a volley (three 3-needle fans), which may be harsh.
- **Leevers** stay at vanilla's cap of 5 per group.
- **Ganondorf's** side balls in a fan can't be returned; a parry or beam bursts them, and they never break a platform.
- **Volvagia's** doubled rock rain, half of it aimed at her, may be too much. Tune with `EXTRA_ROCK_PHASE` and `ROCK_SPREAD`.
- **Left out:** more Gohma larvae (she tracks exactly three) and extra Guay spawns (they'd change the big-Guay counter).

## Shared-file edits I made from agent reports

- `SamusDamageRules.cpp`: the Armos row lost `params` (it never matched), and a new Beamos row zeroes uncharged beams.
- `SamusFreeze.cpp`: Beamos and Freezards no longer freeze (vanilla never freezes them, and a freeze-and-shatter would skip their intended kills).
- New VBs: `VB_BEAMOS_SPOT_PLAYER`, `VB_BEAMOS_STOP_LASER_AIMED_TOO_FLAT`, `VB_GOHMA_BE_STUNNED_BY_EYE_HIT`, `VB_GOHMA_FALL_FROM_CEILING_ON_EYE_HIT`, `VB_TWINROVA_SWITCH_BLAST_TYPE`. Each call site passes vanilla's expression through unchanged.

## Suggested test order

1. **The randomizer fixes:** Big Octo with only the Power Beam (Jabu clears), an Armos from the side, a Freezard, a Flare Dancer with only the Power Beam.
2. **Bosses:** Ganondorf below 20 health (fans, and the middle ball still returns at speed 18), Gohma (charged shot stuns, chip never kills), King Dodongo (missile in the mouth), Morpha (grapple, then 3 hits), Twinrova (absorb 2, dodge 2, absorb 1).
3. **Biggest new behaviors:** Leever burrow, Poe lock-on with the Prism Lens, Peahat blades, Biri/Bari arcs, Skullwalltula drops, Beamos tracking.
4. **Regression:** as Link, and with Tougher Enemies off: vanilla everywhere.

## Follow-ups noted

- The Tougher Enemies tooltip is now very long. It may want splitting or trimming.
- The lightning-arc drawing is copied in `SamusBiri.cpp` and `SamusBossBarinade.cpp` (and similar in `SamusTailpasaran.cpp`). A shared helper would be cleaner.
- Rando `logic.cpp` doesn't yet credit the new Power Beam routes (Flare Dancer), and it still counts hookshot and boomerang stuns.
- Moblins are still on hold, as you asked.
