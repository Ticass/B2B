#include "world/primary_lights.h"

#include "core/files.h"

#include <algorithm>
#include <cmath>
#include <set>
#include <string>

namespace w2b::world
{
    namespace
    {
        using util::Json;
        using Vec4 = std::array<double, 4>;

        // BlackOps.exe sub_740020 adds it to attenuation.x
        constexpr double ATTENUATION_BIAS = 0.000015287891;

        Vec4 ReadVec4(const Json& value)
        {
            return {value.at(0).get<double>(), value.at(1).get<double>(), value.at(2).get<double>(), value.at(3).get<double>()};
        }

        // a BO1 spot or omni light: a BO1 dump carries the attenuation and angle WaW's ComPrimaryLight lacks
        bool IsBlackOpsLocal(const Json& light)
        {
            return light.at("type").get<int>() > 1 && light.contains("attenuation") && light.contains("angle");
        }

        // the light's "roundness" key in BO1's map source (radiant/clientkeys.txt), compiled into angle.w
        double Roundness(const Json& light)
        {
            return light.at("angle").at(3).get<double>();
        }

        Vec4 AttenuationRow(const Json& light)
        {
            const auto attenuation = ReadVec4(light.at("attenuation"));
            return {attenuation[0] + ATTENUATION_BIAS, attenuation[1], attenuation[2], Roundness(light)};
        }

        size_t RowIndex(BlackOpsLightAttenuations& table, const Vec4& row)
        {
            const auto it = std::ranges::find(table.rows, row);
            if (it != table.rows.end())
                return static_cast<size_t>(it - table.rows.begin());
            table.rows.push_back(row);
            return table.rows.size() - 1;
        }

        // T6 sub_784740 remaps falloff.zw after raising z to x and lowering w to y, each kept 2^-12 away; BO1
        // sub_740020 reads (1, -x) and (-1, y) where they are equal. Equal ends staged one unit apart give T6's
        // remap BO1's values; ends T6 would move cannot be carried.
        std::optional<Vec4> T6Falloff(const Vec4& falloff)
        {
            constexpr double window = 1.0 / 4096;
            const double near = falloff[2] == falloff[0] ? falloff[0] + 1 : falloff[2];
            const double far = falloff[3] == falloff[1] ? falloff[1] - 1 : falloff[3];
            if (near - falloff[0] <= window || falloff[1] - far <= window)
                return std::nullopt;
            return Vec4{falloff[0], falloff[1], near, far};
        }

        // a BO1 light keeps its own falloff and aAbB, which T6's setter remaps as BO1's does; roundness carries
        // angle.w (lightConeControl1, one formula in both setters) and dAttenuation its attenuation row
        std::optional<std::string> StageBlackOpsLocal(Json& light, BlackOpsLightAttenuations& table)
        {
            const auto name = "BO1 primary light " + light.value("index", Json{}).dump();
            const auto falloff = T6Falloff(ReadVec4(light.at("falloff")));
            if (!falloff)
                return name + " has a falloff T6's light setter (sub_784740) cannot carry";
            if (Roundness(light) < 0)
                return name + " has a negative roundness (angle.w)";
            light["falloff"] = *falloff;
            light["roundness"] = Roundness(light);
            light["dAttenuation"] = RowIndex(table, AttenuationRow(light));
            return std::nullopt;
        }

        void AddLightFields(Json& light)
        {
            const auto radius = light.at("radius").get<double>();
            const auto near = std::min(1.0, radius * 0.01);
            const auto exponent = light.value("exponent", 0.0);
            light["falloff"] = {near, radius, near, 0.0};
            light["aAbB"] = {light.at("cosHalfFovInner").get<double>(), light.at("cosHalfFovOuter").get<double>(),
                             exponent > 0 ? 1.0 / exponent : 1e30, 0.0};
            light["dAttenuation"] = radius * radius * 1e4;
            light["roundness"] = 0.5;
        }

