// The map's sun flare: a .sun file read as BO1 reads it, T6's sunflare_t
// arithmetic and the stage that ports it (world/sun_flare.h, pipeline/sun_flare_stage.h)
#include "core/files.h"
#include "core/text.h"
#include "pipeline/sun_flare_stage.h"
#include "world/sun_flare.h"

#include <catch2/catch_approx.hpp>
#include <catch2/catch_test_macros.hpp>

#include <algorithm>
#include <random>

namespace
{
    namespace fs = std::filesystem;
    using namespace w2b;

    // a sun file as BO1 maps ship it (zombie_theater.sun's layout and values)
    constexpr std::string_view THEATER_SUN = "r_sr_sunsprite_shader \"sun_flare\"\n"
                                             "r_sunflare_shader \"sun_flare\"\n"
                                             "r_sunsprite_size \"16\"\n"
                                             "r_sun_fx_position \"224 100 0\"\n"
                                             "\n"
                                             "r_sunflare_min_size \"275\"\n"
                                             "r_sunflare_max_size \"375\"\n"
                                             "r_sunflare_min_angle \"45\"\n"
                                             "r_sunflare_max_angle \"35\"\n"
                                             "r_sunflare_max_alpha \"0.83\"\n"
                                             "r_sunflare_fadein \"0.15\"\n"
                                             "r_sunflare_fadeout \"0.15\"\n"
                                             "\n"
                                             "r_sunblind_min_angle \"30\"\n"
                                             "r_sunblind_max_angle \"5\"\n"
                                             "r_sunblind_max_darken \"0\"\n"
                                             "r_sunblind_fadein \"0.25\"\n"
                                             "r_sunblind_fadeout \"0.25\"\n"
                                             "\n"
                                             "r_sunglare_min_angle \"45\"\n"
                                             "r_sunglare_max_angle \"35\"\n"
                                             "r_sunglare_max_lighten \"0\"\n"
                                             "r_sunglare_fadein \"0.5\"\n"
                                             "r_sunglare_fadeout \"0.5\"\n";

    bool HasWarning(const std::vector<std::string>& warnings, std::string_view start)
    {
        return std::any_of(warnings.begin(), warnings.end(), [&](const std::string& w) { return w.starts_with(start); });
    }

    struct Project
    {
        fs::path root = fs::temp_directory_path() / ("w2b-sun-flare-" + std::to_string(std::random_device{}()));
        fs::path zone = root / "zone", stage = root / "stage", stock = root / "t6/materials";

        Project()
        {
            fs::create_directories(zone / "sun");
            fs::create_directories(stage);
            fs::create_directories(stock);
        }
        ~Project()
        {
            std::error_code error;
            fs::remove_all(root, error);
        }
        Project(const Project&) = delete;
        Project& operator=(const Project&) = delete;

        pipeline::SunFlareRequest Request() const
        {
            pipeline::SunFlareRequest request;
            request.projectRoot = stage;
            request.roots = {zone};
            request.worldName = "maps/test_map.d3dbsp";
            request.stockMaterials = stock;
            return request;
        }
    };

    // a stock T6 2d material: the BO2 equivalent the stage falls back to
    void WriteStockMaterial(const fs::path& folder, const std::string& name)
    {
        const util::Json material{{"_type", "material"},     {"layeredSurfaceTypes", 0}, {"surfaceFlags", 0},  {"contents", 0},
                                  {"gameFlags", util::Json::array()}, {"sortKey", 43}, {"textureAtlas", nullptr}, {"surfaceTypeBits", 0},
                                  {"stateBitsEntry", util::Json::array()}, {"stateFlags", 0}, {"cameraRegion", "none"}, {"techniqueSet", "2d"},
                                  {"textures", util::Json::array()}, {"constants", util::Json::array()}, {"stateBits", util::Json::array()}};
        files::WriteText(folder / files::FromUtf8(name + ".json"), util::JsonDumps(material, 2));
    }
}

TEST_CASE("a BO1 sun file sets the dvars it names and warns on the ones BO1 does not know", "[sun]")
{
    const auto read = world::ReadSunFile(THEATER_SUN, "sun/zombie_theater.sun");
    // r_sr_sunsprite_shader is no BO1 dvar: the sprite keeps r_sunsprite_shader's default
    REQUIRE(read.warnings.size() == 1);
    CHECK(read.warnings[0].starts_with("SUN_DVAR_UNKNOWN sun/zombie_theater.sun:1"));
    CHECK(read.dvars.spriteShader == "sun");
    CHECK(read.dvars.flareShader == "sun_flare");
    CHECK(read.dvars.flareMinSize == 275);
    CHECK(read.dvars.blindMaxDarken == 0);
    CHECK(read.dvars.fxPosition == std::array<double, 3>{224, 100, 0});
}

TEST_CASE("a sun dvar the file leaves out keeps BO1's registered default", "[sun]")
{
    const auto read = world::ReadSunFile("r_sunflare_min_size \"100\"\n", "sun/x.sun");
    CHECK(read.warnings.empty());
    CHECK(read.dvars.flareMinSize == 100);
    CHECK(read.dvars.flareMaxSize == 2500);
    CHECK(read.dvars.blindFadeOut == 3);
    CHECK(read.dvars.glareMaxLighten == 0.75);
}

