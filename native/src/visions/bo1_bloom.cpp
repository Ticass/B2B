// BO1's post chain on T6's bloom passes (see bo1_bloom.h). Every constant and step is read from BlackOps.exe.
#include "bo1_bloom.h"

#include "core/files.h"
#include "shaders/d3d.h"
#include "shaders/techsets.h"
#include "shaders/translate.h"
#include "visions.h"

#include <algorithm>
#include <cctype>
#include <cmath>
#include <set>
#include <stdexcept>

namespace w2b::visions::bo1
{
    namespace
    {
        using util::Json;
        namespace fs = std::filesystem;

        constexpr float REMAP_RANGE = 32;              // flt_BA5D78
        constexpr float REMAP_FLOOR = 0.000030517578f; // sub_72D670: 2^-15
        constexpr float GAMMA_DEFAULT = 0.1f;          // sub_72D670: a zero gamma .x reads as 0.1
        constexpr int BLUR_TAPS = 12;                  // sub_72F9E0: weights at 0.5, 1.5, ... 11.5 texels
        constexpr double STREAK_FALLOFF = 0.8999999761581421; // dbl_9DB5E8: texel i of a streak weighs this^i
        constexpr size_t STREAK_PAIRS = 16;                   // sub_72DD10: 32 texels as 16 bilinear pairs
        constexpr float STREAK_TINT_STEP = 0.0625f;           // dword_B4B374: inner to outer tint per pair
        constexpr float STREAK_TINT_SCALE = 0.125f;           // dword_9CDCBC: r_bloomStreak*Tint to hdrControl1
        constexpr float STREAK_LEVEL_FLOOR = 0.00048828125f;  // dword_9F9B08: 2^-11, levels1 .y over .x
        // bloom_streak_x/y's postFxControl0..F registers
        constexpr const char* STREAK_TAP_REGISTERS[STREAK_PAIRS] = {"c7",  "c8",  "c9",  "c10", "c11", "c20", "c21", "c22",
                                                                    "c23", "c24", "c25", "c26", "c27", "c28", "c29", "c30"};

        std::string F(const double v)
        {
            return util::FloatRepr(v);
        }

        std::string F4(const Vec4& v)
        {
            return "float4(" + F(v[0]) + ", " + F(v[1]) + ", " + F(v[2]) + ", " + F(v[3]) + ")";
        }

        // c<n> scaled per component by the source texel: "float4(a * bo1_texel.x, ...)"
        std::string TexelScaled(const Vec4& v, const std::array<char, 4>& axis)
        {
            std::string out = "float4(";
            for (size_t i = 0; i < 4; i++)
                out += (i ? ", " : "") + F(v[i]) + " * bo1_texel." + axis[i];
            return out + ")";
        }

        Vec4 Field4(const Json& fields, const std::string& key)
        {
            const auto it = fields.find(key);
            const auto values = it == fields.end() ? std::vector<double>{} : ScanFloats(it->get<std::string>(), 4);
            return values.empty() ? Vec4{} : Vec4{values[0], values[1], values[2], values[3]};
        }

        std::array<double, 3> Field3(const Json& fields, const std::string& key)
        {
            const auto it = fields.find(key);
            const auto values = it == fields.end() ? std::vector<double>{} : ScanFloats(it->get<std::string>(), 3);
            return values.empty() ? std::array<double, 3>{} : std::array<double, 3>{values[0], values[1], values[2]};
        }

        double Field(const Json& fields, const char* key)
        {
            const auto it = fields.find(key);
            const auto values = it == fields.end() ? std::vector<double>{} : ScanFloats(it->get<std::string>(), 1);
            return values.empty() ? 0 : values[0];
        }

        Bloom::Streak ReadStreak(const Json& fields, const std::string& axis)
        {
            const std::string key = "r_bloomstreak" + axis;
            return {Field4(fields, key + "levels0"), Field4(fields, key + "levels1"), Field3(fields, key + "innertint"),
                    Field3(fields, key + "outertint"), Field4(fields, key + "tintcontrol"), Field3(fields, key + "tint")};
        }

        std::vector<std::string> Lines(std::initializer_list<const char*> lines)
        {
            return {lines.begin(), lines.end()};
        }

        void Append(std::vector<std::string>& lines, const std::vector<std::string>& more)
        {
            lines.insert(lines.end(), more.begin(), more.end());
        }

        std::string Join(const std::vector<std::string>& lines)
        {
            std::string text;
            for (const auto& l : lines)
                text += l + "\n";
            return text;
        }

