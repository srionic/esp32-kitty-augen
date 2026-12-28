// The drawn cat head: outlines from head_geometry.h, materials and mirror
// mosaic rendered in software, so it is sharp at any size and reacts to light.
#pragma once

#include <stdint.h>

// Fills an opaque w*h ARGB image including the background. A head coordinate p
// ends up at pixel (ox + scale * p.x, oy + scale * p.y). `light` is the linear
// room light, 1 = lit room.
void head_art_render(uint32_t* argb, int w, int h, float scale, float ox, float oy,
                     float light);
