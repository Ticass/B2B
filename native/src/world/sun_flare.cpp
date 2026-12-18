// The map's sun flare (see sun_flare.h).
#include "sun_flare.h"

#include "core/text.h"

#include <algorithm>
#include <cctype>
#include <cmath>
#include <variant>

namespace w2b::world
{
    namespace
    {
        struct Token
        {
            std::string text;
            std::size_t line = 0;
        };

        bool IsBlank(char c)
        {
            return c == ' ' || c == '\t' || c == '\r' || c == '\n';
        }

        // Com_Parse's tokens with their 1-based lines: quoted strings whole, // and /* */ comments skipped
        std::vector<Token> Tokenize(std::string_view text)
        {
            std::vector<Token> tokens;
            std::size_t line = 1;
            std::size_t at = 0;
            const auto advance = [&](std::size_t to)
            {
                line += static_cast<std::size_t>(std::count(text.begin() + static_cast<std::ptrdiff_t>(at), text.begin() + static_cast<std::ptrdiff_t>(to), '\n'));
                at = to;
            };
            while (at < text.size())
            {
                if (IsBlank(text[at]))
                {
                    advance(at + 1);
                    continue;
                }
                if (text.substr(at, 2) == "//")
                {
                    advance(std::min(text.find('\n', at), text.size()));
                    continue;
                }
                if (text.substr(at, 2) == "/*")
                {
                    const auto end = text.find("*/", at + 2);
                    advance(end == std::string_view::npos ? text.size() : end + 2);
                    continue;
                }
                if (text[at] == '"')
                {
                    const auto end = std::min(text.find('"', at + 1), text.size());
                    tokens.push_back({std::string(text.substr(at + 1, end - at - 1)), line});
                    advance(std::min(end + 1, text.size()));
                    continue;
                }
                auto end = at;
                while (end < text.size() && !IsBlank(text[end]))
                    ++end;
                tokens.push_back({std::string(text.substr(at, end - at)), line});
                advance(end);
            }
            return tokens;
        }

        bool SameName(std::string_view a, std::string_view b)
        {
            return a.size() == b.size() &&
                   std::equal(a.begin(), a.end(), b.begin(), [](char x, char y) { return std::tolower(static_cast<unsigned char>(x)) == std::tolower(static_cast<unsigned char>(y)); });
        }

        // a float dvar's value and its registered domain (sub_735610)
        struct FloatDvar
        {
            double SunDvars::*value;
            double min, max;
        };
        using DvarSlot = std::variant<std::string SunDvars::*, FloatDvar, std::array<double, 3> SunDvars::*>;

        struct DvarEntry
        {
            std::string_view name;
            DvarSlot slot;
        };

        const std::array<DvarEntry, 21>& SunDvarTable()
        {
            static const std::array<DvarEntry, 21> table{{
                {"r_sunsprite_shader", &SunDvars::spriteShader},
                {"r_sunsprite_size", FloatDvar{&SunDvars::spriteSize, 1, 1000}},
                {"r_sunflare_shader", &SunDvars::flareShader},
                {"r_sunflare_min_size", FloatDvar{&SunDvars::flareMinSize, 0, 10000}},
                {"r_sunflare_min_angle", FloatDvar{&SunDvars::flareMinAngle, 0, 90}},
                {"r_sunflare_max_size", FloatDvar{&SunDvars::flareMaxSize, 0, 10000}},
                {"r_sunflare_max_angle", FloatDvar{&SunDvars::flareMaxAngle, 0, 90}},
                {"r_sunflare_max_alpha", FloatDvar{&SunDvars::flareMaxAlpha, 0, 1}},
                {"r_sunflare_fadein", FloatDvar{&SunDvars::flareFadeIn, 0, 60}},
                {"r_sunflare_fadeout", FloatDvar{&SunDvars::flareFadeOut, 0, 60}},
                {"r_sunblind_min_angle", FloatDvar{&SunDvars::blindMinAngle, 0, 90}},
                {"r_sunblind_max_angle", FloatDvar{&SunDvars::blindMaxAngle, 0, 90}},
                {"r_sunblind_max_darken", FloatDvar{&SunDvars::blindMaxDarken, 0, 1}},
                {"r_sunblind_fadein", FloatDvar{&SunDvars::blindFadeIn, 0, 60}},
                {"r_sunblind_fadeout", FloatDvar{&SunDvars::blindFadeOut, 0, 60}},
                {"r_sunglare_min_angle", FloatDvar{&SunDvars::glareMinAngle, 0, 90}},
                {"r_sunglare_max_angle", FloatDvar{&SunDvars::glareMaxAngle, 0, 90}},
                {"r_sunglare_max_lighten", FloatDvar{&SunDvars::glareMaxLighten, 0, 1}},
                {"r_sunglare_fadein", FloatDvar{&SunDvars::glareFadeIn, 0, 60}},
                {"r_sunglare_fadeout", FloatDvar{&SunDvars::glareFadeOut, 0, 60}},
                {"r_sun_fx_position", &SunDvars::fxPosition},
            }};
            return table;
        }

