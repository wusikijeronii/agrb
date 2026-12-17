#include <agrb/photometric_profile.hpp>
#include <agrb/preview_gi.hpp>
#include <cmath>
#include <iostream>
#include <stdexcept>

namespace
{
    using vec = amal::vec3;
    struct aperture
    {
        std::vector<agrb::diffuse_vertex> vertices;
        std::vector<agrb::diffuse_triangle> triangles;

        void rectangle(float x, float y0, float y1, float z0, float z1, vec rho)
        {
            const auto n = static_cast<unsigned>(vertices.size());
            for (auto p : {vec{x, y0, z0}, vec{x, y1, z0}, vec{x, y1, z1}, vec{x, y0, z1}}) vertices.push_back({p, {1, 0, 0}});
            triangles.push_back({{n, n + 1, n + 2}, rho});
            triangles.push_back({{n, n + 2, n + 3}, rho});
        }

        agrb::preview_gi_grid grid(agrb::diffuse_gi_quality quality) const
        {
            // Same resolution deliberately isolates triangle visibility from grid resolution.
            agrb::preview_gi_grid g({0, -1.5f, -1.5f}, {3, 1.5f, 1.5f}, 16, quality);
            for (const auto &t : triangles)
                g.add_triangle(vertices[t.vertices[0]], vertices[t.vertices[1]], vertices[t.vertices[2]],
                               t.reflectance);
            return g;
        }
    };
} // namespace

