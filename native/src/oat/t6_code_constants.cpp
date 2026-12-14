#include "oat/t6_code_constants.h"

#include "Game/T6/Techset/TechsetConstantsT6.h"

#include <algorithm>
#include <map>
#include <string>

namespace w2b::oat
{
    namespace
    {
        CodeUpdate Update(const techset::CommonCodeSourceUpdateFrequency frequency)
        {
            switch (frequency)
            {
            case techset::CommonCodeSourceUpdateFrequency::PER_PRIM:
                return CodeUpdate::PerPrimitive;
            case techset::CommonCodeSourceUpdateFrequency::PER_OBJECT:
                return CodeUpdate::PerObject;
            case techset::CommonCodeSourceUpdateFrequency::RARELY:
                return CodeUpdate::Rarely;
            case techset::CommonCodeSourceUpdateFrequency::CUSTOM:
                return CodeUpdate::Custom;
            default:
                return CodeUpdate::Ignored;
            }
        }

        const std::map<std::string, T6CodeConstant, std::less<>>& Table()
        {
            static const auto table = []
            {
                std::map<std::string, T6CodeConstant, std::less<>> out;
                for (const auto& source : T6::commonCodeConstSources)
                    {
                    const int rows = source.value >= T6::CONST_SRC_FIRST_CODE_MATRIX ? 4 : std::max<int>(source.arrayCount, 1);
                    out.try_emplace(source.accessor, T6CodeConstant{static_cast<int>(source.value), rows, Update(source.updateFrequency)});
                }
                return out;
            }();
            return table;
        }
    } // namespace

    std::optional<T6CodeConstant> FindT6CodeConstant(const std::string_view name)
    {
        const auto& table = Table();
        if (const auto it = table.find(name); it != table.end())
            return it->second;
        return std::nullopt;
    }

    std::span<const char* const> T6TechniqueTypeNames()
    {
        return T6::techniqueTypeNames;
    }
} // namespace w2b::oat
