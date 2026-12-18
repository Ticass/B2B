#pragma once
// The map's sun sprite and flare in the converted world: its sun/<world>.sun
// read as BO1 reads it (world/sun_flare.h), the two materials it names ported
// under the converter's bo1_sun/ namespace, and BSP/sunflare.json for the
// GfxWorld linker, which bakes it into GfxWorld::sun as T6 draws it.

#include "core/source_game.h"
#include "core/text.h"
#include "pipeline/material_record.h"

#include <filesystem>
#include <optional>
#include <set>
#include <string>
#include <vector>

namespace w2b::extract
{
    class StockWaw;
}

namespace w2b::pipeline
{
    struct SunFlareRequest
    {
        std::filesystem::path projectRoot;
        std::vector<std::filesystem::path> roots;   // the map's asset roots, in lookup order
        std::string worldName;                      // the source GfxWorld's name or file ("maps/x.d3dbsp", "x.gfx.bin")
        std::filesystem::path stockMaterials;       // the stock T6 material dump (material donors)
        std::optional<std::filesystem::path> techsetRoot, bo2Root;
        extract::StockWaw* stock = nullptr;         // the zones the source game loads for every map
        source_game::ProgramReads programReads;
    };

    struct SunFlareStage
    {
        std::optional<std::filesystem::path> source; // the .sun file read; none when the map ships none
        bool staged = false;                         // BSP/sunflare.json written
        std::vector<MaterialRecord> materials;
        std::set<std::string> techsets;              // the T6 technique sets the staged materials use
        std::vector<std::string> warnings, errors;
        util::Json images = util::Json::array();     // the report's image records for the staged materials
    };

    inline constexpr std::string_view SUN_MATERIAL_PREFIX = "bo1_sun/";
    inline constexpr std::string_view SUN_FLARE_FILE = "BSP/sunflare.json";

    // Stages the sun flare; removes a stale BSP/sunflare.json when there is nothing to stage.
    SunFlareStage StageSunFlare(const SunFlareRequest& request);
} // namespace w2b::pipeline
