# Enemy balance sheet for Playable Samus

These are recommended changes for each OoT enemy, so that fights against Samus are as tense as fights against Link. Samus's own tuning stays as it is (user direction, 2026-12-11). Everything here applies only while Playable Samus is on; Link's game is unchanged.

## Why the enemies are easy

Samus's damage output isn't the problem. OoT logic runs at 20 frames a second, and the Power Beam fires every 8 frames, which is 2.5 shots a second. Each shot does half the Master Sword's damage until she absorbs its power, then full damage. That is about what a sword does.

**What breaks the fights:**

1. **Range and safety.** A shot flies 40 units a frame for 20 frames, so about 800 units (farther with the Long Beam). Most enemies only threaten within 100–200 units, walk slowly toward her, and turn slowly.
2. **Perfect aim.** While locked on, every shot goes to the target's focus point, so dodging enemies (Lizalfos, Stalfos, Wolfos) are hit anyway.
3. **Guards that read the sword.** Enemies that block (Stalfos, Wolfos, Lizalfos, Gerudo fighters, Dark Link) mostly react to the player's sword swing. A shot isn't a swing, so it lands.
4. **Stun-lock.** Most enemies flinch on every hit, so a stream of shots keeps interrupting their attacks.
5. **Height.** Spin jumps and the Space Jump take her out of reach of nearly every ground melee attack.
6. **Ice Beam.** It freezes almost anything, and a frozen enemy at zero health shatters, so whole fights end in a freeze and one more shot.

So the levers are closing speed, awareness, guards, ranged threats and poise, more than health or damage.

## Legend

**Tags (how much work):**
- **T:** can be tried today on the Enemy Tuning page (Speed, Attack Speed, Base Damage, Damage).
- **D:** a Samus damage rule. This is mod-side data read where her shot hits are already rewritten (`ProcessShotHits` in `SamusBeam.cpp`), with no decomp edits.
- **B:** a behavior change to the enemy. Most can be done from `OnActorUpdate` or `ShouldActorUpdate` by steering yaw, velocity or the action state. Some need a new VB at the decision point in the enemy's `.c` file.
- **N:** a new attack, made by spawning an existing projectile actor from the mod: Deku nut `EnNutsball`, `EnSkjneedle`, `EnAnubiceFire`, `EnFdFire`, `EnBdfire`, `EnFhgFire` or `EnArrow`.

**Priority:**
- **P1:** common, or a duel the game is built around.
- **P2:** worth doing.
- **P3:** polish.

**HP** is the vanilla health. Nearly every enemy takes 2 from a Master Sword slash, so early on a Power Beam needs about **HP** shots, and **HP / 2** after the Master Sword power.

**Try now** gives Enemy Tuning values to test before any code: Speed / Attack Speed. Leave Damage at 1x unless it says otherwise.

## Global rules (do these first)

These carry most of the per-enemy changes, so the tables below lean on them.

