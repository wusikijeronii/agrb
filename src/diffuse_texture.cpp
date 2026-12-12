#include <agrb/diffuse_texture.hpp>
#include <amal/half.hpp>
#include <bit>
#include <cmath>

namespace agrb
{
    namespace
    {
        using vec = amal::vec3;
        constexpr unsigned limit = 64;
        const auto srgb_lut = [] {
            std::array<float, 256> result{};
            for (unsigned i = 0; i < result.size(); ++i)
            {
                const float raw = i / 255.f;
                result[i] = raw <= .04045f ? raw / 12.92f : std::pow((raw + .055f) / 1.055f, 2.4f);
            }
            return result;
        }();

        vec read_linear(const void *pixels, size_t offset, VkFormat format)
        {
            vec result;
            for (unsigned k = 0; k < 3; ++k)
            {
                const size_t i = offset + k;
                switch (format)
                {
                    case VK_FORMAT_R16G16B16A16_UNORM:
                        result[k] = static_cast<const uint16_t *>(pixels)[i] / 65535.f;
                        break;
                    case VK_FORMAT_R16G16B16A16_SFLOAT:
                        result[k] = amal::half(static_cast<const uint16_t *>(pixels)[i]);
                        break;
                    case VK_FORMAT_R32G32B32A32_SFLOAT:
                        result[k] = static_cast<const float *>(pixels)[i];
                        break;
                    default:
                        result[k] = static_cast<const uint8_t *>(pixels)[i] / 255.f;
                        break;
                }
                if (!std::isfinite(result[k])) result[k] = 0;
            }
            return result;
        }

        vec lerp(vec a, vec b, float t) { return a * (1 - t) + b * t; }
    } // namespace

    diffuse_texture::diffuse_texture(const void *rgba, unsigned width, unsigned height, VkFormat format)
    {
        const bool encoded = format == VK_FORMAT_R8G8B8A8_SRGB || format == VK_FORMAT_R8G8B8A8_UNORM;
        if (!rgba || !width || !height ||
            (!encoded && format != VK_FORMAT_R16G16B16A16_SFLOAT && format != VK_FORMAT_R16G16B16A16_UNORM &&
             format != VK_FORMAT_R32G32B32A32_SFLOAT))
            return;
        // Powers of two admit an exact 2x2 mip reduction all the way to the global mean.
        level top{std::bit_floor(std::min(width, limit)), std::bit_floor(std::min(height, limit)), {}, {}};
        top.linear.resize(top.width * top.height);
        if (encoded) top.srgb.resize(top.linear.size());
        for (unsigned y = 0; y < top.height; ++y)
            for (unsigned x = 0; x < top.width; ++x)
            {
                const double x0 = double(x) * width / top.width, x1 = double(x + 1) * width / top.width;
                const double y0 = double(y) * height / top.height, y1 = double(y + 1) * height / top.height;
                const double inv_area = 1 / ((x1 - x0) * (y1 - y0));
                amal::dvec3 raw{0}, color{0};
                for (unsigned j = unsigned(y0); j < std::ceil(y1); ++j)
                    for (unsigned i = unsigned(x0); i < std::ceil(x1); ++i)
                    {
                        const double weight = (std::min(x1, i + 1.) - std::max(x0, double(i))) *
                                              (std::min(y1, j + 1.) - std::max(y0, double(j))) * inv_area;
                        const size_t offset = 4 * (size_t(j) * width + i);
                        raw += amal::dvec3(read_linear(rgba, offset, format)) * weight;
                        if (encoded)
                        {
                            auto p = static_cast<const uint8_t *>(rgba) + offset;
                            color += amal::dvec3{srgb_lut[p[0]], srgb_lut[p[1]], srgb_lut[p[2]]} * weight;
                        }
                    }
                const size_t k = y * top.width + x;
                top.linear[k] = vec(raw);
                if (encoded) top.srgb[k] = vec(color);
            }
        _levels.push_back(std::move(top));
        while (_levels.back().width > 1 || _levels.back().height > 1)
        {
            const auto &src = _levels.back();
            level dst{std::max(1u, src.width / 2), std::max(1u, src.height / 2), {}, {}};
            auto reduce = [&](const std::vector<vec> &input, std::vector<vec> &output) {
                if (input.empty()) return;
                output.reserve(dst.width * dst.height);
                for (unsigned y = 0; y < dst.height; ++y)
                    for (unsigned x = 0; x < dst.width; ++x)
                    {
                        const unsigned a = 2 * y * src.width + 2 * x, dx = unsigned(src.width > 1);
                        const unsigned dy = src.height > 1 ? src.width : 0;
                        output.push_back((input[a] + input[a + dx] + input[a + dy] + input[a + dx + dy]) * .25f);
                    }
            };
            reduce(src.linear, dst.linear);
            reduce(src.srgb, dst.srgb);
            _levels.push_back(std::move(dst));
        }
    }

    amal::vec3 diffuse_texture::level::bilinear(amal::vec2 uv, bool color) const
    {
        const float x = (uv.x - std::floor(uv.x)) * width - .5f, y = (uv.y - std::floor(uv.y)) * height - .5f;
        const int i = int(std::floor(x)), j = int(std::floor(y));
        const auto &src = color && !srgb.empty() ? srgb : linear;
        auto at = [&](int u, int v) { return src[(unsigned(v) & (height - 1)) * width + (unsigned(u) & (width - 1))]; };
        return lerp(lerp(at(i, j), at(i + 1, j), x - i), lerp(at(i, j + 1), at(i + 1, j + 1), x - i), y - j);
    }

    amal::vec3 diffuse_texture::sample(amal::vec2 uv, amal::vec2 footprint, bool color) const
    {
        if (_levels.empty() || !std::isfinite(uv.x) || !std::isfinite(uv.y)) return vec{0};
        const auto &top = _levels.front();
        const float span = std::max({1.f, footprint.x * top.width, footprint.y * top.height});
        const float lod = std::min(std::log2(span), float(_levels.size() - 1));
        const auto lo = size_t(lod);
        return lerp(_levels[lo].bilinear(uv, color), _levels[std::min(lo + 1, _levels.size() - 1)].bilinear(uv, color),
                    lod - float(lo));
    }
} // namespace agrb
