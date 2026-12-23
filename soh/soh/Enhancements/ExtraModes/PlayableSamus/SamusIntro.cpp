#include <array>
#include <optional>
#include <string>

#include <libultraship/bridge/consolevariablebridge.h>
#include <spdlog/spdlog.h>

#include "soh/ActorDB.h"
#include "soh/Enhancements/ExtraModes/PlayableSamus/PlayableSamus.h"
#include "soh/Enhancements/ExtraModes/PlayableSamus/SamusAudio.h"
#include "soh/Enhancements/ExtraModes/PlayableSamus/SamusIvan.h"
#include "soh/Enhancements/ExtraModes/PlayableSamus/SamusShip.h"
#include "soh/Enhancements/audio/AudioCollection.h"
#include "soh/Enhancements/custom-message/CustomMessageManager.h"
#include "soh/Enhancements/game-interactor/GameInteractor.h"
#include "soh/Extractor/SuperMetroidSfx.h"
#include "soh/ShipInit.hpp"

extern "C" {
#include "z64.h"
#include "src/overlays/actors/ovl_En_Elf/z_en_elf.h"
#include "macros.h"
#include "functions.h"
#include "seqcmd.h"
#include "variables.h"
extern PlayState* gPlayState;
extern SaveContext gSaveContext;
}

// A new file as Samus opens in her ship instead of with the Great Deku Tree and Navi: she sits plugged into the VRECS
// rig, a few lines of text play, and the game picks up with Navi (Ivan) in Link's house.
static constexpr u16 NEW_GAME_INTRO_CS = 0xFFF1;
// The intro chain's step into Link's house, where Navi comes to wake him (the cutscene destination with base 10).
static constexpr u16 LINKS_HOUSE_NAVI_CS = 0xFFF0;

static constexpr s16 OPENING_HOLD_FRAMES = 60;
static constexpr u8 MUSIC_FADE_OUT_FRAMES = 20;
// The text speed control code and the frames it waits between letters.
static const std::string TEXT_SPEED = "\x14\x02";
static constexpr s16 CLOSING_HOLD_FRAMES = 40;
static constexpr u16 INTRO_TEXT_ID = 0x7E00;
// The line wrapper breaks at any period, so an ellipsis stands in as two letters while lines wrap, keeping it whole.
static constexpr const char* ELLIPSIS = "...";
static constexpr const char* ELLIPSIS_STAND_IN = "qq";
// Samus's log in her voice, green, one paragraph per message. ^ breaks to a new box at a natural pause, so no box is
// cut mid-thought; %r and %b mark the VRECS in red and IVAN in blue, %g goes back to green.
static constexpr std::array<const char*, 6> INTRO_LINES = {
    "This was supposed to be my day off...",
    "I had a long week, and I wanted to relax for the rest of the day.^"
    "I stopped by a market on a nearby colony and saw a used video game stall.",
    "There were so many games that I hadn't played in years, and many I had never heard of.^"
    "The owner insisted that I buy this one system:",
    "%r\"Virtual Reality Exploration and Combat Simulator\"%g, or %rVRECS%g.^"
    "He said it was a top-of-the-line, all-in-one console for playing any classic title made before 20X0,^"
    "and that it also worked as a combat training simulator,^"
    "because it put you in the game to fight the enemies yourself.",
    "Unfortunately, I did not have my computer's security system, %bIVAN%g, analyze the console before I "
    "connected myself to it.",
    "I am unable to disconnect myself,^so my mind is stranded in the game...",
};

enum class IntroStep : u8 {
    Opening,
    Talking,
    Closing,
    Leaving,
};

typedef struct {
    Actor actor;
    SamusShip ship;
    s16 timer;
    s8 line;
    IntroStep step;
} SamusIntro;

