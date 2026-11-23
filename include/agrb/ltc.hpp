#pragma once
#include "texture.hpp"

namespace agrb
{
    // Heitz et al. GGX fits for LTC integration of polygonal emitters.
    struct ltc_ggx_tables
    {
        texture inverse_matrix{};
        texture amplitude{};

        AGRB_EXPORT bool allocate(device &device);
        AGRB_EXPORT void destroy(device &device);
    };
}
