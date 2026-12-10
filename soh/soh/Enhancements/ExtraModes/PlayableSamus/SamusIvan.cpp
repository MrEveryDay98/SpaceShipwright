#include <algorithm>
#include <array>
#include <cmath>
#include <cstring>
#include <memory>
#include <vector>

#include <fast/resource/type/DisplayList.h>
#include <fast/resource/type/Texture.h>
#include <libultraship/bridge/consolevariablebridge.h>
#include <ship/Context.h>
#include <ship/resource/ResourceManager.h>

#include "soh/Enhancements/ExtraModes/PlayableSamus/PlayableSamus.h"
#include "soh/Enhancements/ExtraModes/PlayableSamus/SamusAudio.h"
#include "soh/Enhancements/ExtraModes/PlayableSamus/SamusIvan.h"
#include "soh/Enhancements/ExtraModes/PlayableSamus/SamusReflection.h"
#include "soh/Enhancements/game-interactor/GameInteractor.h"
#include "soh/ResourceManagerHelpers.h"
#include "soh/ShipInit.hpp"
#include "soh/frame_interpolation.h"

extern "C" {
#include "z64.h"
#include "variables.h"
#include "macros.h"
#include "functions.h"
#include "src/overlays/actors/ovl_En_Elf/z_en_elf.h"
#include "objects/gameplay_keep/gameplay_keep.h"
extern PlayState* gPlayState;
}

// Ivan as exported is Navi's idle glow color (blue); other glow colors turn his hue by how far theirs is from it.
static constexpr f32 IVAN_BASE_HUE = 240.0f;
static constexpr f32 HUE_STEP = 5.0f;
static constexpr size_t HUE_STEPS = 72;
// Glows grayer than this (max minus min channel) have no hue to follow.
static constexpr f32 MIN_GLOW_CHROMA = 30.0f;

// Navi's usual scale is 0.008, where Ivan (about 150 units across in the export) is about 10 units across.
static constexpr f32 NAVI_SCALE = 0.008f;
static constexpr f32 IVAN_SCALE_FACTOR = 8.0f;
static constexpr f32 IVAN_MODEL_RADIUS = 77.0f;

// Teleporting squeezes him into a flare that stretches up into a streak and fades (in reverse to arrive).
static constexpr f32 TELEPORT_FRAMES = 4.0f;
static constexpr f32 SQUEEZE_SHARE = 0.5f;
static constexpr f32 SQUEEZED_WIDTH = 0.1f;
static constexpr f32 SQUEEZED_HEIGHT = 2.5f;
static constexpr f32 FLARE_RADIUS = 10.0f;
// gEffFlash1DL (Farore's Wind's flare) spans about this far from its center.
static constexpr f32 FLARE_DL_RADIUS = 1000.0f;
static constexpr f32 FLARE_END_WIDTH = 0.25f;
static constexpr f32 FLARE_END_HEIGHT = 4.0f;

// Navi's hat states: 7 flies into Link's hat, 8 is inside it, 11 rises back out of it.
static constexpr s16 NAVI_INTO_HAT = 7;
static constexpr s16 NAVI_IN_HAT = 8;
static constexpr s16 NAVI_OUT_OF_HAT = 11;
// Where Navi settles above the hat when called out, and above what she points at.
static constexpr f32 NAVI_ORBIT_RADIUS = 20.0f;
static constexpr f32 NAVI_HOVER_HEIGHT = 1500.0f * NAVI_SCALE;

struct IvanTeleport {
    const Actor* navi = nullptr;
    u32 frame = 0;
    f32 presence = 1.0f;
    bool leaving = false;
    bool arrivalSounded = false;
    Vec3f anchor = {};
    Vec3f lastPos = {};
};

static IvanTeleport sTeleport;

// How far above Samus's feet Navi's reference point sat while she was last on the ground.
static std::optional<f32> sNaviRefHeight;

[[nodiscard]] static bool NaviInHat(const EnElf& navi) {
    return (navi.unk_2A8 == NAVI_INTO_HAT) || (navi.unk_2A8 == NAVI_IN_HAT);
}

// Fairy flag 8 hides Navi outright, and first person hides her when close to the view.
[[nodiscard]] static bool NaviIsVisible(const EnElf& navi, PlayState* play) {
    const Player* player = GET_PLAYER(play);
    return !(navi.fairyFlags & 8) &&
           (!(player->stateFlags1 & PLAYER_STATE1_FIRST_PERSON) || (kREG(90) < navi.actor.projectedPos.z));
}