// Navi's wake-up cutscene in Link's house follows the ship. Ivan speaks as himself, in light blue, until Samus has
// sat up and he takes on Navi's role: the two wake-up lines before it are his, his explanation comes once she's up,
// and he beeps before going on as Navi, whose lines are recolored from light blue to white.
static constexpr u16 NAVI_WAKE_UP_TEXT_ID = 0x1095;
static constexpr u16 NAVI_GET_UP_TEXT_ID = 0x1096;
static constexpr u16 IVAN_SPEECH_TEXT_ID = 0x7E01;
// Link sitting up in bed (gPlayerAnim_clink_op3_okiagari), during which Navi greets him. Her greeting is put off: an
// invisible box that closes at once stands in for it, and the cutscene waits there. Once the sit-up has played through
// (func_80851FB0 loops the next pose, clink_op3_wait3, and sets actionVar2 = 1), Ivan speaks and beeps, then opens
// her greeting himself and the cutscene goes on; it counts the greeting as shown, so doesn't open it again.
static constexpr u16 SIT_UP_CUE = PLAYER_CUEID_30;
// Long enough for his beeps (0.46 s) and a beat after.
static constexpr u8 BEEP_HOLD_FRAMES = 10;
// A message that closes itself after a frame (the FADE code), in a box type with no box.
static constexpr const char* MESSAGE_FADE_AT_ONCE = "\x0E\x01";

static constexpr std::array<const char*, 7> IVAN_SPEECH = {
    "Your connection to the VRECS console triggered an immediate security alert. I attempted to pull you out, but the "
    "console has locked itself down.",
    "I am unable to rectify your situation.",
    "Based on my analysis of the RAM data, it seems the only way for you to disconnect from the game is to complete "
    "it.",
    "You are missing many of your abilities, but perhaps you can regain them through the items you find.",
    "Additionally, it seems no one here will see you as you are. You will be seen entirely \"in character.\"",
    "I will also stay in character. To ensure that no glitches prevent your progress, from here on I shall play the "
    "role of Navi the fairy, your character's guide in this game.",
    "Good luck, Samus.",
};

enum class WakeUpStep : u8 {
    Asleep,
    SittingUp,
    Speech,
    Beeping,
    Navi,
};

struct WakeUp {
    bool pending = false;
    bool started = false;
    WakeUpStep step = WakeUpStep::Asleep;
    u8 beepTimer = 0;
    u16 deferredText = 0;
};
static WakeUp sWakeUp;

static bool sIntroPending = false;
static s8 sShownLine = -1;

static void SamusIntro_Init(Actor* thisx, PlayState* play) {
    SamusIntro& intro = *reinterpret_cast<SamusIntro*>(thisx);
    SamusShip_Init(intro.ship, play);
    intro.step = IntroStep::Opening;
    intro.timer = OPENING_HOLD_FRAMES;
    intro.line = -1;
}

// The converted Super Metroid intro from the user's own ROM, if they have extracted it.
[[nodiscard]] static std::optional<uint16_t> FindIntroMusic() {
    for (const auto& [seqId, info] : AudioCollection::Instance->GetAllSequences()) {
        if ((info.category == SEQ_BGM_CUSTOM) && (info.label == SuperMetroidSfx::INTRO_MUSIC_NAME)) {
            return seqId;
        }
    }
    return std::nullopt;
}

static void SamusIntro_Destroy(Actor* thisx, PlayState* play) {
    SamusShip_Destroy(reinterpret_cast<SamusIntro*>(thisx)->ship, play);
}

static void ShowNextLine(SamusIntro& intro, PlayState* play) {
    intro.line++;
    sShownLine = intro.line;
    Message_StartTextbox(play, INTRO_TEXT_ID, &intro.actor);
}

// On to the vanilla intro's step in Link's house, where Navi comes in to wake him. The manual cutscene isn't ended
// here: ending it hands the view back to the main camera, outside the ship, and clears the cutscene index the next
// scene needs. The scene change resets it anyway.
static void LeaveForLinksHouse(PlayState* play) {
    sWakeUp = WakeUp{};
    sWakeUp.pending = true;
    SEQCMD_STOP_SEQUENCE(SEQ_PLAYER_BGM_MAIN, MUSIC_FADE_OUT_FRAMES);
    play->nextEntranceIndex = ENTR_LINKS_HOUSE_CHILD_SPAWN;
    gSaveContext.cutsceneIndex = LINKS_HOUSE_NAVI_CS;
    play->transitionTrigger = TRANS_TRIGGER_START;
    play->transitionType = TRANS_TYPE_FADE_BLACK;
}

