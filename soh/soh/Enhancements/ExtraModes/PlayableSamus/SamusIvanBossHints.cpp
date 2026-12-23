#include <algorithm>
#include <array>

#include <libultraship/bridge/consolevariablebridge.h>

#include "soh/Enhancements/ExtraModes/PlayableSamus/PlayableSamus.h"
#include "soh/Enhancements/ExtraModes/PlayableSamus/SamusIvan.h"
#include "soh/Enhancements/game-interactor/GameInteractor.h"
#include "soh/ShipInit.hpp"

extern "C" {
#include "z64.h"
#include "variables.h"
#include "overlays/actors/ovl_Boss_Ganondrof/z_boss_ganondrof.h"
extern PlayState* gPlayState;
}

// Navi's info on a boss (C-Up while targeting it, text 0x600 plus its naviEnemyId) becomes Ivan's hint for Samus's
// fight. %r marks weak points, %y dangers, and weapons take their absorb texts' colors (the Prism Lens white, as his
// voice is light blue). ^ starts the second box; each box holds four lines.
namespace {

typedef struct BossHint {
    u16 textId;
    const char* tougher;
    // Without Tougher Enemies, where that fight differs.
    const char* vanilla;
} BossHint;

} // namespace

// Phantom Ganon's text changes when he first leaves the paintings, but he can go back into them.
static constexpr u16 PHANTOM_GANON_PAINTINGS_TEXT_ID = 0x062B;
static constexpr u16 PHANTOM_GANON_TEXT_ID = 0x061A;

static constexpr std::array<BossHint, 13> BOSS_HINTS = { {
    { 0x0601,
      "Queen Gohma's weak point is her %reye%c. Shoot it while it is open. Three shots stun her, or one %gcharged "
      "shot%c or %gmissile%c.^"
      "While she is stunned, keep firing into her %reye%c. Expect a %ylunge%c the moment she recovers.",
      "Queen Gohma's weak point is her %reye%c. Shoot it while it is open to stun her, even on the ceiling.^"
      "While she is stunned, keep firing into her %reye%c." },
    { 0x060C,
      "When King Dodongo inhales, put a %gbomb%c, %gmissile%c or %gcharged shot%c into his %rmouth%c. While he "
      "is down, every shot counts.^"
      "His inhale %ypulls you in%c, so keep your distance. Jump his %yshockwaves%c and avoid the shadows of falling "
      "fire.",
      "When King Dodongo inhales, lay a %gbomb%c in front of his %rmouth%c. He will swallow it. Shoot him while he "
      "is down." },
    { 0x0614,
      "Barinade hangs from three %rtentacles%c on the ceiling. Cut them with the %pPlasma Lasso%c.^"
      "Then lasso it to stun it and shoot the %rjellyfish%c and %rbody%c. Its %ylightning%c aims ahead of you.",
      "Barinade hangs from three %rtentacles%c on the ceiling. Cut them with the %pPlasma Lasso%c.^"
      "Then lasso it to stun it, and shoot the %rjellyfish%c and its %rbody%c while it is stunned." },
    { PHANTOM_GANON_PAINTINGS_TEXT_ID,
      "Phantom Ganon rides through the paintings. Fakes turn back. Shoot the %rreal one%c as he rides out toward "
      "you.",
      nullptr },
    { PHANTOM_GANON_TEXT_ID,
      "Return his %renergy balls%c with a %gparry%c until one hits him, then blast him while he is down. Your beam "
      "cannot return them.^"
      "When he dives with his %yspear%c, %gparry%c it as it reaches you to stun him. Jump his %yshockwaves%c.",
      "Return his %renergy balls%c with a %gparry%c until one hits him, then blast him while he is down. Your beam "
      "cannot return them." },
    { 0x0621,
      "When Volvagia rises from a hole, hit his %rhead%c with a %gSuper Missile%c to knock him out, then blast it "
      "with your beam.^"
      "Rumbling holes may %yerupt%c or send out his %ytail%c. Jump the tail as it sweeps. His falling rocks can leave "
      "%gmissiles%c.",
      "When Volvagia rises from a hole, hit his %rhead%c with a %gSuper Missile%c to knock him out, then blast it "
      "with your beam.^"
      "His falling rocks can leave %gmissiles%c." },
    { 0x0625,
      "Pull the %rnucleus%c out with the %gGrapple Beam%c, then hit it with a %gcharged shot%c, %gmissile%c or "
      "%gbomb%c. The water is %yelectrified%c.^"
      "If the room floods, wear the %pGravity Suit%c and grapple the nucleus. In the tentacle maze, roll in as the "
      "%gMorph Ball%c and lay %gbombs%c.",
      "Pull the %rnucleus%c out of the water with the %gGrapple Beam%c, then blast it before it escapes." },
    { 0x0629,
      "Shoot its %rhands%c until they reel, then bring the floating %reye%c down with a %gmissile%c and blast it. "
      "The %pShadow Visor%c reveals the eye.^"
      "If a hand grabs you, lay a %gbomb%c in the %gMorph Ball%c. While Bongo Bongo is %ppurple%c, the drum "
      "%yburns%c, so stay off it.",
      "Shoot both %rhands%c to stun them, then shoot the %reye%c when it opens and keep firing. The %pShadow "
      "Visor%c reveals the eye." },
    { 0x0632,
      "Koume attacks with fire, so %rice%c hurts her. Catch Kotake's ice blast with the %wPrism Lens%c and aim it at "
      "Koume.^"
      "When she %ycharges%c, run aside or %gparry%c her. Jump her low %ysweeping beam%c, and stay down for a high "
      "one.",
      "Koume attacks with fire, so %rice%c hurts her. Catch Kotake's ice blast with the %wPrism Lens%c and aim it at "
      "Koume." },
    { 0x0633,
      "Kotake attacks with ice, so %rfire%c hurts her. Catch Koume's fire blast with the %wPrism Lens%c and aim it at "
      "Kotake.^"
      "When she %ycharges%c, run aside or %gparry%c her. Jump her low %ysweeping beam%c, and stay down for a high "
      "one.",
      "Kotake attacks with ice, so %rfire%c hurts her. Catch Koume's fire blast with the %wPrism Lens%c and aim it at "
      "Kotake." },
    { 0x065B,
      "Catch three fire or three ice blasts with the %wPrism Lens%c to knock Twinrova down. The %yother%c element "
      "cancels the charge.^"
      "Then the %yopposite%c beam hurts her most. Stay off glowing %rorange%c floor. If she splits, turn one sister's "
      "beam on the other.",
      "Catch three blasts of the same element with the %wPrism Lens%c. It fires them back and knocks Twinrova down. "
      "Then blast her.^"
      "Dodge blasts of the other element. Catching one cancels the charge." },
    { 0x063D,
      "Return Ganondorf's %rlight balls%c or his %ypunch%c with a %gparry%c to shock him. Then drop him with a %yLight "
      "Beam%c shot, or %gScrew Attack%c him.^"
      "Once he is down, blast him. Keep running from his %yspears%c. Jump his low %ybeam%c, and roll under the high "
      "one.",
      "Return Ganondorf's %rlight balls%c with a %gparry%c until one shocks him. Then drop him with a %yLight Beam%c "
      "shot and blast him while he is down." },
    { 0x063E,
      "Ganon's weak point is his %rtail%c. Roll between his legs and lay a %gbomb%c, or stun him with a %yLight "
      "Beam%c shot to the face.^"
      "Lead his %ycharge%c into the rubble, then strike his %rtail%c. Your %gSpeed Booster%c hits hardest. Step "
      "between his %yflames%c.",
      "Ganon's weak point is his %rtail%c. Stun him with a %yLight Beam%c shot to the face, then get behind him and "
      "blast his tail." },
} };