        // D3D's bilinear filter with clamped addressing, so BO1's pair taps (which sit between texels) do
        // not depend on the sampler state T6 gives a code texture
        std::vector<std::string> BilinearHlsl()
        {
            return Lines({"float4 bilinear(Texture2D<float4> t, float2 uv)", "{", "    uint w, h;", "    t.GetDimensions(w, h);",
                          "    float2 p = uv * float2(w, h) - 0.5;", "    int2 i = int2(floor(p));", "    float2 f = p - floor(p);",
                          "    int2 last = int2(w, h) - 1;",
                          "    float4 a = t.Load(int3(clamp(i, int2(0, 0), last), 0));",
                          "    float4 b = t.Load(int3(clamp(i + int2(1, 0), int2(0, 0), last), 0));",
                          "    float4 c = t.Load(int3(clamp(i + int2(0, 1), int2(0, 0), last), 0));",
                          "    float4 d = t.Load(int3(clamp(i + int2(1, 1), int2(0, 0), last), 0));",
                          "    return lerp(lerp(a, b, f.x), lerp(c, d, f.x), f.y);", "}"});
        }

        // BO1's vertex transform rows c0..c3: the T6 pass draws the quad, so the wrapper only needs the texcoords
        std::map<std::string, std::string> IdentityRows()
        {
            return {{"c0", "float4(1, 0, 0, 0)"}, {"c1", "float4(0, 1, 0, 0)"}, {"c2", "float4(0, 0, 1, 0)"}, {"c3", "float4(0, 0, 0, 1)"}};
        }

        std::string Semantic(const Json& entry)
        {
            return entry.at(0).get<std::string>();
        }

        // the register of an interface that carries the semantic, empty when none does
        std::string RegisterOf(const Json& interface, const std::string& semantic)
        {
            for (const auto& [reg, entry] : interface.items())
                if (Semantic(entry) == semantic)
                    return reg;
            return {};
        }

        // D3D's bilinear filter for a tap on a texel row (axis x) or column (y): BO1's blur and streak taps move
        // along one axis from the pixel centre, so the other weight is 0. texel(int2) is the source, bo1_size its size.
        std::vector<std::string> LinearFetchHlsl(const std::string& name, const std::string& texel, const char axis)
        {
            const std::string along(1, axis), across(1, axis == 'x' ? 'y' : 'x');
            return {"float4 " + name + "(float2 uv)",
                    "{",
                    "    float p = uv." + along + " * bo1_size." + along + " - 0.5;",
                    "    float f = p - floor(p);",
                    "    int2 t;",
                    "    t." + along + " = int(floor(p));",
                    "    t." + across + " = int(floor(uv." + across + " * bo1_size." + across + "));",
                    "    int2 last = int2(bo1_size) - 1;",
                    "    float4 sum = 0.0;",
                    "    [loop] for (int k = 0; k < 2; k++)",
                    "    {",
                    "        int2 at = t;",
                    "        at." + along + " += k;",
                    "        sum += (k == 0 ? 1.0 - f : f) * " + texel + "(clamp(at, int2(0, 0), last));",
                    "    }",
                    "    return sum;",
                    "}"};
        }

        // a BO1 pass evaluated at a texel centre, clamped as its UNORM target stores it
        std::string TexelCallHlsl(const std::string& name, const std::string& entry)
        {
            return "float4 " + name + "(int2 t) { " + entry + "_Input i; i.v0 = (float2(t) + 0.5) * bo1_texel; return saturate(" + entry + "(i).oC0); }";
        }

