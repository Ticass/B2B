#pragma once
// Bind translated WaW programs to measured native
// T6 material passes (contracts, adapters, technique set rewrite).

#include "core/source_game.h"
#include "core/text.h"
#include "materials/t6_material.h"
#include "materials/waw_material.h"
#include "shaders/output.h"
#include "shaders/techsets.h"

#include <filesystem>
#include <optional>
#include <array>
#include <vector>

namespace w2b::shaders
{
    struct BindOptions
    {
        std::optional<std::array<double, 4>> falloffPlacement; // where the map's primary-light falloff sits in T6's light constants
        bool lightShadows = true;
        bool trailGeometry = false;
        // what the source engine left inside each model-lighting block, which the translated programs read at its centre
        source_game::ProgramReads programReads;
        // BO1's lightAttenuation per primary light, indexed by the staged dAttenuation (world::BlackOpsLightAttenuations)
        std::vector<std::array<double, 4>> blackOpsLightAttenuations;
    };

    // shaderruntime.bind_material (with nativeprobes.bind on the result):
    // rewrites output_material's technique set, writes the bound programs to
    // `output` and returns the runtime report
    util::Json BindMaterial(const materials::WawMaterial& sourceMaterial, materials::T6Material& outputMaterial, const std::vector<std::filesystem::path>& roots, Output& output,
                          const std::filesystem::path& nativeRoot, const BindOptions& options = {});
    // the source technique that T6 slot `slot` draws, if the source set has one for it
    std::optional<int> SourceTechniqueIndex(const materials::WawMaterial& sourceMaterial, const WawTechniqueSet& set, int slot);
    // shaderruntime.apply_source_pass_states: the T6 slots changed
    std::vector<int> ApplySourcePassStates(const materials::WawMaterial& sourceMaterial, materials::T6Material& outputMaterial, const util::Json& runtime);
    // nativeprobes.bind: native probe readers adapted to WaW cube channels;
    // reads and writes technique sets and programs in `output`
    int BindNativeProbes(materials::T6Material& material, Output& output, const std::filesystem::path& stock);
    // a stock program disassembly, cached by path
    const std::string& AssemblyOf(const std::filesystem::path& path);
} // namespace w2b::shaders