TEST_CASE("a sun value outside the dvar's domain keeps the default, reported", "[sun]")
{
    const auto read = world::ReadSunFile("r_sunflare_max_alpha \"2\"\nr_sunflare_min_angle \"wide\"\nr_sun_fx_position \"10 20\"\n", "sun/x.sun");
    CHECK(read.dvars.flareMaxAlpha == 1);
    CHECK(read.dvars.flareMinAngle == 45);
    CHECK(read.dvars.fxPosition == std::array<double, 3>{0, 0, 0});
    REQUIRE(read.warnings.size() == 3);
    for (const auto& warning : read.warnings)
        CHECK(warning.starts_with("SUN_VALUE_INVALID"));
}

TEST_CASE("sun dvar names match without case and comments are skipped", "[sun]")
{
    const auto read = world::ReadSunFile("// tuned by hand\nR_SUNFLARE_MAX_SIZE \"300\" // trailing\n/* r_sunflare_min_size \"5\" */\n", "sun/x.sun");
    CHECK(read.warnings.empty());
    CHECK(read.dvars.flareMaxSize == 300);
    CHECK(read.dvars.flareMinSize == 0);
}

TEST_CASE("the sun flare carries sub_735A30's halved sizes, cosines, milliseconds and direction", "[sun]")
{
    const auto flare = world::ToSunFlare(world::ReadSunFile(THEATER_SUN, "sun/zombie_theater.sun").dvars);
    CHECK(flare.spriteMaterial == "sun");
    CHECK(flare.flareMaterial == "sun_flare");
    CHECK(flare.spriteSize == 16);
    CHECK(flare.flareMinSize == 137.5f);
    CHECK(flare.flareMaxSize == 187.5f);
    CHECK(flare.flareMinDot == Catch::Approx(0.7071068).epsilon(1e-6));
    CHECK(flare.flareMaxDot == Catch::Approx(0.8191520).epsilon(1e-6));
    CHECK(flare.flareMaxAlpha == 0.83f);
    CHECK(flare.flareFadeInTime == 150);
    CHECK(flare.flareFadeOutTime == 150);
    CHECK(flare.blindMinDot == Catch::Approx(0.8660254).epsilon(1e-6));
    CHECK(flare.blindMaxDot == Catch::Approx(0.9961947).epsilon(1e-6));
    CHECK(flare.blindFadeInTime == 250);
    CHECK(flare.glareFadeOutTime == 500);
    // AngleVectors(224, 100, 0): a pitch of 224 degrees points 44 degrees above the horizon
    CHECK(flare.sunFxPosition[0] == Catch::Approx(0.1249125).epsilon(1e-5));
    CHECK(flare.sunFxPosition[1] == Catch::Approx(-0.7084157).epsilon(1e-5));
    CHECK(flare.sunFxPosition[2] == Catch::Approx(0.6946584).epsilon(1e-5));
}

TEST_CASE("BO1 names the sun file after the world without folders or extensions", "[sun]")
{
    CHECK(world::SunFileStem("maps/zombie_theater.d3dbsp") == "zombie_theater");
    CHECK(world::SunFileStem("C:\\dump\\zombie_theater.gfx.bin") == "zombie_theater");
    CHECK(world::SunFileStem("nazi_zombie_prototype") == "nazi_zombie_prototype");
}

TEST_CASE("a map without a sun file stages no sun flare, reported", "[sun]")
{
    const Project project;
    files::WriteText(project.stage / "BSP/sunflare.json", "{}");
    const auto stage = pipeline::StageSunFlare(project.Request());
    CHECK_FALSE(stage.source);
    CHECK_FALSE(stage.staged);
    CHECK(HasWarning(stage.warnings, "SUN_FILE_ABSENT sun/test_map.sun"));
    CHECK_FALSE(fs::exists(project.stage / "BSP/sunflare.json"));
}

TEST_CASE("a sun flare whose material no source defines stages nothing and fails loudly", "[sun]")
{
    const Project project;
    files::WriteText(project.zone / "sun/test_map.sun", "r_sunflare_shader \"lens_flare\"\n");
    const auto stage = pipeline::StageSunFlare(project.Request());
    CHECK(stage.source);
    CHECK_FALSE(stage.staged);
    CHECK(HasWarning(stage.errors, "UNSUPPORTED_SUN_FLARE sun/test_map.sun"));
    CHECK_FALSE(fs::exists(project.stage / "BSP/sunflare.json"));
}

TEST_CASE("the sun flare's materials stage under the converter's namespace with the linker's flare", "[sun]")
{
    const Project project;
    files::WriteText(project.zone / "sun/test_map.sun", THEATER_SUN);
    WriteStockMaterial(project.stock, "sun");
    WriteStockMaterial(project.stock, "sun_flare");
    const auto stage = pipeline::StageSunFlare(project.Request());
    REQUIRE(stage.staged);
    // in no source zone: BO2's same-named materials stand in, each reported
    CHECK(HasWarning(stage.warnings, "BO2_FALLBACK material sun "));
    CHECK(HasWarning(stage.warnings, "BO2_FALLBACK material sun_flare "));
    REQUIRE(stage.materials.size() == 2);
    CHECK(stage.materials[0].name == "bo1_sun/sun");
    CHECK(stage.materials[1].name == "bo1_sun/sun_flare");
    CHECK(fs::exists(project.stage / "materials/bo1_sun/sun_flare.json"));
    CHECK(stage.techsets == std::set<std::string>{"2d"});
    const auto flare = util::Json::parse(files::ReadText(project.stage / "BSP/sunflare.json"));
    CHECK(flare.at("spriteMaterial") == "bo1_sun/sun");
    CHECK(flare.at("flareMaterial") == "bo1_sun/sun_flare");
    CHECK(flare.at("flareFadeInTime") == 150);
    CHECK(flare.at("sunFxPosition").size() == 3);
}
