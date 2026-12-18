#include "core/source_game.h"
#include "world/grid_models.h"
#include "world/render_world.h"
#include "world/collision_plan.h"
#include "world/collision_records.h"
#include "world/terrain_ownership.h"
#include "world/world_trace.h"

#include <catch2/catch_test_macros.hpp>

#include <fstream>
#include <random>
#include <stdexcept>
#include <string_view>

namespace
{
    using namespace w2b::world;
    using w2b::source_game::ModelLightingLookup;
    const ModelLightingLookup BlackOpsLookup = w2b::source_game::BlackOps().modelLookup;
    const ModelLightingLookup WorldAtWarLookup = w2b::source_game::WorldAtWar().modelLookup;

    class Fixture
    {
    public:
        Fixture() : path(std::filesystem::temp_directory_path() /
                         ("w2b-clip-" + std::to_string(std::random_device{}()) + ".bin"))
        {
        }

        ~Fixture()
        {
            std::error_code error;
            std::filesystem::remove(path, error);
        }

        std::filesystem::path path;
    };

    template <typename T>
    void Write(std::ostream& out, const T& value)
    {
        out.write(reinterpret_cast<const char*>(&value), sizeof(T));
    }

    void String(std::ostream& out, std::string_view text)
    {
        Write(out, static_cast<std::uint32_t>(text.size()));
        out.write(text.data(), text.size());
    }

    void WriteClip(const std::filesystem::path& path, std::uint32_t version)
    {
        std::ofstream out(path, std::ios::binary);
        out.write("W2BSP001", 8);
        Write(out, version);
        String(out, "maps/test");
        Write(out, 1u); // materials
        String(out, "clip");
        Write(out, 0x80000000u);
        Write(out, 1u);
        Write(out, 1u); // vertices
        Write(out, ClipPoint{1, 2, 3});
        Write(out, 1u); // triangles
        Write(out, std::array<std::uint16_t, 3>{0, 0, 0});
        Write(out, 1u); // brushes
        Write(out, ClipPoint{});
        Write(out, ClipPoint{1, 2, 3});
        Write(out, 1u); // contents
        Write(out, 1u); // planes
        Write(out, BrushPlane{{0, 0, 1}, 3, 0});
        Write(out, 0u); // brush vertices
        if (version >= 3)
        {
            Write(out, 1u); // cmodels
            Write(out, ClipPoint{});
            Write(out, ClipPoint{1, 2, 3});
            Write(out, 1u); // brush ids
            Write(out, std::uint16_t{0});
            Write(out, 0u); // static models
        }
        if (version >= 4)
        {
            Write(out, 1u); // triangle materials
            Write(out, std::uint16_t{0});
        }
        if (version >= 6)
        {
            Write(out, 4u); // compiled edge bitset bytes
            Write(out, 3u);
        }
        if (version >= 7)
        {
            Write(out, 1u); // terrain nodes
            Write(out, TerrainNode{0, 0, 0});
            Write(out, 1u); // terrain roots
            Write(out, TerrainRoot{0, 1, 1});
            Write(out, 1u); // partitions
            Write(out, TerrainPartition{0, 1});
        }
        if (version >= 8)
        {
            Write(out, 1u); // brush reach
            Write(out, 1u);
        }
        if (version >= 9)
        {
            Write(out, 1u); // model roots
            Write(out, TerrainRoot{0, 0, 0});
        }
    }
}

TEST_CASE("Native clip reader preserves versions 2 through 9")
{
    const Fixture fixture;
    for (std::uint32_t version = 2; version <= 9; ++version)
    {
        CAPTURE(version);
        WriteClip(fixture.path, version);
        const auto clip = ReadCollisionWorld(fixture.path);
        CHECK(clip.name == "maps/test");
        CHECK(clip.materials.at(0).surfaceFlags == 0x80000000u);
        CHECK(clip.vertices.at(0) == ClipPoint{1, 2, 3});
        CHECK(clip.brushes.at(0).planes.at(0).distance == 3);
        CHECK(clip.models.empty() == (version < 3));
        CHECK(clip.triangleMaterials.empty() == (version < 4));
        CHECK(clip.brushOwnershipComplete == (version >= 5));
        CHECK(clip.edgeWalkable.empty() == (version < 6));
        CHECK(clip.partitions.empty() == (version < 7));
        CHECK(clip.brushReach.has_value() == (version >= 8));
        CHECK(clip.modelRoots.has_value() == (version >= 9));
    }
    std::filesystem::resize_file(fixture.path, std::filesystem::file_size(fixture.path) - 1);
    CHECK_THROWS_AS(ReadCollisionWorld(fixture.path), std::runtime_error);
}