struct IvanBody {
    std::shared_ptr<Fast::DisplayList> source;
    std::vector<Gfx> instructions;
};

// His material with the texture and primitive color turned by one hue step.
struct IvanMaterial {
    std::vector<u8> texture;
    std::vector<Gfx> instructions;
};

// Turns a color's hue by `degrees`, keeping its brightness (the CSS hue-rotate matrix).
static void RotateHue(u8& r, u8& g, u8& b, f32 degrees) {
    const f32 c = cosf(degrees * static_cast<f32>(M_PI) / 180.0f);
    const f32 s = sinf(degrees * static_cast<f32>(M_PI) / 180.0f);
    const f32 in[3] = { static_cast<f32>(r), static_cast<f32>(g), static_cast<f32>(b) };
    const f32 m[3][3] = {
        { 0.213f + 0.787f * c - 0.213f * s, 0.715f - 0.715f * c - 0.715f * s, 0.072f - 0.072f * c + 0.928f * s },
        { 0.213f - 0.213f * c + 0.143f * s, 0.715f + 0.285f * c + 0.140f * s, 0.072f - 0.072f * c - 0.283f * s },
        { 0.213f - 0.213f * c - 0.787f * s, 0.715f - 0.715f * c + 0.715f * s, 0.072f + 0.928f * c + 0.072f * s },
    };
    u8* out[3] = { &r, &g, &b };
    for (s32 row = 0; row < 3; row++) {
        const f32 value = m[row][0] * in[0] + m[row][1] * in[1] + m[row][2] * in[2];
        *out[row] = static_cast<u8>(std::clamp(value, 0.0f, 255.0f));
    }
}

[[nodiscard]] static f32 Hue(f32 r, f32 g, f32 b) {
    const f32 max = std::max({ r, g, b });
    const f32 chroma = max - std::min({ r, g, b });
    f32 hue;
    if (max == r) {
        hue = fmodf((g - b) / chroma, 6.0f);
    } else if (max == g) {
        hue = (b - r) / chroma + 2.0f;
    } else {
        hue = (r - g) / chroma + 4.0f;
    }
    return fmodf(hue * 60.0f + 360.0f, 360.0f);
}

[[nodiscard]] static Gfx* IvanMaterialDL(size_t step) {
    static std::array<IvanMaterial, HUE_STEPS> sMaterials;
    IvanMaterial& material = sMaterials[step];
    if (!material.instructions.empty()) {
        return material.instructions.data();
    }

    auto* resourceManager = Ship::Context::GetRawInstance()->GetResourceManager().get();
    const auto source =
        std::static_pointer_cast<Fast::DisplayList>(resourceManager->LoadResource(PLAYABLE_SAMUS_IVAN_MATERIAL_PATH));
    const auto texture =
        std::static_pointer_cast<Fast::Texture>(resourceManager->LoadResource(PLAYABLE_SAMUS_IVAN_TEXTURE_PATH));
    if ((source == nullptr) || (texture == nullptr) || (texture->Type != Fast::TextureType::RGBA32bpp)) {
        return nullptr;
    }

    const f32 degrees = static_cast<f32>(step) * HUE_STEP;
    material.texture.assign(texture->ImageData, texture->ImageData + texture->ImageDataSize);
    for (size_t i = 0; (i + 3) < material.texture.size(); i += 4) {
        RotateHue(material.texture[i], material.texture[i + 1], material.texture[i + 2], degrees);
    }

    material.instructions = source->Instructions;
    for (Gfx& command : material.instructions) {
        const u8 opcode = static_cast<u8>(command.words.w0 >> 24);
        if (opcode == G_SETTIMG_OTR_FILEPATH) {
            command = gsDPSetTextureImage(G_IM_FMT_RGBA, G_IM_SIZ_32b, 1, material.texture.data());
        } else if (opcode == G_SETPRIMCOLOR) {
            u8 r = (command.words.w1 >> 24) & 0xFF;
            u8 g = (command.words.w1 >> 16) & 0xFF;
            u8 b = (command.words.w1 >> 8) & 0xFF;
            RotateHue(r, g, b, degrees);
            command.words.w1 = (static_cast<u32>(r) << 24) | (static_cast<u32>(g) << 16) | (static_cast<u32>(b) << 8) |
                               (command.words.w1 & 0xFF);
        }
    }
    return material.instructions.data();
}