| # | Rule | What it does | Tags |
|---|---|---|---|
| G1 | **Samus damage rules table** (built, first entries) | A per-enemy table next to `EnemyTuningTable`: a damage multiplier per Samus weapon (Power, Charged, Missile, Super, Ice, Fire, Light, Bomb, Power Bomb, Screw Attack, Speed Booster), plus an **armored** flag (no damage, a ricochet spark and a "tink") and a **weak side** (front, back or none, compared against the shot's direction). Nearly every "immune to X" or "weak from behind" below is a row in this table. It's data, so it carries into the full Metroid game. | D, P1 |
| G2 | **Poise** (built, for every attack state) | Uncharged beam hits on an enemy that's mid-attack take health quietly: clear `AC_HIT`, subtract the health, flash the color filter. The enemy only sees the hit when it's lethal, a charged shot, a missile or a bomb, or after N beam hits (per-enemy poise). `WoundOctorok` already uses this pattern. It ends stun-locks without making anything tankier. | D, P1 |
| G3 | **Turn Speed and Notice Range sliders** (built) | Two more Enemy Tuning sliders. Turn Speed adds a yaw step toward Samus after the enemy's update. Notice Range scales `xzDistToPlayer` down in `ShouldActorUpdate`, only while the enemy is idle or patrolling, so it engages from farther. Scaling it during attacks would make enemies swing at air. | T, B, P1 |
| G3b | **Health sliders** (built) | Enemy Tuning gained a per-enemy and fallback Health multiplier (0.25–5x), applied when an enemy appears. Fixed health thresholds (Iron Knuckle armor at 10, Lizalfos tag-outs) don't scale with it. |
| G3c | **No waiting turns; pressure while she's busy** (built) | Enemies no longer hang back while Samus is locked onto another one. While she's dealing with one enemy, the others' steps toward her stretch 60%. |
| G4 | **Alert when shot** (built, as Enemies Chase When Hit From Afar) | An enemy shot from beyond its notice range turns and comes for her (or takes cover, for shooters) instead of standing still or wandering. | B, P1 |
| G5 | **Ice Beam rules (Metroid style)** (built: size by spawn health, ≤4 small and ≤12 medium, with overrides; a charged Ice shot counts as 2 hits; a killing hit from anything that doesn't shatter thaws the enemy so it dies normally) | Freezing takes 1 hit for small enemies, 2 for medium and 3 for heavy, and heavy enemies freeze for half as long. A frozen enemy shatters only to a missile, Super Missile, charged shot or bomb. Power Beam hits on a frozen enemy deal normal damage and don't shatter it. | D, P1 |
| G6 | **Projectiles lead their target** (built: Octorok rocks, Mad Scrub nuts, Skull Kid needles, Anubis fireballs, flying tiles and pots; shop and hint scrub nuts only 1.2x faster; every shot also tilts up or down at her chest where she'll be) | Enemy projectiles aim where Samus will be (her velocity times the flight time, capped) and fly about 1.5x faster. She moves much faster than Link, especially boosting. | B, P2 |
| G7 | **Anti-air** (built for Wolfos and Tektites) | Ground enemies that lose her to a jump wait under her landing point instead of losing interest. Jumpers (Tektites, Lizalfos, Stalfos) can leap at her in the air. | B, P2 |
| G8 | **Dodge on charge** | Agile enemies read Samus's charge (the charge orb is out) and sidestep or backflip when the shot is released. Uncharged shots still connect, which rewards mixing them in. | B, P2 |
| G9 | **Energy economy** | Weak enemies drop energy less often, so chip damage adds up over a dungeon. This is tuning in `SamusPickup.cpp`, not enemies. | D, P3 |

**No new stuns (applies to every row):** the mod's combat changes add no stuns except the parry. Vanilla stuns, such as Ice Beam freezing and Gohma's eye, stay, except that the hookshot and boomerang no longer stun enemies (built). A guard break knocks the guard aside for a moment, but the enemy keeps fighting.

**Randomizer safety (applies to every row):** logic says which items beat each enemy, and the Power Beam stands in for the sword. So "immune to the Power Beam" must always leave an item-free way through: a weak side, a window after its attack, or parry and counter. Otherwise a seed could ask Samus to beat an enemy she can't hurt. Each row below that adds an immunity names its item-free route.

## Armored and heavy enemies

| Enemy (HP) | Problem as Samus | Recommended changes | Try now | Tags |
|---|---|---|---|---|
| **Iron Knuckle** (30; built except the parry, whose axe is unblockable) | Walks slowly, turns slowly, and its axe only reaches about 120 units. She can back-pedal and shoot it all fight. | 1. **Armor ignores the Power Beam** (ricochet), uncharged or not. Charged shots, missiles, Super Missiles, bombs and the Screw Attack break armor pieces. 2. **Rando-safe route:** the back has no armor plate, so Power Beam hits from behind, or during the recovery after its overhead swing buries the axe, do full damage. 3. **Turns about 3x faster**, and walks about 2x faster while armored, more once the armor is off (vanilla already speeds it up). 4. **Lunge:** every swing steps forward about 150 units, and the horizontal swipe sweeps it forward too. 5. **Ranged attack:** the overhead slam sends a ground shockwave along the floor toward her, like the club Moblin's, which she can jump. Or, every third attack, it throws the axe in a short boomerang arc. 6. **Poise:** only charged shots and explosives make it flinch. 7. **Parry:** a parried swing staggers it long enough for a few back shots. | 2.0 / 1.5 | D, B, N, P1 |
| **Stalfos** (10; built) | It guards against sword swings, not shots, and its jump slash is short. | 1. **Raises its shield when Samus aims or fires from the front.** Front shots ricochet (G1 front-armored). Charged shots and missiles knock the shield aside for 2 seconds; it keeps fighting. 2. **Rando-safe route:** sides and back take full damage, and so does the window after its jump slash. 3. **Gap-closer:** the jump slash starts from about 300 units and tracks her landing. 4. **Faster turning** while guarding, so circling it takes real speed (Speed Booster or Space Jump). 5. **Pairs:** in two-Stalfos rooms, one guards and advances while the other circles to flank. | 1.5 / 1.3 | D, B, P1 |
| **Armos** (1; built: wakes within 300 or when shot, longer steering hops, explosions only, bigger visible death blast) | Wakes only when touched, then hops slowly. One hit stuns it and it blows up. | Wakes when she comes within about 300 units, or when shot. Hops 1.5x faster and steers toward her. Only explosions hurt it: bombs, missiles, Super Missiles and Power Bombs. Beams glance off and it can't be frozen. Its death blast deals 6 hearts out to 180 units (vanilla: half a heart, about 80) inside a visible orange shell. | 1.5 / 1.5 | D, B, P3 |
| **Beamos** (1 or 2; built: 2x reach, scans 2.5x faster and spots her only in its view cone, tracks while she is in sight, eye ignores uncharged shots and doesn't freeze) | Its laser is short and slow to track. Missiles stun it (not a kill: their blast isn't an explosive actor). | Laser range 2x, but it has to sweep its head onto her first (2.5x vanilla's scan speed); it tracks continuously while she's in line of sight. Its eye is armored to everything except explosives (vanilla) and charged shots. Bombs stay the intended kill. | – / 1.5 | D, B, P3 |
| **Dodongo** (4; built) | It turns slowly, and its fire breath has short reach. | Breath range 1.5x, and it sweeps. Turns 2x faster, and while she's in range it pauses only 6 frames between moves (vanilla idles 30–80). Swipes its tail (vanilla's swipe, no hurt flinch first) when she's within 120 beside or behind it. Immune to every hit (they ricochet) unless frozen by the Ice Beam, when it takes damage and can be shattered; otherwise it dies only by swallowing a bomb, or a missile fired into its open mouth while it breathes. Its death blast is the Armos blast shrunk to vanilla's reach (about 140) and costs 4 hearts. | 1.3 / 1.3 | D, B, P2 |
| **Moblin, spear** (2) | Charges in a straight line that she sidesteps, and has no ranged attack. | The charge keeps turning toward her (about 0x400 a frame). If she's more than about 500 units away it throws its spear: an `EnArrow`-style projectile with the spear model, or a reused arrow. Notice range 2x. | 1.5 / 1.3 | B, N, P2 |
| **Moblin, club** (6) | Its slam's shockwave is the only threat, and it's slow. | Slam cadence 1.5x; the shockwave travels 2x as far. The club blocks frontal beam shots. Poise: only charged shots and explosives make it flinch. | 1.2 / 1.5 | D, B, P2 |

## Agile fighters

| Enemy (HP) | Problem as Samus | Recommended changes | Try now | Tags |
|---|---|---|---|---|
| **Lizalfos** (6) and **Dinolfos** (12; built: pairs (not the Dodongo's Cavern tag team), guard, jump-in, dodge on charge, Dinolfos fire breath) | Their hop-dodges and shield guard answer sword swings. Lock-on shots hit them anyway. | 1. **Shield up against shots from the front** (front ricochet, dropped while attacking; charged shots get through). 2. **Sidestep on charge** (G8), plus a hop-back when she fires a missile. 3. **Jump-in attack** from about 350 units. 4. **Lizalfos pairs:** one engages while the other circles behind her (vanilla only takes turns). 5. **Dinolfos:** roars out a sweep of Anubis fireballs now and then (built; OoT's Dinolfos has no breath of its own), and jumps in and dodges more often than Lizalfos. 6. **Anti-air:** they leap at her midair (G7). **Rando-safe:** sides and back, and the window after a jump attack. | 1.5 / 1.3 | D, B, P1 |
| **Wolfos** (8) and **White Wolfos** (built; the howl at half health) | It guards against swings, not shots, approaches by circling slowly, and its claws barely reach. | 1. **Paws up against frontal shots** (ricochet, vanilla); charged shots and missiles get through and keep the guard down for 2 seconds. 2. **No back weak point** (built; vanilla took 4x from behind): it presses in relentlessly instead, darting aside from charged shots. 3. **Pounce** from about 300 units that leads her movement. 4. **Circles 1.5x faster.** 4b. **Longer claws:** swipes lunge in and reach about 4x as far past the paw, shown by three red scratch trails (built). 4c. **Screw-attack somersault** (built): its pounce flip hits with its whole body for double claw damage, trailing the scratches. 4d. **Anti-air** (built): it leaps to meet her when she's in the air nearby. 4e. **Advances behind its guard** (built): shot at, it walks in with its guard up and slashes, and sidesteps instead of backflipping away. 5. **Packs:** packmates circle her in opposite directions. 6. **Howl:** at low health it backs off and howls, and its packmates rush in. | 1.6 / 1.4 | D, B, P1 |
| **Gerudo Fighter** (20; built) | A sword duelist with no answer to range. | 1. **Crossed blades deflect frontal shots** (vanilla's block, which it already raises at incoming shots); charged shots and missiles knock the guard down for 2 seconds, and it walks in behind the guard and slashes instead of standing still. 2. **Cartwheels** sideways when she charges (G8), and sidesteps instead of rolling away from side shots. 3. **Dash slash:** its forward flip from 200–400 units, landing in slashing range. 4. **Rando-safe:** sides, back, and the recovery after its dash slash; parrying its slash stuns it. These fighters guard carpenters and Training Ground keys, so never make them missile-only. | 1.4 / 1.4 | D, B, P1 |
| **Dark Link** (built) | It mirrors a sword-user, and shots don't trigger its jump-on-blade tricks. | 1. **Reads Samus:** dodges every uncharged shot (backflip or sidestep). Charged shots, missiles, and shots during its own recovery land. 2. **Gets a ranged attack:** it fires sword beams, flat slash waves, using `EnFhgFire`-style movement with a slash model. Samus can parry them back. 3. **Space Jumps** after her. 4. **Mirror rule:** when she backs off, it backs off and fires; when she closes in, it closes in. That keeps the duel at her chosen range. | 1.4 / 1.5 | D, B, N, P1 |
| **Skull Kid** (10, hostile only) (built: 3-needle fans, backflips away within 180) | Its needles are slow and straight. | Needles fly 1.5x faster and lead her (G6), in 3-needle fans. It hops backward to keep its distance. | – / 1.5 | B, P3 |

## Grabbers and undead

| Enemy (HP) | Problem as Samus | Recommended changes | Try now | Tags |
|---|---|---|---|---|
| **ReDead and Gibdo** (8; built except the Light Beam stun) | The scream only works close up, and she shoots them before they reach her. Shots are already converted to sword slashes (`TakeShotAsSlash`). | 1. **Scream range 2x**, triggered by line of sight while she faces it, not only by proximity. 2. **Twice as fast** (built): they walk at 2x vanilla speed (a lunge was tried and dropped). 3. **Poise:** uncharged shots don't stop the shamble. 4. **Group call:** killing one makes the others in the room scream (vanilla has them crouch over the body). 4c. **Metroid-style latch** (built): its grab holds her and bites until she bombs herself in the morph ball; it rolls with the ball, which rolls at half speed. 4b. **Longer leash** (built): they follow her up to 500 from home instead of 150, so shooting one from range doesn't send it home. 5. **Light Beam** stuns them as Sun's Song does. | 1.3 / 1.0 | D, B, P1 |
| **Like Like** (4; built, plus swallowed shots and missile theft) | It only grabs on touch, and she never touches it. | 1. **Suction:** within about 250 units it pulls her toward its mouth, slowly, but enough to stop her standing still to shoot. 2. **Swallows shots:** beams make it bloat (no damage); missiles and charged shots hurt. **Rando-safe:** hitting the mouth while it pulls takes full beam damage. 3. **What it steals:** missiles (10–20) instead of a suit. Losing a suit to a Like Like is harsh, since the suits double as the tunics. | 1.5 / 1.0 | D, B, P2 |
| **Dead Hand** (14 adult; built) and **hands** (8) | She shoots the head from across the room while it's walking. | 1. **Hides its head** (retracts into its body, ignoring shots) when she is beyond about 300 units. It only shows the head close up, the risk-reward of the original. 2. **Hands drag** her toward the centre when they grab. 3. **Hands re-emerge** 2x faster. **Rando-safe:** close-range shots work, so nothing beyond the beam is needed. | 1.5 / 1.5 | D, B, P2 |
| **Wallmaster** (4; built except two at once, since extra hands would change room clears) | Its fall is easy to outrun at her speed. | Its shadow tracks her with a lead and shrinks before the drop. The drop is 1.5x faster. In big rooms, two can be active at once. | – / 1.6 | B, T, P2 |
| **Floormaster** (4; built; "the big one" is the piece that was the big Floormaster, which now hops at her) | Slow, and the split minis are slow. | Minis 1.5x faster, with a leap grab from about 200 units. The big one charges straight at her when it splits, and regrows 1.5x faster. | 1.5 / 1.3 | B, T, P2 |
| **Stalchild** (2) (built: 1.5x spawns, small ones 1.5x faster) | Fodder. | Spawn 1.5x as many, and walk faster. Big ones keep vanilla. | 1.5 / 1.0 | T, P3 |
| **Poe** (4) and **Big Poe** (field) (built: no lock-on while see-through except with the Prism Lens, lobbed lantern flames; Big Poes only jink from charged shots) | They go transparent, but lock-on still finds them. | 1. Turns invisible to the lock-on while transparent, with the Prism Lens showing it. 2. Throws lantern fireballs (`EnFdFire`) from range. 3. **Big Poes:** keep them catchable on horseback (rando checks); only their dodging changes. | 1.3 / 1.3 | B, N, P2 |
| **Poe Sisters** (10) | Decoys and spins are built for melee. | Meg's decoys appear 1.5x faster and move between spins. Each sister fires lantern flames between spin attacks instead of only spinning in. | 1.3 / 1.4 | B, N, P2 |

## Shooters and stationary enemies

| Enemy (HP) | Problem as Samus | Recommended changes | Try now | Tags |
|---|---|---|---|---|
| **Octorok** (1; two shots in the mod; built) | It loses every trade at range. | Rocks 1.5x faster and leading her (G6); a 3-rock burst beyond 400 units. It submerges while she charges, so charged shots miss. Parried rocks still kill it. | – / 1.5 | B, P2 |
| **Mad Scrub** (built: ducks when aimed at but must rise to fire within 2 s; hidden flower duds beams) | Hides slowly; nuts are slow and straight. | It ducks as soon as she aims at it in first person (not when she only locks on). Nuts 1.5x faster and leading her, in 2-shot volleys. Beam hits on the flower bounce off while it's hidden. The reflected nut, missiles and bombs stay the kills. | – / 1.5 | D, B, P3 |
| **Business and Hint Scrubs** (built: nuts 1.2x only) | They're rando shop and hint checks. | Only make their nuts faster, so catching them stays simple. | – / 1.2 | B, P3 |
| **Deku Baba** (2), **Big Deku Baba** (4) (built for Big Babas: 1.5x lunge, 2x recovery, spits nuts) | She shoots them from outside their reach. | Big Babas lunge 1.5x farther and recover 2x faster. If she lingers just outside their reach, they spit a Deku nut. | – / 2.0 | B, N, P3 |
| **Withered Baba** (1) | Fodder. | None. | – | P3 |
| **Peahat** (6) and **larvae** (built: blades deflect uncharged shots while spinning; it lands to rest after 10 s, when any shot hurts) | Slow to engage; larvae drift. | The spinning blades reflect beams (no damage); charged shots and missiles get through the blades. Larvae 2x faster, and they swarm in threes. It hunts within 2x the range. | 1.3 / 1.5 | D, B, P2 |
| **Anubis** (built: fires back when she shoots, since vanilla only answered sword swings; tighter mirroring) | It mirrors her movement, and its fire is slow. | Fireballs 1.5x faster and leading her. It mirrors her sideways movement more tightly. Fire Beam stays the kill. | 1.3 / 1.5 | B, T, P3 |
| **Arwing** (vanilla by choice; strafing passes and laser lead were built, then removed) | Lasers are slow. | Unchanged. | 1.3 / 1.5 | B, T, P3 |

## Flyers and jumpers

| Enemy (HP) | Problem as Samus | Recommended changes | Try now | Tags |
|---|---|---|---|---|
| **Keese, Fire Keese, Ice Keese** (1; built: 3x flight speed, a short rebound after hitting her, and vanilla's burn and freeze already work on her) | Lock-on kills them as they flutter in. | Dives are faster, from farther, and staggered when several are around. They barrel-roll out of the lock-on once per approach. **Fire Keese:** a burn that does damage over time, or briefly heats the cannon and blocks firing (Samus has no Deku Shield to burn). **Ice Keese:** freeze her, as vanilla does. | 1.5 / 1.5 | B, T, P2 |
| **Guay** (1) (built: a diving Guay brings up to 2 flockmates; flies 3x as fast, from the user's Enemy Tuning settings) | Fodder. | Flocks of 3 diving together, flying 3x as fast. | 1.5 / 1.5 | T, P3 |
| **Tektite, red** (2), **blue** (4) (built) | Their hops are predictable. | Hops lead her landing spot and chain 1.5x faster. They leap at her when she's midair (G7). Blue ones skate faster on water. | 1.6 / 1.5 | B, T, P2 |
| **Bubble, blue/green** (1) | The curse is built around the sword. | **Check whether the curse stops the cannon; if not, make it.** The curse should block firing for its duration, the Samus version of "no sword". They swoop at her. | 1.4 / 1.0 | B, P2 |
| **Bubble, red and white (fire and ice)** (4) (built: red bounces 1.5x at her landing spot; white flies 1.5x, swoops, freezes; all bite 3x) | Slow bouncing. | Bounce 1.5x faster and toward her. Fire sets her burning, ice freezes her. | 1.5 / 1.0 | T, P3 |
| **Bubble, flying skull** (built: blue charges and green orbits 1.5x, all bite 3x; OoT has no Bubble curse) | Fodder. | Swoops faster. | 1.5 / 1.0 | T, P3 |
| **Stinger, land and water** (2) (vanilla by choice; longer ranges, faster attacks and leading were built, then removed) | Slow dives. | Unchanged. | 1.5 / 1.5 | T, P3 |

## Water, Jabu-Jabu and dungeon creatures

| Enemy (HP) | Problem as Samus | Recommended changes | Try now | Tags |
|---|---|---|---|---|
| **Biri** (1), **Bari** (2) (built: charge in turns; beams fizzle while charged; an arc within 150 after a wind-up; the split is 1.5x faster) | The shock only hurts on touch, and she never touches them. | While charged up, they arc to her within about 150 units (a ranged zap), and beams fizzle on them. Between charges they're vulnerable. Bari splits into its Biri 1.5x faster. | 1.5 / 1.5 | D, B, P2 |
| **Tailpasaran** (built: 1.5x, spark burst within 100) | Only the tail tip can be hurt; slow. | 1.5x faster; a short spark burst from the head. | 1.5 / 1.3 | B, T, P3 |
| **Shabom** (Jabu bubbles) (built: homes in at 1.5x) | Fodder. | Drifts toward her 1.5x faster. | 1.5 / 1.0 | T, P3 |
| **Jabu tentacles** (Bx, Ba) (built: tentacles 1.3x; pillars never move) | Scripted hazards. | Speed only. | 1.3 / 1.3 | T, P3 |
| **Big Octo** (mini-boss; 4; built: back hits from any Samus shot now hurt it, which they didn't before; missiles 2x to the back; 2x turning with a rock barrage) | Back-only weak point; she can shoot it from across the arena. | Turns to face her 2x faster. It spits a rock barrage forward while turning. Missiles to the back do double damage. | 1.3 / 1.5 | B, N, P2 |
| **Shell Blade** (2) (built: 1.5x lunges that re-aim) | Vulnerable only when open; slow. | Snaps toward her 1.5x faster. | 1.5 / 1.5 | T, P3 |
| **Spike (water spiked balls)** (2) (built: 1.5x roll and turning) | Slow roll. | Rolls 1.5x faster and toward her. | 1.5 / 1.3 | T, P3 |
| **Freezard** (6) (built: 1.5x breath, slides, shatter shards, beam reflection) | Breath range is short; it doesn't move. | Breath range 1.5x; it slides toward her. When shattered, its shards fly outward as hazards. Only missiles and the Fire Beam hurt it; other hits ricochet, and Power Beam shots fly back at her as an Ice Beam shot, at the Power Beam's speed, that freezes her. | – / 1.5 | B, T, P3 |
| **Torch Slug** (6) (built: 1.5x crawl, burning trail) | Slow. | 1.5x faster; its fire trail lasts longer. | 1.5 / 1.0 | T, P3 |
| **Baby Dodongo** (1) (built: 1.5x crawl, lunge from 40–110, bite ¼ heart, Armos-style blast 120 for 3 hearts) | Slow, and it blows up harmlessly at range. | 1.5x faster, with a telegraphed lunge from about 110 units. Its bite and lunge cost ¼ heart (vanilla ½), and touching it costs nothing more. Its explosion radius is 1.5x. | 2.0 / 1.0 | T, B, P3 |
| **Gohma larva and eggs** (2) (built: faster hatch, crouch and aimed leap) | Slow hatching. | Eggs hatch 1.5x faster, and larvae jump at her. | 1.5 / 1.5 | T, P3 |
| **Leever** (4), **Big Leever** (20) (built: burrows after 0.5 s of lock-on and comes up behind her, 5 s cooldown; groups of 4–5, Wasteland 3) | Slow chase. | Burrows when she locks on and resurfaces near her (behind her if possible). Spawns in larger groups. The existing Leever slider stays. | 1.4 / 1.3 | B, T, P2 |
| **Flare Dancer** (24) and **core** (8) (built: beams now reach it; Ice Beam or a charged shot douses it, or four quick Power Beam hits; Fire Beam feeds it; 1.5x dash and fire reach) | Its fire spreads slowly; the core is slow to flee. | Fire pillars spread 1.5x wider and it dashes 1.5x faster. The core flees faster and re-ignites 1.5x sooner. The Ice Beam puts out its flames (a Metroid weakness), as an alternative to the grapple. | 1.5 / 1.5 | D, B, P2 |
| **Skulltula** (2), **Skullwalltula** (1) (built: faster drop; a shell hit swings it back then into her; Skullwalltulas fall onto her) | The shell rule already exists in the mod. | Drops down 1.5x faster. Skullwalltulas drop onto her when she passes beneath them. Gold Skulltulas are unchanged (tokens). | 1.5 / 1.5 | B, T, P3 |

## Hazards

These are only Enemy Tuning values; no behavior changes.

| Hazard | Recommended |
|---|---|
| Flying floor tiles and pots | Launch toward her predicted position (G6). Speed 1.5. |
| Blade traps, spike traps | Speed 1.3–1.5 where they're room obstacles, not puzzles. |
| Falling rocks, Death Mountain fire rocks | Damage only; their Speed is skipped. |
| Attacking Cuccos | No change. They already scale with Base Damage. |

## Bosses (notes, tune after the enemies)

Bosses are scripted, so these are cadence and window changes, not new AI.

| Boss | Recommended |
|---|---|
| **Gohma** (built; more larvae as four opening eggs, since she tracks exactly three of her own) | The eye stays open for a shorter time. Charged shots or missiles to the eye stun her at once; uncharged shots take three hits. Four eggs drop as the fight starts, and she climbs faster. New attacks (built): a charging lunge (1 heart), a tail sweep (half a heart), a slam from the ceiling (1 heart under her, a half-heart shockwave ring); kept low since Samus arrives with 3 hearts and eggs dropped over Samus. |
| **King Dodongo** (built; enhanced fight) | Bombs, missiles or a charged shot into his mouth while he breathes in send him down, and every shot counts while he's down (2.5 s); health scales with beam power, about 5 downs at 50%. Every roll winds up in place, then launches at full speed (2.2x), and the roll hits for 1 heart. Breathing in pulls Samus toward his mouth (bite: 1 heart). Close at his side he stomps a jumpable shockwave, drawn as a glowing ring (½). Rolls that end far from her bring lava rain (3 fireballs, each with a shadow under it that darkens as it falls, ½ each). Every 20 s he roars and 2 Baby Dodongos leap out of the lava onto spots around her, shadows under them. Below half health: 3 babies, double rolls, the second leaving fire, a wider breath sweep and a shorter bomb window. |
| **Barinade** (built; enhanced fight) | The Biri orbit is faster, and the body sends lightning bolts at range between phases. Every attack hits harder: body 1 heart (1½ in the last round), bolts 1 heart, zapper beams and Biri ½. Zappers aim where she'll be when they fire, and once a tentacle is cut the middle one aims straight at her. Bolts lead her too, and half come as a chain of 3 striking ahead along her path, each spot crackling first. Biri flash and dive at her one at a time, more often as fewer remain. In the final phase it steers after her, harder each round, and rolls 1.3x as fast. |
| **Phantom Ganon** (built; enhanced fight) | Painting phase: shorter windows and more fake-outs (fakes never attack); his lightning's floor shocks curve so the gaps move (1 heart, from 2). Tennis: the ball speeds up with each volley, and below half health his throws fan out in threes; health scales with beam power, about 4 stuns with the Master Sword (expected here). Most of his moves are attacks, never two ball moves in a row: 1–3 very fast dives (2–3 below half) at where she's heading, darting to a new spot in the air between, each slamming a jumpable shockwave (spear 3 hearts, body 2, ring 1½), and a parry timed as the spear arrives stuns him; or his spear crackles and he sends a fan of 3 floor shocks at her (2 hearts; a second fan of 2 below half). Built for Samus with at least 6 hearts: a ball that reaches her hits for 3 hearts with a big shock knockback, and all his lightning for 2. At half health he goes back into the paintings once (one hit brings him out). Below half he also calls 3 lightning strikes onto her path, each spot crackling first (1 heart). Only the parry (or Prism Lens) returns his balls; shots do nothing. |
| **Volvagia** (built) | More rock rain, faster holes, and he flies 1.5x as fast. Faked holes erupt in fire pillars (2 hearts, burns) or send up his tail to sweep a wide circle (2 hearts, jump it), he spits 3–5 rocks instead of breathing sometimes, attacks sooner from holes, swoops during chases (2 hearts; twice when enraged), and below half health the hole nearest her erupts while he flies. Knockouts take 3 (about 5 with the Master Sword). Missile drops on stun stay. |
| **Morpha** (built in three phases) | Pull and pop, then a flooded room where the grapple stuns the hiding nucleus, then a tentacle maze where the swallowed ball chases it and bombs it. Tentacles come sooner and move faster. |
| **Bongo Bongo** (built; enhanced fight) | Hands attack 1.3x faster, take 3 hits to reel, and flick fans of shadow spheres in the lulls; from the second drumming spell on, the drum is cursed for 20 seconds (burning skin, the blue warp's crown of light in purple round the rim, the hands pounding it fast and shielded, the eye glowing green and firing a beam every 5 seconds, quickening to every 2 as it loses health). Every grab crushes until she bombs out of the fist in the ball. Only missiles bring the floating eye down; then 4 hits of 2 per window, 24 health. |
| **Twinrova** (built) | Faster attack cadence; the combined phase alternates fire and ice blasts more often. The sisters also charge across the platform wrapped in a cone of their element (2 hearts, leaving a burning or icy trail, parryable) and sweep it with a low or high beam (2 hearts). Merged, she adds ice lances (2 hearts and a freeze), meteors (2 hearts) and a spinning dive (3 hearts) between blasts. At half health she splits for a crossfire until two beams are returned; after that she's faster, can throw both elements in a row, and sets half the platform on fire while the other half ices over (1 heart a touch). Knocked down, she takes 3 from the beam opposite to the returned blast, 1 from the same one and 2 from the rest; one knockdown can't take her past half health. |
| **Ganondorf** (built; enhanced fight) | The ball volleys speed up, plus a spread attack. Only the parry (or Prism Lens) returns his balls; shots do nothing. He roams the room high and low instead of hovering in the middle, swoops in with a burning punch (3 hearts, parryable for the same shock as a returned ball), and his pound's shockwave crosses the room (2 hearts). At 30 health he adds a low or high lightning sweep (2 hearts), at 20 a rain of dark spears (2 hearts a spear) and bolts with a shorter charge, and at 10 he chains two attacks. While he's shocked the Light Beam drops him, or the Screw Attack takes 4 at once. Down, charged shots, Super Missiles (4) and a Power Bomb (8) hit harder, but one knockdown takes at most 10 of his 40. |
| **Ganon** (built; enhanced fight) | Shorter waits and quicker recoveries. His front still blocks; only his tail takes damage, whatever the weapon: beams and Missiles 2, charged shots and the Screw Attack 3, bombs and Super Missiles 4, a Power Bomb 6, a Speed Booster ram 8, of his 30 health, with 3 seconds between hits as in vanilla. A Morph Ball rolls between his legs and bombs his tail from below; stay under him too long and he stomps (2 hearts). At 20 health he charges faster than she can run (3 hearts), and crashing into breakable rubble opens his tail from every side. At 10 his swords burn: every swing sends blades of fire along the floor (2 hearts), and he leaps at her and slams down (3 hearts). |

## Suggested build order

1. **G1 damage rules table and G2 poise.** Together they cover about half of the rows (every armored, weak side and poise item).
2. **G3 Turn Speed and Notice Range sliders, and G4 alert when shot.** These are cheap and apply to every listed enemy.
3. **P1 behaviors:**
   - Iron Knuckle
   - Stalfos
   - Lizalfos and Dinolfos
   - Wolfos
   - Gerudo Fighter
   - ReDead
   - Dark Link
4. **G5 Ice Beam rules.**
5. **G6 projectile leading,** then the new ranged attacks (N tags).
6. **P2 and P3 rows,** then bosses.

**After each step:**
- Recheck the randomizer-safe route for any enemy that got an immunity.
- Play one room of each changed enemy as Link, to confirm nothing changed for him.