static void SamusIntro_Update(Actor* thisx, PlayState* play) {
    SamusIntro& intro = *reinterpret_cast<SamusIntro*>(thisx);
    if (SamusShip_Update(intro.ship, intro.actor, play)) {
        // Custom sequences are past the play command's 8-bit id, so this plays it the way the audio editor previews.
        if (const std::optional<uint16_t> music = FindIntroMusic()) {
            Audio_QueuePreviewSeqCmd(*music);
        }
    }

    switch (intro.step) {
        case IntroStep::Opening:
            if (DECR(intro.timer) == 0) {
                intro.step = IntroStep::Talking;
                ShowNextLine(intro, play);
            }
            break;
        case IntroStep::Talking:
            if (play->msgCtx.msgMode != MSGMODE_NONE) {
                break;
            }
            if ((intro.line + 1) < static_cast<s8>(INTRO_LINES.size())) {
                ShowNextLine(intro, play);
            } else {
                sShownLine = -1;
                intro.step = IntroStep::Closing;
                intro.timer = CLOSING_HOLD_FRAMES;
            }
            break;
        case IntroStep::Closing:
            if (DECR(intro.timer) == 0) {
                intro.step = IntroStep::Leaving;
                LeaveForLinksHouse(play);
            }
            break;
        case IntroStep::Leaving:
            break;
    }
}

static void SamusIntro_Draw(Actor* thisx, PlayState* play) {
    SamusIntro& intro = *reinterpret_cast<SamusIntro*>(thisx);
    SamusShip_Draw(intro.ship, intro.actor, play, true);
}

static s16 SamusIntro_GetActorId() {
    static std::optional<s16> sActorId;

    if (!sActorId.has_value()) {
        ActorDBInit init;
        init.name = "En_Samus_Intro";
        init.desc = "Samus Intro";
        init.category = ACTORCAT_ITEMACTION;
        init.flags = ACTOR_FLAG_UPDATE_CULLING_DISABLED | ACTOR_FLAG_DRAW_CULLING_DISABLED;
        init.objectId = OBJECT_GAMEPLAY_KEEP;
        init.instanceSize = sizeof(SamusIntro);
        init.init = SamusIntro_Init;
        init.destroy = SamusIntro_Destroy;
        init.update = SamusIntro_Update;
        init.draw = SamusIntro_Draw;
        sActorId = static_cast<s16>(ActorDB::Instance->AddEntry(init).entry.id);
    }
    return *sActorId;
}

// A new file loads Link's house with the intro's first cutscene; as Samus, the ship's scene loads in its place.
static void SkipToShip(bool* should) {
    if ((gSaveContext.cutsceneIndex != NEW_GAME_INTRO_CS) ||
        (gSaveContext.entranceIndex != ENTR_LINKS_HOUSE_CHILD_SPAWN) || !SamusShip_IsInstalled()) {
        return;
    }
    gSaveContext.entranceIndex = ENTR_BESITU_0;
    gSaveContext.cutsceneIndex = 0;
    sIntroPending = true;
    *should = false;
}

static void SpawnShip() {
    if (!sIntroPending || (gPlayState == nullptr) || (gPlayState->sceneNum != SCENE_BESITU)) {
        return;
    }
    sIntroPending = false;
    SamusShip_SpawnDirector(gPlayState, SamusIntro_GetActorId());
}