// The hue step that turns Ivan from Navi's idle glow to her current one.
[[nodiscard]] static size_t HueStep(const EnElf& navi) {
    const Color_RGBAf& glow = navi.outerColor;
    if (std::max({ glow.r, glow.g, glow.b }) - std::min({ glow.r, glow.g, glow.b }) < MIN_GLOW_CHROMA) {
        return 0;
    }
    const f32 turn = fmodf(Hue(glow.r, glow.g, glow.b) - IVAN_BASE_HUE + 360.0f, 360.0f);
    return static_cast<size_t>(lroundf(turn / HUE_STEP)) % HUE_STEPS;
}

// Ivan's display list without its material call, so the hue-turned material can be drawn first.
[[nodiscard]] static Gfx* IvanBodyDL() {
    static IvanBody sBody;
    if (sBody.instructions.empty()) {
        sBody.source = std::static_pointer_cast<Fast::DisplayList>(
            Ship::Context::GetRawInstance()->GetResourceManager()->LoadResource(PLAYABLE_SAMUS_IVAN_DL_PATH));
        if (sBody.source == nullptr) {
            return nullptr;
        }
        sBody.instructions = sBody.source->Instructions;
        for (size_t i = 0; i < sBody.instructions.size(); i++) {
            const u8 opcode = static_cast<u8>(sBody.instructions[i].words.w0 >> 24);
            if (opcode == G_DL_OTR_FILEPATH) {
                sBody.instructions[i] = gsDPNoOp();
            } else if ((opcode == G_DL_OTR_HASH) && ((i + 1) < sBody.instructions.size())) {
                sBody.instructions[i] = gsDPNoOp();
                sBody.instructions[++i] = gsDPNoOp();
            }
        }
    }
    return sBody.instructions.data();
}

// Instead of rising out of the hat, Navi starts where she would settle, so Ivan beams in there.
static void PlaceNaviOutOfHat(EnElf& navi, PlayState* play) {
    if (play->csCtx.state != CS_STATE_IDLE) {
        return;
    }
    Vec3f dest;
    if (navi.unk_2A8 == NAVI_OUT_OF_HAT) {
        const Vec3f& hat = GET_PLAYER(play)->bodyPartsPos[PLAYER_BODYPART_HAT];
        navi.unk_2B8 = NAVI_ORBIT_RADIUS;
        dest = { hat.x + (Math_SinS(navi.unk_2AC) * NAVI_ORBIT_RADIUS), hat.y + NAVI_HOVER_HEIGHT,
                 hat.z + (Math_CosS(navi.unk_2AC) * NAVI_ORBIT_RADIUS) };
    } else if ((navi.unk_2A8 == 0) || (navi.unk_2A8 == 1)) {
        dest = play->actorCtx.targetCtx.naviRefPos;
        dest.y += NAVI_HOVER_HEIGHT;
    } else {
        return;
    }
    navi.actor.world.pos = dest;
    navi.actor.velocity = { 0.0f, 0.0f, 0.0f };
    navi.actor.speedXZ = 0.0f;
    Actor_SetScale(&navi.actor, NAVI_SCALE);
}

// Instead of following Navi into the hat, he beams out where he is, and beams back in where she comes out.
static void UpdateIvanTeleport(void* actorPtr) {
    Actor& actor = *static_cast<Actor*>(actorPtr);
    if ((actor.params != FAIRY_NAVI) || (gPlayState == nullptr)) {
        return;
    }
    const bool inHat = NaviInHat(*reinterpret_cast<EnElf*>(&actor));
    const u32 frame = gPlayState->gameplayFrames;
    if ((sTeleport.navi != &actor) || ((sTeleport.frame + 1) != frame)) {
        sTeleport = { &actor, frame, inHat ? 0.0f : 1.0f, inHat, false, actor.world.pos, actor.world.pos };
        return;
    }
    sTeleport.frame = frame;

    EnElf& navi = *reinterpret_cast<EnElf*>(&actor);
    if (inHat && !sTeleport.leaving) {
        sTeleport.leaving = true;
        sTeleport.anchor = sTeleport.lastPos;
    } else if (!inHat) {
        if (sTeleport.leaving) {
            PlaceNaviOutOfHat(navi, gPlayState);
            if (!sTeleport.arrivalSounded && (navi.unk_2C7 == 0)) {
                SamusAudio_Play(SamusSfx::IvanTeleportIn);
            }
        }
        sTeleport.leaving = false;
        sTeleport.lastPos = actor.world.pos;
    }
    sTeleport.arrivalSounded = false;
    const f32 step = 1.0f / TELEPORT_FRAMES;
    sTeleport.presence =
        sTeleport.leaving ? std::max(sTeleport.presence - step, 0.0f) : std::min(sTeleport.presence + step, 1.0f);

    // Her glow would otherwise follow her into the hat; it's drawn after this, so a zero radius hides it.
    if (sTeleport.leaving) {
        Lights_PointGlowSetInfo(&navi.lightInfoGlow, static_cast<s16>(actor.world.pos.x),
                                static_cast<s16>(actor.world.pos.y), static_cast<s16>(actor.world.pos.z), 255, 255, 255,
                                0);
    }
}

