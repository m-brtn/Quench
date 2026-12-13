#pragma once

// The headland light. Metres above the rock platform, with the origin on the tower axis.
// Keep the ironwork, glazing and optic separate so the lamp is visible through the panes.
#include "BoatBuilder.h"

namespace demo {
struct LightStation : BoatBuilder {
    Mesh wall, fittings, glass, lens, shaft;
    static constexpr float focus = 20.51f;
    static constexpr float turn = 12.f;
    static constexpr V up{0, 1, 0}, lime{0.69f, 0.657f, 0.568f}, oxide{0.418f, 0.047f, 0.024f};
    static constexpr V iron{0.041f, 0.053f, 0.056f}, brass{0.34f, 0.192f, 0.068f}, stone{0.344f, 0.303f, 0.245f};
    static constexpr V copper{0.066f, 0.138f, 0.124f}, blue{0.021f, 0.054f, 0.068f};
    static V dir(float a) { return {std::cos(a), 0, std::sin(a)}; }
    static float radius(float y) { return 3.28f - 0.067f * y; }

    static void skin(Mesh& dst, V tint, float h, float r, float y, float end, int n = 72) {
        patch(dst, tint, 1, n,
              [=](float t, float v) { return up * glm::mix(h, y, t) + dir(2 * pi * v) * glm::mix(r, end, t); });
    }
    static void course(Mesh& dst, V tint, float h, float r, float y, float end) {
        skin(dst, tint, h, r, y, end);
        skin(dst, tint, h, 0.001f, h, r);
        skin(dst, tint, y, end, y, 0.001f);
    }
    void bead(float y, float r, float gauge, V tint) {
        tube(fittings, tint, gauge, 64, [=](float t) { return up * y + dir(2 * pi * t) * r; });
    }
    void rod(V a, V b, float r, V tint) {
        const V axis = glm::normalize(b - a);
        const V u = glm::normalize(glm::cross(axis, std::abs(axis.y) < 0.95f ? up : V(1, 0, 0)));
        const V v = glm::cross(u, axis);
        patch(fittings, tint, 1, 7, [=](float t, float s) {
            return glm::mix(a, b, t) + r * (u * std::cos(s * 2 * pi) + v * std::sin(s * 2 * pi));
        });
    }
    static void facePart(Mesh& mesh, V centre, V half, float a, V tint) {
        const V out = dir(a), across = dir(a + 0.5f * pi);
        const auto first = mesh.vertices.size();
        solid(mesh, V(0), half, tint);
        for (auto k = first; k < mesh.vertices.size(); ++k) {
            auto& v = mesh.vertices[k];
            const auto rotate = [&](V p) { return across * p.x + up * p.y - out * p.z; };
            v.position = centre + rotate(v.position);
            v.normal = rotate(v.normal);
            v.tangent = glm::vec4(rotate(V(v.tangent)), 1);
        }
    }

