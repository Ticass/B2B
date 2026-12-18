#include "core/files.h"
#include "world/primary_lights.h"

#include <catch2/catch_test_macros.hpp>

#include <filesystem>

namespace fs = std::filesystem;
using w2b::util::Json;

namespace
{
    struct Fixture
    {
        fs::path root = fs::temp_directory_path() / "w2b_primary_light_tests";

        Fixture() { fs::create_directories(root); }
        ~Fixture() { fs::remove_all(root); }

        Json Stage(const Json& light) const
        {
            w2b::files::WriteText(root / "source.json", Json{{"lights", Json::array({light})}}.dump());
            w2b::world::StagePrimaryLights(root / "source.json", root / "staged.json", true);
            return Json::parse(w2b::files::ReadText(root / "staged.json")).at("lights").at(0);
        }
    };

    Json Spot()
    {
        return {{"type", 2}, {"radius", 400.0}, {"exponent", 0}, {"cosHalfFovInner", 0.9}, {"cosHalfFovOuter", 0.8},
                {"color", Json::array({1.0, 1.0, 1.0})}, {"defName", "white_light"}};
    }
}

TEST_CASE("a spot light is staged with WaW's cone in falloff and aAbB")
{
    const Fixture fixture;
    const auto staged = fixture.Stage(Spot());
    CHECK(staged.at("aAbB") == Json::array({0.9, 0.8, 1e30, 0.0}));
    CHECK(staged.at("falloff") == Json::array({1.0, 400.0, 1.0, 0.0}));
    CHECK(staged.at("roundness") == 0.5);
}

namespace
{
    // Kino's primary light 29 as the BO1 dumper writes it
    Json BlackOpsSpot()
    {
        auto light = Spot();
        light["radius"] = 200.0;
        light["diffuseColor"] = Json::array({4.03, 3.62, 3.16, 0.0});
        light["aAbB"] = Json::array({0.75, 1.0, 0.75, 1.0});
        light["falloff"] = Json::array({0.0, 200.0, 0.0, 0.0});
        light["attenuation"] = Json::array({1.0, 0.0, 0.0, 0.0});
        light["angle"] = Json::array({0.0, 0.0, 0.0, 1.0});
        light["cookieControl0"] = Json::array({0.0, 0.0, 1.0, 1.0});
        return light;
    }
}

TEST_CASE("a BO1 spot keeps its own cone, with falloff ends T6's setter remaps as BO1's does")
{
    const Fixture fixture;
    const auto staged = fixture.Stage(BlackOpsSpot());
    CHECK(staged.at("aAbB") == Json::array({0.75, 1.0, 0.75, 1.0}));
    // falloff.z equal to falloff.x: one unit apart, so T6's remap gives BO1's (1, -x)
    CHECK(staged.at("falloff") == Json::array({0.0, 200.0, 1.0, 0.0}));
    CHECK(staged.at("roundness") == 1.0);
    CHECK(staged.at("dAttenuation") == 0);
    CHECK(staged.at("cookieControl0") == Json::array({0.0, 0.0, 1.0, 1.0}));
}

TEST_CASE("BO1 lights index their attenuation rows in dAttenuation")
{
    const Fixture fixture;
    auto second = BlackOpsSpot();
    second["attenuation"] = Json::array({1.0, 0.01, 0.0001, 0.0});
    second["falloff"] = Json::array({0.0, 400.0, 0.0, 400.0});
    w2b::files::WriteText(fixture.root / "source.json", Json{{"lights", Json::array({BlackOpsSpot(), second, BlackOpsSpot()})}}.dump());
    w2b::world::StagePrimaryLights(fixture.root / "source.json", fixture.root / "staged.json", true);
    const auto staged = Json::parse(w2b::files::ReadText(fixture.root / "staged.json")).at("lights");
    CHECK(staged.at(0).at("dAttenuation") == 0);
    CHECK(staged.at(1).at("dAttenuation") == 1);
    CHECK(staged.at(2).at("dAttenuation") == 0);
    // falloff.w equal to falloff.y: one unit inside, so T6's remap gives BO1's (-1, y)
    CHECK(staged.at(1).at("falloff") == Json::array({0.0, 400.0, 1.0, 399.0}));
    const auto attenuations = w2b::world::ReadBlackOpsLightAttenuations(fixture.root / "source.json");
    REQUIRE(attenuations.has_value());
    REQUIRE(attenuations->rows.size() == 2);
    CHECK(attenuations->rows[1] == std::array<double, 4>{1.0 + 0.000015287891, 0.01, 0.0001, 1.0});
}

TEST_CASE("a BO1 light whose falloff T6's setter would move fails to stage")
{
    const Fixture fixture;
    auto light = BlackOpsSpot();
    light["falloff"] = Json::array({0.0, 200.0, 0.0, 300.0});
    w2b::files::WriteText(fixture.root / "source.json", Json{{"lights", Json::array({light})}}.dump());
    CHECK(w2b::world::StagePrimaryLights(fixture.root / "source.json", fixture.root / "staged.json", true).contains("error"));
}

TEST_CASE("WaW lights carry no BO1 attenuation rows")
{
    const Fixture fixture;
    w2b::files::WriteText(fixture.root / "source.json", Json{{"lights", Json::array({Spot()})}}.dump());
    CHECK_FALSE(w2b::world::ReadBlackOpsLightAttenuations(fixture.root / "source.json").has_value());
}

TEST_CASE("a WaW light's gamma colour is staged linear")
{
    const Fixture fixture;
    auto light = Spot();
    light["color"] = Json::array({0.5, 2.0, 3.0});
    CHECK(fixture.Stage(light).at("color") == Json::array({0.25, 4.0, 9.0}));
}

TEST_CASE("a light that carries diffuseColor keeps its linear colour")
{
    const Fixture fixture;
    auto light = Spot();
    light["color"] = Json::array({0.5, 2.0, 3.0});
    light["diffuseColor"] = Json::array({0.5, 2.0, 3.0, 1.0});
    CHECK(fixture.Stage(light).at("color") == Json::array({0.5, 2.0, 3.0}));
}

TEST_CASE("a BO1 light whose specular colour differs from its diffuse one is reported")
{
    const Fixture fixture;
    auto light = Spot();
    light["index"] = 7;
    light["diffuseColor"] = Json::array({1.0, 0.5, 0.25, 1.0});
    light["specularColor"] = Json::array({1.0, 0.5, 0.25, 1.0});
    w2b::files::WriteText(fixture.root / "source.json", Json{{"lights", Json::array({light})}}.dump());
    CHECK(w2b::world::StagePrimaryLights(fixture.root / "source.json", fixture.root / "staged.json", true).at("specular_differs").empty());
    light["specularColor"] = Json::array({0.0, 0.0, 0.0, 1.0});
    w2b::files::WriteText(fixture.root / "source.json", Json{{"lights", Json::array({light})}}.dump());
    CHECK(w2b::world::StagePrimaryLights(fixture.root / "source.json", fixture.root / "staged.json", true).at("specular_differs") == Json::array({7}));
}