        // a separable blur pass as float4 name(float2 uv): BO1's vertex program builds the 12 tap coordinates
        // around uv, BO1's pixel program weighs them, reading the source through fetch
        std::vector<std::string> BlurFunctionHlsl(const Programs& programs, const std::string& techniqueSet, const Blur& blur, const char axis,
                                                  std::map<std::string, std::string> pixelConstants, const std::string& fetch, const std::string& name)
        {
            const std::array<char, 4> along{axis, axis, axis, axis};
            auto vertexConstants = IdentityRows();
            vertexConstants["c23"] = TexelScaled(blur.offsets0, along);
            vertexConstants["c36"] = TexelScaled(blur.offsets1, along);
            pixelConstants["c5"] = F4(blur.weights0);
            pixelConstants["c6"] = F4(blur.weights1);
            const std::string vs = "bo1_" + techniqueSet + "_vs", ps = "bo1_" + techniqueSet;
            const auto vertex = programs.Translate(techniqueSet, "vs", vs, vertexConstants, {});
            const auto pixel = programs.Translate(techniqueSet, "ps", ps, pixelConstants, {{"s0", fetch}});
            std::vector<std::string> lines{vertex.hlsl, pixel.hlsl, "float4 " + name + "(float2 uv)", "{", "    " + vs + "_Input v;"};
            for (const auto& [reg, entry] : vertex.inputs.items())
                lines.push_back("    v." + reg + " = " + (Semantic(entry).starts_with("POSITION") ? "float4(0, 0, 0, 1);" : "float4(uv, 0, 0);"));
            Append(lines, {"    " + vs + "_Output o = " + vs + "(v);", "    " + ps + "_Input p;"});
            for (const auto& [reg, entry] : pixel.inputs.items())
            {
                const auto source = RegisterOf(vertex.outputs, Semantic(entry));
                if (source.empty())
                    throw std::runtime_error("BO1 " + techniqueSet + ": pixel input " + reg + " (" + Semantic(entry) + ") has no vertex output");
                lines.push_back("    p." + reg + " = o." + source + ";");
            }
            Append(lines, {"    return saturate(" + ps + "(p).oC0);", "}"});
            return lines;
        }

        // one axis of sub_72DD10 as float4 streak_<axis>(float2 uv): bloom_remap_streak of RT27 (convolved), then
        // bloom_streak_<axis> over it, added to bo1_bloom. RT30 and the bloom target are A8R8G8B8, so both clamp.
        std::vector<std::string> StreakHlsl(const Programs& programs, const Bloom::Streak& streak, const char axis)
        {
            const std::string a(1, axis);
            const auto remap = RemapStreakConstants(streak);
            const auto taps = StreakConstants(streak);
            const auto finite = [](const Vec4& v) { return std::ranges::all_of(v, [](const double x) { return std::isfinite(x); }); };
            if (!finite(remap[0]) || !finite(remap[1]))
                throw std::runtime_error("BO1 vision r_bloomStreak" + std::string(1, static_cast<char>(std::toupper(axis))) +
                                         "Levels0/1 give the streak remap no finite value (BlackOps.exe sub_72DD10 divides by levels0.w)");
            const auto remapProgram = programs.Translate("bloom_remap_streak", "ps", "bo1_remap_streak_" + a, {{"c5", F4(remap[0])}, {"c6", F4(remap[1])}},
                                                         {{"s0", "convolved"}});
            std::map<std::string, std::string> constants{{"c5", F4(taps.control)}, {"c6", F4(taps.tint)}};
            for (size_t k = 0; k < STREAK_PAIRS; k++)
            {
                const auto& tap = taps.taps[k];
                constants[STREAK_TAP_REGISTERS[k]] = "float4(" + F(tap[0]) + ", " + F(tap[1]) + ", " + F(tap[2]) + ", " + F(tap[3]) + " * bo1_texel." + a + ")";
            }
            const std::string source = "streak_source_" + a, entry = "bo1_streak_" + a;
            const auto program = programs.Translate("bloom_streak_" + a, "ps", entry, constants, {{"s0", source + "_linear"}, {"s1", "fetch_bloom"}});
            std::vector<std::string> lines{remapProgram.hlsl, TexelCallHlsl(source, "bo1_remap_streak_" + a)};
            Append(lines, LinearFetchHlsl(source + "_linear", source, axis));
            Append(lines, {program.hlsl, "float4 streak_" + a + "(float2 uv)", "{", "    " + entry + "_Input p;", "    p.v0 = uv;",
                           "    return saturate(" + entry + "(p).oC0);", "}"});
            return lines;
        }

