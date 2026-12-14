#include "materials/prepare.h"

#include "core/files.h"
#include "core/parallel.h"
#include "materials/material.h"
#include "materials/techsets.h"
#include "materials/waw_material_json.h"

#include <algorithm>
#include <map>
#include <mutex>

namespace w2b::materials
{
    using util::Json;
    using files::fs::path;

    Donors::Donors(const Json& paths)
            {
                for (const auto& [name, source] : paths.items())
                {
                    candidates.push_back(ParseTechnique(name));
                    paths_.emplace(name, files::FromUtf8(source.get<std::string>()));
                }
            }

    const T6Material& Donors::Get(const std::string& name)
            {
                // The stock donor files are shared by many converted materials.
                std::lock_guard guard(lock_);
                auto it = cached_.find(name);
                if (it == cached_.end())
                    it = cached_.emplace(name, ReadT6Material(paths_.at(name))).first;
                return it->second;
            }

    namespace
    {
        bool HasSemantic(const WawMaterial& material, std::string_view semantic)
        {
            return std::ranges::any_of(material.textures, [&](const WawTexture& t) { return t.semantic == semantic; });
        }

        // the colour-writing state most of the material's techniques use
        const WawStateBits* DominantColorState(const WawMaterial& material)
        {
            std::map<int, int> uses;
            for (const int index : material.stateBitsEntry)
                if (index >= 0 && static_cast<std::size_t>(index) < material.stateBits.size() && material.stateBits[index].colorWriteRgb)
                    ++uses[index];
            const auto best = std::ranges::max_element(uses, {}, [](const auto& entry) { return entry.second; });
            return best == uses.end() ? nullptr : &material.stateBits[best->first];
        }

        char BlendLetter(const WawStateBits* state)
        {
            if (!state)
                return 'r';
            if (state->srcBlendRgb != "one" || state->dstBlendRgb != "zero")
                return 'b';
            return state->alphaTest.empty() || state->alphaTest == "disabled" ? 'r' : 't';
        }

    }

    SourceSurface SurfaceOf(const WawMaterial& material)
    {
        return {BlendLetter(DominantColorState(material)), HasSemantic(material, "normalMap"), HasSemantic(material, "specularMap")};
    }

    MaterialSelection SelectMaterial(const WawMaterial& input, bool programs, bool layered, Donors& donors)
        {
            const auto& original = input.techniqueSet;
            auto source = SourceTechnique(input);
            const auto alternatives = LastResort(source, SurfaceOf(input));
            auto alternative = alternatives.begin();
            bool approximated = false;
            std::string firstError;
            std::vector<std::string> attempts;
            std::set<std::string> rejected;
            for (;;)
            {
                Match match;
                try
                {
                    match = MatchTechnique(source, donors.candidates, rejected, programs, layered);
                }
                catch (const TechniqueError& error)
                {
                    if (firstError.empty())
                        firstError = error.what();
                    if (alternative != alternatives.end())
                    {
                        source = *alternative++;
                        approximated = true;
                        rejected.clear();
                        continue;
                    }
                    if (!attempts.empty())
                    {
                        firstError += "; rejected: ";
                        for (std::size_t i = 0; i < attempts.size(); ++i)
                            firstError += (i ? "; " : "") + attempts[i];
                    }
                    MaterialSelection failed;
                    failed.error = firstError;
                    return failed;
                }

                auto notes = match.notes;
                if (approximated)
                    notes.push_back("APPROXIMATED: no T6 rule for '" + original + "', drawn as '" + source + "'");
                try
                {
                    auto material = BuildMaterial(input, donors.Get(match.target), notes);
                    for (const auto& attempt : attempts)
                        notes.push_back(attempt + ", not used");
                    return {std::nullopt, match.target, match.cost, std::move(match.notes), std::move(notes), std::move(material),
                            approximated ? std::optional(source) : std::nullopt};
                }
                catch (const TechniqueError& error)
                {
                    attempts.push_back(match.target + ": " + error.what());
                    rejected.insert(std::move(match.target));
                }
            }
        }
}
