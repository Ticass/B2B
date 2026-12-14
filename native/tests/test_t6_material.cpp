// T6 material documents load into T6Material and write back byte for byte.
#include "core/files.h"
#include "materials/t6_material.h"

#include <catch2/catch_test_macros.hpp>

#include <cstdlib>
#include <nlohmann/json.hpp>

namespace
{
    constexpr std::string_view material = R"({
  "$schema": "http://openassettools.dev/schema/material.v1.json",
  "_game": "t6",
  "_type": "material",
  "_version": 1,
  "cameraRegion": "lit",
  "constants": [
    {
      "literal": [
        1.0,
        0.5,
        0.25,
        1.0
      ],
      "name": "colorTint"
    }
  ],
  "contents": 1,
  "gameFlags": [
    "100"
  ],
  "layeredSurfaceTypes": 536870912,
  "sortKey": 4,
  "stateBits": [
    {
      "alphaTest": "gt0",
      "blendOpAlpha": "add",
      "blendOpRgb": "add",
      "colorWriteAlpha": true,
      "colorWriteRgb": true,
      "cullFace": "back",
      "depthTest": "less_equal",
      "depthWrite": true,
      "dstBlendAlpha": "zero",
      "dstBlendRgb": "zero",
      "polygonOffset": "offset0",
      "polymodeLine": false,
      "srcBlendAlpha": "one",
      "srcBlendRgb": "one",
      "stencilFront": {
        "fail": "keep",
        "func": "always",
        "pass": "replace",
        "zfail": "keep"
      }
    }
  ],
  "stateBitsEntry": [
    0,
    -1
  ],
  "stateFlags": 3,
  "surfaceFlags": 13631488,
  "surfaceTypeBits": 0,
  "techniqueSet": "mc_lit_sm_r0c0n0s0",
  "textureAtlas": {
    "columns": 1,
    "rows": 1
  },
  "textures": [
    {
      "image": "~-gcamo_bark",
      "isMatureContent": false,
      "name": "colorMap",
      "samplerState": {
        "clampU": false,
        "clampV": false,
        "clampW": false,
        "filter": "aniso2x",
        "mipMap": "linear"
      },
      "semantic": "colorMap"
    },
    {
      "image": ",$identitynormalmap",
      "isMatureContent": false,
      "nameEnd": "p",
      "nameHash": 1503017986,
      "nameStart": "n",
      "samplerState": {
        "clampU": false,
        "clampV": false,
        "clampW": false,
        "filter": "aniso2x",
        "mipMap": "linear"
      },
      "semantic": "normalMap"
    }
  ]
}
)";
}

TEST_CASE("T6 material documents round-trip byte for byte", "[materials]")
{
    using namespace w2b::materials;
    const auto parsed = T6MaterialFromJson(w2b::util::Json::parse(material));
    CHECK(T6MaterialText(parsed) == material);
    REQUIRE(parsed.FindTexture("colorMap"));
    CHECK(parsed.FindTexture("colorMap")->image == "~-gcamo_bark");
    CHECK(parsed.textures[1].nameHash == 1503017986u);
    CHECK(parsed.stateBits[0].stencilFront->pass == "replace");

    // W2B_MATERIAL_ROUNDTRIP=<folder>: every material document under it
    if (const char* folder = std::getenv("W2B_MATERIAL_ROUNDTRIP"); folder && *folder)
        for (const auto& path : w2b::files::RGlob(w2b::files::FromUtf8(folder), ".json"))
        {
            const auto text = w2b::files::ReadText(path);
            INFO(w2b::files::Utf8(path));
            CHECK(T6MaterialText(ReadT6Material(path)) == text);
        }
}

#include "shaders/techsets.h"