        // bloom_combine_hilo: RT40 holds BO1's RT27 (the W/8 convolution); bloom_remap, bloom_blur_x, then
        // bloom_blur_y in BO1's order, each pass read through D3D's filter at its own target's texels, then the
        // streaks. The stock W/16 input (t1) carries nothing of BO1's.
        std::string CombineHlsl(const Programs& programs, const Bloom& bloom)
        {
            std::map<std::string, std::string> remapConstants;
            const char* registers[] = {"c5", "c6", "c7", "c8", "c9", "c10", "c11", "c20", "c21"};
            const auto remap = RemapConstants(bloom);
            for (size_t i = 0; i < remap.size(); i++)
                remapConstants[registers[i]] = F4(remap[i]);
            const auto remapProgram = programs.Translate("bloom_remap", "ps", "bo1_remap", remapConstants, {{"s0", "convolved"}});
            const auto blur = BlurConstants(bloom.blurRadius);
            const auto scale = BlurScaleConstants(bloom);
            std::vector<std::string> lines{"Texture2D<float4> source : register(t0);",
                                           "static float2 bo1_size;",
                                           "static float2 bo1_texel;",
                                           "static float4 bo1_bloom;",
                                           "float4 convolved(float2 uv)",
                                           "{",
                                           "    int2 t = clamp(int2(floor(uv * bo1_size)), int2(0, 0), int2(bo1_size) - 1);",
                                           "    return source.Load(int3(t, 0));",
                                           "}",
                                           "float4 fetch_bloom(float2 uv) { return bo1_bloom; }",
                                           remapProgram.hlsl,
                                           TexelCallHlsl("remapped", "bo1_remap")};
            Append(lines, LinearFetchHlsl("remapped_linear", "remapped", 'x'));
            Append(lines, BlurFunctionHlsl(programs, "bloom_blur_x", blur, 'x', {}, "remapped_linear", "blurred_x_at"));
            lines.emplace_back("float4 blurred_x(int2 t) { return blurred_x_at((float2(t) + 0.5) * bo1_texel); }");
            Append(lines, LinearFetchHlsl("blurred_x_linear", "blurred_x", 'y'));
            Append(lines, BlurFunctionHlsl(programs, "bloom_blur_y", blur, 'y', {{"c7", F4(scale[0])}, {"c8", F4(scale[1])}}, "blurred_x_linear", "blurred_at"));
            const bool streakX = StreakDrawn(bloom.streakX), streakY = StreakDrawn(bloom.streakY);
            if (streakX)
                Append(lines, StreakHlsl(programs, bloom.streakX, 'x'));
            if (streakY)
                Append(lines, StreakHlsl(programs, bloom.streakY, 'y'));
            Append(lines, {"float4 main(float4 pos : SV_Position) : SV_Target0", "{", "    float w, h;", "    source.GetDimensions(w, h);",
                           "    bo1_size = float2(w, h);", "    bo1_texel = 1.0 / bo1_size;", "    float2 uv = pos.xy * bo1_texel;",
                           "    bo1_bloom = blurred_at(uv);"});
            if (streakX)
                lines.emplace_back("    bo1_bloom = streak_x(uv);");
            if (streakY)
                lines.emplace_back("    bo1_bloom = streak_y(uv);");
            Append(lines, {"    return bo1_bloom;", "}"});
            return Join(lines);
        }

        // T6's blur passes: after combine_hilo the bloom is already blurred, so they copy; before it they draw the
        // W/16 level, which no pass of BO1's chain reads
        std::string CopyHlsl()
        {
            return Join(Lines({"Texture2D<float4> source : register(t0);", "float4 main(float4 pos : SV_Position) : SV_Target0", "{",
                               "    return source.Load(int3(int2(pos.xy), 0));", "}"}));
        }
    } // namespace

    Bloom ReadBloom(const Json& fields)
    {
        Bloom bloom;
        bloom.tintWeights = Field4(fields, "r_bloomtintweights");
        bloom.colorScale = Field4(fields, "r_bloomcolorscale");
        bloom.tintScale = Field4(fields, "r_bloomtintscale");
        bloom.curveBreakpoint = Field4(fields, "r_bloomcurvebreakpoint");
        bloom.loGamma = Field4(fields, "r_bloomcurvelogamma");
        bloom.hiGamma = Field4(fields, "r_bloomcurvehigamma");
        bloom.blurRadius = Field(fields, "r_bloomblurradius");
        bloom.streakX = ReadStreak(fields, "x");
        bloom.streakY = ReadStreak(fields, "y");
        return bloom;
    }

    bool StreakDrawn(const Bloom::Streak& streak)
    {
        // sub_72DD10 (0x72DFFA): tint.z + tint.y + tint.x in float, compared with 0
        const auto& tint = streak.tint;
        return static_cast<float>(tint[2]) + static_cast<float>(tint[1]) + static_cast<float>(tint[0]) != 0;
    }

