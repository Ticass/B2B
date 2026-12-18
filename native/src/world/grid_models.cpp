#include "world/grid_models.h"

#include "core/parallel.h"

#include <algorithm>
#include <cmath>
#include <map>
#include <span>
#include <stdexcept>

namespace w2b::world
{
    namespace
    {
        constexpr Vec3 cellSize{32.0, 32.0, 64.0};
        constexpr double gridOffset = 131072.0;
        constexpr double cornerMinWeight = 0.001;

        struct Corner
        {
            Vec3 position;
            Vec3 volumePoint; // where the lookup tests it against the light's volume
            double weight;
            const GridEntry* entry;
            std::optional<bool> visible;

            bool Visible(const WorldTracer& tracer, const Vec3& origin)
            {
                if (!visible)
                {
                    Vec3 end;
                    for (std::size_t axis = 0; axis < end.size(); ++axis)
                        end[axis] = position[axis] + 0.01 * (origin[axis] - position[axis]);
                    visible = tracer.Visible(origin, end);
                }
                return *visible;
            }
        };

        struct ModelCell
        {
            Vec3 origin;
            Cell first;
            Vec3 fractions;

            explicit ModelCell(const Vec3& at) : origin(at)
            {
                for (std::size_t axis = 0; axis < first.size(); ++axis)
                {
                    const auto value = (origin[axis] + gridOffset) / cellSize[axis];
                    first[axis] = FloorCell(value);
                    fractions[axis] = value - first[axis];
                }
            }
        };

        std::array<Corner, 8> Corners(const LightGrid& grid, const ModelCell& cell)
        {
            std::array<Corner, 8> corners;
            for (unsigned bits = 0; bits < corners.size(); ++bits)
            {
                Cell step{};
                step[grid.rowAxis] = (bits & 4) != 0;
                step[grid.colAxis] = (bits & 2) != 0;
                step[2] = (bits & 1) != 0;
                Cell key;
                Vec3 position;
                double weight = 1.0;
                for (std::size_t axis = 0; axis < key.size(); ++axis)
                {
                    key[axis] = cell.first[axis] + step[axis];
                    weight *= step[axis] ? cell.fractions[axis] : 1.0 - cell.fractions[axis];
                    position[axis] = key[axis] * cellSize[axis] - gridOffset;
                }
                // t4sp sub_71D340 and BlackOps.exe sub_70F250 rebuild the corner from the origin for the light volume test,
                // and both floor the origin's x, not its z, for the height (BO1 0x70F297: x * 1/64, floored, times 64)
                auto volumePoint = position;
                volumePoint[2] = std::floor(cell.origin[0] / cellSize[2]) * cellSize[2] + step[2] * cellSize[2];
                const auto found = grid.points.find(key);
                corners[bits] = {position, volumePoint, weight, found == grid.points.end() ? nullptr : &grid.entries[found->second], {}};
            }
            return corners;
        }

        using source_game::ModelCornerTrace;

        int DominantLight(std::array<Corner, 8>& corners, const WorldTracer& tracer, const Vec3& origin,
                          ModelCornerTrace trace, std::vector<Corner*>& kept)
        {
            bool found = false;
            int light = 0;
            double best = 0;
            for (std::size_t i = 0; i < corners.size(); ++i)
            {
                auto& corner = corners[i];
                if (!corner.entry || corner.weight < cornerMinWeight)
                    continue;
                const auto primary = corner.entry->primary;
                const bool marked = trace == ModelCornerTrace::EveryCornerOnce || (corner.entry->trace & (1u << i));
                const bool blocked = marked && !corner.Visible(tracer, origin);
                if (blocked && found)
                    continue;
                if (!blocked && !found)
                {
                    found = true;
                    best = corner.weight;
                    light = primary;
                    kept.clear();
                    kept.push_back(&corner);
                    continue;
                }
                kept.push_back(&corner);
                if (light == 0 || (primary && (light == 255 || (primary != 255 && corner.weight > best))))
                {
                    best = corner.weight;
                    light = primary;
                }
            }
            return light;
        }