// Her sparkles would trail her into the hat.
static void HideSparklesIntoHat(va_list args, bool* should) {
    const EnElf* elf = va_arg(args, EnElf*);
    if ((elf != nullptr) && (&elf->actor == sTeleport.navi) && sTeleport.leaving) {
        *should = false;
    }
}

// Navi follows Samus's head, which circles her body during flips, so in the air she follows a point at the height the
// head had on the ground instead.
static void SteadyNaviOverJumps() {
    if (gPlayState == nullptr) {
        return;
    }
    const Player* player = GET_PLAYER(gPlayState);
    TargetContext& target = gPlayState->actorCtx.targetCtx;
    if (!PlayableSamus_UsesSamusSkeleton(player->skelAnime)) {
        sNaviRefHeight.reset();
        return;
    }
    // Pointing at something, or still moving over to Samus.
    if ((target.arrowPointedActor != nullptr) || (target.unk_40 != 0.0f)) {
        return;
    }
    const Vec3f& feet = player->actor.world.pos;
    if (player->actor.bgCheckFlags & BGCHECKFLAG_GROUND) {
        sNaviRefHeight = target.naviRefPos.y - feet.y;
    } else if (sNaviRefHeight.has_value()) {
        target.naviRefPos = { feet.x, feet.y + *sNaviRefHeight, feet.z };
    }
}

[[nodiscard]] static bool NaviIsTalking() {
    return (gPlayState != nullptr) && (sTeleport.navi != nullptr) &&
           (GET_PLAYER(gPlayState)->talkActor == sTeleport.navi);
}

// Navi's voice lines played as system sounds: her call to C-Up, her lines in text and cutscenes, and her "Listen!" and
// "Hello!" as she starts talking, which share sound IDs with Skull Kid's and Nabooru's laughs.
[[nodiscard]] static std::optional<SamusSfx> NaviVoiceBeep(u16 sfxId) {
    switch (sfxId) {
        case NA_SE_VO_NA_HELLO_0:
            return SamusSfx::IvanWatchOut;
        case NA_SE_VO_NAVY_CALL:
        case NA_SE_VO_NA_HELLO_1:
        case NA_SE_VO_NA_HELLO_2:
            return SamusSfx::IvanHey;
        case NA_SE_VO_NA_HELLO_3:
            return SamusSfx::IvanHello;
        case NA_SE_VO_SK_LAUGH:
            return NaviIsTalking() ? std::optional(SamusSfx::IvanHey) : std::nullopt;
        case NA_SE_VO_NB_LAUGH:
            return NaviIsTalking() ? std::optional(SamusSfx::IvanHello) : std::nullopt;
        default:
            return std::nullopt;
    }
}

std::optional<bool> SamusIvan_ReplaceSfx(u16 sfxId, const Vec3f* pos) {
    if (!CVAR_PLAYABLE_SAMUS_VALUE || !CVAR_PLAYABLE_SAMUS_IVAN_VALUE) {
        return std::nullopt;
    }
    if (pos == &gSfxDefaultPos) {
        if (const std::optional<SamusSfx> beep = NaviVoiceBeep(sfxId)) {
            return !SamusAudio_Play(*beep);
        }
    }
    if ((sTeleport.navi == nullptr) || (pos != &sTeleport.navi->projectedPos)) {
        return std::nullopt;
    }
    if (sfxId == NA_SE_EV_NAVY_VANISH) {
        return !SamusAudio_Play(SamusSfx::IvanTeleportOut);
    }
    // Her dash as she leaves the hat; UpdateIvanTeleport covers the ways out that make no sound.
    if ((sfxId == NA_SE_EV_FAIRY_DASH) && sTeleport.leaving) {
        sTeleport.arrivalSounded = SamusAudio_Play(SamusSfx::IvanTeleportIn);
        return !sTeleport.arrivalSounded;
    }
    switch (sfxId) {
        // Her chime as she dashes or switches targets is silent for Ivan.
        case NA_SE_EV_FAIRY_DASH:
            return false;
        case NA_SE_VO_NAVY_HELLO:
            return !SamusAudio_Play(SamusSfx::IvanHello);
        case NA_SE_VO_NAVY_HEAR:
            return !SamusAudio_Play(SamusSfx::IvanHey);
        case NA_SE_VO_NAVY_ENEMY:
            return !SamusAudio_Play(SamusSfx::IvanWatchOut);
        default:
            return std::nullopt;
    }
}