TEST_CASE("T6 technique sets round-trip", "[materials]")
{
    // W2B_TECHSET_ROUNDTRIP=<folder>: every techniquesets document under it
    const char* folder = std::getenv("W2B_TECHSET_ROUNDTRIP");
    if (!folder || !*folder)
        return;
    for (const auto& path : w2b::files::RGlob(w2b::files::FromUtf8(folder), ".json"))
    {
        if (w2b::files::Utf8(path).find("techniquesets") == std::string::npos || w2b::files::Utf8(path).find("waw_techniquesets") != std::string::npos)
            continue;
        INFO(w2b::files::Utf8(path));
        const auto data = w2b::util::Json::parse(w2b::files::ReadText(path));
        const auto written = w2b::shaders::ToJson(w2b::shaders::T6TechniqueSetFromJson(data));
        // key order aside: an argument the runtime added type-first is written sorted
        CHECK(w2b::util::Json::diff(data, written).empty());
    }
}

TEST_CASE("JSON documents match by content", "[parity]")
{
    // W2B_JSON_PAIRS=<file>: lines "<base>|<new>"; each pair must hold the same document, key order aside
    const char* list = std::getenv("W2B_JSON_PAIRS");
    if (!list || !*list)
        return;
    const auto pairs = w2b::files::ReadText(w2b::files::FromUtf8(list)); // SplitLines views into it
    for (const auto line : w2b::util::SplitLines(pairs))
    {
        const auto bar = line.find('|');
        if (bar == std::string_view::npos)
            continue;
        const auto base = w2b::files::FromUtf8(std::string(line.substr(0, bar)));
        const auto fresh = w2b::files::FromUtf8(std::string(line.substr(bar + 1)));
        INFO(std::string(line.substr(bar + 1)));
        const auto a = nlohmann::json::parse(w2b::files::ReadText(base));
        const auto b = nlohmann::json::parse(w2b::files::ReadText(fresh));
        INFO((a == b ? std::string() : nlohmann::json::diff(a, b).dump().substr(0, 600)));
        CHECK(a == b);
    }
}

#include "materials/material.h"

namespace
{
    w2b::materials::WawTexture SourceTexture(std::string name, std::string semantic, std::string image)
    {
        w2b::materials::WawTexture texture;
        texture.name = std::move(name);
        texture.semantic = std::move(semantic);
        texture.image = std::move(image);
        return texture;
    }
} // namespace

TEST_CASE("a donor slot binds the only source texture of its semantic", "[materials]")
{
    w2b::materials::T6Material donor;
    donor.techniqueSet = "mc_lit_sm_t0c0";
    donor.textures.push_back({"colorMap", {}, {}, {}, "colorMap", false, {}, ",$white"});
    w2b::materials::WawMaterial source;
    source.techniqueSet = "mc_sw4_3d_char_skin";
    source.textures = {SourceTexture("Diffuse_MapSampler", "colorMap", "head_c"), SourceTexture("Normal_Map", "normalMap", "head_n"),
                       SourceTexture("Detail_Map", "normalMap", "pores")};
    std::vector<std::string> notes;
    const auto built = w2b::materials::BuildMaterial(source, donor, notes);
    REQUIRE(built.textures.size() == 1);
    CHECK(built.textures[0].image == "head_c");
    CHECK(notes.size() == 2); // the semantic binding, and both unbound normal maps
}

TEST_CASE("a donor slot whose semantic several source textures share stays unbound", "[materials]")
{
    w2b::materials::T6Material donor;
    donor.textures.push_back({"normalMap", {}, {}, {}, "normalMap", false, {}, ",$identitynormalmap"});
    w2b::materials::WawMaterial source;
    source.techniqueSet = "mc_sw4_3d_char_skin";
    source.textures = {SourceTexture("Normal_Map", "normalMap", "head_n"), SourceTexture("Detail_Map", "normalMap", "pores")};
    std::vector<std::string> notes;
    const auto built = w2b::materials::BuildMaterial(source, donor, notes);
    CHECK(built.textures[0].image == ",$identitynormalmap");
}

#include "materials/techsets.h"

#include <algorithm>

