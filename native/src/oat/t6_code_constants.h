#pragma once
// T6's code constants (MaterialConstantSource) by the name its shaders give them, read from
// OpenAssetTools' T6 table (TechsetConstantsT6.h, commonCodeConstSources).

#include <optional>
#include <span>
#include <string_view>

namespace w2b::oat
{
    enum class CodeUpdate
    {
        PerPrimitive,
        PerObject,
        Rarely,
        Custom,
        Ignored,
    };

    struct T6CodeConstant
    {
        int index = 0;      // CONST_SRC_CODE_* of t6zm
        int rows = 1;       // rows a shader may read: 4 for a matrix, the array's length for an array
        CodeUpdate update = CodeUpdate::PerObject;
    };

    // the T6 code constant a shader names `name` (its cbuffer variable), if T6 has one
    std::optional<T6CodeConstant> FindT6CodeConstant(std::string_view name);

    // T6's technique types in its slot order ("lit spot square shadow"), from TechsetConstantsT6.h
    std::span<const char* const> T6TechniqueTypeNames();
} // namespace w2b::oat
