#pragma once

extern "C" {
#include "z64.h"
}

// Calls visit on each element's info of a collider, whatever its shape.
template <typename Visit> void SamusColliders_ForEachInfo(Collider& collider, Visit visit) {
    switch (collider.shape) {
        case COLSHAPE_JNTSPH: {
            ColliderJntSph& jntSph = reinterpret_cast<ColliderJntSph&>(collider);
            for (s32 i = 0; (jntSph.elements != nullptr) && (i < jntSph.count); i++) {
                visit(jntSph.elements[i].info);
            }
            break;
        }
        case COLSHAPE_CYLINDER:
            visit(reinterpret_cast<ColliderCylinder&>(collider).info);
            break;
        case COLSHAPE_TRIS: {
            ColliderTris& tris = reinterpret_cast<ColliderTris&>(collider);
            for (s32 i = 0; (tris.elements != nullptr) && (i < tris.count); i++) {
                visit(tris.elements[i].info);
            }
            break;
        }
        case COLSHAPE_QUAD:
            visit(reinterpret_cast<ColliderQuad&>(collider).info);
            break;
        default:
            break;
    }
}
