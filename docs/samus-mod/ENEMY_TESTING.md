# Enemy testing checklist (Playable Samus, Tougher Enemies)

What each enemy does differently against Samus, from the 2026-12-11 enemy work and the 2026-12-12 morning changes. Everything needs **Playable Samus** with **Tougher Enemies** on, unless it says otherwise. To mark one tested, change its `[ ]` to `[x]`.

Already ticked: everything built before the all-nighter (up to the Octorok, Keese, Tektite, Wallmaster and Floormaster commit), plus the Dodongo and Freezard from this morning.

## Shared rules

- [x] **Armor and poise.** Some enemies guard from the front: uncharged beams ricochet with a metal spark and a dud sound, but the sides and back are always open. Poise lets an enemy shrug off a few uncharged hits in a row without flinching. It stores their damage and takes it all on the next hit that gets through, and a lethal hit always lands.
- [x] **Pressure.** Enemies no longer hang back while Samus is locked onto another one. While she deals with one, the others close in 60% faster.
- [x] **Enemies see her shots.** Stalfos, Wolfos, Lizalfos, Gerudo fighters and Dark Link block and dodge her shots in flight, as they do arrows.
- [x] **No hookshot or boomerang stuns.** Hits that only stunned now do nothing; hits that did damage are unchanged, and bosses keep their stuns.
- [x] **Ice Beam rules.** Small enemies freeze in 1 hit, medium in 2 and heavy in 3, and a charged Ice shot counts as 2. Heavy enemies thaw twice as fast. Only missiles, charged shots and bombs shatter a frozen enemy; other hits do normal damage, and a killing hit thaws it so it dies normally.
- [x] **Projectiles lead her.** Octorok rocks, scrub nuts, Skull Kid needles, Anubis fireballs, flying tiles and pots fly 1.5x faster and aim where she'll be, including up and down at her chest. Shop and hint scrub nuts are only 1.2x.

## Armored and heavy

