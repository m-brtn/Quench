#pragma once

#include <cstdint>
#include <vector>

namespace squall {

// The print of an inflatable donut ring: raspberry icing over its top with soft, rounded drips down both sides, thick
// white drizzle across it, sprinkles of many colours (rods and dots) and a crease at each weld, on pastel pink vinyl.
// sRGB RGBA8 texels over the torus's uv: x round the ring, y round its tube from the outer equator over the top. Its
// sizes are in metres on the ring, whose centre line and tube radii it takes.
struct DonutPrint {
    int width = 0;
    int height = 0;
    std::vector<std::uint8_t> pixels; // width * height * 4
};

DonutPrint paintDonut(int width, int height, float ringRadius, float tubeRadius);

} // namespace squall
