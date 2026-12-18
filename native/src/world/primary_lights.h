#pragma once

#include "core/text.h"

#include <array>
#include <filesystem>
#include <optional>
#include <vector>

namespace w2b::world
{
    // BO1's lightAttenuation, which T6's setter (t6zm sub_784740) has no row for: BlackOps.exe sub_740020 sets it to
    // (attenuation.x + 1.5288e-5, attenuation.y, attenuation.z, angle.w). A staged BO1 spot or omni light carries the
    // index of its row in dAttenuation (T6 lightSpotDir.w), which only T6's own programs read.
    struct BlackOpsLightAttenuations
    {
        std::vector<std::array<double, 4>> rows;
    };

    // the attenuation rows of a BO1 primary-light dump (one that carries BO1's attenuation and angle fields);
    // nothing for another source's lights
    std::optional<BlackOpsLightAttenuations> ReadBlackOpsLightAttenuations(const std::filesystem::path& source);

    util::Json StagePrimaryLights(const std::filesystem::path& source, const std::filesystem::path& destination,
                                bool keepShadows);
}