- [x] **Iron Knuckle.** Uncharged beams ricochet off its armor; missiles and bombs do double. It walks about twice as fast, turns much faster, and lunges into its swings from about 220 units. Its overhead slam sends a shockwave along the floor that she has to jump, and from mid range it slams from where it stands.
- [x] **Stalfos.** Its shield is up whenever it isn't attacking or recovering, and frontal uncharged shots ricochet. A charged shot or missile knocks the shield aside for 2 seconds. Aimed at, it walks in behind its shield, jump-slashes from up to about 330 units, and steers the jump onto her. In pairs, one fights while the other circles behind her, then laughs and attacks.
- [x] **Dodongo.** Every hit glances off: beams, missiles, bomb blasts, Power Bombs and the Screw Attack. It dies only by swallowing a bomb (it inhales loose ones while it breathes) or a missile fired into its open mouth. The Ice Beam still freezes it, and frozen it takes damage and can be shattered. Its breath reaches 1.5x farther, sweeps across her, and it turns twice as fast. The breath is now visible even when it's spawned outside its usual areas. Randomizer logic now expects the Bomb Bag, Bow, Hammer or Ice Arrows for it.
- [x] **Armos.** It wakes when she comes within 300 units or when anything hits it. Its hops go 1.5x farther and steer toward her. Only explosions hurt it (bombs, missiles, Super Missiles, Power Bombs, another Armos's blast); beams glance off with a metal spark and it can't be frozen. When it dies it bursts in a visible orange shell out to 180 units (vanilla's bomb reached about 80) that deals 2 hearts to Samus and hits nearby enemies too.
- [x] **Beamos.** Its head sweeps around 2.5x as fast as vanilla and only spots her once it faces her (no snapping round when she gets close). It spots her from twice as far and at flatter angles, and tracks her while firing as long as she's in sight. Its eye ignores uncharged beams and can't be frozen. Charged shots and missiles stun it, and bombs still kill it.

## Agile fighters

- [x] **Lizalfos and Dinolfos.** They guard frontal uncharged shots except while attacking or hurt. They leap in from 200–350 units, and sidestep when she aims a charge at them. Dinolfos roar out a sweep of four fireballs. Pairs flank like the Stalfos, except the Dodongo's Cavern tag team.
- [x] **Wolfos and White Wolfos.** No more back weak point: they press in relentlessly instead, walking in behind their guard when shot. They pounce from up to 300 units, leap at her when she jumps, and dart aside from charged shots. Their claws reach four times as far, with red scratch trails, and the somersault hits with the whole body. At half health one runs off and howls, and the rest of the pack rushes her.
- [x] **Gerudo Fighter.** Crossed blades deflect frontal shots; a charged shot or missile drops the guard for 40 frames. It advances behind its guard with its legs walking, dash-flips in from 200–400 units, and cartwheels away from charged shots instead of rolling off.
- [x] **Dark Link.** He dodges uncharged shots by mirroring her: backflips if she backs off, sidesteps if she holds still. Charged shots, missiles, and shots during his recovery land. He throws flat sword-beam waves she can jump, roll under or parry back, Space Jumps after her, and slashes fast up close.

## Grabbers and undead

- [x] **ReDead and Gibdo.** They scream from twice as far when she can see them, walk twice as fast, and follow her up to 500 units from home. When one dies, the others scream at her instead of mourning. A grab latches on like a Metroid, biting until she bombs it off in the morph ball, and the ball rolls at half speed while it clings.
- [x] **Like Like.** It inhales from 250 units, pulling her toward its mouth. Outside the inhale, uncharged beams make it bloat instead of hurting it; during the inhale its mouth takes any beam. Spitting her out costs 10–20 missiles, which drop back when it dies.
- [x] **Dead Hand.** Beyond 300 units its head ignores everything, and it tunnels back toward her if she keeps her distance. It walks after her relentlessly. Its retreats can't be skipped by burst damage, so the fight always takes three surfacings. Hands drag her toward it and rise twice as fast.
- [x] **Wallmaster.** Its shadow leads her movement and shrinks before the drop, and it falls about 1.5x faster.
- [x] **Floormaster.** The minis move 1.5x faster and leap-grab from up to 200 units. The piece that was the big one charges at her when it splits, and they merge back 1.5x faster.
- [x] **Poe.** It can't be locked onto while see-through, except with the Prism Lens raised, which also makes a hidden one fade back in. From range it lobs lantern flames that land where she'll be. Big Poes only jink sideways from charged shots, so catching them for checks is unchanged.

## Shooters

- [x] **Octorok.** From beyond 400 units it fires bursts of three rocks. It dives when she aims a charge at it and stays under until she lets go.
- [x] **Mad Scrub.** Locking on no longer makes it duck; it still ducks when she aims at it in first person. After 40 frames down it has to come up and fire at least two nuts, and that's the Power Beam's window. Hidden, its flower bounces beams; missiles, bombs and its own parried nut still pop it out.
- [x] **Business and Hint Scrubs.** Only their nuts are faster (1.2x), so they stay easy to catch.
- [x] **Reflected scrub nuts.** A parried or shield-bounced nut flies straight back along the line it came in on, whichever way Samus faces, and hits the scrub.
- [x] **Big Deku Baba.** Its lunge reaches 1.5x farther and it recovers twice as fast. If she lingers just out of reach, it spits a Deku nut at her.
- [x] **Skull Kid** (hostile ones only). Every needle comes with two more in a fan. If she gets within 180 units, it backflips away and fires.
- [x] **Anubis.** It now fires back whenever she shoots (it never fired at Samus before, since it only answered sword swings), and it mirrors her more tightly. The Fire Beam still kills it.
- [x] **Arwing.** Left vanilla: its strafing runs and faster, leading lasers were removed.

## Flyers and jumpers

- [x] **Keese.** They fly three times as fast, dive from 300 units, and only pause briefly after hitting her. Dives are staggered when several are around, and one barrel-rolls out of her lock-on once per dive. Fire and Ice Keese burn and freeze her as in vanilla.
- [x] **Tektite.** Hops aim at where she'll land and chain faster; they leap at her when she's in the air. Blue ones skate toward her on water.
- [x] **Peahat.** While its blades spin, uncharged shots glance off; charged shots, missiles, bombs and the Screw Attack get through. It gives up the chase sooner and lands to rest, when every shot hurts. It hunts from twice as far, and its larvae fly twice as fast and swarm in from different angles.
- [x] **Guay.** It flies 3x as fast across the ground in every state (stopping at walls), and when one dives, one or two flockmates dive with it.
- [x] **Bubbles.** Every Bubble bites 3x as hard (24 instead of 8). Red ones bounce 1.5x faster toward where she'll land. White ones fly faster, swoop at her, and freeze her on touch. Blue and green ones charge and orbit 1.5x faster.
- [x] **Stinger** (land and water). Left vanilla: their longer reach, faster attacks and steering were removed.
- [x] **Leever.** If she keeps one locked on for half a second, it burrows and comes up behind her, charging (5-second cooldown). Groups are bigger: at least 4, or 3 in the Haunted Wasteland.

## Water, Jabu-Jabu and dungeon creatures

- [x] **Freezard.** Only missiles, Super Missiles and the Fire Beam hurt it, including the charged Fire Beam's Din's Fire blast, which melts it. Other hits ricochet, and Power Beam shots, charged or not, come back at her as an Ice Beam shot at the Power Beam's speed that freezes her. Its breath reaches 1.5x farther, it slides toward her on the ice, and when shattered it throws ice shards. Randomizer logic now expects the Bow, Hammer or Fire Arrows for it.
- [x] **Biri and Bari.** They alternate calm and charged. Charged, they make every beam fizzle and arc lightning to her from up to 150 units after a wind-up; calm, they take beams as before. A Bari splits 1.5x faster.
- [x] **Big Octo.** Samus's shots to its back now hurt it, even with Tougher Enemies off; they did nothing before, which would block Jabu-Jabu. Missiles to the back do double. It turns twice as fast and spits rock barrages while turning.
- [x] **Flare Dancer.** Beams now reach its flaming body. The Ice Beam, a charged shot, or four quick Power Beam hits knock its flames off, and the Fire Beam feeds them. The Ice Beam also puts out its floor flames. Its flames fly farther, and it and its core run 1.5x faster.
- [x] **Tailpasaran.** It moves and turns 1.5x faster, and bursts in sparks when she's close.
- [ ] **Shabom.** It drifts toward her faster.
- [ ] **Jabu tentacles.** They swing 1.3x faster.
- [ ] **Shell Blade.** It lunges 1.5x faster, re-aiming at her each time.
- [ ] **Spike.** It rolls and turns toward her 1.5x faster.
- [ ] **Torch Slug.** It crawls 1.5x faster and leaves a trail of floor flames while lit.

## Crawlers

- [x] **Skulltula.** It drops 1.5x faster. A shot on its shell swings it away from her and then back into her (vanilla swung it side to side), so standing close means taking its touch.
- [x] **Skullwalltula.** Plain ones let go and fall onto her when she walks underneath, for double damage. Gold Skulltulas are unchanged.
- [x] **Stalchild.** 1.5x as many spawn, the small ones walk 1.5x faster, and they rise beside her instead of in a clump.
- [x] **Gohma larvae and eggs.** Eggs hatch faster, and larvae crouch from farther and leap at where she'll be.
- [x] **Baby Dodongo.** It crawls twice as fast, lunges at her from 40–150 units, and its death blast reaches 1.5x farther.
- [ ] **Baby Dodongo, toned down.** It crawls and turns 1.5x vanilla speed, lunges only from about 110 units after a longer brace, waits longer between lunges, and its bite or lunge costs ¼ heart. Brushing against it shouldn't cost anything more. Its death blast is unchanged.
- [x] **Dodongo death blasts.** The Armos blast, shrunk: a Dodongo's reaches about 140 and costs 4 hearts, a Baby Dodongo's about 120 for 3. Bunched Baby Dodongos still set each other off.
- [x] **Dodongo pace and tail.** In range it goes from idle to walking at her almost at once, after spawning and after each breath. Close beside or behind it, it spins its tail at her (vanilla's swipe, half a heart, no flinch first), then turns and breathes fire. Its fire hits wherever the flame visibly is, as it sweeps, standing or as a ball, and not past the flame's tip.

## Bosses

- [x] **Queen Gohma.** Her eye opens in shorter windows and her stuns are shorter. Charged shots and missiles stun her and knock her down. She climbs 1.5x faster.
- [x] **Queen Gohma stun and opening eggs.** Three uncharged shots into her open eye stun her or knock her off the ceiling (the first two flash her red); then shoot her with the beam while she's down. Four eggs drop from the ceiling as the fight starts and hatch on landing.
- [ ] **Queen Gohma health.** With the 50% Power Beam, shooting her eye as much as you can during each stun, she should die on about the 4th stun.
- [ ] **Queen Gohma attacks.** After every stun she lunges at once, and for 2.5 seconds eye hits glance off. Lunge: stay out of her claw reach (~160) for a second while she walks toward you; she rears up red-eyed for half a second, then charges in a straight line (1 heart), and rests with her eye open. Sweep: stay close behind her; she turns a full circle with her tail (half a heart). Slam: once she has been on the ceiling 2 seconds, or when she would drop on her own, she crawls over you, holds still, and drops (1 heart under her); a dust ring runs out along the floor (half a heart, jump it). An eye hit while she stalks knocks her down. Egg drops: on the ceiling she drops an egg over you every 75 frames, with at most four eggs or larvae from the ceiling alive.
- [ ] **Queen Gohma tail, stun contact and immune eye.** As she winds up a lunge her tail curls up off the floor, and it stays up through the charge; roll under her and the tail neither blocks nor hurts you. Touching her while she lies stunned doesn't hurt. For 2.5 seconds after a stun her body and eye stay their normal colors, even while she lunges; red comes back once eye hits count again.
- [x] **King Dodongo.** He rolls 1.3x faster and sweeps his fire breath. Missiles into his mouth while he inhales count like bombs.
- [ ] **King Dodongo fight.** Bomb him (or hit his open mouth with a charged shot) and shoot him while he's down: every shot counts, he stays down about 2.5 s, and he should die in about 4 downs at the starting beam. Every roll: he curls, spins in place faster and faster for a second, then launches at full speed. While he breathes in you're pulled toward his mouth; reaching it bites for 1 heart. Stand close at his side or behind him: he crouches, hops and lands with a shockwave ring (jump it). Stay far off as a roll ends: fireballs arc out of the lava onto marked spots (embers) and burn there. Below half health he glows, rolls twice (the second red-hot, leaving fire), sweeps his breath wider and breathes in for less time. Check Queen Gohma's ceiling-slam shockwave still works. Then: both bosses' shockwaves show as a glowing ring as wide as the part that hits; his roll after the wind-up is really fast; each fireball has a plain shadow on the floor under it that grows and darkens as it falls. His roll hits for 1 heart, and he takes about 5 downs. About 10 s in and every 20 s after, he roars and 2 Baby Dodongos (3 below half health) leap from the lava onto spots around you, shadows under them, and crawl at you.
- [x] **Barinade.** The Biri orbit faster, and in its lulls it calls down marked lightning strikes on her from range.
- [ ] **Barinade fight.** Every hit costs more: body 1 heart (1½ in the last round), bolts 1 heart, zapper beams and Biri ½. Run in a straight line during phase 1: the zapper beams should land ahead of you; after the first tentacle is cut, stopping should get you hit by the middle zapper, and the zappers re-aim faster. Bolts strike where you're heading; some come as a chain of 3 stepping ahead along your path, each spot crackling before it strikes. A Biri now and then flashes and dives at you, then swings back; more often as fewer are left; its tether shouldn't hurt mid-dive. In the final phase the body steers after you, harder each round, and rolls faster. The lasso stuns and when you can hurt it should be unchanged. Also check the Jabu-Jabu Biri and Bari arcs still look the same.
- [x] **Phantom Ganon.** The painting phase has shorter windows and more fakes. In tennis the ball speeds up with every return (up to 18), and at low health his throws come in fans of three. Only the parry (or the Prism Lens) sends his balls back; shots do nothing to them.
- [x] **Phantom Ganon fight.** Painting phase: the fakes only ride and vanish, they never attack. When the real one's lightning strikes, its floor shocks curve (the other way next time), and they hit for 1 heart. Once he's out, he should take about 4 stuns with the Master Sword. Most of his moves should be attacks, never two ball throws or volleys in a row. Dive: he laughs, moves off and dives at where you're heading, faster than vanilla's charge; coming in low he slams the floor with a green ring (half a heart, jump it). His spear hits for 1 heart. Parry right as he reaches you: he's stunned. Shock fan: his spear tip crackles, then 3 shocks run along the floor at you (1 heart); step between them or jump. Below half a second fan of 2 follows into the gaps. When the stun that takes him to half ends, he warps back into the paintings, and one painting hit brings him out again. Below half he throws fans of three, and sometimes raises his spear: 3 spots crackle one after another where you're heading, then lightning strikes each (1 heart). Check he still dies normally, the balls still go back only to the parry, and Link without Samus is vanilla.
- [ ] **Phantom Ganon dives and damage.** A dive attack is 1–3 dives (2–3 below half health): each is much faster, he homes in only briefly before committing, passes through you and slams the floor, then darts to another spot in the air and goes again. His spear hits for 3 hearts, his body for 2, the ring for 1½. The parry only works timed right as he arrives. A ball you don't send back hits for 3 hearts and knocks you back hard; every lightning shock, strike and burst hits for 2 hearts. Check he doesn't fly through walls or out of the room, and that the dive still ends in neutral after the last one.
- [ ] **Volvagia.** Twice the rock rain, half of it aimed at her, and much shorter waits between holes.
- [ ] **Volvagia's tail sweep.** About 3 in 4 times he goes under, his first faked hole sends up his tail before his head comes up: it leaps out, slaps down and bounces, and swings a full circle with the tip trailing and whipping, looking loose and alive rather than stiff (different each time); jumping clears it, and it pulls in if he's knocked out.
- [ ] **Volvagia's enhanced fight.** Fake-out holes spark then erupt in fire pillars (one per hole even at full health), rock spit from the hole, quicker attacks after surfacing, swoops during chases (doubled below half health), eruptions near her while he flies below half health, and about 5 Super Missile knockouts with the Master Sword.
- [ ] **Morpha.** Pull and pop to 14 (2 hits per pull, the Power Beam lands while pulled out and only pushes otherwise; electric until pulled out, and its pool shocks her), the flood to 8 (cut it off around a column so it's startled, grapple it, 2 hits per stun; needs the Gravity Suit and grapple), then the tentacle maze (roll in at a mouth, chase it, bomb its path, dodge its eggs; needs the Morph Ball). Check the fallbacks without the suit or the Morph Ball, and a game over mid-flood.
- [ ] **Bongo Bongo.** The hands attack 1.3x faster and take 3 hits to reel, and flick fans of spinning purple shadow spheres in the lulls (dodge by moving, Prism Lens blocks); from the second drumming spell the drum is cursed (the warp's crown of light in purple round the rim, glowing skin burns her for 20 seconds while she stands on it, the hands pound fast and bounce shots, and every 5 seconds, down to every 2 as its health drops, green noise covers the eye, a glow swells in front of it, and it fires a fast green beam at her; all of Bongo is tinted purple through the curse, and only the eye can be targeted). Yellow noise covers the floating eye while a missile can knock it down. Grabs always crush: morph in the fist and bomb out (no mashing); the hand reels. Everything but missiles bounces off the floating eye; a missile drops it, then 4 hits of 2 per window, 24 health.
- [ ] **Twinrova.** All their waits and moves are about 1.3x faster, and Twinrova switches elements after two blasts instead of three.
- [ ] **Ganondorf.** The tennis ball speeds up with every return (up to 18). Below 20 health each throw adds two side balls that can't be returned; a parry bursts them. Only the parry (or Prism Lens) returns his balls; shots do nothing to them.
- [ ] **Ganon.** His guarded waits are shorter and his swings recover faster.

## Not built

- **Moblins** (spear and club): on hold.
