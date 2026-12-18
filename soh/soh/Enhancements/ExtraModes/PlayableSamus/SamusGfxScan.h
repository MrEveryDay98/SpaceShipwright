#pragma once

#include <functional>

#include <libultraship/libultra/gbi.h>
#include <libultraship/libultra/types.h>

// Visits every vertex a loaded display list (and the lists it calls) loads, with the matrix segment it's drawn under.
void SamusGfxScan_ForEachVertex(const Gfx* gfx, const std::function<void(u8 matrixSegment, const Vtx& vtx)>& visit);
