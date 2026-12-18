#pragma once
// The map's sun sprite, flare, blind and glare: its sun/<world>.sun file read
// the way BO1 reads it and turned into T6's GfxWorld::sun (sunflare_t).
//
// BO1 (BlackOps.exe): at world load sub_6F6060 calls sub_741CF0, which clears
// the sun and parses sun/<world basename>.sun (sub_735D30) with the dvar-file
// reader sub_68F6F0: every sun dvar is reset to its registered default
// (sub_735610), each line names one dvar and its value, an unknown name only
// warns, and sub_861DE0 keeps the default for a value outside the dvar's
// domain. sub_735A30 then fills sunflare_t from the dvars.
// T6 (t6zm.exe): sub_75E720 fills sunflare_t with the same arithmetic, but the
// release game only runs it under r_sun_from_dvars (sub_7108F0); otherwise the
// zone's GfxWorld::sun (GfxWorld+0x244) is what sub_7668C0 draws when
// hasValidData is set.

#include <array>
#include <optional>
#include <string>
#include <string_view>
#include <vector>

namespace w2b::world
{
    // the sun dvars after BO1 read a .sun file: degrees, seconds, pixels at 640x480
    struct SunDvars
    {
        std::string spriteShader = "sun";
        double spriteSize = 16;
        std::string flareShader = "sun_flare";
        double flareMinSize = 0, flareMinAngle = 45, flareMaxSize = 2500, flareMaxAngle = 2, flareMaxAlpha = 1;
        double flareFadeIn = 1, flareFadeOut = 1;
        double blindMinAngle = 30, blindMaxAngle = 5, blindMaxDarken = 0.75, blindFadeIn = 0.5, blindFadeOut = 3;
        double glareMinAngle = 30, glareMaxAngle = 5, glareMaxLighten = 0.75, glareFadeIn = 0.5, glareFadeOut = 3;
        std::array<double, 3> fxPosition{0, 0, 0}; // pitch, yaw, roll
    };

    struct SunFileRead
    {
        SunDvars dvars;
        std::vector<std::string> warnings; // what BO1 printed reading the file, with the file and line
    };

    // sub_68F6F0 over a .sun file's text; `file` names it in the warnings
    SunFileRead ReadSunFile(std::string_view text, std::string_view file);

    // T6's sunflare_t without hasValidData: material names, dot products, milliseconds, a unit direction
    struct SunFlare
    {
        std::string spriteMaterial, flareMaterial;
        float spriteSize = 0, flareMinSize = 0, flareMinDot = 0, flareMaxSize = 0, flareMaxDot = 0, flareMaxAlpha = 0;
        int flareFadeInTime = 0, flareFadeOutTime = 0;
        float blindMinDot = 0, blindMaxDot = 0, blindMaxDarken = 0;
        int blindFadeInTime = 0, blindFadeOutTime = 0;
        float glareMinDot = 0, glareMaxDot = 0, glareMaxLighten = 0;
        int glareFadeInTime = 0, glareFadeOutTime = 0;
        std::array<float, 3> sunFxPosition{0, 0, 0};
    };

    // sub_735A30 (BO1) / sub_75E720 (T6); the materials are named as BO1 named them
    SunFlare ToSunFlare(const SunDvars& dvars);

    // sub_741CF0: the world name without folders and from its first '.' on ("maps/x.d3dbsp" -> "x")
    std::string SunFileStem(std::string_view worldName);

    // BSP/sunflare.json, the GfxWorld linker's input; the materials as staged
    std::string SunFlareJsonText(const SunFlare& flare);
} // namespace w2b::world
