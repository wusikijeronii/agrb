#pragma once
#include "texture.hpp"

namespace agrb
{
    // RGBA16F atlas with directional albedo, projected microfacet area and incident-light moments.
    AGRB_EXPORT bool allocate_sheen_lut(texture &target, device &device);
}