        // a primary light as the model lookup tests a corner against it (t4sp sub_5953C0, BlackOps.exe sub_640F80)
        struct LightVolume
        {
            int type = 0;
            Vec3 origin{}, dir{};
            double radius = 0, cosHalfFovOuter = 0, rotationLimit = 1;
        };

        std::vector<LightVolume> ReadLightVolumes(const util::Json& lights)
        {
            std::vector<LightVolume> volumes;
            volumes.reserve(lights.size());
            for (const auto& light : lights)
            {
                const auto type = light.at("type").get<int>();
                if (type < 2)
                {
                    volumes.push_back({type});
                    continue;
                }
                LightVolume volume{type, light.at("origin").get<Vec3>(), {}, light.at("radius").get<double>()};
                if (type != 3) // an omni light has no cone (sub_640F80 returns before it)
                {
                    volume.dir = light.at("dir").get<Vec3>();
                    volume.cosHalfFovOuter = light.at("cosHalfFovOuter").get<double>();
                    volume.rotationLimit = light.at("rotationLimit").get<double>();
                }
                volumes.push_back(volume);
            }
            return volumes;
        }

        // the cone a rotating spot sweeps: cos(outer half angle + rotation limit angle) (t4sp sub_595370, inline in sub_640F80)
        double ExpandedCone(const double cosOuter, const double rotation)
        {
            return cosOuter * rotation - std::sqrt((1.0 - cosOuter * cosOuter) * (1.0 - rotation * rotation));
        }

        double Reach(const LightVolume& light, const source_game::SpotLightReach reach)
        {
            const bool spot = light.type == 2;
            return spot && reach == source_game::SpotLightReach::RadiusOverCosOuter ? light.radius / light.cosHalfFovOuter : light.radius;
        }

        bool InLightVolume(const LightVolume& light, const Vec3& position, const source_game::SpotLightReach reach, bool compensated)
        {
            if (light.type < 2)
                return light.type == 1;
            const auto delta = Subtract(light.origin, position);
            const auto distance = SumDot(delta, delta, compensated);
            const auto radius = Reach(light, reach);
            if (distance >= radius * radius)
                return false;
            if (light.type == 3 || !(-light.cosHalfFovOuter < light.rotationLimit))
                return true;
            const auto along = SumDot(light.dir, delta, compensated);
            const auto cone = light.rotationLimit == 1.0 ? light.cosHalfFovOuter : ExpandedCone(light.cosHalfFovOuter, light.rotationLimit);
            if (light.rotationLimit != 1.0 && cone <= 0.0)
                return light.radius * cone >= along;
            return along > 0 && cone * cone * distance <= along * along;
        }

        constexpr std::uint8_t noPrimaryLight = 255; // T6 counts it toward the sun (sub_757600)

        // Points a quarter cell from the grid point toward each corner of its cell.
        constexpr std::array<Vec3, 8> VisibilitySamples()
        {
            std::array<Vec3, 8> offsets{};
            for (unsigned bits = 0; bits < offsets.size(); ++bits)
                for (std::size_t axis = 0; axis < cellSize.size(); ++axis)
                    offsets[bits][axis] = ((bits >> axis) & 1 ? 0.25 : -0.25) * cellSize[axis];
            return offsets;
        }

        Vec3 GridPoint(const Cell& key)
        {
            Vec3 position;
            for (std::size_t axis = 0; axis < position.size(); ++axis)
                position[axis] = key[axis] * cellSize[axis] - gridOffset;
            return position;
        }

        bool SeesLight(const WorldTracer& tracer, const LightSource& light, const Vec3& at)
        {
            if (light.towardSun)
                return tracer.VisibleToward(at, *light.towardSun);
            // Stops just short of the origin, which often sits inside the light's own fixture.
            Vec3 end;
            for (std::size_t axis = 0; axis < end.size(); ++axis)
                end[axis] = light.origin[axis] + 0.01 * (at[axis] - light.origin[axis]);
            return tracer.Visible(at, end);
        }

