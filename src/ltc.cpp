#include <agrb/ltc.hpp>

namespace agrb
{
    static const unsigned char matrix_data[] = {
#include <agrb/detail/ltc_1.inc>
    };
    static const unsigned char amplitude_data[] = {
#include <agrb/detail/ltc_2.inc>
    };

    bool ltc_ggx_tables::allocate(device &device)
    {
        if (inverse_matrix.image || amplitude.image) return false;
        auto upload = [&](texture &target, const unsigned char (&bytes)[64 * 64 * 8]) {
            return allocate_texture_mip_chain(target, {64, 64}, 1, vk::Format::eR16G16B16A16Sfloat,
                {reinterpret_cast<const char *>(bytes), sizeof(bytes)}, vk::ImageViewType::e2D, device);
        };
        if (upload(inverse_matrix, matrix_data) && upload(amplitude, amplitude_data)) return true;
        destroy(device);
        return false;
    }

    void ltc_ggx_tables::destroy(device &device)
    {
        destroy_texture(inverse_matrix, device);
        destroy_texture(amplitude, device);
        *this = {};
    }
}