[[nodiscard]] static bool PhantomGanonInPaintings() {
    for (Actor* actor = gPlayState->actorCtx.actorLists[ACTORCAT_BOSS].head; actor != nullptr; actor = actor->next) {
        if (actor->id == ACTOR_BOSS_GANONDROF) {
            return reinterpret_cast<BossGanondrof*>(actor)->flyMode == GND_FLY_PAINTING;
        }
    }
    return false;
}

[[nodiscard]] static u16 HintTextId(u16 textId) {
    if ((textId != PHANTOM_GANON_PAINTINGS_TEXT_ID) && (textId != PHANTOM_GANON_TEXT_ID)) {
        return textId;
    }
    return PhantomGanonInPaintings() ? PHANTOM_GANON_PAINTINGS_TEXT_ID : PHANTOM_GANON_TEXT_ID;
}

// English only, as the mod's other texts; other languages keep Navi's.
static void WriteBossHint(uint16_t* textId, bool* loadFromMessageTable) {
    if ((gPlayState == nullptr) || (gSaveContext.language != LANGUAGE_ENG)) {
        return;
    }
    const u16 id = HintTextId(*textId);
    const auto hint =
        std::find_if(BOSS_HINTS.begin(), BOSS_HINTS.end(), [id](const BossHint& entry) { return entry.textId == id; });
    if (hint == BOSS_HINTS.end()) {
        return;
    }
    const bool tougher = CVAR_PLAYABLE_SAMUS_TOUGHER_ENEMIES_VALUE || (hint->vanilla == nullptr);
    SamusIvan_LoadSpeech(tougher ? hint->tougher : hint->vanilla);
    *loadFromMessageTable = false;
}

static void RegisterSamusIvanBossHints() {
    COND_HOOK(OnOpenText, CVAR_PLAYABLE_SAMUS_VALUE && CVAR_PLAYABLE_SAMUS_IVAN_VALUE, WriteBossHint);
}

static RegisterShipInitFunc initFunc(RegisterSamusIvanBossHints,
                                     { CVAR_PLAYABLE_SAMUS_NAME, CVAR_PLAYABLE_SAMUS_IVAN_NAME });