        std::uint8_t EntryVisibility(const LightGrid& grid, const WorldTracer& tracer, std::span<const LightSource> lights,
                                     const Cell& key, const std::uint8_t primary)
        {
            if (!primary)
                return 0;
            const std::size_t index = primary == noPrimaryLight ? grid.sun : primary;
            if (index >= lights.size())
                throw std::runtime_error("light grid entry names primary light " + std::to_string(index) + " of " +
                                         std::to_string(lights.size()));
            static constexpr auto samples = VisibilitySamples();
            const auto centre = GridPoint(key);
            const auto seen = std::ranges::count_if(samples, [&](const Vec3& offset)
            {
                return SeesLight(tracer, lights[index], {centre[0] + offset[0], centre[1] + offset[1], centre[2] + offset[2]});
            });
            return static_cast<std::uint8_t>(std::nearbyint(255.0 * static_cast<double>(seen) / samples.size()));
        }

        using Columns = std::map<std::pair<int, int>, int>;

        bool BelowGrid(const LightGrid& grid, const Columns& columns, const ModelCell& cell)
        {
            const auto row = cell.first[grid.rowAxis];
            const auto col = cell.first[grid.colAxis];
            for (const auto lookup : {row, row + 1})
            {
                const auto found = columns.find({lookup, col});
                if (found != columns.end() && cell.first[2] < found->second)
                    return true;
            }
            return false;
        }

        // a model's palette entry and how much of its primary light reaches it
        struct Sample
        {
            std::size_t color;
            int visibility;
        };

        std::size_t NextPaletteEntry(const LightGrid& grid, const std::vector<std::uint8_t>& palette)
        {
            return (grid.colors.size() + palette.size()) / gridPaletteSize - 1;
        }

        // BlackOps.exe sub_71E200: a model with groundLighting takes it as every sample of its lighting texel
        // (A8R8G8B8, sub_70C4D0's layout): the colour bytes are the palette's, alpha the primary light's share.
        Sample GroundSample(const LightGrid& grid, std::uint32_t texel, std::vector<std::uint8_t>& palette)
        {
            const std::array<std::uint8_t, 3> rgb{static_cast<std::uint8_t>(texel >> 16), static_cast<std::uint8_t>(texel >> 8),
                                                  static_cast<std::uint8_t>(texel)};
            for (std::size_t sample = 0; sample < gridPaletteSize; sample += rgb.size())
                palette.insert(palette.end(), rgb.begin(), rgb.end());
            return {NextPaletteEntry(grid, palette), static_cast<int>(texel >> 24)};
        }

        // BO1's extrapolation (sub_70E880): the default entry, or the last one when the grid has fewer
        std::size_t FallbackEntry(const LightGrid& grid, const Columns& columns, const ModelCell& cell)
        {
            const std::size_t entry = BelowGrid(grid, columns, cell) ? 0 : 1;
            return std::min(entry, grid.colors.size() / gridPaletteSize - 1);
        }