TEST_CASE("Collision planning keeps moving water and removes one-sided traversal sheets")
{
    CollisionWorld clip;
    clip.vertices = {{0, 0, 0}, {0, 1, 0}, {0, 0, 1}};
    clip.indices = {0, 1, 2, 0, 2, 1, 0, 1, 2};
    clip.materials = {{"clip_water", 0, 0x20}, {"sheet", 0, 0x30200}};
    clip.triangleMaterials = {0, 0, 1};
    clip.terrainNodes = {{0, 0, 0}};
    clip.partitions = {{1, 1}};
    clip.modelRoots = std::vector<TerrainRoot>{{0, 0, 0}, {0, 1, 1}};
    const auto plan = PlanCollision(clip);
    CHECK(plan.triangleSlots == std::vector<int>{-1, 0, -1});
    CHECK(plan.waterDropped == 1);
    CHECK(plan.oneWayTriangles == std::vector<std::size_t>{2});
    REQUIRE(plan.slots.size() == 1);
    CHECK(plan.slots.front().model == 1);
    const auto preview = PlanCollision(clip, 2);
    CHECK(preview.triangleSlots == std::vector<int>{-1, 0});
    CHECK(preview.oneWayTriangles.empty());
    REQUIRE(preview.slots.size() == 1);
    CHECK(preview.slots.front().model == 1);

    clip.triangleMaterials[1] = 1;
    CHECK(PlanCollision(clip).oneWayTriangles.empty());
    clip.modelRoots->push_back({0, 1, 1});
    CHECK_THROWS_AS(TerrainOwners(clip), std::runtime_error);
    clip.terrainNodes[0].children = 1;
    CHECK_THROWS_AS(TerrainOwners(clip), std::runtime_error);
}

TEST_CASE("Unlisted legacy brushes retain their planes and moving brush ownership")
{
    CollisionWorld world;
    ClipBrush brush{{-1, -1, -1}, {1, 1, 1}, 1, {}, {}};
    brush.planes = {{{1, 0, 0}, 1, 0}, {{-1, 0, 0}, 1, 0},
                    {{0, 1, 0}, 1, 0}, {{0, -1, 0}, 1, 0},
                    {{0, 0, 1}, 1, 0}, {{0, 0, -1}, 1, 0}};
    world.materials.push_back({"clip", 0x80000000u, 1});
    world.brushes.push_back(brush);
    world.brushes.push_back(brush);
    auto recovered = brush;
    recovered.mins[0] = 10;
    recovered.maxs[0] = 12;
    recovered.planes[0].distance = 12;
    recovered.planes[1].distance = -10;
    world.brushes.push_back(recovered);
    world.models = {{{-32, -32, -32}, {32, 32, 32}, {0, 1}},
                    {{-1, -1, -1}, {1, 1, 1}, {1}}};

    const auto brushes = BuildWorldBrushes(world);
    CHECK(brushes.summary.at("world_brushes_recovered_unlisted") == 1);
    CHECK(brushes.summary.at("entity_brushes_excluded") == 1);
    REQUIRE(brushes.records.size() == 2);
    CHECK(brushes.records[0].verts.size() == 8);
    CHECK(brushes.records[1].verts.size() == 8);
    CHECK(brushes.records[0].axial[0][1] == -2147483647 - 1);
    CHECK(BuildSubmodels(world).at(0).brushes.size() == 1);

    world.brushOwnershipComplete = true;
    CHECK(BuildWorldBrushes(world).records.size() == 1);
}

TEST_CASE("Light-grid traces respect the world brush reach and terrain material")
{
    CollisionWorld world;
    world.vertices = {{0, 0, 0}, {4, 0, 0}, {0, 4, 0}};
    world.indices = {0, 1, 2};
    world.materials = {{"solid", 0, 1}};
    world.triangleMaterials = {0};
    ClipBrush brush{{-1, -1, 5}, {1, 1, 7}, 1, {}, {}};
    brush.planes = {{{1, 0, 0}, 1, 0}, {{-1, 0, 0}, 1, 0},
                    {{0, 1, 0}, 1, 0}, {{0, -1, 0}, 1, 0},
                    {{0, 0, 1}, 7, 0}, {{0, 0, -1}, -5, 0}};
    world.brushes.push_back(brush);
    CHECK_FALSE(WorldTracer(world, 0x2001, true).Visible({0, 0, 4}, {0, 0, 8}));
    world.brushReach = std::vector<std::uint32_t>{0};
    const WorldTracer tracer(world, 0x2001, true);
    CHECK(tracer.Visible({0, 0, 4}, {0, 0, 8}));
    CHECK_FALSE(tracer.Visible({1, 1, -1}, {1, 1, 1}));
    CHECK(tracer.Visible({3, 3, -1}, {3, 3, 1}));
}