    // Leave an arc out of each storey and close the opening with deep jambs, a divided
    // sash and a projecting drip sill. The tower itself never crosses a window.
    void opening(float lo, float hi, float a, V paint, bool entry = false) {
        const float h = (hi + lo) * 0.5f, r = radius(h), w = entry ? 0.74f : 0.412f;
        const float span = std::asin(w / r);
        const V f = dir(a), right = dir(a + pi * 0.5f);
        patch(wall, paint, 1, 80, [&](float t, float v) {
            const float y = glm::mix(lo, hi, t);
            return up * y + dir(a + span + v * (2 * pi - 2 * span)) * radius(y);
        });
        auto local = [&](float x, float y, float z) { return right * x + up * y + f * (r + z); };
        const float half = (hi - lo) * 0.5f;
        for (float s : {-1.f, 1.f}) {
            facePart(wall, local(s * (w + 0.085f), h, -0.105f), {0.129f, half + 0.041f, 0.271f}, a, lime * 0.85f);
            facePart(fittings, local(s * (w - 0.085f), h, -0.148f), {0.047f, half, 0.089f}, a, iron);
        }
        facePart(wall, local(0, lo - 0.034f, -0.04f), {w + 0.29f, 0.086f, 0.381f}, a, stone);
        facePart(wall, local(0, hi + 0.035f, -0.103f), {w + 0.245f, 0.108f, 0.296f}, a, lime);
        facePart(wall, local(0, hi + 0.179f, 0.092f), {w + 0.298f, 0.052f, 0.162f}, a, stone);
        facePart(fittings, local(0, h, -0.248f), {w, half, 0.031f}, a, entry ? copper : blue);
        if (entry) {
            for (int j = -4; j <= 4; ++j)
                facePart(fittings, local(j * 0.133f, h, -0.198f), {0.062f, half - 0.071f, 0.021f}, a, copper * 0.86f);
            for (float y : {lo + 0.21f, hi - 0.25f})
                facePart(fittings, local(0, y, -0.162f), {0.62f, 0.043f, 0.02f}, a, iron);
            facePart(fittings, local(0.47f, h, -0.142f), {0.038f, 0.132f, 0.061f}, a, brass);
        } else {
            for (float y : {lo + 0.09f, h, hi - 0.09f})
                facePart(fittings, local(0, y, -0.143f), {w - 0.055f, 0.029f, 0.049f}, a, lime * 0.73f);
            facePart(fittings, local(0, h, -0.139f), {0.021f, half - 0.07f, 0.05f}, a, lime * 0.73f);
        }
    }
    void tower() {
        course(wall, stone * 0.51f, -1.7f, 3.98f, 0.38f, 3.76f);
        course(wall, stone, 0.38f, 3.79f, 0.66f, 3.45f);
        course(wall, lime, 0.66f, 3.45f, 0.72f, radius(0.72f));
        for (int i = 0; i < 5; ++i)
            solid(wall, {0, 0.08f + 0.145f * i, -4.39f + i * 0.31f}, {1.09f, 0.09f, 0.31f}, stone);
        const float front = -0.5f * pi;
        opening(0.72f, 3.1f, front, lime, true);
        const auto band = [&](float y, float h, V color) { skin(wall, color, y, radius(y), h, radius(h), 96); };
        band(3.1f, 4.14f, lime);
        opening(4.14f, 5.63f, front - 0.25f, lime);
        band(5.63f, 6.51f, lime);
        band(6.51f, 8.05f, oxide);
        opening(8.05f, 9.54f, front + 0.32f, oxide);
        band(9.54f, 11.44f, oxide);
        band(11.44f, 12.12f, lime);
        opening(12.12f, 13.61f, front - 0.25f, lime);
        band(13.61f, 15.46f, lime);
        opening(15.46f, 16.76f, front + 0.32f, lime);
        band(16.76f, 17.42f, lime);
        // Rain leader strapped to the taper, with offsets at both ends.
        const V drain = dir(-2.87f);
        auto at = [&](float y) { return up * y + drain * (radius(y) + 0.089f); };
        rod(at(0.77f), at(17.71f), 0.062f, copper);
        for (float y = 1.1f; y < 17.5f; y += 1.96f) rod(at(y), at(y + 0.13f), 0.087f, iron);
        rod(at(0.77f), at(0.61f) + drain * 0.49f, 0.067f, copper);
        // Corbelled cornice under the cast iron walk.
        course(wall, stone, 17.31f, 2.196f, 17.48f, 2.37f);
        course(wall, lime, 17.48f, 2.33f, 18.19f, 2.67f);
        course(fittings, iron, 18.19f, 3.31f, 18.46f, 3.31f);
        bead(18.23f, 3.314f, 0.043f, iron * 1.52f);
        bead(18.46f, 3.296f, 0.053f, iron);
        for (int j = 0; j < 24; ++j) {
            const float a = 2 * pi * j / 24;
            const V out = dir(a);
            const auto rim = [&](float y, float r) { return y * up + r * out; };
            if (j % 2 == 0) {
                rod(rim(17.06f, 2.11f), rim(18.22f, 3.13f), 0.073f, iron);
                rod(rim(17.72f, 2.61f), rim(18.21f, 2.67f), 0.048f, iron);
                facePart(fittings, rim(17.13f, 2.152f), {0.141f, 0.158f, 0.061f}, a, iron);
            }
            rod(rim(18.45f, 3.18f), rim(19.62f, 3.18f), 0.036f, iron);
            rod(rim(18.45f, 3.18f), rim(18.59f, 3.18f), 0.072f, iron);
            facePart(fittings, rim(18.35f, 3.315f), V(0.032f), a, brass * 0.43f);
        }
        for (float y : {18.66f, 19.01f, 19.31f, 19.61f}) bead(y, 3.18f, y > 19.5f ? 0.048f : 0.021f, iron);
    }
    void lantern() {
        course(fittings, iron, 18.46f, 2.03f, 18.66f, 2.03f);
        course(fittings, oxide * 0.68f, 18.66f, 1.93f, 19.34f, 1.93f);
        course(fittings, iron, 19.33f, 2.01f, 19.49f, 2.01f);
        course(fittings, iron, 21.59f, 2.076f, 21.76f, 2.076f);
        const float step = 2 * pi / 16;
        for (int j = 0; j < 16; ++j) {
            const float a = j * step;
            const V p = dir(a) * 1.862f, q = dir(a + step) * 1.862f;
            patch(glass, blue, 1, 1, [&](float t, float v) { return glm::mix(p, q, v) + up * (19.48f + 2.12f * t); });
            facePart(fittings, p + up * 20.52f, {0.038f, 1.13f, 0.067f}, a, iron);
            facePart(fittings, p + up * 19.02f, {0.028f, 0.365f, 0.101f}, a, iron);
            for (float y : {19.78f, 21.31f}) rod(p + up * y, q + up * y, 0.019f, iron);
            if (j % 2 == 0) {
                rod(p + up * 19.49f, q + up * 21.59f, 0.014f, brass * 0.61f);
                rod(q + up * 19.49f, p + up * 21.59f, 0.014f, brass * 0.61f);
            }
            // Standing seams follow the curved, weathered sheet metal dome.
            tube(fittings, copper * 1.35f, 0.023f, 10, [&](float t) { return dome(t, a); }, dir(a + pi * 0.5f));
        }
        patch(fittings, copper, 16, 80, [&](float t, float v) { return dome(t, 2 * pi * v); });
        bead(21.79f, 2.21f, 0.061f, iron);
        course(fittings, iron, 21.74f, 2.21f, 21.79f, 2.21f);
        course(fittings, copper, 23.21f, 0.395f, 23.67f, 0.373f);
        for (int j = 0; j < 5; ++j) bead(23.29f + 0.078f * j, 0.392f, 0.029f, iron);
        course(fittings, copper, 23.67f, 0.493f, 23.99f, 0.071f);
        rod(up * 23.87f, up * 25.03f, 0.041f, iron);
        course(fittings, brass, 24.01f, 0.149f, 24.22f, 0.099f);
        rod(up * 24.52f + V(-0.74f, 0, 0), up * 24.52f + V(0.81f, 0, 0), 0.023f, brass);
        solid(fittings, {0.582f, 24.53f, 0}, {0.216f, 0.124f, 0.019f}, copper);
        for (float s : {-1.f, 1.f}) rod({-0.79f, 24.52f, 0}, {-0.5f, 24.52f + s * 0.144f, 0}, 0.03f, brass);
        // An annular drum lens around the light source. Ring facets catch the sky even by day.
        course(fittings, iron, 19.47f, 0.44f, 19.76f, 0.29f);
        for (float s : {-1.f, 1.f}) {
            const float h = focus + s * 0.79f;
            course(fittings, brass, h - 0.041f, 0.57f, h + 0.041f, 0.57f);
        }
        for (int j = -9; j <= 9; ++j) {
            const float h = focus + 0.079f * j;
            const float r = 0.547f - 0.0015f * j * j;
            skin(lens, blue, h - 0.04f, r - 0.066f, h, r, 48);
            skin(lens, blue, h, r, h + 0.04f, r - 0.066f, 48);
        }
        for (int j = 0; j < 6; ++j) {
            const V p = dir(j * pi / 3) * 0.542f;
            rod(p + up * 19.71f, p + up * 21.32f, 0.017f, brass);
        }
        // A single front surface enclosing the illuminated mist. Local +X is the optical axis.
        patch(shaft, V(1), 1, 32, [](float t, float v) {
            const float x = 1.98f + t * 144.f;
            return V(x, focus, 0) +
                   (up * std::cos(v * 2 * pi) - V(0, 0, 1) * std::sin(v * 2 * pi)) * (0.62f + x * 0.059f);
        });
    }
    static V dome(float t, float a) {
        return up * (21.79f + 1.47f * t) + dir(a) * (2.21f - 1.855f * t + 0.396f * std::sin(pi * t));
    }
    LightStation() {
        tower();
        lantern();
        for (auto* mesh : {&wall, &fittings, &glass, &lens, &shaft})
            for (auto& v : mesh->vertices) v.uv = {v.position.x, v.position.y};
    }
};
} // namespace demo
