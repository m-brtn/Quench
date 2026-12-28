#include <quench/weather/Weather.h>

#include <glm/common.hpp>
#include <glm/geometric.hpp>

#include <algorithm>
#include <atomic>
#include <cmath>

namespace quench::weather {

namespace {

// Versions of the remembered wetness, unique across every Weather (a renderer that is given another one uploads its
// grid even when the two have changed as often).
std::atomic<std::uint64_t> g_wetVersions{0};

std::uint64_t nextWetVersion() { return g_wetVersions.fetch_add(1, std::memory_order_relaxed) + 1; }

glm::vec2 unitOr(glm::vec2 v, glm::vec2 fallback) {
    const float len = glm::length(v);
    return len > 1e-6f ? v / len : fallback;
}

Sample toSample(glm::vec4 v) { return {v.x, v.y, v.z, v.w}; }

// A per-cell phase of the evolution, so two cells never have the same lobes. From QUENCH_CELL_HEAP on it asks for a
// heap of the cell's own, for 1024 numbers a different one each.
float cellPhase(CellId id, std::uint32_t shape) {
    const std::uint32_t lobes = (id + 23u * (shape % 64u)) % 64u + 64u * (shape / 64u % 16u);
    return float(lobes) * 7.31f + (shape > 0 ? QUENCH_CELL_HEAP : 0.0f);
}

// The wetness estimate: steps over the weather's past, as far back as soaked ground and full puddles take to dry
// after wetting (at most two hours).
constexpr int kEstimateSteps = 48;

glm::vec2 gridOrigin(glm::vec2 focus) {
    const float cell = Weather::kWetnessCell;
    return glm::floor(focus / cell) * cell - float(Weather::kWetnessGrid / 2) * cell;
}

} // namespace

float typeValue(CloudType type) { return float(type) / 3.0f; }

CloudType nearestType(float value) {
    return CloudType(std::clamp(int(std::lround(std::clamp(value, 0.0f, 1.0f) * 3.0f)), 0, 3));
}

Weather::Weather(const Settings& settings) : m_settings(settings) {
    refresh();
    m_wetOrigin = gridOrigin(m_wetFocus);
    m_wetCells.resize(std::size_t(kWetnessGrid) * kWetnessGrid);
    estimateGrid();
}

void Weather::setSettings(const Settings& settings) {
    m_settings = settings;
    refresh();
    m_fallStale = true;
}

void Weather::update(double dt) {
    if (m_fallStale) refreshFall();
    if (!(dt > 0.0)) return;
    m_time += dt;
    const glm::vec2 dir = unitOr(m_settings.wind.direction, {1.0f, 0.0f});
    m_airOffset += dir * float(double(m_settings.wind.speed) * dt);
    m_evolution += dt * double(std::max(m_settings.evolution, 0.0f)) / kEvolutionPeriod;
    refresh();
    m_wetPending += dt;
    if (m_wetPending < kWetnessStep) return;
    const float cell = kWetnessCell;
    for (int z = 0; z < kWetnessGrid; ++z)
        for (int x = 0; x < kWetnessGrid; ++x) {
            WetnessCell& c = m_wetCells[std::size_t(z * kWetnessGrid + x)];
            const glm::vec2 at = m_wetOrigin + glm::vec2((float(x) + 0.5f) * cell, (float(z) + 0.5f) * cell);
            c.precipitation = sample(at).precipitation;
            c.snowShare = shader::quenchWeatherSnow(m_uniforms, at, 0.0f);
            c.wetness = wetted(c.wetness, c.precipitation, c.snowShare, m_wetPending);
        }
    m_wetPending = 0.0;
    m_wetVersion = nextWetVersion();
}

void Weather::refreshFall() {
    for (int z = 0; z < kWetnessGrid; ++z)
        for (int x = 0; x < kWetnessGrid; ++x) {
            WetnessCell& c = m_wetCells[std::size_t(z * kWetnessGrid + x)];
            const glm::vec2 at =
                m_wetOrigin + glm::vec2((float(x) + 0.5f) * kWetnessCell, (float(z) + 0.5f) * kWetnessCell);
            c.precipitation = sample(at).precipitation;
            c.snowShare = shader::quenchWeatherSnow(m_uniforms, at, 0.0f);
        }
    m_fallStale = false;
    m_wetVersion = nextWetVersion();
}

void Weather::setTime(double time) {
    m_time = time;
    const glm::vec2 dir = unitOr(m_settings.wind.direction, {1.0f, 0.0f});
    m_airOffset = dir * float(double(m_settings.wind.speed) * time);
    m_evolution = time * double(std::max(m_settings.evolution, 0.0f)) / kEvolutionPeriod;
    refresh();
    estimateGrid();
}

Wetness Weather::wetted(Wetness w, float precipitation, float snowShare, double dt) const {
    const Settings& s = m_settings;
    const float t = float(dt);
    const float rain = precipitation * (1.0f - snowShare);
    const float snow = precipitation * snowShare;
    if (precipitation > kWettingThreshold && snow > 0.0f)
        w.snow = std::min(1.0f, w.snow + t * snow / std::max(s.snowTime, 1.0f));
    // Melting above freezing, as fast as the air is warm; the meltwater soaks the ground twice as fast as it melts and
    // fills the hollows with half of it.
    float melted = 0.0f;
    const float warm = std::max(s.temperature - QUENCH_SNOW_BELOW, 0.0f);
    if (w.snow > 0.0f && warm > 0.0f) {
        melted = std::min(w.snow, t * warm / (5.0f * std::max(s.meltTime, 1.0f)));
        w.snow -= melted;
    }
    if (rain > kWettingThreshold) {
        w.ground = std::min(1.0f, w.ground + t * rain / std::max(s.wettingTime, 1.0f));
        w.water = std::min(1.0f, w.water + t * rain / std::max(s.puddleFillTime, 1.0f));
    } else if (melted <= 0.0f && w.snow <= 0.0f) {
        // Snow that lies keeps the ground under it as it is.
        w.ground = std::max(0.0f, w.ground - t / std::max(s.dryingTime, 1.0f));
        w.water = std::max(0.0f, w.water - t / std::max(s.puddleDryTime, 1.0f));
    }
    if (melted > 0.0f) {
        w.ground = std::min(1.0f, w.ground + melted * 2.0f);
        w.water = std::min(1.0f, w.water + melted * 0.5f);
    }
    return w;
}

shader::WeatherUniforms Weather::pastUniforms(double ago) const {
    shader::WeatherUniforms u = m_uniforms;
    const glm::vec2 moved = glm::vec2(u.air.z, u.air.w) * float(double(m_settings.wind.speed) * ago);
    u.air.x -= moved.x;
    u.air.y -= moved.y;
    u.shape.y = float(m_evolution - ago * double(std::max(m_settings.evolution, 0.0f)) / kEvolutionPeriod);
    for (std::size_t i = 0; i < m_cells.size(); ++i) {
        if (!m_cells[i].cell.drifts) continue;
        u.cells[i * 2].x -= moved.x;
        u.cells[i * 2].y -= moved.y;
    }
    return u;
}

void Weather::estimateWetness(std::span<const glm::vec2> points, std::span<WetnessCell> out) const {
    const Settings& s = m_settings;
    const double span =
        std::min(7200.0, double(std::max({std::max(s.wettingTime, 1.0f) + std::max(s.dryingTime, 1.0f),
                                          std::max(s.puddleFillTime, 1.0f) + std::max(s.puddleDryTime, 1.0f),
                                          std::max(s.snowTime, 1.0f) + std::max(s.meltTime, 1.0f)})));
    const double step = span / double(kEstimateSteps);
    for (std::size_t i = 0; i < points.size(); ++i) out[i] = {};
    for (int k = 0; k < kEstimateSteps; ++k) {
        const shader::WeatherUniforms u = pastUniforms(span - (double(k) + 0.5) * step);
        for (std::size_t i = 0; i < points.size(); ++i) {
            const float p = shader::quenchWeatherSample(u, points[i]).z;
            const float share = p > 0.0f ? shader::quenchWeatherSnow(u, points[i], 0.0f) : 0.0f;
            out[i].wetness = wetted(out[i].wetness, p, share, step);
        }
    }
    for (std::size_t i = 0; i < points.size(); ++i) {
        out[i].precipitation = sample(points[i]).precipitation;
        out[i].snowShare = shader::quenchWeatherSnow(m_uniforms, points[i], 0.0f);
    }
}

void Weather::estimateGrid() {
    std::vector<glm::vec2> points(m_wetCells.size());
    for (int z = 0; z < kWetnessGrid; ++z)
        for (int x = 0; x < kWetnessGrid; ++x)
            points[std::size_t(z * kWetnessGrid + x)] =
                m_wetOrigin + glm::vec2((float(x) + 0.5f) * kWetnessCell, (float(z) + 0.5f) * kWetnessCell);
    estimateWetness(points, m_wetCells);
    m_wetPending = 0.0;
    m_fallStale = false;
    m_wetVersion = nextWetVersion();
}

void Weather::setWetnessFocus(glm::vec2 xz) {
    m_wetFocus = xz;
    const glm::vec2 origin = gridOrigin(xz);
    if (origin == m_wetOrigin) return;
    const glm::ivec2 shift = glm::ivec2(glm::round((origin - m_wetOrigin) / kWetnessCell));
    std::vector<WetnessCell> cells(m_wetCells.size());
    std::vector<glm::vec2> fresh;
    std::vector<std::size_t> freshIndex;
    for (int z = 0; z < kWetnessGrid; ++z)
        for (int x = 0; x < kWetnessGrid; ++x) {
            const int ox = x + shift.x;
            const int oz = z + shift.y;
            const std::size_t i = std::size_t(z * kWetnessGrid + x);
            if (ox >= 0 && ox < kWetnessGrid && oz >= 0 && oz < kWetnessGrid) {
                cells[i] = m_wetCells[std::size_t(oz * kWetnessGrid + ox)];
            } else {
                fresh.push_back(origin + glm::vec2((float(x) + 0.5f) * kWetnessCell, (float(z) + 0.5f) * kWetnessCell));
                freshIndex.push_back(i);
            }
        }
    std::vector<WetnessCell> estimated(fresh.size());
    estimateWetness(fresh, estimated);
    for (std::size_t k = 0; k < fresh.size(); ++k) cells[freshIndex[k]] = estimated[k];
    m_wetCells = std::move(cells);
    m_wetOrigin = origin;
    m_wetVersion = nextWetVersion();
}

Wetness Weather::wetness(glm::vec2 xz) const {
    // Bilinear between the cell centres inside the grid; the estimate outside it.
    const glm::vec2 g = (xz - m_wetOrigin) / kWetnessCell - 0.5f;
    const float last = float(kWetnessGrid - 1);
    if (g.x >= -0.5f && g.y >= -0.5f && g.x <= last + 0.5f && g.y <= last + 0.5f) {
        const glm::vec2 c = glm::clamp(g, glm::vec2(0.0f), glm::vec2(last));
        const glm::ivec2 i0 = glm::min(glm::ivec2(glm::floor(c)), glm::ivec2(kWetnessGrid - 2));
        const glm::vec2 f = c - glm::vec2(i0);
        const auto at = [&](int x, int z) { return m_wetCells[std::size_t(z * kWetnessGrid + x)].wetness; };
        const Wetness a = at(i0.x, i0.y), b = at(i0.x + 1, i0.y), d = at(i0.x, i0.y + 1), e = at(i0.x + 1, i0.y + 1);
        const auto mix = [&](float va, float vb, float vd, float ve) {
            return (va * (1.0f - f.x) + vb * f.x) * (1.0f - f.y) + (vd * (1.0f - f.x) + ve * f.x) * f.y;
        };
        return {mix(a.ground, b.ground, d.ground, e.ground), mix(a.water, b.water, d.water, e.water),
                mix(a.snow, b.snow, d.snow, e.snow)};
    }
    WetnessCell out{};
    estimateWetness({&xz, 1}, {&out, 1});
    return out.wetness;
}

CellId Weather::addCell(const Cell& cell) {
    if (m_cells.size() >= kMaxCells) return kNoCell;
    CellEntry entry{m_nextId++, cell, cell.drifts ? cell.position - m_airOffset : cell.position};
    m_cells.push_back(entry);
    refresh();
    m_fallStale = true;
    return entry.id;
}

bool Weather::setCell(CellId id, const Cell& cell) {
    for (CellEntry& entry : m_cells)
        if (entry.id == id) {
            entry.cell = cell;
            entry.anchor = cell.drifts ? cell.position - m_airOffset : cell.position;
            refresh();
            m_fallStale = true;
            return true;
        }
    return false;
}

bool Weather::removeCell(CellId id) {
    const auto it = std::find_if(m_cells.begin(), m_cells.end(), [id](const CellEntry& e) { return e.id == id; });
    if (it == m_cells.end()) return false;
    m_cells.erase(it);
    refresh();
    m_fallStale = true;
    return true;
}

void Weather::clearCells() {
    m_cells.clear();
    refresh();
    m_fallStale = true;
}

std::optional<Cell> Weather::cell(CellId id) const {
    for (const CellEntry& entry : m_cells)
        if (entry.id == id) {
            Cell c = entry.cell;
            c.position = cellPosition(entry);
            return c;
        }
    return std::nullopt;
}

glm::vec2 Weather::cellPosition(const CellEntry& entry) const {
    return entry.cell.drifts ? entry.anchor + m_airOffset : entry.anchor;
}

void Weather::refresh() {
    const Settings& s = m_settings;
    shader::WeatherUniforms& u = m_uniforms;
    u = {};
    u.field = {std::clamp(s.coverage, 0.0f, 1.0f), typeValue(s.type), std::clamp(s.typeVariation, 0.0f, 1.0f),
               std::clamp(s.precipitation, 0.0f, 1.0f)};
    u.shape = {1.0f / std::max(s.featureSize, 1.0f), float(m_evolution), std::clamp(s.cirrus, 0.0f, 1.0f),
               float(s.seed & 0xffffffu)};
    const glm::vec2 dir = unitOr(s.wind.direction, {1.0f, 0.0f});
    u.air = {m_airOffset.x, m_airOffset.y, dir.x, dir.y};
    const float base = std::max(s.cloudBase, 0.0f);
    u.layer = {base, std::max(s.cloudTop, base + 100.0f), s.cirrusHeight, float(m_cells.size())};
    bool ownSnow = false;
    for (std::size_t i = 0; i < m_cells.size(); ++i) {
        const CellEntry& e = m_cells[i];
        const glm::vec2 p = cellPosition(e);
        const float snow = e.cell.snow < 0.0f ? -1.0f : std::min(e.cell.snow, 1.0f);
        ownSnow = ownSnow || snow >= 0.0f;
        u.cells[i * 2] = {p.x, p.y, std::max(e.cell.radius, 1.0f), std::clamp(e.cell.coverage, 0.0f, 1.0f)};
        u.cells[i * 2 + 1] = {typeValue(e.cell.type), std::clamp(e.cell.precipitation, 0.0f, 1.0f),
                              cellPhase(e.id, e.cell.shape), snow};
        u.reaches[i / 4][int(i % 4)] = std::clamp(e.cell.reach, 0.45f, 1.0f);
    }
    u.climate = {s.temperature, std::max(s.lapseRate, 0.0f), ownSnow ? 1.0f : 0.0f, 0.0f};
    constexpr double kPeriod = double(QUENCH_WIND_PERIOD);
    m_wind.air = u.air;
    m_wind.speed = {std::max(s.wind.speed, 0.0f), base, std::clamp(s.wind.gusts, 0.0f, 1.0f),
                    std::clamp(s.wind.turbulence, 0.0f, 1.0f)};
    m_wind.time = {float(m_time - std::floor(m_time / kPeriod) * kPeriod), float(s.seed & 0xffffffu), 0.0f, 0.0f};
}

Sample Weather::sample(glm::vec2 xz) const { return toSample(shader::quenchWeatherSample(m_uniforms, xz)); }

float Weather::precipitation(glm::vec3 point) const {
    if (point.y >= m_uniforms.layer.x) return 0.0f;
    return sample({point.x, point.z}).precipitation;
}

float Weather::snowShare(glm::vec3 point) const {
    return shader::quenchWeatherSnow(m_uniforms, {point.x, point.z}, point.y);
}

float Weather::temperature(glm::vec3 point) const {
    return m_uniforms.climate.x - m_uniforms.climate.y * std::max(point.y, 0.0f);
}

float Weather::distanceToPrecipitation(glm::vec2 xz, float threshold, float maxDistance, Precipitation kind) const {
    const auto raining = [&](glm::vec2 p) {
        const float amount = sample(p).precipitation;
        if (kind == Precipitation::Any || amount < threshold) return amount >= threshold;
        const float snow = shader::quenchWeatherSnow(m_uniforms, p, 0.0f);
        return amount * (kind == Precipitation::Snow ? snow : 1.0f - snow) >= threshold;
    };
    if (raining(xz)) return 0.0f;
    if (!(maxDistance > 0.0f)) return 0.0f;
    // Without precipitation in the field or in a cell there is nothing to find.
    bool any = m_uniforms.field.w > 0.0f;
    for (const CellEntry& e : m_cells) any = any || e.cell.precipitation >= threshold;
    if (!any) return maxDistance;

    constexpr int kDirections = 32;
    const float step = std::max(maxDistance / 48.0f, 50.0f);
    float previous = 0.0f;
    for (float r = step; previous < maxDistance; r += step) {
        const float ring = std::min(r, maxDistance);
        float best = maxDistance;
        for (int k = 0; k < kDirections; ++k) {
            const float a = 6.2831853f * (float(k) + 0.5f * float(int(ring / step) & 1)) / float(kDirections);
            const glm::vec2 dir{std::cos(a), std::sin(a)};
            if (!raining(xz + dir * ring)) continue;
            // Bisection between the previous ring and this one along the direction.
            float lo = previous;
            float hi = ring;
            for (int i = 0; i < 10; ++i) {
                const float mid = 0.5f * (lo + hi);
                if (raining(xz + dir * mid))
                    hi = mid;
                else
                    lo = mid;
            }
            best = std::min(best, hi);
        }
        if (best < maxDistance) return best;
        previous = ring;
    }
    return maxDistance;
}

template <class F>
float Weather::meanAround(glm::vec2 xz, float radius, F f) const {
    float sum = f(sample(xz));
    int count = 1;
    for (int ring = 1; ring <= 2; ++ring) {
        const int n = ring * 6;
        const float r = radius * float(ring) / 2.0f;
        for (int k = 0; k < n; ++k) {
            const float a = 6.2831853f * (float(k) + 0.5f * float(ring - 1)) / float(n);
            sum += f(sample(xz + glm::vec2(std::cos(a), std::sin(a)) * r));
            ++count;
        }
    }
    return sum / float(count);
}

float Weather::cover(glm::vec2 xz, float radius) const {
    return meanAround(xz, radius, [](const Sample& s) { return s.coverage; });
}

float Weather::coverAbove(glm::vec3 point, float radius) const {
    const float base = m_uniforms.layer.x;
    if (point.y <= base) return cover({point.x, point.z}, radius);
    return meanAround({point.x, point.z}, radius, [&](const Sample& s) {
        const float top = cloudTop(s.type);
        return s.coverage * std::clamp((top - point.y) / std::max(top - base, 1.0f), 0.0f, 1.0f);
    });
}

glm::vec3 Weather::windAt(glm::vec3 point) const {
    const shader::QuenchWind w = shader::quenchWeatherWind(m_wind, point);
    return w.mean + w.gust;
}

glm::vec3 Weather::meanWindAt(glm::vec3 point) const {
    const glm::vec2 dir(m_wind.air.z, m_wind.air.w);
    const float speed = m_wind.speed.x * shader::quenchWindProfile(point.y, m_wind.speed.y);
    return {dir.x * speed, 0.0f, dir.y * speed};
}

glm::vec3 Weather::windOffset(glm::vec3 point) const { return shader::quenchWeatherWind(m_wind, point).offset; }

glm::vec3 Weather::rainVelocity(glm::vec3 point) const {
    return meanWindAt(point) - glm::vec3(0.0f, kRainFallSpeed, 0.0f);
}

glm::vec3 Weather::snowVelocity(glm::vec3 point) const {
    return meanWindAt(point) - glm::vec3(0.0f, kSnowFallSpeed, 0.0f);
}

void Weather::strikes(glm::vec2 xz, float radius, double from, double to, std::vector<Strike>& out) const {
    out.clear();
    const float rate = std::max(m_settings.lightning, 0.0f);
    if (!(radius > 0.0f) || !(to > from) || rate <= 0.0f) return;
    // Only a storm flashes: a cumulonimbus raining heavily, in the field or in a cell.
    const bool stormy = (m_uniforms.field.w > 0.0f && m_uniforms.field.x > 0.0f && highestType() > 0.75f) ||
                        std::any_of(m_cells.begin(), m_cells.end(), [](const CellEntry& e) {
                            return e.cell.precipitation > 0.4f && e.cell.type == CloudType::Cumulonimbus;
                        });
    if (!stormy) return;
    from = std::max(from, to - 60.0);
    // Candidates on a lattice of kSite m squares in the air's coordinates (the flashes drift with the storms) and
    // whole seconds: each square has one flash in a second with the probability kChance * rate, kept where the
    // weather at its place and time is a storm (by how stormy it is there). At rate 1 and a storm everywhere: 0.04 a
    // second per 4 km^2, 0.6 a minute per km^2.
    constexpr float kSite = 2000.0f;
    constexpr float kChance = 0.04f;
    // In nature five to ten times as many flashes stay in the cloud as reach the ground. Here more of them come down:
    // a simplification, for a storm is watched for minutes, not for an evening.
    constexpr float kGround = 0.5f;
    const float chance = std::min(kChance * rate, 1.0f);
    const std::uint32_t seed = (m_settings.seed & 0xffffffu) ^ 0x5bd1e9u;
    const glm::vec2 dir = unitOr(m_settings.wind.direction, {1.0f, 0.0f});
    const float speed = m_settings.wind.speed;
    // Every candidate has a rank of its own. One that stands too close to another of a lower rank, in time and place,
    // is left out. That needs no memory of the flashes before it, so a span gives the same ones however it is cut. The
    // candidates around the span and the circle count too.
    struct Candidate {
        Strike strike;
        float rank = 0.0f;
    };
    std::vector<Candidate> found;
    const auto look = [&](double first, double last, float wide) {
        for (double second = std::floor(first); second < last; second += 1.0) {
            const int slot = int(std::fmod(second + 16777216.0, 16777216.0));
            // The air's offset at the start of that second; the lattice there covers the circle.
            const glm::vec2 air = m_airOffset - dir * float(double(speed) * (m_time - second));
            const glm::vec2 lo = glm::floor((xz - air - glm::vec2(wide + kSite)) / kSite);
            const glm::vec2 hi = glm::floor((xz - air + glm::vec2(wide + kSite)) / kSite);
            for (int j = int(lo.y); j <= int(hi.y); ++j)
                for (int i = int(lo.x); i <= int(hi.x); ++i) {
                    if (shader::quenchWeatherHash(i, j, slot, seed) >= chance) continue;
                    const float u = shader::quenchWeatherHash(i, j, slot, seed + 1u);
                    const float v = shader::quenchWeatherHash(i, j, slot, seed + 2u);
                    const double time = second + double(shader::quenchWeatherHash(i, j, slot, seed + 3u));
                    if (time < first || time >= last) continue;
                    const glm::vec2 airAt = m_airOffset - dir * float(double(speed) * (m_time - time));
                    const glm::vec2 at = airAt + (glm::vec2(float(i), float(j)) + glm::vec2(u, v)) * kSite;
                    if (glm::length(at - xz) > wide) continue;
                    const shader::WeatherUniforms past = pastUniforms(m_time - time);
                    const glm::vec4 s = shader::quenchWeatherSample(past, at);
                    const float storm = shader::smoothstep(0.75f, 0.95f, s.y) * shader::smoothstep(0.4f, 0.8f, s.z);
                    if (shader::quenchWeatherHash(i, j, slot, seed + 4u) >= storm) continue;
                    found.push_back({{time, at, 0.5f + 0.5f * shader::quenchWeatherHash(i, j, slot, seed + 5u),
                                      shader::quenchWeatherHash(i, j, slot, seed + 6u) < kGround},
                                     shader::quenchWeatherHash(i, j, slot, seed + 7u)});
                }
        }
    };
    look(from, to, radius);
    if (found.empty()) return; // most frames, at a hundredth of a millisecond
    found.clear();
    look(from - kFlashApart, to + kFlashApart, radius + kFlashNear);
    std::sort(found.begin(), found.end(),
              [](const Candidate& a, const Candidate& b) { return a.strike.time < b.strike.time; });
    for (std::size_t i = 0; i < found.size(); ++i) {
        const Candidate& c = found[i];
        if (c.strike.time < from || c.strike.time >= to || glm::length(c.strike.position - xz) > radius) continue;
        const auto yields = [&](const Candidate& other) {
            return other.rank < c.rank && glm::length(other.strike.position - c.strike.position) < kFlashNear;
        };
        bool alone = true;
        for (std::size_t k = i; alone && k-- > 0 && c.strike.time - found[k].strike.time < kFlashApart;)
            alone = !yields(found[k]);
        for (std::size_t k = i + 1; alone && k < found.size() && found[k].strike.time - c.strike.time < kFlashApart;
             ++k)
            alone = !yields(found[k]);
        if (alone) out.push_back(c.strike);
    }
}

// The numbers follow measurements of negative flashes to the ground (Poelman et al. 2021,
// https://nhess.copernicus.org/articles/21/1909/2021/): a third have a single stroke, the others three or four on
// average with a mean of 85 ms between them, and in half of these a stroke, mostly the second, opens a new channel.
// Here that is a quarter of all, and the pause before it is at the long end of those measured, or the eye would take
// the two for one flash with two channels.
Stroke Weather::stroke(const Strike& strike, double time) {
    Stroke now{.position = strike.position};
    const double age = time - strike.time;
    if (!(age >= 0.0) || age >= kFlashLength) return now;
    const std::int64_t tick = std::int64_t(std::floor(strike.time * 4096.0));
    const auto random = [&](int k) {
        return shader::quenchWeatherHash(int(tick & 0xffff), int((tick >> 16) & 0xffffff), k, 0x2545f491u);
    };
    const float many = random(0);
    const int strokes = many < 0.3f ? 1 : 2 + std::min(int((many - 0.3f) / 0.7f * 4.0f), 3);
    const int parts = strike.ground && random(10) < 0.36f ? 1 : strokes; // the stroke that opens the second channel
    double at = 0.0, opened = 0.0;
    int channel = 0;
    for (int k = 0; k < strokes; ++k) {
        if (k > 0) at += k == parts ? 0.22 + 0.16 * double(random(k)) : 0.04 + 0.08 * double(random(k));
        if (age < at) break;
        if (k == parts) {
            channel = 1;
            opened = at;
        }
        now.light += (1.0f - 0.15f * float(k)) * float(std::exp(-(age - at) / 0.03));
    }
    // The channel's glow and the lit cloud around it, fading to nothing by kFlashLength.
    now.light += 0.3f * float(std::exp(-age / 0.25)) * float(1.0 - age / kFlashLength);
    now.light = std::min(now.light, 1.3f) * strike.brightness;
    if (!strike.ground) return now;
    now.channel = channel;
    now.branches = float(std::exp(-(age - opened) / 0.05));
    if (channel > 0) {
        const float turn = 6.2831853f * random(11);
        now.position += glm::vec2(std::cos(turn), std::sin(turn)) * (1200.0f + 2000.0f * random(12));
    }
    return now;
}

float Weather::cloudTop(float type) const {
    const float base = m_uniforms.layer.x;
    const float top = m_uniforms.layer.y;
    // Thickness by type: stratus 500 m, cumulus 1.5 km, towering cumulus 5 km, cumulonimbus up to the top.
    const float t = std::clamp(type, 0.0f, 1.0f) * 3.0f;
    const float thick[4] = {500.0f, 1500.0f, 5000.0f, std::max(top - base, 5000.0f)};
    const int i = std::min(int(t), 2);
    return base + std::min(thick[i] + (thick[i + 1] - thick[i]) * (t - float(i)), top - base);
}

float Weather::highestType() const {
    // The field's type is the setting moved by the variation times at most 1.25 (its noise) plus 0.2 (its coverage):
    // quenchWeatherSample in quench/WeatherField.h.
    float highest =
        m_uniforms.field.x > 0.0f ? std::clamp(m_uniforms.field.y + m_uniforms.field.z * 1.45f, 0.0f, 1.0f) : 0.0f;
    for (const CellEntry& e : m_cells)
        if (e.cell.coverage > 0.0f) highest = std::max(highest, typeValue(e.cell.type));
    return highest;
}

void Weather::fill(glm::vec2 origin, float size, std::uint32_t resolution, std::span<Sample> out) const {
    if (resolution == 0 || out.size() < std::size_t(resolution) * resolution) return;
    const float texel = size / float(resolution);
    for (std::uint32_t z = 0; z < resolution; ++z)
        for (std::uint32_t x = 0; x < resolution; ++x)
            out[std::size_t(z) * resolution + x] =
                sample(origin + glm::vec2((float(x) + 0.5f) * texel, (float(z) + 0.5f) * texel));
}

} // namespace quench::weather