namespace
{
    ClipBrush Box(const ClipPoint& mins, const ClipPoint& maxs)
    {
        ClipBrush brush{mins, maxs, 1, {}, {}};
        brush.planes = {{{1, 0, 0}, maxs[0], 0}, {{-1, 0, 0}, -mins[0], 0},
                        {{0, 1, 0}, maxs[1], 0}, {{0, -1, 0}, -mins[1], 0},
                        {{0, 0, 1}, maxs[2], 0}, {{0, 0, -1}, -mins[2], 0}};
        return brush;
    }

    // A roof over x < 0, 50 to 60 units above the grid point at the world origin.
    CollisionWorld Roof()
    {
        CollisionWorld world;
        world.brushes.push_back(Box({-1000, -1000, 50}, {0, 1000, 60}));
        return world;
    }
}

TEST_CASE("A long trace finds a blocker far along the ray")
{
    CollisionWorld world;
    world.brushes.push_back(Box({-1000, -1000, 50}, {1000, 1000, 60}));
    world.brushes.push_back(Box({5000, 5000, 5000}, {5010, 5010, 5010}));
    const WorldTracer tracer(world, 0x2001, true);
    CHECK_FALSE(tracer.Visible({4000, 4000, 4005}, {6000, 6000, 6005}));
    CHECK(tracer.Visible({4000, 4000, 4100}, {6000, 6000, 6100}));
    CHECK_FALSE(tracer.VisibleToward({0, 0, 0}, {0, 0, 1}));
    CHECK(tracer.VisibleToward({0, 0, 100}, {0, 0, 1}));
}

TEST_CASE("Grid entries take the share of their cell that sees their primary light")
{
    const auto world = Roof();
    const WorldTracer tracer(world, 0x2001, true);
    LightGrid grid{};
    grid.sun = 1;
    // Cell (4096, 4096, 2048) is the world origin: the cells are 32 x 32 x 64 units from -131072.
    grid.entries = {{0, 1, 0}, {0, 1, 0}, {0, 255, 0}, {0, 0, 0}, {0, 2, 0}};
    grid.points = {{{4096, 4096, 2048}, 0}, {{4096, 4096, 2050}, 1}, {{4090, 4096, 2048}, 2}, {{4100, 4096, 2048}, 3},
                   {{4110, 4096, 2048}, 4}};
    const std::vector<LightSource> lights{{{0, 0, 0}, std::nullopt}, {{0, 0, 0}, Vec3{0, 0, 1}}, {{320, 0, 200}, std::nullopt}};
    TracePrimaryVisibility(grid, tracer, lights);
    CHECK(grid.visibility == std::vector<std::uint8_t>{128, 255, 0, 0, 255});
    grid.entries[4].primary = 3;
    CHECK_THROWS(TracePrimaryVisibility(grid, tracer, lights));
}

TEST_CASE("A version 7 render world carries each static model's compiled lighting")
{
    Fixture file;
    {
        std::ofstream out(file.path, std::ios::binary);
        out.write("W2BSP001", 8);
        for (const std::uint32_t value : {7u, 0u, 0u, 0u, 1u}) // version, vertices, indices, surfaces, static models
            Write(out, value);
        for (const auto text : {"zombie_theater", "zombie_theater", ""})
            String(out, text);
        String(out, "p_glo_cinder_block");
        for (const float value : {1.0f, 2.0f, 3.0f, 1.0f, 0.0f, 0.0f, 0.0f, 1.0f, 0.0f, 0.0f, 0.0f, 1.0f, 1.0f}) // origin, axis, scale
            Write(out, value);
        Write(out, std::uint32_t{0});  // flags
        Write(out, 1100.0f);           // cull distance
        Write(out, std::uint32_t{80}); // primary light
        for (const float value : {1.5f, 2.5f, 9.0f})
            Write(out, value);
        Write(out, std::uint32_t{0x80102030});
        for (const std::uint32_t value : {1u, 0u, 0u, 0u, 0u}) // one brush model, no layer data, no shadow lights
            Write(out, value);
    }
    const auto world = ReadRenderWorld(file.path, true);
    REQUIRE(world.staticModels.size() == 1);
    const auto& model = world.staticModels.front();
    CHECK(model.primaryLight == 80);
    REQUIRE(model.lighting);
    CHECK(model.lighting->origin == std::array<float, 3>{1.5f, 2.5f, 9.0f});
    CHECK(model.lighting->groundLighting == 0x80102030u);
}