    std::array<Vec4, 2> RemapStreakConstants(const Bloom::Streak& streak)
    {
        // sub_72DD10 (0x72E0F4): levels1 .x..y is the input range, levels0 .xyz the luminance weights and .w the
        // inverse power, levels1 .z..w the output range
        const auto& l0 = streak.levels0;
        const auto& l1 = streak.levels1;
        const float lo = static_cast<float>(l1[0]);
        float hi = static_cast<float>(l1[1]);
        if (lo >= hi)
            hi = lo + STREAK_LEVEL_FLOOR;
        const float scale = 1 / (hi - lo);
        return {Vec4{static_cast<float>(l0[0]) * scale, static_cast<float>(l0[1]) * scale, static_cast<float>(l0[2]) * scale, 1 / static_cast<float>(l0[3])},
                Vec4{-(scale * lo), static_cast<float>(l1[3]) - static_cast<float>(l1[2]), static_cast<float>(l1[2]), 0}};
    }

    StreakTaps StreakConstants(const Bloom::Streak& streak)
    {
        // sub_72DD10 (0x72DD24): texel i weighs STREAK_FALLOFF^i; texels 2k and 2k + 1 are one bilinear tap of
        // their summed weight at 2k + the odd texel's share. The tint moves from inner to outer by a sixteenth
        // per pair (0x72E36D).
        std::array<float, 2 * STREAK_PAIRS> w{};
        for (size_t i = 0; i < w.size(); i++)
            w[i] = static_cast<float>(std::pow(STREAK_FALLOFF, static_cast<double>(i)));
        std::array<float, 3> tint{}, step{};
        for (size_t c = 0; c < 3; c++)
        {
            tint[c] = static_cast<float>(streak.innerTint[c]);
            step[c] = (static_cast<float>(streak.outerTint[c]) - tint[c]) * STREAK_TINT_STEP;
        }
        StreakTaps out;
        for (size_t k = 0; k < STREAK_PAIRS; k++)
        {
            const float weight = w[2 * k] + w[2 * k + 1];
            for (size_t c = 0; c < 3; c++)
            {
                out.taps[k][c] = weight * tint[c];
                tint[c] = step[c] + tint[c];
            }
            out.taps[k][3] = static_cast<float>(static_cast<double>(w[2 * k + 1]) / weight + static_cast<double>(2 * k));
        }
        out.control = streak.tintControl;
        for (size_t c = 0; c < 3; c++)
            out.tint[c] = static_cast<float>(streak.tint[c]) * STREAK_TINT_SCALE;
        out.tint[3] = 1;
        return out;
    }

    std::array<Vec4, 9> RemapConstants(const Bloom& bloom)
    {
        // sub_72D670, in BO1's float arithmetic
        float lo = std::min(static_cast<float>(bloom.colorScale[3]) * 4, REMAP_RANGE);
        float hi = std::min(static_cast<float>(bloom.tintScale[3]) * 4, REMAP_RANGE);
        if (lo >= hi)
            hi = lo + REMAP_FLOOR;
        std::array<float, 4> breakpoint{};
        for (size_t i = 0; i < 4; i++)
            breakpoint[i] = std::clamp(static_cast<float>(bloom.curveBreakpoint[i]) * 4, REMAP_FLOOR, REMAP_RANGE);
        const float ramp = 1 / ((hi - lo) * 0.03125f);
        std::array<Vec4, 9> p{};
        p[0] = bloom.tintWeights;
        p[1] = {ramp, -(lo * 0.03125f * ramp), 0.25, 0.5};
        for (size_t i = 0; i < 4; i++)
        {
            const float low = breakpoint[i] * 0.03125f, high = (REMAP_RANGE - breakpoint[i]) * 0.03125f;
            p[2][i] = 1 / low;
            p[3][i] = 1 / high;
            p[4][i] = -((1 / high) * low);
            p[7][i] = low;
            p[8][i] = high;
        }
        const auto inverseGamma = [](const Vec4& gamma, Vec4& out)
        {
            for (size_t i = 0; i < 4; i++)
                out[i] = 1 / (gamma[0] == 0 ? GAMMA_DEFAULT : static_cast<float>(gamma[i]));
        };
        inverseGamma(bloom.loGamma, p[5]);
        inverseGamma(bloom.hiGamma, p[6]);
        return p;
    }

    std::array<Vec4, 2> BlurScaleConstants(const Bloom& bloom)
    {
        // sub_72D670: postFxControlE = (colorScale.xyz, 0), F = (tintScale.xyz, 1 / 32)
        return {Vec4{bloom.colorScale[0], bloom.colorScale[1], bloom.colorScale[2], 0}, Vec4{bloom.tintScale[0], bloom.tintScale[1], bloom.tintScale[2], 0.03125}};
    }