TEST_CASE("BO1 layer tokens with two-letter features parse as layers", "[materials]")
{
    const auto technique = w2b::materials::ParseTechnique("mc_l_sm_r0c0n0s0sc0x0_clrdtl_hero");
    REQUIRE(technique.layers.size() == 1);
    CHECK(technique.layers[0].blend == 'r');
    CHECK(technique.layers[0].features == std::set<std::string, std::less<>>{"c", "n", "s", "sc", "x"});
    CHECK(technique.modifiers == std::vector<std::string>{"clrdtl", "hero"});
}

TEST_CASE("a BO1 feature T6 lacks is dropped and reported", "[materials]")
{
    const std::vector candidates{w2b::materials::ParseTechnique("mc_lit_sm_r0c0n0s0_4w3wqfe5")};
    const auto match = w2b::materials::MatchTechnique("mc_l_sm_r0c0n0s0sc0x0", candidates, {}, false, false);
    CHECK(match.target == "mc_lit_sm_r0c0n0s0_4w3wqfe5");
    CHECK(std::ranges::count(match.notes, std::string("layer 0: 'sc' dropped")) == 1);
}

#include "materials/prepare.h"

TEST_CASE("an unmatched normal-mapped source technique falls back to a normal-mapped lit donor first", "[materials]")
{
    const auto order = w2b::materials::LastResort("mc_sw4_3d_char_skin", {'r', true, true});
    REQUIRE(order.size() >= 3);
    CHECK(order[0] == "mc_l_sm_r0c0n0s0");
    CHECK(order[1] == "mc_l_sm_r0c0n0");
    CHECK(order[2] == w2b::materials::LastResort("mc_sw4_3d_char_skin").front());
    CHECK(w2b::materials::LastResort("mc_sw4_3d_char_skin", {'r', false, true}) == w2b::materials::LastResort("mc_sw4_3d_char_skin"));
}

TEST_CASE("the source surface comes from the material's dominant colour state and texture semantics", "[materials]")
{
    w2b::materials::WawMaterial source;
    w2b::materials::WawStateBits opaque;
    opaque.srcBlendRgb = "one", opaque.dstBlendRgb = "zero", opaque.alphaTest = "disabled", opaque.colorWriteRgb = true;
    auto blended = opaque;
    blended.srcBlendRgb = "srcalpha", blended.dstBlendRgb = "invsrcalpha";
    source.stateBits = {blended, opaque};
    source.stateBitsEntry = {0, 1, 1, 1};
    source.textures.push_back({.semantic = "normalMap"});
    const auto surface = w2b::materials::SurfaceOf(source);
    CHECK(surface.blend == 'r');
    CHECK(surface.normalMap);
    CHECK_FALSE(surface.specularMap);
}

TEST_CASE("named material constants take the hash their game's passes use", "[materials]")
{
    // BO1's mc_sw4_3d_char_skin passes name Reflection_Amount by 211931156 (c | 0x20 per character)
    w2b::materials::WawMaterial skin;
    skin.constants.push_back({.name = "Reflection_Amount"});
    skin.constants.push_back({.name = "unnamed", .nameHash = 7u});
    w2b::materials::ResolveNameHashes(skin, "t5");
    CHECK(skin.constants[0].nameHash == 211931156u);
    CHECK(skin.constants[1].nameHash == 7u);
}

#include "shaders/runtime.h"

namespace
{
    // a set in WaW's slot order: 4 unlit, 5 emissive, 8 lit
    w2b::shaders::WawTechniqueSet SourceSet(const std::string& unlit, const std::string& lit)
    {
        w2b::shaders::WawTechniqueSet set;
        set.types.resize(59);
        set.types[4] = "unlit";
        set.types[5] = "emissive";
        set.types[8] = "lit";
        set.techniques.resize(59);
        set.techniques[4] = w2b::shaders::WawTechnique{unlit, {}};
        set.techniques[8] = w2b::shaders::WawTechnique{lit, {}};
        return set;
    }

