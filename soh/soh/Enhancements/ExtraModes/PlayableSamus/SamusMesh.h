#pragma once

#include <array>
#include <vector>

extern "C" {
#include "z64.h"
}

struct SamusMesh {
    std::vector<Vec3f> points;
    std::vector<std::array<size_t, 3>> triangles;
};

// The distinct positions and the triangles a display list draws, following its calls.
[[nodiscard]] SamusMesh SamusMesh_Read(const Gfx* dl);