        // BlackOps.exe sub_70F3B0 at the model's lighting origin; `compiled` is the non-sun light it is given
        Sample BlendModel(const LightGrid& grid, const util::Json& model, int compiled, const Columns& columns,
                          const WorldTracer& tracer, const source_game::ModelLightingLookup& lookup,
                          std::span<const LightVolume> lights, bool compensated,
                          std::vector<std::uint8_t>& palette, std::size_t& outside, std::size_t& unreached)
        {
            const auto origin = model.at("lightingOrigin").get<Vec3>();
            const ModelCell cell(origin);
            auto corners = Corners(grid, cell);
            outside += std::ranges::none_of(corners, [](const Corner& corner) { return corner.entry != nullptr; });
            std::vector<Corner*> kept;
            kept.reserve(corners.size());
            const auto dominant = DominantLight(corners, tracer, origin, lookup.cornerTrace, kept);
            const int sun = static_cast<int>(grid.sun);
            const auto light = dominant == 255 ? sun : grid.hasLightRegions && dominant != sun ? compiled : dominant;
            if (static_cast<std::size_t>(light) >= lights.size())
                throw std::runtime_error("static model " + model.value("name", std::string{}) + " is lit by primary light " +
                                         std::to_string(light) + " of " + std::to_string(lights.size()));
            double lit = 0, against = 0, total = 0;
            std::array<double, gridPaletteSize> blend{};
            for (const auto corner : kept)
            {
                if (lookup.cornerTrace == ModelCornerTrace::MarkedCornersTwice && !corner->Visible(tracer, origin))
                    continue;
                const auto primary = corner->entry->primary;
                const auto weight = corner->weight;
                if (primary == light)
                    lit += weight;
                else if ((primary == 0 || (primary == 255 && light != 0)) &&
                         InLightVolume(lights[static_cast<std::size_t>(light)], corner->volumePoint, lookup.spotReach, compensated))
                    against += weight;
                total += weight;
                const auto offset = corner->entry->color * gridPaletteSize;
                for (std::size_t i = 0; i < blend.size(); ++i)
                    blend[i] += grid.colors[offset + i] * weight;
            }
            if (total == 0)
            {
                ++unreached;
                return {FallbackEntry(grid, columns, cell), 255};
            }
            const double visible = !light ? 0.0 : against == 0 ? (lit != 0 ? 1.0 : 0.0) : lit / (lit + against);
            for (const auto value : blend)
                palette.push_back(static_cast<std::uint8_t>(std::min(255.0, std::nearbyint(value / total))));
            return {NextPaletteEntry(grid, palette), static_cast<int>(visible * 255.0 + 0.5)};
        }
    }

    namespace
    {
        Columns LowestPoints(const LightGrid& grid)
        {
            Columns columns;
            for (const auto& [point, _] : grid.points)
            {
                const auto [column, added] = columns.try_emplace({point[grid.rowAxis], point[grid.colAxis]}, point[2]);
                if (!added)
                    column->second = std::min(column->second, point[2]);
            }
            return columns;
        }

        using Blend = std::array<double, gridPaletteSize>;

        struct Lookup
        {
            Blend colors{};
            int dominant = 0;
        };

        // T4's lookup at a point: the corners it can trace to, or its fallback palettes
        Lookup LightingAt(const LightGrid& grid, const Columns& columns, const WorldTracer& tracer, const Vec3& origin)
        {
            const ModelCell cell(origin);
            auto corners = Corners(grid, cell);
            std::vector<Corner*> kept;
            kept.reserve(corners.size());
            Lookup out;
            out.dominant = DominantLight(corners, tracer, origin, ModelCornerTrace::MarkedCornersTwice, kept);
            double total = 0;
            for (const auto corner : kept)
            {
                if (!corner->Visible(tracer, origin))
                    continue;
                total += corner->weight;
                const auto offset = corner->entry->color * gridPaletteSize;
                for (std::size_t i = 0; i < out.colors.size(); ++i)
                    out.colors[i] += grid.colors[offset + i] * corner->weight;
            }
            if (total > 0)
            {
                for (auto& value : out.colors)
                    value /= total;
                return out;
            }
            const std::size_t fallback = BelowGrid(grid, columns, cell) ? 0 : 1;
            for (std::size_t i = 0; i < out.colors.size(); ++i)
                out.colors[i] = grid.colors.size() >= (fallback + 1) * gridPaletteSize ? grid.colors[fallback * gridPaletteSize + i] : 0;
            out.dominant = static_cast<int>(grid.sun);
            return out;
        }