[[nodiscard]] static f32 Lerp(f32 from, f32 to, f32 t) {
    return from + ((to - from) * t);
}

// Stretching upward keeps his bottom where it was.
static void SetIvanMatrix(const Actor& actor, const Vec3f& pos, f32 scale, f32 width, f32 height) {
    Matrix_Translate(pos.x, pos.y + (IVAN_MODEL_RADIUS * scale * (height - 1.0f)), pos.z, MTXMODE_NEW);
    Matrix_RotateY(static_cast<f32>(BINANG_TO_RAD(actor.shape.rot.y)), MTXMODE_APPLY);
    Matrix_Scale(scale * width, scale * height, scale * width, MTXMODE_APPLY);
}

static void DrawIvanBody(PlayState* play, const Actor& actor, Gfx* material, Gfx* body, const Vec3f& pos, f32 scale,
                         f32 width, f32 height) {
    OPEN_DISPS(play->state.gfxCtx);

    Gfx_SetupDL_25Opa(play->state.gfxCtx);
    // Aims the reflection (texture gen) from the camera at Ivan; otherwise it keeps the last object's and smears.
    POLY_OPA_DISP = SamusReflection_Aim(play, POLY_OPA_DISP, pos);
    SetIvanMatrix(actor, pos, scale, width, height);
    gSPMatrix(POLY_OPA_DISP++, MATRIX_NEWMTX(play->state.gfxCtx), G_MTX_NOPUSH | G_MTX_LOAD | G_MTX_MODELVIEW);
    gSPDisplayList(POLY_OPA_DISP++, material);
    gSPDisplayList(POLY_OPA_DISP++, body);

    CLOSE_DISPS(play->state.gfxCtx);
}

// Farore's Wind's flare, white in the middle and Navi's glow color at the edges, facing the camera.
static void DrawTeleportFlare(PlayState* play, const EnElf& navi, const Vec3f& pos, f32 width, f32 height, f32 alpha) {
    OPEN_DISPS(play->state.gfxCtx);

    const f32 scale = FLARE_RADIUS / FLARE_DL_RADIUS;
    POLY_XLU_DISP = Gfx_SetupDL(POLY_XLU_DISP, 0x19);
    gDPSetPrimColor(POLY_XLU_DISP++, 128, 128, 255, 255, 255, static_cast<u8>(alpha * 255.0f));
    gDPSetEnvColor(POLY_XLU_DISP++, static_cast<u8>(navi.outerColor.r), static_cast<u8>(navi.outerColor.g),
                   static_cast<u8>(navi.outerColor.b), 255);
    Matrix_Translate(pos.x, pos.y + (FLARE_RADIUS * (height - 1.0f) * 0.5f), pos.z, MTXMODE_NEW);
    Matrix_Mult(&play->billboardMtxF, MTXMODE_APPLY);
    Matrix_Scale(scale * width, scale * height, scale, MTXMODE_APPLY);
    gSPMatrix(POLY_XLU_DISP++, MATRIX_NEWMTX(play->state.gfxCtx), G_MTX_NOPUSH | G_MTX_LOAD | G_MTX_MODELVIEW);
    gSPDisplayList(POLY_XLU_DISP++, (Gfx*)gEffFlash1DL);

    CLOSE_DISPS(play->state.gfxCtx);
}