    Blur BlurConstants(const double radius)
    {
        // sub_72F9E0: sigma = 1 up to a radius of 1, then the radius up to 3
        const float r = static_cast<float>(radius);
        const float sigma = 1 - r >= 0 ? 1.f : (r - 3 >= 0 ? 3.f : r);
        const float k = -0.5f / (sigma * sigma);
        std::array<float, BLUR_TAPS> w{};
        float total = 0, x = 0.5f;
        for (auto& v : w)
        {
            v = static_cast<float>(std::exp(static_cast<double>(x * x * k)));
            total += v * 2;
            x += 1;
        }
        for (auto& v : w)
            v *= 1 / total;
        std::array<float, BLUR_TAPS / 2> weight{}, offset{};
        for (size_t i = 0; i < weight.size(); i++)
        {
            weight[i] = w[2 * i] + w[2 * i + 1];
            offset[i] = weight[i] == 0 ? 0 : w[2 * i + 1] / weight[i] + static_cast<float>(2 * i);
        }
        return {{offset[0], offset[1], offset[2], 0}, {offset[3], offset[4], offset[5], 0}, {weight[0], weight[1], weight[2], weight[3]}, {weight[4], weight[5], 0, 0}};
    }

    std::array<Vec4, 3> ApplyConstants(const SCurve& c)
    {
        // sub_72FD20, the curve normalised at the white point 8
        const double toe = c.toeNumerator / c.toeDenominator;
        const double white = ((c.shoulder * 8 + c.linearAngle * c.linearStrength) * 8 + c.toeNumerator * c.toeStrength) /
                             ((c.shoulder * 8 + c.linearStrength) * 8 + c.toeDenominator * c.toeStrength);
        const double scale = 1 / (white - toe);
        if (!std::isfinite(scale) || !std::isfinite(toe))
            throw std::runtime_error("BO1 vision S-curve has no finite value at white (r_sCurve* fields)");
        return {Vec4{c.shoulder, c.linearStrength, c.toeDenominator * c.toeStrength, 0}, Vec4{c.shoulder, c.linearAngle * c.linearStrength, c.toeNumerator * c.toeStrength, 0},
                Vec4{-toe, scale, 0, 0}};
    }

    std::map<std::string, Vec4> PostfxConstants(const Grade& grade)
    {
        // sub_72FE40: three rows per zone (dark c5..c7, mid c8..c10, light c11, c20, c21), the bleach of each
        // zone (c22) and the zone blend ramps (c23)
        const char* rows[3][3] = {{"c5", "c6", "c7"}, {"c8", "c9", "c10"}, {"c11", "c20", "c21"}};
        std::map<std::string, Vec4> out;
        for (size_t z = 0; z < 3; z++)
            for (size_t c = 0; c < 3; c++)
                out[rows[z][c]] = grade.zones[z].channels[c];
        out["c22"] = {grade.zones[0].bleach, grade.zones[1].bleach, grade.zones[2].bleach, 0};
        out["c23"] = grade.blend;
        return out;
    }

    Programs::Programs(fs::path root) : root(std::move(root))
    {
    }

    Program Programs::Translate(const std::string& techniqueSet, const std::string& stage, const std::string& entry,
                                const std::map<std::string, std::string>& constants, const std::map<std::string, std::string>& fetches) const
    {
        const auto set = shaders::ReadWawTechniqueSet(root / "waw_techniquesets" / files::FromUtf8(techniqueSet + ".json"));
        const auto technique = std::ranges::find_if(set.techniques, [](const auto& t) { return t && !t->passes.empty(); });
        if (technique == set.techniques.end())
            throw std::runtime_error("BO1 technique set " + techniqueSet + " has no pass");
        const auto& pass = (*technique)->passes[0];
        const auto program = stage == "ps" ? pass.pixelShader : pass.vertexShader;
        const auto path = root / "shader_bin" / files::FromUtf8(stage + "_" + program + ".cso");
        std::string bytes;
        if (!files::ReadBytes(path, bytes))
            throw std::runtime_error("BO1 program " + files::Utf8(path) + " missing (technique set " + techniqueSet + ")");
        const auto assembly = shaders::Disassemble(bytes);
        // the program's own interface, then every constant and sampler bound to the wrapper's values
        const auto probe = shaders::Translate(assembly, nullptr).report;
        Json bindings{{"entry", entry}, {"inputs", Json::object()}, {"outputs", Json::object()}, {"constants", Json::object()}, {"samplers", Json::object()}};
        for (const char* kind : {"inputs", "outputs"})
            for (const auto& [reg, decl] : probe.at(kind).items())
                bindings[kind][reg] = Json{{"semantic", decl.at(0)}, {"width", decl.at(1)}};
        for (const auto& reg : probe.at("constants"))
        {
            const auto it = constants.find(reg.get<std::string>());
            if (it == constants.end())
                throw std::runtime_error("BO1 " + techniqueSet + " " + stage + ": no value for constant " + reg.get<std::string>());
            bindings["constants"][reg.get<std::string>()] = Json{{"expr", it->second}};
        }
        for (const auto& [reg, _] : probe.at("samplers").items())
        {
            const auto it = fetches.find(reg);
            if (it == fetches.end())
                throw std::runtime_error("BO1 " + techniqueSet + " " + stage + ": no texture for sampler " + reg);
            bindings["samplers"][reg] = Json{{"texture", 0}, {"sampler", 0}, {"fetch", it->second}};
        }
        return {shaders::Translate(assembly, &bindings).hlsl, probe.at("inputs"), probe.at("outputs")};
    }