        bool InOpen(const WorldTracer& tracer, const Vec3& at)
        {
            unsigned open = 0;
            for (std::size_t axis = 0; axis < at.size(); ++axis)
                for (const double step : {-4.0, 4.0})
                {
                    auto end = at;
                    end[axis] += step;
                    open += tracer.Visible(at, end);
                }
            return open >= 4;
        }

        struct HiddenPoint
        {
            std::uint32_t entry = 0;
            double change = 0;
            std::array<std::uint8_t, gridPaletteSize> colors{};
            std::optional<std::uint8_t> primary;
        };

        std::optional<HiddenPoint> FillPoint(const LightGrid& grid, const Columns& columns, const WorldTracer& tracer, const Cell& key, const std::uint32_t index)
        {
            const auto& entry = grid.entries[index];
            Vec3 point;
            for (std::size_t axis = 0; axis < point.size(); ++axis)
                point[axis] = key[axis] * cellSize[axis] - gridOffset;
            double seen = 0, hidden = 0;
            Blend around{};
            std::map<int, double> lights;
            for (unsigned bits = 0; bits < 8; ++bits)
            {
                Cell step{};
                step[grid.rowAxis] = (bits & 4) != 0;
                step[grid.colAxis] = (bits & 2) != 0;
                step[2] = (bits & 1) != 0;
                for (unsigned sample = 0; sample < 8; ++sample)
                {
                    Vec3 at;
                    double weight = 1;
                    for (std::size_t axis = 0; axis < at.size(); ++axis)
                    {
                        const double away = (sample >> axis) & 1 ? 0.6 : 0.2;
                        at[axis] = point[axis] + (step[axis] ? -away : away) * cellSize[axis];
                        weight *= 1 - away;
                    }
                    Vec3 end;
                    for (std::size_t axis = 0; axis < end.size(); ++axis)
                        end[axis] = point[axis] + 0.01 * (at[axis] - point[axis]);
                    if (!(entry.trace & (1u << bits)) || tracer.Visible(at, end))
                    {
                        seen += weight;
                        continue;
                    }
                    if (!InOpen(tracer, at))
                        continue;
                    const auto lit = LightingAt(grid, columns, tracer, at);
                    hidden += weight;
                    for (std::size_t i = 0; i < around.size(); ++i)
                        around[i] += lit.colors[i] * weight;
                    lights[lit.dominant] += weight;
                }
            }
            if (hidden == 0)
                return std::nullopt;
            HiddenPoint out;
            out.entry = index;
            const auto* original = grid.colors.data() + entry.color * gridPaletteSize;
            for (std::size_t i = 0; i < around.size(); ++i)
            {
                const double value = (original[i] * seen + around[i]) / (seen + hidden);
                out.colors[i] = static_cast<std::uint8_t>(std::min(255.0, std::nearbyint(value)));
                const double difference = static_cast<double>(out.colors[i]) - original[i];
                out.change += difference * difference * hidden;
            }
            if (hidden > seen)
                out.primary = static_cast<std::uint8_t>(std::ranges::max_element(lights, {}, [](const auto& light) { return light.second; })->first);
            return out;
        }
    }

