#pragma once
// Program contracts: how a translated WaW program reads
// its inputs, constants and textures from a native T6 pass.

#include "core/source_game.h"
#include "core/text.h"
#include "materials/t6_material.h"
#include "materials/waw_material.h"
#include "shaders/runtime_analysis.h"
#include "shaders/techsets.h"

#include <array>
#include <filesystem>
#include <functional>
#include <map>
#include <optional>
#include <set>
#include <string>
#include <vector>

namespace w2b::shaders::runtime
{
    using Json = util::Json;
    namespace fs = std::filesystem;

    const std::string& NativeProgram(const fs::path& root, const std::string& stage, const T6Pass& pass);
    std::string EmbedLiterals(std::string assembly, const WawPass& sourcePass, const std::string& stage);
    Json PixelContract(const std::string& sourceAssembly, const WawPass& sourcePass, const T6Pass& nativePass, const fs::path& nativeRoot, const materials::WawMaterial& sourceMaterial);
    Json PairedPixelContract(const std::string& sourceAssembly, const WawPass& sourcePass, T6Pass& nativePass, const fs::path& nativeRoot, const Json& linked,
                             const std::optional<std::string>& visibility, const materials::WawMaterial& sourceMaterial,
                             const std::optional<std::array<double, 4>>& falloffPlacement, const std::vector<std::array<double, 4>>& blackOpsLightAttenuations,
                             source_game::ProgramReads programReads, materials::T6Material* outputMaterial);
    Json VertexContract(const std::string& sourceAssembly, const WawPass& sourcePass, T6Pass& nativePass, const fs::path& nativeRoot, bool paired,
                        const materials::WawMaterial& sourceMaterial, bool layered, bool trailGeometry);
    // (assembly, adapted pass)
    std::pair<std::string, WawPass> BindLocalLightRamp(std::string assembly, const WawPass& sourcePass, const materials::WawMaterial& sourceMaterial);
    // (assembly, normalized)
    std::pair<std::string, bool> NormalizeSoftParticleDepth(const std::string& assembly, const std::string& pixelAssembly);
    // a code uniform T6 keeps inside a row (extraCamParam: a float at cb0 row 141 .y), bound as a swizzle
    // of that row for the components the source reads; nothing when they do not fit
    std::optional<Json> SubRowUniform(const T6Pass& pass, const Field& field, long long row, const std::set<char>& reads);
    // a vertex program that carries fog visibility in several outputs gets T6's fog where it computes its own
    void AddFogHook(Json& contract, const std::string& sourceAssembly, const T6Pass& nativePass, const fs::path& nativeRoot);
    std::string NativeFogAdapter(const std::string& hlsl, const std::string& sourceAssembly, const Json& contract, const T6Pass& nativePass, const fs::path& nativeRoot);
    void CheckLinkage(const std::string& vertexCode, const std::string& pixelCode);
    void PruneMissingMaterialConstants(T6Pass& nativePass, const materials::T6Material& material, const std::vector<const Json*>& contracts, bool unread);
    bool IsScorchProgram(const materials::WawMaterial& sourceMaterial);
    uint32_t WawHash(const std::string& name);
    uint32_t T6Hash(const std::string& name);

    // Where stock T6 passes keep code constants. Stock T6 shaders share one cbuffer layout, so every stock
    // pass that binds a constant binds it at one place, and a buffer reaches at least as far as the furthest
    // row a stock pass writes.
    struct StockCodeLayout
    {
        std::map<std::pair<long long, long long>, T6PassArg> byValue;         // (arg type, value) -> argument
        std::map<std::pair<long long, long long>, std::set<long long>> rows; // (arg type, buffer) -> rows stock passes write
        std::map<std::pair<long long, long long>, long long> extent;        // (arg type, buffer) -> bytes stock passes reach
    };
    StockCodeLayout CodeLayoutOf(const std::vector<T6TechniqueSet>& stockSets);

    // A T6 light code constant row as HLSL ("t6_cb0[3]") and its use ([buffer, row])
    struct LightCodeRow
    {
        std::string expr;
        Json use;
    };
    using LightRowResolver = std::function<LightCodeRow(const std::string& field)>;

    // the HLSL table a BO1 program's lightAttenuation reads (world::BlackOpsLightAttenuations rows)
    inline constexpr std::string_view BLACK_OPS_ATTENUATION_TABLE = "waw_bo1_light_attenuation";

    // A BO1 light constant as BlackOps.exe sub_740020 sets it, rebuilt from the T6 rows t6zm sub_784740 fills for a
    // light world::StagePrimaryLights staged ({"expr", "uses"}); nothing for a constant both setters fill alike.
    // `spot`: the program draws a spot light.
    std::optional<Json> BlackOpsLightConstant(const std::string& name, bool spot, const LightRowResolver& rows,
                                              const std::vector<std::array<double, 4>>& attenuations);

    // How a translated program's modelLightingSampler scales T6's model-lighting volume ({"rgb_scale", "uses"}). T6
    // stores the light grid palette bytes unchanged (t6zm sub_7540E0 decodes 32 (b/255)^2 and the texel encodes it
    // back), so a source texel is sqrt(8) times T6's. A program that applies hdrControl0 itself before its own sqrt
    // (BO1's: mul_sat r0.xyz, r0, hdrControl0.x) reads that alone; a WaW program has no exposure of its own, so T6's
    // (the hdrControl0 row `hdrRow`) is folded in.
    Json ModelLightingScale(bool appliesOwnExposure, int hdrRow);

    // A source code constant the native programs do not declare, bound to the T6 code constant of the same
    // engine name (OAT's T5 and T6 code constant tables name both): the pass gains its argument where stock
    // passes keep it, else in a row no stock pass writes inside a buffer range stock passes write. The
    // binding ({"buffer", "index"}), or nothing when T6 has no such constant or no row is free.
    std::optional<Json> AddedCodeConstant(T6Pass& pass, const StockCodeLayout& layout, long long argType, const std::string& name, long long row);
} // namespace w2b::shaders::runtime