    PostChain PostChainHlsl(const Programs& programs, const Bloom& bloom)
    {
        PostChain chain;
        {
            // bloom_downsample (scene -> W/4): each texel covers 2x2 of BO1's W/2 RT25 texels; each of those
            // is downsample_ldr of the 8-bit stored scene (2 |s|, RT6 is the back buffer format, sub_71F3F0)
            // averaged over its pixels, then resample_final averages the four
            const auto down = programs.Translate("bloom_downsample_ldr", "ps", "bo1_downsample", {}, {{"s0", "fetch_scene"}});
            const auto resample = programs.Translate("resample_final", "ps", "bo1_resample", {}, {{"s0", "fetch_value"}});
            std::vector<std::string> lines{"Texture2D<float4> scene : register(t0);", "SamplerState scene_sampler : register(s0);",
                                           "static float2 quad_size;", "static float4 bo1_value;",
                                           "float4 fetch_value(float2 uv) { return bo1_value; }", "float4 fetch_scene(float2 uv)", "{",
                                           "    float w, h;", "    scene.GetDimensions(w, h);",
                                           "    int2 count = max(int2(round(quad_size * float2(w, h))), int2(1, 1));",
                                           "    float2 step = quad_size / float2(count);", "    float2 origin = uv - quad_size * 0.5;",
                                           "    float4 sum = 0.0;", "    [loop] for (int y = 0; y < count.y; y++)",
                                           "        [loop] for (int x = 0; x < count.x; x++)",
                                           "            sum += saturate(2.0 * abs(scene.SampleLevel(scene_sampler, origin + (float2(x, y) + 0.5) * step, 0)));",
                                           "    return sum / float(count.x * count.y);", "}", down.hlsl, resample.hlsl,
                                           "float4 main(float4 pos : SV_Position, float4 taps : TEXCOORD0) : SV_Target0", "{",
                                           "    float2 centre = (taps.xy + taps.zw) * 0.5;",
                                           "    quad_size = float2(abs(ddx(centre.x)), abs(ddy(centre.y))) * 0.5;", "    float4 sum = 0.0;",
                                           "    [unroll] for (int q = 0; q < 4; q++)", "    {", "        bo1_downsample_Input d;",
                                           "        d.v0 = centre + (float2(q & 1, q >> 1) - 0.5) * quad_size;",
                                           "        sum += saturate(bo1_downsample(d).oC0);", "    }", "    bo1_value = sum * 0.25;",
                                           "    bo1_resample_Input r;", "    r.v0 = centre;", "    return saturate(bo1_resample(r).oC0);", "}"};
            chain.downsample = Join(lines);
        }
        {
            // bloom_downsample_convolution (W/4 -> W/8): BO1's tent at +-2 source texels, BO1's RT27
            const auto convolution = programs.Translate("bloom_downsample_convolution", "ps", "bo1_convolution",
                                                        {{"c5", TexelScaled({-2, -2, 2, 2}, {'x', 'y', 'x', 'y'})}}, {{"s0", "fetch_source"}});
            std::vector<std::string> lines{"Texture2D<float4> source : register(t0);", "static float2 bo1_texel;"};
            Append(lines, BilinearHlsl());
            Append(lines, {"float4 fetch_source(float2 uv) { return bilinear(source, uv); }", convolution.hlsl,
                           "float4 main(float4 pos : SV_Position, float4 taps : TEXCOORD0) : SV_Target0", "{", "    float w, h;",
                           "    source.GetDimensions(w, h);", "    bo1_texel = 1.0 / float2(w, h);", "    bo1_convolution_Input c;",
                           "    c.v0 = (taps.xy + taps.zw) * 0.5;", "    return saturate(bo1_convolution(c).oC0);", "}"});
            chain.convolution = Join(lines);
        }
        chain.combine = CombineHlsl(programs, bloom);
        chain.blurX = CopyHlsl();
        chain.blurY = CopyHlsl();
        {
            // bloom_apply: bloom_smooth_a on the W/8 bloom, upsampled bilinearly as BO1's apply samples it, and
            // bloom_apply_ldr's input h = 64 bloom + 8 c^2; the S-curve depends on the vision, so the overlay
            // runs bloom_apply_ldr on x = sqrt(h / 8) (8 x^2 = h). x >= 1 is white either way: BO1's apply
            // output is 8-bit and the curve is normalised at h = 8.
            const auto smooth = programs.Translate("bloom_smooth_a", "ps", "bo1_smooth",
                                                   {{"c5", TexelScaled({1.5, 0.5, 0.5, -1.5}, {'x', 'y', 'x', 'y'})},
                                                    {"c6", TexelScaled({-1.5, -0.5, -0.5, 1.5}, {'x', 'y', 'x', 'y'})}},
                                                   {{"s0", "fetch_bloom"}});
            std::vector<std::string> lines{"Texture2D<float4> scene : register(t0);", "Texture2D<float4> bloom : register(t1);", "static float2 bo1_texel;"};
            Append(lines, BilinearHlsl());
            Append(lines, {"float4 fetch_bloom(float2 uv) { return bilinear(bloom, uv); }", smooth.hlsl,
                           "float4 smoothed(float2 texel)", "{", "    bo1_smooth_Input s;", "    s.v0 = (texel + 0.5) * bo1_texel;",
                           "    return saturate(bo1_smooth(s).oC0);", "}",
                           "float4 main(float4 pos : SV_Position, float2 uv : TEXCOORD0) : SV_Target0", "{", "    float w, h;",
                           "    bloom.GetDimensions(w, h);", "    bo1_texel = 1.0 / float2(w, h);", "    float2 p = uv * float2(w, h) - 0.5;",
                           "    float2 i = floor(p);", "    float2 f = p - i;",
                           "    float4 b = lerp(lerp(smoothed(i), smoothed(i + float2(1, 0)), f.x), lerp(smoothed(i + float2(0, 1)), smoothed(i + 1.0), f.x), f.y);",
                           "    float3 c = saturate(2.0 * abs(scene.Load(int3(int2(pos.xy), 0)).rgb));",
                           "    float3 x = saturate(sqrt(b.rgb * 8.0 + c * c));",
                           "    return float4(x, dot(x, float3(0.299, 0.587, 0.114)));", "}"});
            chain.apply = Join(lines);
        }
        return chain;
    }

