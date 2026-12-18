// The map's sun sprite and flare (see sun_flare_stage.h).
#include "sun_flare_stage.h"

#include "core/asset_paths.h"
#include "core/files.h"
#include "extract/stockwaw.h"
#include "materials/donor_index.h"
#include "pipeline/materials_stage.h"
#include "world/sun_flare.h"

#include <algorithm>
#include <map>

namespace w2b::pipeline
{
    namespace
    {
        namespace fs = std::filesystem;

        std::string Generic(const fs::path& path)
        {
            return files::Utf8(path.generic_wstring());
        }

        std::optional<fs::path> FindFile(const std::vector<fs::path>& roots, const fs::path& relative)
        {
            for (const auto& root : roots)
                if (fs::is_regular_file(root / relative))
                    return root / relative;
            return std::nullopt;
        }

        void AddStrings(std::vector<std::string>& out, const util::Json& strings)
        {
            for (const auto& text : strings)
                out.push_back(text.get<std::string>());
        }

        // the map's roots, then the stock BO1 zone defining each material the map does not
        std::vector<fs::path> MaterialRoots(const SunFlareRequest& request, const std::set<std::string>& names, std::vector<std::string>& warnings)
        {
            auto roots = request.roots;
            if (!request.stock)
                return roots;
            for (const auto& name : names)
            {
                if (FindFile(roots, assets::MaterialPath(name)))
                    continue;
                const auto hit = request.stock->RootFor("material", name);
                if (!hit)
                    continue;
                warnings.push_back("BO1_STOCK_ASSET material " + name + ": the sun file's material, from stock zone " + hit->first);
                if (std::find(roots.begin(), roots.end(), hit->second) == roots.end())
                    roots.push_back(hit->second);
            }
            return roots;
        }

        // BO2's material of the same name, only for a material the whole source lookup lacks (StageNative reports BO2_FALLBACK)
        std::map<std::string, fs::path> Bo2Fallbacks(const SunFlareRequest& request, const std::set<std::string>& names, const std::vector<fs::path>& roots)
        {
            std::vector<fs::path> candidates{request.stockMaterials.parent_path()};
            if (request.bo2Root)
                candidates.push_back(*request.bo2Root / "raw");
            std::map<std::string, fs::path> fallbacks;
            for (const auto& name : names)
                if (!FindFile(roots, assets::MaterialPath(name)))
                    if (const auto candidate = FindFile(candidates, assets::MaterialPath(name)))
                        fallbacks.emplace(name, *candidate);
            return fallbacks;
        }

        // ports the materials under SUN_MATERIAL_PREFIX; false when one of them could not be ported
        bool StageSunMaterials(const SunFlareRequest& request, const std::set<std::string>& names, SunFlareStage& stage)
        {
            MaterialStageRequest materials;
            materials.names = names;
            materials.roots = MaterialRoots(request, names, stage.warnings);
            materials.stockMaterials = request.stockMaterials;
            materials.projectRoot = request.projectRoot;
            materials.techsetRoot = request.techsetRoot;
            materials.donors = materials::IndexUsableDonors(request.stockMaterials, request.techsetRoot);
            materials.nativeFallbacks = Bo2Fallbacks(request, names, materials.roots);
            materials.programReads = request.programReads;
            for (const auto& name : names)
                materials.rename.emplace(name, std::string(SUN_MATERIAL_PREFIX) + name);
            bool complete = true;
            for (auto& outcome : StageMaterials(materials))
            {
                AddStrings(stage.warnings, outcome.warnings);
                AddStrings(stage.errors, outcome.errors);
                for (auto& image : outcome.images)
                    stage.images.push_back(std::move(image));
                if (!outcome.entry)
                {
                    complete = false;
                    continue;
                }
                stage.techsets.insert(outcome.techset);
                stage.materials.push_back(std::move(*outcome.entry));
            }
            return complete;
        }
    } // namespace

    SunFlareStage StageSunFlare(const SunFlareRequest& request)
    {
        SunFlareStage stage;
        const auto output = request.projectRoot / SUN_FLARE_FILE;
        fs::remove(output);
        const auto relative = fs::path("sun") / files::FromUtf8(world::SunFileStem(request.worldName) + ".sun");
        stage.source = FindFile(request.roots, relative);
        if (!stage.source)
        {
            stage.warnings.push_back("SUN_FILE_ABSENT " + Generic(relative) +
                                     ": no zone of the map ships it; BO1 warned and drew no sun sprite, flare, blind or glare (sub_735D30)");
            return stage;
        }
        const auto read = world::ReadSunFile(files::ReadText(*stage.source), Generic(relative));
        stage.warnings.insert(stage.warnings.end(), read.warnings.begin(), read.warnings.end());
        auto flare = world::ToSunFlare(read.dvars);
        if (flare.spriteMaterial.empty() || flare.flareMaterial.empty())
        {
            stage.errors.push_back("UNSUPPORTED_SUN_FLARE " + Generic(relative) +
                                   ": an empty sprite or flare shader draws BO1's default material (sub_735A30); the converted world draws no sun flare");
            return stage;
        }
        if (!StageSunMaterials(request, {flare.spriteMaterial, flare.flareMaterial}, stage))
        {
            stage.errors.push_back("UNSUPPORTED_SUN_FLARE " + Generic(relative) + ": its materials " + flare.spriteMaterial + " and " + flare.flareMaterial +
                                   " did not all port; the converted world draws no sun flare");
            return stage;
        }
        flare.spriteMaterial = std::string(SUN_MATERIAL_PREFIX) + flare.spriteMaterial;
        flare.flareMaterial = std::string(SUN_MATERIAL_PREFIX) + flare.flareMaterial;
        fs::create_directories(output.parent_path());
        files::WriteText(output, world::SunFlareJsonText(flare));
        stage.staged = true;
        return stage;
    }
} // namespace w2b::pipeline