static void WriteIntroLine(uint16_t* textId, bool* loadFromMessageTable) {
    if ((*textId != INTRO_TEXT_ID) || (sShownLine < 0) || (sShownLine >= static_cast<s8>(INTRO_LINES.size()))) {
        return;
    }
    CustomMessage msg(std::string("%g") + TEXT_SPEED + INTRO_LINES[sShownLine]);
    msg.Replace(ELLIPSIS, ELLIPSIS_STAND_IN);
    msg.AutoFormat();
    msg.Replace(ELLIPSIS_STAND_IN, ELLIPSIS);
    // Typed out slowly, as the Great Deku Tree's opening speech is; the green and the speed are set again at each box.
    const std::string boxStart = CustomMessage::COLOR(QM_GREEN) + TEXT_SPEED;
    msg.Replace(CustomMessage::WAIT_FOR_INPUT(), CustomMessage::WAIT_FOR_INPUT() + boxStart);
    msg.LoadIntoFont();
    *loadFromMessageTable = false;
}

[[nodiscard]] static bool InWakeUpCutscene() {
    return sWakeUp.pending && (gPlayState != nullptr) && (gPlayState->sceneNum == SCENE_LINKS_HOUSE) &&
           (gPlayState->csCtx.state != CS_STATE_IDLE);
}

// Once Samus is sitting up, Ivan's explanation plays with the cutscene and her animation held where they are.
static void UpdateWakeUp() {
    PlayState* play = gPlayState;
    if (!sWakeUp.pending || (play == nullptr) || (play->sceneNum != SCENE_LINKS_HOUSE)) {
        return;
    }
    if (play->csCtx.state == CS_STATE_IDLE) {
        if (sWakeUp.started) {
            sWakeUp = WakeUp{};
        }
        return;
    }
    sWakeUp.started = true;

    const Player& player = *GET_PLAYER(play);
    switch (sWakeUp.step) {
        case WakeUpStep::Asleep:
            if (player.cueId == SIT_UP_CUE) {
                sWakeUp.step = WakeUpStep::SittingUp;
            }
            break;
        case WakeUpStep::SittingUp: {
            // Should the cutscene move on before the sit-up ends, he speaks as soon as it does.
            const bool satUp = (player.cueId != SIT_UP_CUE) || (player.av2.actionVar2 == 1);
            if (satUp && (play->msgCtx.msgMode == MSGMODE_NONE)) {
                SPDLOG_INFO("Samus wake-up: Ivan speaks at cue {}, sit-up {}", player.cueId,
                            (player.cueId == SIT_UP_CUE) ? "finished" : "cut short by the cutscene");
                Message_StartTextbox(play, IVAN_SPEECH_TEXT_ID, nullptr);
                sWakeUp.step = WakeUpStep::Speech;
            }
            break;
        }
        case WakeUpStep::Speech:
            if (play->msgCtx.msgMode == MSGMODE_NONE) {
                SamusAudio_Play(SamusSfx::IvanBeeps);
                sWakeUp.beepTimer = BEEP_HOLD_FRAMES;
                sWakeUp.step = WakeUpStep::Beeping;
            }
            break;
        case WakeUpStep::Beeping:
            if (DECR(sWakeUp.beepTimer) == 0) {
                sWakeUp.step = WakeUpStep::Navi;
                if (sWakeUp.deferredText != 0) {
                    Message_StartTextbox(play, sWakeUp.deferredText, nullptr);
                }
            }
            break;
        case WakeUpStep::Navi:
            break;
    }
}

[[nodiscard]] static bool IvanHoversCalmly() {
    return InWakeUpCutscene() && ((sWakeUp.step == WakeUpStep::SittingUp) || (sWakeUp.step == WakeUpStep::Speech) ||
                                  (sWakeUp.step == WakeUpStep::Beeping));
}

[[nodiscard]] static bool WakeUpHoldsCutscene() {
    return IvanHoversCalmly() && ((sWakeUp.step != WakeUpStep::SittingUp) || (sWakeUp.deferredText != 0));
}