TEST_CASE("Static models keep their compiled primary light, as BlackOps.exe sub_71E200 draws them")
{
    CollisionWorld world;
    const WorldTracer tracer(world, 0x2001, true);
    LightGrid grid{};
    grid.sun = 1;
    grid.rowAxis = 0;
    grid.colAxis = 1;
    grid.colors.assign(2 * gridPaletteSize, 0);
    std::fill(grid.colors.begin() + gridPaletteSize, grid.colors.end(), std::uint8_t{90});
    grid.entries = {{1, 1, 0}}; // palette 1, sun
    grid.points = {{{4096, 4096, 2048}, 0}}; // the world origin
    w2b::util::Json lights = w2b::util::Json::array();
    for (int light = 0; light < 8; ++light)
        lights.push_back({{"type", light == 1 ? 1 : 3}, {"origin", {0, 0, 0}}, {"radius", 100.0}});
    w2b::util::Json placements{{"models", {
        {{"name", "grid"}, {"lightingOrigin", {0, 0, 0}}, {"primaryLightIndex", 5}},
        {{"name", "ground"}, {"lightingOrigin", {0, 0, 0}}, {"primaryLightIndex", 7}, {"groundLighting", 0x80102030u}},
        {{"name", "unreached"}, {"lightingOrigin", {5000, 5000, 0}}, {"primaryLightIndex", 0}}}}};

    const auto samples = SampleModelLighting(grid, placements, tracer, BlackOpsLookup, lights, true);

    const auto& models = placements.at("models");
    // the grid's sun decides the visibility, the compiled light is drawn
    CHECK(models[0].at("primaryLightIndex") == 5);
    CHECK(models[0].at("visibility") == 255);
    CHECK(models[0].at("colorsIndex") == 2);
    // groundLighting is the whole texel: colour bytes R 0x10, G 0x20, B 0x30, alpha the visibility
    CHECK(models[1].at("primaryLightIndex") == 7);
    CHECK(models[1].at("visibility") == 0x80);
    CHECK(models[1].at("colorsIndex") == 3);
    REQUIRE(samples.palette.size() == 2 * gridPaletteSize);
    CHECK(samples.palette[0] == 90);
    CHECK(samples.palette[gridPaletteSize] == 0x10);
    CHECK(samples.palette[gridPaletteSize + 1] == 0x20);
    CHECK(samples.palette[2 * gridPaletteSize - 1] == 0x30);
    // no corner reached: the default entry at full visibility, still the compiled (here no) primary light
    CHECK(models[2].at("primaryLightIndex") == 0);
    CHECK(models[2].at("visibility") == 255);
    CHECK(models[2].at("colorsIndex") == 1);
    CHECK(samples.summary.at("ground_lit") == 1);
    CHECK(samples.summary.at("no_corner_reached") == 1);
}

TEST_CASE("A model whose corners are all hidden blends them in BO1 and falls back in WaW")
{
    // walls on both sides of the model hide all 8 corners of its cell
    CollisionWorld world;
    world.brushes.push_back(Box({8, -1000, -1000}, {10, 1000, 1000}));
    world.brushes.push_back(Box({22, -1000, -1000}, {24, 1000, 1000}));
    const WorldTracer tracer(world, 0x2001, true);
    LightGrid grid{};
    grid.sun = 1;
    grid.rowAxis = 0;
    grid.colAxis = 1;
    grid.colors.assign(2 * gridPaletteSize, 40);
    std::fill(grid.colors.begin() + gridPaletteSize, grid.colors.end(), std::uint8_t{90});
    grid.entries = {{0, 1, 0xFF}}; // palette 0, the sun, every corner marked for tracing
    for (const int x : {4096, 4097})
        for (const int y : {4096, 4097})
            for (const int z : {2048, 2049})
                grid.points[{x, y, z}] = 0;
    w2b::util::Json lights = w2b::util::Json::array({{{"type", 0}}, {{"type", 1}}});
    const auto sample = [&](const ModelLightingLookup& lookup)
    {
        w2b::util::Json placements{{"models", {{{"lightingOrigin", {16, 16, 32}}, {"primaryLightIndex", 0}}}}};
        auto samples = SampleModelLighting(grid, placements, tracer, lookup, lights, true);
        return std::pair{placements.at("models")[0], std::move(samples)};
    };

    // BlackOps.exe sub_70F3B0 blends the corners sub_70EE50 kept, hidden or not
    const auto [bo1, bo1Samples] = sample(BlackOpsLookup);
    CHECK(bo1.at("colorsIndex") == 2);
    CHECK(bo1.at("visibility") == 255);
    REQUIRE(bo1Samples.palette.size() == gridPaletteSize);
    CHECK(bo1Samples.palette[0] == 40);
    CHECK(bo1Samples.summary.at("no_corner_reached") == 0);
    // t4sp sub_71D440 traces each kept corner again: none is reached, so the default entry
    const auto [waw, wawSamples] = sample(WorldAtWarLookup);
    CHECK(waw.at("colorsIndex") == 1);
    CHECK(wawSamples.palette.empty());
    CHECK(wawSamples.summary.at("no_corner_reached") == 1);
}