static void DrawIvan(void* actorPtr, bool* result) {
    Actor& actor = *static_cast<Actor*>(actorPtr);
    if ((actor.params != FAIRY_NAVI) || !*result || (gPlayState == nullptr) ||
        (ResourceMgr_FileExists("__OTR__" PLAYABLE_SAMUS_IVAN_DL_PATH) == 0) ||
        (ResourceMgr_FileExists("__OTR__" PLAYABLE_SAMUS_IVAN_MATERIAL_PATH) == 0) ||
        (ResourceMgr_FileExists("__OTR__" PLAYABLE_SAMUS_IVAN_TEXTURE_PATH) == 0)) {
        return;
    }
    *result = false;

    PlayState* play = gPlayState;
    const EnElf& navi = *reinterpret_cast<EnElf*>(&actor);
    const f32 presence = (sTeleport.navi == &actor) ? sTeleport.presence : (NaviInHat(navi) ? 0.0f : 1.0f);
    if ((presence <= 0.0f) || !NaviIsVisible(navi, play)) {
        return;
    }
    Gfx* material = IvanMaterialDL(HueStep(navi));
    Gfx* body = IvanBodyDL();
    if ((material == nullptr) || (body == nullptr)) {
        return;
    }

    if (presence >= 1.0f) {
        const f32 scale = std::max(actor.scale.x, NAVI_SCALE) * IVAN_SCALE_FACTOR;
        DrawIvanBody(play, actor, material, body, actor.world.pos, scale, 1.0f, 1.0f);
        return;
    }

    // Navi shrinks into the hat and grows back out of it; Ivan keeps his size while teleporting.
    const f32 scale = NAVI_SCALE * IVAN_SCALE_FACTOR;
    const Vec3f& pos = sTeleport.leaving ? sTeleport.anchor : actor.world.pos;
    const f32 gone = 1.0f - presence;
    if (gone < SQUEEZE_SHARE) {
        const f32 squeeze = gone / SQUEEZE_SHARE;
        FrameInterpolation_RecordOpenChild(&sTeleport, 0);
        DrawIvanBody(play, actor, material, body, pos, scale, Lerp(1.0f, SQUEEZED_WIDTH, squeeze),
                     Lerp(1.0f, SQUEEZED_HEIGHT, squeeze));
        FrameInterpolation_RecordCloseChild();
    }
    FrameInterpolation_RecordOpenChild(&sTeleport, 1);
    DrawTeleportFlare(play, navi, pos, Lerp(1.0f, FLARE_END_WIDTH, gone), Lerp(1.0f, FLARE_END_HEIGHT, gone),
                      sinf(gone * static_cast<f32>(M_PI)));
    FrameInterpolation_RecordCloseChild();
}

[[nodiscard]] static bool IsLetter(char c) {
    return ((c >= 'a') && (c <= 'z')) || ((c >= 'A') && (c <= 'Z'));
}

// English text calls Navi Ivan; both names are four letters, so lines keep their layout.
static void RenameNavi(uint16_t textId) {
    if ((gSaveContext.language != LANGUAGE_ENG) || (gPlayState == nullptr)) {
        return;
    }
    MessageContext& msgCtx = gPlayState->msgCtx;
    char* text = msgCtx.font.msgBuf;
    const size_t length = msgCtx.font.msgLength;
    for (size_t i = 0; (i + 4) <= length; i++) {
        const bool wordStart = (i == 0) || !IsLetter(text[i - 1]);
        const bool wordEnd = ((i + 4) == length) || !IsLetter(text[i + 4]);
        if (wordStart && wordEnd && (memcmp(text + i, "Navi", 4) == 0)) {
            memcpy(text + i, "Ivan", 4);
        }
    }
}

static void RegisterSamusIvan() {
    const bool ivan = CVAR_PLAYABLE_SAMUS_VALUE && CVAR_PLAYABLE_SAMUS_IVAN_VALUE;
    COND_ID_HOOK(ShouldActorDraw, ACTOR_EN_ELF, ivan, DrawIvan);
    COND_ID_HOOK(OnActorUpdate, ACTOR_EN_ELF, ivan, UpdateIvanTeleport);
    COND_VB_SHOULD(VB_SPAWN_FAIRY_SPARKLES, ivan, { HideSparklesIntoHat(args, should); });
    COND_HOOK(OnPlayerUpdate, CVAR_PLAYABLE_SAMUS_VALUE, SteadyNaviOverJumps);
    COND_HOOK(OnTextLoaded, ivan, RenameNavi);
}

static RegisterShipInitFunc initFunc(RegisterSamusIvan, { CVAR_PLAYABLE_SAMUS_NAME, CVAR_PLAYABLE_SAMUS_IVAN_NAME });
