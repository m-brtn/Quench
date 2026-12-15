#include <quench/assets/StreamingGrid.h>

#include <quench/core/Assert.h>

#include <glm/geometric.hpp>

#include <algorithm>
#include <cmath>
#include <limits>

namespace quench::assets {

StreamingGrid::StreamingGrid(const Settings& settings) : m_settings(settings) {
    QUENCH_ASSERT(settings.cellsX > 0 && settings.cellsZ > 0 && settings.cellSize > 0.0f,
                  "StreamingGrid needs cells of a positive size");
    QUENCH_ASSERT(settings.keepRadius >= settings.loadRadius, "StreamingGrid: keepRadius below loadRadius");
    m_settings.cellsX = std::max(1, settings.cellsX);
    m_settings.cellsZ = std::max(1, settings.cellsZ);
    m_settings.keepRadius = std::max(settings.keepRadius, settings.loadRadius);
    m_active.assign(std::size_t(m_settings.cellsX) * std::size_t(m_settings.cellsZ), 0);
}

StreamingGrid::Changes StreamingGrid::update(std::span<const glm::vec2> focuses) { return updateCells(focuses, {}); }

StreamingGrid::Changes StreamingGrid::updateAhead(glm::vec2 focus, glm::vec2 velocity, float seconds, float maxLead) {
    const float speed = glm::length(velocity);
    if (!(speed > 0 && seconds > 0 && maxLead > 0) || !std::isfinite(speed)) return update(focus);
    return updateCells({&focus, 1}, velocity * (std::min(speed * seconds, maxLead) / speed));
}

StreamingGrid::Changes StreamingGrid::updateCells(std::span<const glm::vec2> focuses, glm::vec2 lead) {
    const float length2 = glm::dot(lead, lead);
    const auto alongPath = [&](int x, int z, float nearest) {
        if (!(length2 > 0) || nearest <= m_settings.loadRadius) return nearest;
        // Exact segment to rectangle distance. The separating axes are X, Z and the path normal.
        // For disjoint shapes a closest pair includes an endpoint or a rectangle corner.
        const auto start = focuses.front();
        const auto delta = cellCenter(x, z) - start;
        const float h = m_settings.cellSize * 0.5f;
        const glm::vec2 mid = glm::abs(delta - lead * 0.5f);
        const auto reach = glm::abs(lead) * 0.5f + h;
        if (mid.x <= reach.x && mid.y <= reach.y &&
            std::abs(delta.x * lead.y - delta.y * lead.x) <= h * (std::abs(lead.x) + std::abs(lead.y)))
            return 0.f;
        float d = std::min(nearest, distance(x, z, start + lead));
        float best = d * d;
        for (float u : {-h, h})
            for (float v : {-h, h}) {
                const auto corner = delta + glm::vec2(u, v);
                const auto gap = corner - lead * std::clamp(glm::dot(lead, corner) / length2, 0.f, 1.f);
                best = std::min(best, glm::dot(gap, gap));
            }
        return std::sqrt(best);
    };
    Changes changes;
    for (int z = 0; z < m_settings.cellsZ; ++z)
        for (int x = 0; x < m_settings.cellsX; ++x) {
            float nearest = std::numeric_limits<float>::infinity();
            for (glm::vec2 focus : focuses) nearest = std::min(nearest, distance(x, z, focus));
            std::uint8_t& active = m_active[std::size_t(z) * std::size_t(m_settings.cellsX) + std::size_t(x)];
            const float swept = alongPath(x, z, nearest);
            if (!active && swept <= m_settings.loadRadius) {
                active = 1;
                changes.load.push_back({x, z, nearest});
            } else if (active && swept > m_settings.keepRadius) {
                active = 0;
                changes.unload.push_back({x, z, nearest});
            }
        }
    const auto byDistance = [](const Cell& a, const Cell& b) {
        if (a.distance != b.distance) return a.distance < b.distance;
        return a.z != b.z ? a.z < b.z : a.x < b.x;
    };
    std::sort(changes.load.begin(), changes.load.end(), byDistance);
    std::sort(changes.unload.begin(), changes.unload.end(),
              [&](const Cell& a, const Cell& b) { return byDistance(b, a); });
    m_stats.loads += changes.load.size();
    m_stats.unloads += changes.unload.size();
    m_stats.active = m_stats.active + std::uint32_t(changes.load.size()) - std::uint32_t(changes.unload.size());
    return changes;
}

StreamingGrid::Changes StreamingGrid::clear() {
    Changes changes;
    for (int z = 0; z < m_settings.cellsZ; ++z)
        for (int x = 0; x < m_settings.cellsX; ++x) {
            std::uint8_t& active = m_active[std::size_t(z) * std::size_t(m_settings.cellsX) + std::size_t(x)];
            if (!active) continue;
            active = 0;
            changes.unload.push_back({x, z, 0.0f});
        }
    m_stats.unloads += changes.unload.size();
    m_stats.active = 0;
    return changes;
}

bool StreamingGrid::active(int x, int z) const {
    if (x < 0 || z < 0 || x >= m_settings.cellsX || z >= m_settings.cellsZ) return false;
    return m_active[std::size_t(z) * std::size_t(m_settings.cellsX) + std::size_t(x)] != 0;
}

float StreamingGrid::distance(int x, int z, glm::vec2 point) const {
    const glm::vec2 lo = cellMin(x, z);
    const float s = m_settings.cellSize;
    const float dx = std::max({lo.x - point.x, 0.0f, point.x - (lo.x + s)});
    const float dz = std::max({lo.y - point.y, 0.0f, point.y - (lo.y + s)});
    return std::hypot(dx, dz);
}

bool StreamingGrid::cellAt(glm::vec2 point, int& x, int& z) const {
    const float fx = std::floor((point.x - m_settings.origin.x) / m_settings.cellSize);
    const float fz = std::floor((point.y - m_settings.origin.y) / m_settings.cellSize);
    if (fx < 0.0f || fz < 0.0f || fx >= float(m_settings.cellsX) || fz >= float(m_settings.cellsZ)) return false;
    x = int(fx);
    z = int(fz);
    return true;
}

glm::vec2 StreamingGrid::cellMin(int x, int z) const {
    return m_settings.origin + glm::vec2(float(x), float(z)) * m_settings.cellSize;
}

glm::vec2 StreamingGrid::cellCenter(int x, int z) const {
    return cellMin(x, z) + glm::vec2(0.5f * m_settings.cellSize);
}

} // namespace quench::assets