    std::vector<std::string> OverlayFilmHlsl(const Programs& programs, const Grade& grade)
    {
        const auto apply = ApplyConstants(grade.curve);
        const auto applyProgram = programs.Translate("bloom_apply_ldr", "ps", "bo1_apply",
                                                     {{"c5", F4(apply[0])}, {"c6", F4(apply[1])}, {"c7", F4(apply[2])}},
                                                     {{"s0", "fetch_zero"}, {"s1", "fetch_value"}});
        std::map<std::string, std::string> postfxConstants;
        for (const auto& [reg, value] : PostfxConstants(grade))
            postfxConstants[reg] = F4(value);
        const auto postfx = programs.Translate("postfx_color", "ps", "bo1_postfx", postfxConstants, {{"s0", "fetch_value"}});
        // bloom_apply carried h as x (8 x^2 = h), so apply_ldr reads no bloom and x as the scene
        return {"static float4 bo1_value;", "float4 fetch_zero(float2 uv) { return 0.0; }", "float4 fetch_value(float2 uv) { return bo1_value; }",
                applyProgram.hlsl, postfx.hlsl, "float3 film(float3 x)", "{", "    bo1_value = float4(x, 1.0);", "    bo1_apply_Input a;",
                "    a.v0 = 0.0;", "    bo1_value = saturate(bo1_apply(a).oC0);", "    bo1_postfx_Input p;", "    p.v0 = 0.0;",
                "    return bo1_postfx(p).oC0.rgb;", "}"};
    }
} // namespace w2b::visions::bo1
