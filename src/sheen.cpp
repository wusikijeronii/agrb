#include <agrb/sheen.hpp>

namespace agrb
{
    bool allocate_sheen_lut(texture &target, device &device)
    {
        static const unsigned char data[] = {
#include "sheen_lut.inc"
        };
        static_assert(sizeof(data) == 96 * 32 * 8);
        return allocate_texture_mip_chain(target, {96, 32}, 1, vk::Format::eR16G16B16A16Sfloat,
            {reinterpret_cast<const char *>(data), sizeof(data)}, vk::ImageViewType::e2D, device);
    }
}
