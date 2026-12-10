#include "soh/Enhancements/ExtraModes/PlayableSamus/SamusReflection.h"
#include "soh/frame_interpolation.h"

extern "C" {
#include "z64.h"
#include "functions.h"
}

Gfx* SamusReflection_Aim(PlayState* play, Gfx* gfx, const Vec3f& pos) {
    static Mtx sView;
    Hilite hilite;
    auto* lookAt = static_cast<LookAt*>(Graph_Alloc(play->state.gfxCtx, sizeof(LookAt)));
    Vec3f object = pos;
    Vec3f eye = play->view.eye;
    Vec3f lightDir = { static_cast<f32>(play->envCtx.dirLight1.params.dir.x),
                       static_cast<f32>(play->envCtx.dirLight1.params.dir.y),
                       static_cast<f32>(play->envCtx.dirLight1.params.dir.z) };
    const f32 eyeX = ((eye.x == object.x) && (eye.z == object.z)) ? eye.x + 0.001f : eye.x;

    guLookAtHilite(&sView, lookAt, &hilite, eyeX, eye.y, eye.z, object.x, object.y, object.z, 0.0f, 1.0f, 0.0f,
                   lightDir.x, lightDir.y, lightDir.z, lightDir.x, lightDir.y, lightDir.z, 0x10, 0x10);
    gSPLookAt(gfx++, lookAt);
    FrameInterpolation_RecordLookAt(lookAt, &object, &eye, &lightDir);
    return gfx;
}
