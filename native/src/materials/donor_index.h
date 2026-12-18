#pragma once

#include "core/text.h"

#include <filesystem>
#include <optional>

namespace w2b::materials
{
    util::Json IndexDonors(const std::filesystem::path& stockMaterials);
    // IndexDonors without the technique sets the native technique dump `techsetRoot` lacks
    util::Json IndexUsableDonors(const std::filesystem::path& stockMaterials, const std::optional<std::filesystem::path>& techsetRoot);
}