        const DvarEntry* FindDvar(std::string_view name)
        {
            const auto& table = SunDvarTable();
            const auto it = std::find_if(table.begin(), table.end(), [&](const DvarEntry& entry) { return SameName(entry.name, name); });
            return it == table.end() ? nullptr : &*it;
        }

        std::optional<double> ParseNumber(std::string_view text)
        {
            double value = 0;
            if (!util::ParseFloat(util::Strip(text), value) || !std::isfinite(value))
                return std::nullopt;
            return value;
        }

        // the three floats of a vec3 dvar, separated by blanks
        std::optional<std::array<double, 3>> ParseVector(std::string_view text)
        {
            std::array<double, 3> out{};
            std::size_t count = 0;
            for (const auto part : util::Split(util::Strip(text), " "))
            {
                if (part.empty())
                    continue;
                const auto number = ParseNumber(part);
                if (!number || count == out.size())
                    return std::nullopt;
                out[count++] = *number;
            }
            if (count != out.size())
                return std::nullopt;
            return out;
        }

        struct Assignment
        {
            SunDvars& dvars;
            std::string_view value;
            std::optional<std::string> error; // why BO1 kept the default

            void operator()(std::string SunDvars::*slot)
            {
                dvars.*slot = std::string(value);
            }

            void operator()(const FloatDvar& slot)
            {
                const auto number = ParseNumber(value);
                if (!number)
                {
                    error = "not a number";
                    return;
                }
                if (*number < slot.min || *number > slot.max)
                {
                    error = "outside the dvar's domain " + util::FloatRepr(slot.min) + " to " + util::FloatRepr(slot.max);
                    return;
                }
                dvars.*slot.value = *number;
            }

            void operator()(std::array<double, 3> SunDvars::*slot)
            {
                const auto vector = ParseVector(value);
                if (!vector)
                {
                    error = "not three numbers";
                    return;
                }
                if (std::any_of(vector->begin(), vector->end(), [](double v) { return v < -360 || v > 360; }))
                {
                    error = "outside the dvar's domain -360 to 360";
                    return;
                }
                dvars.*slot = *vector;
            }
        };

        // the constants sub_735A30 multiplies by: 0x3C8EFA35 (pi / 180), 0.5 for flare sizes, 1000 for fades
        constexpr float DEGREES_TO_RADIANS = 0.0174532924f;

        float Dot(double degrees)
        {
            return static_cast<float>(std::cos(static_cast<double>(static_cast<float>(degrees) * DEGREES_TO_RADIANS)));
        }

        float FlareSize(double pixels)
        {
            return static_cast<float>(pixels) * 0.5f;
        }

        // fistp of seconds * 1000 + 2^-30 in the default round-to-nearest mode
        int Milliseconds(double seconds)
        {
            const float scaled = static_cast<float>(seconds) * 1000.0f;
            return static_cast<int>(std::lrint(static_cast<double>(scaled) + 0x1p-30));
        }

        // AngleVectors' forward (T6 sub_453DC0): pitch, yaw in degrees
        std::array<float, 3> Forward(const std::array<double, 3>& angles)
        {
            const double pitch = static_cast<float>(angles[0]) * DEGREES_TO_RADIANS;
            const double yaw = static_cast<float>(angles[1]) * DEGREES_TO_RADIANS;
            const auto cp = static_cast<float>(std::cos(pitch)), sp = static_cast<float>(std::sin(pitch));
            const auto cy = static_cast<float>(std::cos(yaw)), sy = static_cast<float>(std::sin(yaw));
            return {cp * cy, cp * sy, -sp};
        }
    } // namespace