    std::vector<std::uint8_t> FillHiddenPoints(LightGrid& grid, const WorldTracer& tracer, const std::size_t firstColor, util::Json& summary)
    {
        const auto columns = LowestPoints(grid);
        std::vector<std::pair<Cell, std::uint32_t>> points;
        for (const auto& [key, index] : grid.points)
            if (grid.entries[index].trace)
                points.emplace_back(key, index);
        std::ranges::sort(points, {}, [](const auto& point) { return point.second; });
        std::vector<std::optional<HiddenPoint>> filled(points.size());
        parallel::For(points.size(), [&](const std::size_t i) { filled[i] = FillPoint(grid, columns, tracer, points[i].first, points[i].second); });
        std::vector<HiddenPoint> changed;
        for (auto& point : filled)
            if (point && point->change > 0)
                changed.push_back(std::move(*point));
        std::ranges::stable_sort(changed, [](const HiddenPoint& a, const HiddenPoint& b) { return a.change > b.change; });
        std::vector<std::uint8_t> palette;
        std::map<std::array<std::uint8_t, gridPaletteSize>, std::size_t> indices;
        std::size_t written = 0;
        for (const auto& point : changed)
        {
            auto found = indices.find(point.colors);
            if (found == indices.end())
            {
                const auto index = firstColor + palette.size() / gridPaletteSize;
                if (index >= 0x10000) // the index is 16 bits
                    continue;
                palette.insert(palette.end(), point.colors.begin(), point.colors.end());
                found = indices.emplace(point.colors, index).first;
            }
            auto& entry = grid.entries[point.entry];
            entry.color = static_cast<std::uint16_t>(found->second);
            if (point.primary)
                entry.primary = *point.primary;
            ++written;
        }
        summary["traced_points"] = points.size();
        summary["hidden_points_filled"] = written;
        return palette;
    }

    std::vector<LightSource> ReadLightSources(const util::Json& lights)
    {
        std::vector<LightSource> sources;
        sources.reserve(lights.size());
        for (const auto& light : lights)
        {
            const auto origin = light.at("origin").get<Vec3>();
            if (light.at("type").get<int>() != 1)
            {
                sources.push_back({origin, std::nullopt});
                continue;
            }
            // The sun's dir points toward it: (cos p cos y, cos p sin y, -sin p) of the map's sundirection (p, y).
            const auto dir = light.at("dir").get<Vec3>();
            const auto length = std::sqrt(Dot(dir, dir));
            if (!(length > 0))
                throw std::runtime_error("the sun primary light has no direction");
            sources.push_back({origin, Vec3{dir[0] / length, dir[1] / length, dir[2] / length}});
        }
        return sources;
    }

    void TracePrimaryVisibility(LightGrid& grid, const WorldTracer& tracer, std::span<const LightSource> lights)
    {
        const std::vector<std::pair<Cell, std::uint32_t>> points(grid.points.begin(), grid.points.end());
        std::vector<std::uint8_t> seen(points.size());
        parallel::For(points.size(), [&](const std::size_t i)
        {
            const auto& [key, entry] = points[i];
            seen[i] = EntryVisibility(grid, tracer, lights, key, grid.entries[entry].primary);
        });
        grid.visibility.assign(grid.entries.size(), 0);
        for (std::size_t i = 0; i < points.size(); ++i)
            grid.visibility[points[i].second] = seen[i];
    }

    ModelGridSamples SampleModelLighting(const LightGrid& grid, util::Json& placements, const WorldTracer& tracer,
                                        const source_game::ModelLightingLookup& lookup, const util::Json& lights, bool compensated)
    {
        const auto columns = LowestPoints(grid);
        const auto volumes = ReadLightVolumes(lights);
        std::vector<std::uint8_t> palette;
        std::size_t count = 0, grounded = 0, unreached = 0, outside = 0;
        for (auto& model : placements.at("models"))
        {
            if (!model.contains("lightingOrigin"))
                continue;
            ++count;
            // sub_71E200 draws the model with its compiled primary light: it restores draw instance byte 0x4B after the
            // lookup, so the lookup's light only decides the visibility
            const auto compiled = model.value("primaryLightIndex", 0);
            const auto ground = model.value("groundLighting", std::uint32_t{0});
            grounded += ground != 0;
            const auto sample = ground ? GroundSample(grid, ground, palette)
                                       : BlendModel(grid, model, compiled, columns, tracer, lookup, volumes, compensated, palette, outside, unreached);
            model["colorsIndex"] = sample.color;
            model["visibility"] = sample.visibility;
        }
        return {std::move(palette),
                {{"static_models", count}, {"ground_lit", grounded}, {"no_corner_reached", unreached}, {"outside_grid", outside}}};
    }
}