// Navi's cutscene flight style 6 is her darting dance to wake Link (cue action 3). From the sit-up until he speaks as
// Navi, Ivan flies it with style 0's gentle hover instead: the same movement, with that style's bob and speed. Style 6
// itself is kept, so her update doesn't switch it back.
static constexpr s16 WAKE_UP_DANCE_STYLE = 6;

static void CalmIvan(void* actorPtr) {
    EnElf& fairy = *static_cast<EnElf*>(actorPtr);
    if (!IvanHoversCalmly() || (fairy.unk_2A8 != WAKE_UP_DANCE_STYLE)) {
        return;
    }
    fairy.unk_2AE = 0x400;
    fairy.unk_2B0 = 0x200;
    fairy.unk_2B4 = 5.0f;
    fairy.unk_2B8 = 20.0f;
    fairy.skelAnime.playSpeed = 1.0f;
}

static void WriteWakeUpText(uint16_t* textId, bool* loadFromMessageTable) {
    if (!InWakeUpCutscene()) {
        return;
    }
    const bool asleep = (sWakeUp.step == WakeUpStep::Asleep);
    std::string text;
    if (*textId == IVAN_SPEECH_TEXT_ID) {
        for (const char* line : IVAN_SPEECH) {
            text += text.empty() ? line : std::string("^") + line;
        }
    } else if (asleep && (*textId == NAVI_WAKE_UP_TEXT_ID)) {
        text = "Samus.";
    } else if (asleep && (*textId == NAVI_GET_UP_TEXT_ID)) {
        text = "Wake up, Samus.";
    } else if ((sWakeUp.step == WakeUpStep::SittingUp) && (sWakeUp.deferredText == 0)) {
        sWakeUp.deferredText = *textId;
        CustomMessage standIn(MESSAGE_FADE_AT_ONCE, TEXTBOX_TYPE_NONE_NO_SHADOW);
        standIn += CustomMessage::MESSAGE_END();
        standIn.LoadIntoFont();
        *loadFromMessageTable = false;
        return;
    } else {
        // Navi's own lines, in white.
        using namespace std::string_literals;
        CustomMessage navi = CustomMessage::LoadVanillaMessageTableEntry(*textId);
        if (navi.GetEnglish(MF_RAW).empty()) {
            return;
        }
        navi.Replace(CustomMessage::COLOR(QM_LBLUE), CustomMessage::COLOR(QM_WHITE));
        navi.LoadIntoFont();
        *loadFromMessageTable = false;
        return;
    }
    SamusIvan_LoadSpeech(text);
    *loadFromMessageTable = false;
}

static void RegisterSamusIntro() {
    // The randomizer and the Skip Intro time saver skip the whole intro, the ship with it.
    const bool active =
        CVAR_PLAYABLE_SAMUS_VALUE && !IS_RANDO && !CVarGetInteger(CVAR_ENHANCEMENT("TimeSavers.SkipCutscene.Intro"), 0);

    SamusIntro_GetActorId();
    COND_VB_SHOULD(VB_PLAY_TRANSITION_CS, active, { SkipToShip(should); });
    COND_VB_SHOULD(VB_ADVANCE_CUTSCENE_SCRIPT, active, {
        if (WakeUpHoldsCutscene()) {
            *should = false;
        }
    });
    // The ship's scene has no actors of its own, so it never runs the setup-actor spawn hook, and its spawn leaves the
    // player without an update; the first game frame there starts it instead.
    COND_HOOK(OnGameFrameUpdate, active, SpawnShip);
    COND_HOOK(OnOpenText, active, WriteIntroLine);
    COND_HOOK(OnOpenText, active, WriteWakeUpText);
    COND_HOOK(OnPlayerUpdate, active, UpdateWakeUp);
    COND_ID_HOOK(OnActorUpdate, ACTOR_EN_ELF, active, CalmIvan);
}

static RegisterShipInitFunc initFunc(RegisterSamusIntro, { CVAR_PLAYABLE_SAMUS_NAME, "IS_RANDO",
                                                           CVAR_ENHANCEMENT("TimeSavers.SkipCutscene.Intro") });