void test_fast_gi()
{
    aperture scene;
    scene.rectangle(0, -.045f, .045f, -.045f, .045f, vec{.8f, 0, 0});
    scene.rectangle(1, -1, -.055f, -1, 1, vec{0});
    scene.rectangle(1, .055f, 1, -1, 1, vec{0});
    const agrb::diffuse_vertex receiver{{2, 0, 0}, {-1, 0, 0}};
    scene.vertices.push_back(receiver);
    const agrb::diffuse_light light{{.5f, 0, 0}, vec{1}, false};
    auto illumination = std::span(&light, 1);
    const float reference = agrb::bake_diffuse_bounce(scene.vertices, scene.triangles, illumination, 512).back().x;
    auto preview = scene.grid(agrb::diffuse_gi_quality::preview);
    auto fast = scene.grid(agrb::diffuse_gi_quality::fast);
    preview.bake(illumination);
    fast.bake(illumination);
    const auto result = [&](const agrb::preview_gi_grid &field) {
        return field.sample(receiver.position, receiver.normal);
    };
    const auto baseline = result(preview), open = result(fast);
    if (!(reference > 0 && std::abs(open.x - reference) < .3f * reference &&
          std::abs(open.x - reference) < .5f * std::abs(baseline.x - reference) && open.y == 0 && open.z == 0))
        throw std::runtime_error(
            "Exact triangle visibility did not recover the reference light through a subcell aperture");
    std::vector<agrb::diffuse_light> many(320, light);
    for (auto &source : many) source.intensity *= 1.f / many.size();
    fast.bake(many);
    if (std::abs(result(fast).x - open.x) > 1e-4f * open.x)
        throw std::runtime_error("Large light list was truncated during GI bake");
    auto stronger = light;
    stronger.intensity *= 2.f;
    fast.bake(std::span(&stronger, 1));
    if (std::abs(result(fast).x - 2 * open.x) > 1e-5f * open.x)
        throw std::runtime_error("Cached visibility did not preserve linear relighting");
    auto measure = [&](const agrb::diffuse_light &source) {
        fast.bake(std::span(&source, 1));
        return result(fast).x / open.x;
    };
    auto finite = light;
    finite.range = .45f;
    if (measure(finite) != 0.f) throw std::runtime_error("Light leaked beyond its range");
    finite.range = 1.f;
    if (std::abs(measure(finite) - .9375f * .9375f) > .005f)
        throw std::runtime_error("Point range attenuation differs from direct PBR");
    auto spot = light;
    spot.shape = agrb::diffuse_light_shape::spot;
    spot.direction = {-1, 0, 0};
    spot.inner_cos = .95f;
    spot.outer_cos = .8f;
    if (std::abs(measure(spot) - 1.f) > 1e-4f) throw std::runtime_error("Spot axis lost peak intensity");
    spot.position_or_direction.x = 1.f;
    if (std::abs(measure(spot) - .25f) > .002f)
        throw std::runtime_error("Spot illumination did not obey inverse square falloff");
    spot.position_or_direction = light.position_or_direction;
    spot.direction = {0, 1, 0};
    if (measure(spot) != 0) throw std::runtime_error("A donor outside the cone received spot light");
    spot.direction = {-.875f, .48412292f, 0};
    if (std::abs(measure(spot) - .25f) > .005f) throw std::runtime_error("Spot penumbra differs from direct PBR");
    auto ies = light;
    auto profile =
        agrb::photometric_profile::from_absolute_samples({0, 90, 180}, {0, 180}, {5, 5, 5, 0, 0, 0}, 1.f, 1.f);
    if (!profile) throw std::runtime_error("Invalid test photometry");
    ies.ies_profile = std::make_shared<agrb::photometric_profile>(std::move(*profile));
    ies.direction = {0, 1, 0};
    ies.reference_axis = {-1, 0, 0};
    if (std::abs(measure(ies) - 5.f) > .005f) throw std::runtime_error("IES peak was not absolute candela");
    ies.reference_axis = {1, 0, 0};
    if (measure(ies) > .005f) throw std::runtime_error("Rotating C0 did not rotate the bounced-light distribution");
    ies.ies_radius = 0.3f;
    const float spill = measure(ies);
    ies.ies_radius = 0.1f;
    if (!(spill > measure(ies) && measure(ies) > 0.f && spill < 2.5f))
        throw std::runtime_error("IES angular spread should increase with emitter radius");
    auto area = light;
    area.shape = agrb::diffuse_light_shape::rectangle;
    area.half_axis_u = {0, 0, .02f};
    area.half_axis_v = {0, .02f, 0};
    const float emitted = measure(area);
    if (std::abs(emitted - .0016f) > .00002f) throw std::runtime_error("Far-field rectangle did not scale by its area");
    area.half_axis_u *= 2.f;
    if (std::abs(measure(area) / emitted - 2.f) > .03f)
        throw std::runtime_error("Rectangle dimension did not change GI power");
    area.intensity *= 2.f;
    if (std::abs(measure(area) / emitted - 4.f) > .06f)
        throw std::runtime_error("Rectangle luminance did not change GI power");
    area.half_axis_u = -area.half_axis_u;
    if (measure(area) != 0) throw std::runtime_error("Rectangle emitted indirect light on its back side");
    area.intensity = light.intensity;
    area.half_axis_u = {0, 0, .7f};
    area.half_axis_v = {0, .6f, 0};
    double dense = 0;
    constexpr int steps = 128;
    for (int i = 0; i < steps; ++i)
        for (int j = 0; j < steps; ++j)
        {
            const double y = ((i + .5) / steps - .5) * 1.2;
            const double z = ((j + .5) / steps - .5) * 1.4;
            const double d2 = .25 + y * y + z * z;
            dense += .25 / (d2 * d2) * (1.2 * 1.4 / (steps * steps));
        }
    if (std::abs(measure(area) - float(dense * .25)) > .002f)
        throw std::runtime_error("Nearby rectangle disagrees with dense independent integration");
    // A cached solve after editing one source must match a cold solve with
    // the same ordered lights, including when a different source takes its slot.
    std::array mixed{light, area, spot};
    fast.bake(mixed);
    auto check_relight = [&] {
        auto cold = scene.grid(agrb::diffuse_gi_quality::fast);
        cold.bake(mixed);
        fast.bake(mixed);
        if (cold.data() != fast.data()) throw std::runtime_error("Stale Fast GI after a local light edit");
    };
    mixed[0].position_or_direction.x += .3f;
    check_relight();
    mixed[1].intensity = {0, 0, 0};
    check_relight();
    std::swap(mixed[1], mixed[2]);
    check_relight();
    mixed = {light, area, spot};
    check_relight();
    fast.bake(illumination);
    // Add an opaque triangle pair after a successful solve; all previously visible segments must be invalidated.
    const size_t old = scene.triangles.size();
    scene.rectangle(1, -.055f, .055f, -1, 1, vec{0});
    for (size_t i = old; i < scene.triangles.size(); ++i)
    {
        const auto &t = scene.triangles[i];
        fast.add_triangle(scene.vertices[t.vertices[0]], scene.vertices[t.vertices[1]], scene.vertices[t.vertices[2]],
                          t.reflectance);
    }
    fast.bake(illumination);
    if (result(fast).x > .001f * open.x) throw std::runtime_error("Fast GI leaked through the closed aperture");
}
#ifndef PROCESS_UNITTEST
int main()
{
    try
    {
        test_fast_gi();
    }
    catch (const std::exception &e)
    {
        std::cerr << e.what() << '\n';
        return 1;
    }
}
#endif