namespace
{
    // the visibility of a model at (80, 16, 32), in the middle of its cell: the four lower corners (real height 0) lit by
    // primary light 2, the four upper ones (real height 64) by none, so only the upper ones can count against light 2
    int UpperCornersAgainst(const w2b::util::Json& light, const ModelLightingLookup& lookup)
    {
        CollisionWorld world;
        const WorldTracer tracer(world, 0x2001, true);
        LightGrid grid{};
        grid.sun = 1;
        grid.rowAxis = 0;
        grid.colAxis = 1;
        grid.colors.assign(2 * gridPaletteSize, 50);
        grid.entries = {{0, 2, 0}, {0, 0, 0}};
        for (const int x : {4098, 4099})
            for (const int y : {4096, 4097})
                for (const int z : {2048, 2049})
                    grid.points[{x, y, z}] = z == 2049;
        const auto lights = w2b::util::Json::array({{{"type", 0}}, {{"type", 1}}, light});
        w2b::util::Json placements{{"models", {{{"lightingOrigin", {80, 16, 32}}, {"primaryLightIndex", 2}}}}};
        SampleModelLighting(grid, placements, tracer, lookup, lights, true);
        return placements.at("models")[0].at("visibility").get<int>();
    }

    w2b::util::Json Light(int type, std::array<double, 3> origin, std::array<double, 3> dir, double radius, double rotationLimit)
    {
        return {{"type", type}, {"origin", origin}, {"dir", dir}, {"radius", radius}, {"cosHalfFovOuter", 0.70710678},
                {"rotationLimit", rotationLimit}};
    }
}

TEST_CASE("The model lookup tests a corner's light volume at the height of the origin's x")
{
    // t4sp sub_71D340 and BlackOps.exe sub_70F250: the upper corners are tested at floor(80 / 64) * 64 + 64 = 128, outside
    // this omni light around their real height of 64, so nothing counts against light 2
    const auto omni = Light(3, {80, 16, 64}, {0, 0, 1}, 40, 1);
    CHECK(UpperCornersAgainst(omni, WorldAtWarLookup) == 255);
    CHECK(UpperCornersAgainst(omni, BlackOpsLookup) == 255);
    // the same light around the tested height: half the weight is against it
    const auto tested = Light(3, {80, 16, 128}, {0, 0, 1}, 40, 1);
    CHECK(UpperCornersAgainst(tested, BlackOpsLookup) == 128);
}

TEST_CASE("BO1 lengthens a spot light's reach to its radius over cosHalfFovOuter")
{
    // a spot 72 units above the tested corners, 75.5 away: past its radius of 60, within 60 / cos 45 = 84.9
    const auto spot = Light(2, {80, 16, 200}, {0, 0, 1}, 60, 1);
    CHECK(UpperCornersAgainst(spot, WorldAtWarLookup) == 255);
    CHECK(UpperCornersAgainst(spot, BlackOpsLookup) == 128);
}

TEST_CASE("A spot light with a rotation limit reaches the cone it sweeps")
{
    // facing +x: the corners at x 64 lie 77 degrees off its axis, outside the 45 degree cone and inside 45 + 40 degrees
    const auto fixed = Light(2, {80, 16, 200}, {1, 0, 0}, 200, 1);
    const auto rotating = Light(2, {80, 16, 200}, {1, 0, 0}, 200, 0.76604444);
    for (const auto& lookup : {WorldAtWarLookup, BlackOpsLookup})
    {
        CHECK(UpperCornersAgainst(fixed, lookup) == 255);
        CHECK(UpperCornersAgainst(rotating, lookup) == 170);
    }
}