        // a BO1 light whose specular colour is not its diffuse one: T6 binds BO1's dlightSpecular with dlightDiffuse
        bool SpecularDiffers(const Json& light)
        {
            if (!light.contains("specularColor") || !light.contains("diffuseColor"))
                return false;
            const auto& specular = light.at("specularColor");
            const auto& diffuse = light.at("diffuseColor");
            for (size_t channel = 0; channel < 3; channel++)
                if (std::abs(specular.at(channel).get<double>() - diffuse.at(channel).get<double>()) > 1e-5)
                    return true;
            return false;
        }

        bool Enabled(const Json& light, std::string_view key)
        {
            const auto it = light.find(key);
            if (it == light.end() || it->is_null())
                return false;
            return it->is_boolean() ? it->get<bool>() : it->get<double>() != 0;
        }

        Json Square(const Json& color)
        {
            if (color.is_boolean())
                return color.get<bool>() ? 1 : 0;
            if (color.is_number_integer())
            {
                const auto value = color.get<double>();
                if (value >= -3037000499.0 && value <= 3037000499.0)
                {
                    const auto integer = color.get<std::int64_t>();
                    return integer * integer;
                }
            }
            const auto value = color.get<double>();
            return value * value;
        }
    }

    std::optional<BlackOpsLightAttenuations> ReadBlackOpsLightAttenuations(const files::fs::path& source)
    {
        if (!files::fs::exists(source))
            return std::nullopt;
        const auto data = Json::parse(files::ReadText(source));
        const auto& lights = data.at("lights");
        if (std::none_of(lights.begin(), lights.end(), IsBlackOpsLocal))
            return std::nullopt;
        BlackOpsLightAttenuations table;
        for (const auto& light : lights)
            if (IsBlackOpsLocal(light))
                RowIndex(table, AttenuationRow(light));
        return table;
    }

    util::Json StagePrimaryLights(const files::fs::path& source, const files::fs::path& destination, bool keepShadows)
    {
        auto data = Json::parse(files::ReadText(source));
        BlackOpsLightAttenuations attenuations;
        std::set<std::string> definitions;
        auto unshadowed = Json::array(), specularDiffers = Json::array();
        for (auto& light : data.at("lights"))
        {
            auto type = light.at("type").get<int>();
            if (type < 0 || type > 3)
                return {{"error", "unsupported WaW primary light type " + std::to_string(type)}};
            if (type == 3)
            {
                type = 5;
                light["type"] = type;
            }
            // WaW's ComPrimaryLight keeps its colour in gamma units. BO1's also carries diffuseColor, the field T6
            // loads as lightDiffuse (t6zm sub_784740 row 1): its colour is linear already.
            const bool linearColor = light.contains("diffuseColor");
            if (type != 1 && !linearColor && light.contains("color"))
                for (auto& channel : light.at("color"))
                    channel = Square(channel);
            if (type > 1)
            {
                if (SpecularDiffers(light))
                    specularDiffers.push_back(light.value("index", Json{}));
                if (!IsBlackOpsLocal(light))
                    AddLightFields(light);
                else if (const auto error = StageBlackOpsLocal(light, attenuations))
                    return {{"error", *error}};
                if (!keepShadows && Enabled(light, "canUseShadowMap"))
                {
                    light["canUseShadowMap"] = 0;
                    unshadowed.push_back(light.value("index", Json{}));
                }
            }
            const auto& definition = light.at("defName");
            if (!definition.is_null() && !definition.get_ref<const std::string&>().empty())
            {
                const auto name = definition.get<std::string>();
                definitions.insert(name);
                light["defName"] = "waw_light/" + name;
            }
        }
        files::WriteText(destination, util::JsonDumps(data, 1) + "\n");
        return {{"definitions", definitions}, {"unshadowed", std::move(unshadowed)}, {"specular_differs", std::move(specularDiffers)}};
    }
}