    SunFileRead ReadSunFile(std::string_view text, std::string_view file)
    {
        SunFileRead read;
        const auto tokens = Tokenize(text);
        const auto where = [&](const Token& token) { return std::string(file) + ":" + std::to_string(token.line); };
        for (std::size_t at = 0; at < tokens.size();)
        {
            const auto& name = tokens[at];
            const bool hasValue = at + 1 < tokens.size() && tokens[at + 1].line == name.line;
            const std::string_view value = hasValue ? std::string_view(tokens[at + 1].text) : std::string_view();
            // the rest of the entry's line is skipped (sub_4EB360)
            while (at < tokens.size() && tokens[at].line == name.line)
                ++at;
            const auto* dvar = FindDvar(name.text);
            if (!dvar)
            {
                read.warnings.push_back("SUN_DVAR_UNKNOWN " + where(name) + ": '" + name.text + "' is no sun dvar; BO1 warned and ignored it");
                continue;
            }
            Assignment assignment{read.dvars, value, std::nullopt};
            std::visit(assignment, dvar->slot);
            if (assignment.error)
                read.warnings.push_back("SUN_VALUE_INVALID " + where(name) + ": " + name.text + " '" + std::string(value) + "' is " + *assignment.error +
                                        "; BO1 kept the dvar's default");
        }
        return read;
    }

    SunFlare ToSunFlare(const SunDvars& dvars)
    {
        SunFlare flare;
        flare.spriteMaterial = dvars.spriteShader;
        flare.flareMaterial = dvars.flareShader;
        flare.spriteSize = static_cast<float>(dvars.spriteSize);
        flare.flareMinSize = FlareSize(dvars.flareMinSize);
        flare.flareMinDot = Dot(dvars.flareMinAngle);
        flare.flareMaxSize = FlareSize(dvars.flareMaxSize);
        flare.flareMaxDot = Dot(dvars.flareMaxAngle);
        flare.flareMaxAlpha = static_cast<float>(dvars.flareMaxAlpha);
        flare.flareFadeInTime = Milliseconds(dvars.flareFadeIn);
        flare.flareFadeOutTime = Milliseconds(dvars.flareFadeOut);
        flare.blindMinDot = Dot(dvars.blindMinAngle);
        flare.blindMaxDot = Dot(dvars.blindMaxAngle);
        flare.blindMaxDarken = static_cast<float>(dvars.blindMaxDarken);
        flare.blindFadeInTime = Milliseconds(dvars.blindFadeIn);
        flare.blindFadeOutTime = Milliseconds(dvars.blindFadeOut);
        flare.glareMinDot = Dot(dvars.glareMinAngle);
        flare.glareMaxDot = Dot(dvars.glareMaxAngle);
        flare.glareMaxLighten = static_cast<float>(dvars.glareMaxLighten);
        flare.glareFadeInTime = Milliseconds(dvars.glareFadeIn);
        flare.glareFadeOutTime = Milliseconds(dvars.glareFadeOut);
        flare.sunFxPosition = Forward(dvars.fxPosition);
        return flare;
    }

    std::string SunFileStem(std::string_view worldName)
    {
        const auto slash = worldName.find_last_of("/\\");
        auto stem = slash == std::string_view::npos ? worldName : worldName.substr(slash + 1);
        return std::string(stem.substr(0, stem.find('.')));
    }

    std::string SunFlareJsonText(const SunFlare& flare)
    {
        const util::Json data{
            {"spriteMaterial", flare.spriteMaterial},
            {"flareMaterial", flare.flareMaterial},
            {"spriteSize", flare.spriteSize},
            {"flareMinSize", flare.flareMinSize},
            {"flareMinDot", flare.flareMinDot},
            {"flareMaxSize", flare.flareMaxSize},
            {"flareMaxDot", flare.flareMaxDot},
            {"flareMaxAlpha", flare.flareMaxAlpha},
            {"flareFadeInTime", flare.flareFadeInTime},
            {"flareFadeOutTime", flare.flareFadeOutTime},
            {"blindMinDot", flare.blindMinDot},
            {"blindMaxDot", flare.blindMaxDot},
            {"blindMaxDarken", flare.blindMaxDarken},
            {"blindFadeInTime", flare.blindFadeInTime},
            {"blindFadeOutTime", flare.blindFadeOutTime},
            {"glareMinDot", flare.glareMinDot},
            {"glareMaxDot", flare.glareMaxDot},
            {"glareMaxLighten", flare.glareMaxLighten},
            {"glareFadeInTime", flare.glareFadeInTime},
            {"glareFadeOutTime", flare.glareFadeOutTime},
            {"sunFxPosition", flare.sunFxPosition},
        };
        return util::JsonDumps(data, 2) + "\n";
    }
} // namespace w2b::world