    w2b::materials::WawStateBits Blend(std::string src, std::string dst)
    {
        w2b::materials::WawStateBits state;
        state.srcBlendRgb = std::move(src);
        state.dstBlendRgb = std::move(dst);
        state.blendOpRgb = "add";
        state.alphaTest = "disabled";
        state.colorWriteRgb = true;
        return state;
    }
} // namespace

TEST_CASE("a source set drawing its unlit technique when lit feeds T6's emissive slot", "[shaders]")
{
    w2b::materials::WawMaterial decal;
    decal.techniqueSet = "wc_unlitdecalblend_multiply";
    const auto unlitWhenLit = SourceSet("pimp_technique_unlitdecalblend_e975f8dd", "pimp_technique_unlitdecalblend_e975f8dd");
    CHECK(w2b::shaders::SourceTechniqueIndex(decal, unlitWhenLit, 2) == 4);
    CHECK(w2b::shaders::SourceTechniqueIndex(decal, unlitWhenLit, 3) == 4);

    w2b::materials::WawMaterial wall;
    wall.techniqueSet = "wc_l_sm_r0c0";
    const auto lit = SourceSet("pimp_technique_vertexcolorshaded_445818d", "pimp_technique_lmap_1f91e4d4");
    CHECK(w2b::shaders::SourceTechniqueIndex(wall, lit, 3) == std::nullopt);
}

TEST_CASE("T6 slots draw the source technique of the same type, in the source game's own order", "[shaders]")
{
    // BO1's order (TechsetConstantsT5.h): 10 lit, 13 lit spot, 31 lit dlight glight
    w2b::shaders::WawTechniqueSet set;
    set.types.resize(40);
    set.techniques.resize(40);
    for (const auto& [index, type] : std::vector<std::pair<size_t, std::string>>{{4, "unlit"}, {10, "lit"}, {13, "lit spot"}, {31, "lit dlight glight"}})
    {
        set.types[index] = type;
        set.techniques[index] = w2b::shaders::WawTechnique{"technique_" + type, {}};
    }
    w2b::materials::WawMaterial wall;
    wall.techniqueSet = "wc_l_sm_r0c0";
    CHECK(w2b::shaders::SourceTechniqueIndex(wall, set, 4) == 10);
    CHECK(w2b::shaders::SourceTechniqueIndex(wall, set, 15) == 31);
    // T6's spot cookie shapes, which BO1 lacks, draw BO1's plain spot technique
    CHECK(w2b::shaders::SourceTechniqueIndex(wall, set, 9) == 13);
    CHECK(w2b::shaders::SourceTechniqueIndex(wall, set, 13) == std::nullopt);
}

TEST_CASE("a self-lit source pass bound to the emissive slot brings its blend", "[shaders]")
{
    w2b::materials::WawMaterial decal;
    decal.techniqueSet = "wc_unlitdecalblend_multiply";
    decal.stateBits = {Blend("zero", "srccolor")};
    decal.stateBitsEntry = {-1, -1, -1, -1, 0};

    w2b::materials::T6Material donor;
    donor.stateBits = {w2b::materials::ToT6(Blend("srcalpha", "invsrcalpha")), w2b::materials::ToT6(Blend("zero", "srccolor"))};
    donor.stateBitsEntry = {-1, -1, 1, 0};
    w2b::util::Json runtime{{"active", w2b::util::Json::array({w2b::util::Json{{"slot", 2}}, w2b::util::Json{{"slot", 3}}})}};
    runtime["source_states"]["2"] = 4;
    runtime["source_states"]["3"] = 4;

    const auto changed = w2b::shaders::ApplySourcePassStates(decal, donor, runtime);
    CHECK(changed == std::vector<int>{3});
    const auto& emissive = donor.stateBits[static_cast<size_t>(donor.stateBitsEntry[3])];
    CHECK(emissive.srcBlendRgb == "zero");
    CHECK(emissive.dstBlendRgb == "srccolor");
}
