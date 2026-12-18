#pragma once
// The game a map is converted from. Everything the converter knows about a
// source game's install is here, as data: callers ask, they never branch on
// which game it is.

#include <filesystem>
#include <string_view>
#include <vector>

namespace w2b::source_game
{
    // the post-process grade a vision file drives
    enum class VisionFilm
    {
        WorldAtWar, // contrast, brightness, desaturation and a dark-light tint
        BlackOps,   // a filmic S-curve, then a colour film in dark, mid and light zones
    };

    // which reflection probe mips reach the GPU; the shaders pick the mip by gloss
    enum class ProbeMips
    {
        MipZeroOnly, // WaW: faces upload largest mip first with PreLoad after each lock (sub_70F790, sub_73B8D0)
        FullChain,   // BO1: each face uploads smallest mip first, mip 0 last (sub_736370, MIPCUBEMAP in sub_6B6C70)
    };

    // the units of a primary light's colour, which a light entity's script intensity scales: makelight sets the
    // intensity to the colour's largest component and SetLightIntensity stores the script value as given, in BO1
    // (sub_787F50, sub_7883C0) as in T6 (sub_7C26A0, sub_7C2B50)
    enum class LightColor
    {
        Gamma,  // WaW: the colour is gamma, staged squared (world/primary_lights), so a script intensity is squared
        Linear, // BO1: the colour is linear (diffuseColor equals it), staged as it is, so a script intensity carries over
    };

    // what the 8 inner texels of a model's 4x4x4 lighting block hold. The 56 outer texels are the light grid's
    // directional samples, which a program reads along the normal; a program reading the block centre (its
    // baseLightingCoords, unoffset) gets the inner ones. T6 fills only the outer texels and leaves the inner ones zero.
    enum class ModelLightingInterior
    {
        Unfilled,   // WaW: CoDWaW.exe has no mean of the 56 samples (no 1/56 constant): its programs read the block as T6 fills it
        SampleMean, // BO1: sub_70CF40 writes them with the 56 samples' mean (sum times dword_B61548 = 1/56) through sub_70C4D0
    };

    // what a program's read of shadowmapSamplerSun/shadowmapSamplerSpot returns
    enum class ShadowMapRead
    {
        DepthTexel,      // WaW: the stored depth, which the program compares with its own reference
        // BO1: both maps are bound as D3DFMT_D24S8 depth textures (75 in the d3d9 capture of BlackOps.exe: sun 1024x2048,
        // spot 512x2048), so texldl/texldp return the hardware compare of the coordinate's z with the stored depth,
        // which its programs average as the light's visibility
        HardwareCompare,
    };

    // how the game's own shader programs read the textures the engine builds for them
    struct ProgramReads
    {
        ModelLightingInterior modelLightingInterior = ModelLightingInterior::Unfilled;
        ShadowMapRead shadowMap = ShadowMapRead::DepthTexel;
    };

    // which of the 8 light grid corners around a static model's lighting origin the model lookup traces to
    enum class ModelCornerTrace
    {
        // WaW: t4sp sub_71C8E0 traces a corner only when its entry's needsTrace bit for that corner is set (byte 3),
        // and sub_71D440 traces each kept corner again (sub_71C770) before it blends it
        MarkedCornersTwice,
        // BO1: BlackOps.exe sub_70EE50 traces every corner (sub_70ECE0, no needsTrace test at 0x70F0FA) and
        // sub_70F3B0 blends the corners it kept without tracing them again
        EveryCornerOnce,
    };

    // how far a spot primary light reaches when the model lookup tests a corner against it
    enum class SpotLightReach
    {
        Radius,             // WaW: t4sp sub_5953C0 compares the distance with the light's radius
        RadiusOverCosOuter, // BO1: BlackOps.exe sub_640F80 divides a spot's (type 2) radius by its cosHalfFovOuter
    };

    // the static model lighting lookup's rules that differ between the games
    struct ModelLightingLookup
    {
        ModelCornerTrace cornerTrace;
        SpotLightReach spotReach;
    };

    struct SourceGame
    {
        std::string_view engine; // OAT's game tag: the unlinker detects it from the zone header
        std::string_view title;
        std::string_view executable; // the file that identifies an install
        std::vector<std::string_view> zoneFolders; // relative to the install, unlocalized first
        std::vector<std::string_view> baseZones; // zones a zombies session always loads, newest (overriding) first
        std::string_view mapZonePrefix; // the stock zombies map zones
        std::string_view localizedPrefix; // a language's copy of a zone
        std::string_view soundAssetTypes; // OAT's asset types of its sound aliases and loaded sounds, comma-separated
        std::string_view weaponInfoFont; // the font of the stock zombies weaponinfo menu's clip, stock and weapon name texts
        std::string_view waveletBooks; // the install file holding the wavelet image code books; empty when only the Mod Tools have them
        std::string_view weaponFields; // OAT's weapon field table of the game, relative to the checkout: the types of its weapon file keys
        VisionFilm visionFilm;
        ProbeMips probeMips;
        LightColor lightColor;
        ProgramReads programReads;
        ModelLightingLookup modelLookup;
    };

    const SourceGame& WorldAtWar();
    const SourceGame& BlackOps();

    // the source game installed in the folder; null when none is
    const SourceGame* Installed(const std::filesystem::path& install);
    // throws std::runtime_error naming the folder when no source game is installed there
    const SourceGame& Detect(const std::filesystem::path& install);

    // Stock zone search order: the game's zombies map zones, then the rest,
    // localized zones last.
    int ZoneRank(const SourceGame& game, std::string_view zone);

    // The zone file in the first of the game's zone folders that holds it;
    // empty when none does.
    std::filesystem::path FindZone(const SourceGame& game, const std::filesystem::path& install, std::string_view zone);
} // namespace w2b::source_game
