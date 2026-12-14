// BO1's post chain on T6's bloom passes (visions/bo1_bloom.h)
#include "core/files.h"
#include "shaders/d3d.h"
#include "visions/bo1_bloom.h"

#include <catch2/catch_approx.hpp>
#include <catch2/catch_test_macros.hpp>

#include <filesystem>
#include <cmath>
#include <numeric>

namespace
{
    namespace fs = std::filesystem;
    using w2b::util::Json;
    using namespace w2b::visions;

    // SM3 stand-ins for BO1's post programs, with BO1's register layout (BlackOps.exe code_post_gfx technique sets)
    const std::pair<const char*, const char*> PIXEL_PROGRAMS[] = {
        {"bloom_downsample_ldr", "sampler2D s0 : register(s0); float4 main(float2 uv : TEXCOORD0) : COLOR0 { float4 t = tex2D(s0, uv); return t * t * 0.125; }"},
        {"resample_final", "sampler2D s0 : register(s0); float4 main(float2 uv : TEXCOORD0) : COLOR0 { return tex2D(s0, uv); }"},
        {"bloom_downsample_convolution",
         "sampler2D s0 : register(s0); float4 c5 : register(c5); float4 main(float2 uv : TEXCOORD0) : COLOR0 { return tex2D(s0, uv + c5.xy) + tex2D(s0, uv + c5.zw); }"},
        {"bloom_remap", "sampler2D s0 : register(s0); float4 c5 : register(c5); float4 c6 : register(c6); float4 c7 : register(c7); float4 c8 : register(c8);"
                        " float4 c9 : register(c9); float4 c10 : register(c10); float4 c11 : register(c11); float4 c20 : register(c20); float4 c21 : register(c21);"
                        " float4 main(float2 uv : TEXCOORD0) : COLOR0 { float4 x = tex2D(s0, uv); return pow(saturate(x * c7), c10) * c20"
                        " + pow(saturate(x * c8 + c9), c11) * c21 + dot(x, c5) + c6; }"},
        {"bloom_blur_x", "sampler2D s0 : register(s0); float4 c5 : register(c5); float4 c6 : register(c6);"
                         " float4 main(float4 a : TEXCOORD0, float4 b : TEXCOORD1, float4 c : TEXCOORD2, float4 d : TEXCOORD3) : COLOR0"
                         " { return tex2D(s0, a.yx) * c5.x + tex2D(s0, b.yx) * c5.y + tex2D(s0, c.yx) * c6.x + tex2D(s0, d.yx) * c6.y; }"},
        {"bloom_blur_y", "sampler2D s0 : register(s0); float4 c5 : register(c5); float4 c6 : register(c6); float4 c7 : register(c7); float4 c8 : register(c8);"
                         " float4 main(float4 a : TEXCOORD0, float4 b : TEXCOORD1, float4 c : TEXCOORD2, float4 d : TEXCOORD4) : COLOR0"
                         " { float4 r = tex2D(s0, a.xy) * c5.x + tex2D(s0, b.xy) * c5.y + tex2D(s0, c.xy) * c6.x + tex2D(s0, d.xy) * c6.y;"
                         " return float4(r.xyz * c7.xyz + r.w * c8.xyz, r.w); }"},
        {"bloom_remap_streak", "sampler2D s0 : register(s0); float4 c5 : register(c5); float4 c6 : register(c6);"
                               " float4 main(float2 uv : TEXCOORD0) : COLOR0 { float4 x = tex2D(s0, uv) * 8;"
                               " float w = pow(saturate(dot(x.xyz, c5.xyz) + c6.x), c5.w) * c6.y + c6.z; return float4(x.xyz * w, w); }"},
        {"bloom_smooth_a", "sampler2D s0 : register(s0); float4 c5 : register(c5); float4 c6 : register(c6);"
                           " float4 main(float2 uv : TEXCOORD0) : COLOR0 { return (tex2D(s0, uv + c5.xy) + tex2D(s0, uv + c6.zw)) * 0.5; }"},
        {"bloom_apply_ldr", "sampler2D s0 : register(s0); sampler2D s1 : register(s1); float4 c5 : register(c5); float4 c6 : register(c6); float4 c7 : register(c7);"
                            " float4 main(float2 uv : TEXCOORD0) : COLOR0 { float3 h = tex2D(s0, uv).rgb * 64 + tex2D(s1, uv).rgb * tex2D(s1, uv).rgb * 8;"
                            " return float4(((h * (c6.x * h + c6.y) + c6.z) / (h * (c5.x * h + c5.y) + c5.z) + c7.x) * c7.y, 1); }"},
        {"postfx_color", "sampler2D s0 : register(s0); float4 c5 : register(c5); float4 c6 : register(c6); float4 c7 : register(c7); float4 c8 : register(c8);"
                         " float4 c9 : register(c9); float4 c10 : register(c10); float4 c11 : register(c11); float4 c20 : register(c20); float4 c21 : register(c21);"
                         " float4 c22 : register(c22); float4 c23 : register(c23);"
                         " float4 main(float2 uv : TEXCOORD0) : COLOR0 { float4 x = float4(tex2D(s0, uv).rgb, 1);"
                         " return float4(dot(x, c5) + dot(x, c6) + dot(x, c7) + dot(x, c8) + dot(x, c9) + dot(x, c10), dot(x, c11) + dot(x, c20), dot(x, c21), 1)"
                         " * c22.x + c23; }"},
    };

    // the blur passes' vertex program: BO1's quad transform (c0..c3) and the tap offsets (c23, c36)
    constexpr const char* BLUR_VERTEX = "float4 c0 : register(c0); float4 c1 : register(c1); float4 c2 : register(c2); float4 c3 : register(c3);"
                                        " float4 c23 : register(c23); float4 c36 : register(c36);"
                                        " struct V { float4 p : POSITION; float4 a : TEXCOORD0; float4 b : TEXCOORD1; float4 c : TEXCOORD2; float4 d : %LAST%; };"
                                        " V main(float4 p : POSITION, float4 uv : TEXCOORD0) { V o; o.p = float4(dot(p, c0), dot(p, c1), dot(p, c2), dot(p, c3));"
                                        " o.a = uv.yxxx - c36; o.b = uv.yxxx - c23; o.c = uv.yxxx + c23; o.d = uv.yxxx + c36; return o; }";

    // bloom_streak_x/y: 16 tap pairs at +-postFxControl0..F .w along the axis, weighed by their .xyz, then the
    // tint control's luminance mix (c5) and tint (c6) added to the bloom (s1)
    std::string StreakProgram(const char axis)
    {
        const char* registers[] = {"c7", "c8", "c9", "c10", "c11", "c20", "c21", "c22", "c23", "c24", "c25", "c26", "c27", "c28", "c29", "c30"};
        std::string source = "sampler2D s0 : register(s0); sampler2D s1 : register(s1); float4 c5 : register(c5); float4 c6 : register(c6);";
        std::string sum;
        for (const char* r : registers)
        {
            source += std::string(" float4 ") + r + " : register(" + r + ");";
            const std::string offset = axis == 'x' ? std::string("float2(") + r + ".w, 0)" : std::string("float2(0, ") + r + ".w)";
            sum += std::string(" s += (tex2D(s0, uv - ") + offset + ").xyz + tex2D(s0, uv + " + offset + ").xyz) * " + r + ".xyz;";
        }
        return source + " float4 main(float2 uv : TEXCOORD0) : COLOR0 { float3 s = 0;" + sum +
               " float4 b = tex2D(s1, uv); return float4(lerp(dot(s, c5.xyz), s, c5.w) * c6.xyz + b.xyz, b.w); }";
    }

    void WriteProgram(const fs::path& root, const std::string& name, const std::string& pixel, const std::string& vertex)
    {
        w2b::files::WriteBytes(root / "shader_bin" / ("ps_p_" + name + ".cso"), w2b::shaders::CompileHlsl(pixel, "ps_3_0"));
        w2b::files::WriteBytes(root / "shader_bin" / ("vs_v_" + name + ".cso"), w2b::shaders::CompileHlsl(vertex, "vs_3_0"));
        const Json set{{"name", name},
                       {"types", Json::array({"build"})},
                       {"techniques", Json::array({Json{{"name", name}, {"passes", Json::array({Json{{"pixelShader", "p_" + name}, {"vertexShader", "v_" + name}, {"args", Json::array()}}})}}})}};
        w2b::files::WriteText(root / "waw_techniquesets" / (name + ".json"), set.dump());
    }

    fs::path Fixture()
    {
        const auto root = fs::temp_directory_path() / "w2b_bo1_bloom_tests";
        fs::create_directories(root / "shader_bin");
        fs::create_directories(root / "waw_techniquesets");
        const std::string plainVertex = "float4 main(float4 p : POSITION) : POSITION { return p; }";
        for (const auto& [name, pixel] : PIXEL_PROGRAMS)
        {
            std::string vertex = plainVertex;
            if (std::string(name).starts_with("bloom_blur_"))
            {
                vertex = BLUR_VERTEX;
                vertex.replace(vertex.find("%LAST%"), 6, std::string(name) == "bloom_blur_y" ? "TEXCOORD4" : "TEXCOORD3");
            }
            WriteProgram(root, name, pixel, vertex);
        }
        WriteProgram(root, "bloom_streak_x", StreakProgram('x'), plainVertex);
        WriteProgram(root, "bloom_streak_y", StreakProgram('y'), plainVertex);
        return root;
    }

    Json KinoLikeVision()
    {
        return Json{{"r_bloomtintweights", "0.25 0.25 0.25 0"}, {"r_bloomcolorscale", "0.519 0.519 0.519 0"}, {"r_bloomtintscale", "0 0 0 1"},
                    {"r_bloomcurvebreakpoint", "0.4947 0.4947 0.4947 1"}, {"r_bloomcurvelogamma", "0.55 0.6205 0.7942 1"},
                    {"r_bloomcurvehigamma", "1.0022 1 1 1"}, {"r_bloomblurradius", "1.75"}};
    }

    // zombie_theater.vision's streaks
    Json KinoStreaks()
    {
        auto fields = KinoLikeVision();
        fields["r_bloomstreakxlevels0"] = "0.0842 0.0842 0.0842 1";
        fields["r_bloomstreakxlevels1"] = "0 1 0 1";
        fields["r_bloomstreakxinnertint"] = "1 1 1";
        fields["r_bloomstreakxoutertint"] = "1 1 1";
        fields["r_bloomstreakxtintcontrol"] = "0.8491 0.8491 0.8491 1";
        fields["r_bloomstreakxtint"] = "0.0211 0 0";
        fields["r_bloomstreakylevels0"] = "0.0561 0.0561 0.0561 1.0371";
        fields["r_bloomstreakylevels1"] = "0 1 0 1";
        fields["r_bloomstreakyinnertint"] = "1 1 1";
        fields["r_bloomstreakyoutertint"] = "1 1 1";
        fields["r_bloomstreakytintcontrol"] = "0.9965 0.9965 0.9965 1";
        fields["r_bloomstreakytint"] = "0.0281 0.0491 0.0491";
        return fields;
    }

    Json NeutralFilm()
    {
        return Json{{"r_filmcolortemp", "6500 6500 6500"}, {"r_filmhue", "0 0 0"},          {"r_filmsaturation", "1 1 1"},
                    {"r_filmdarktint", "1 1 1"},           {"r_filmmidtint", "1 1 1"},       {"r_filmlighttint", "1 1 1"},
                    {"r_filmcontrast", "1 1 1"},           {"r_filmbleach", "0 0 0"},        {"r_filmmidstart", "0.2"},
                    {"r_filmmidend", "0.5"},               {"r_filmdarkfeather", "0.5"},     {"r_filmlightfeather", "0.5"},
                    {"r_scurveshoulderstrength", "0.15"},  {"r_scurvelinearstrength", "0.5"}, {"r_scurvelinearangle", "0.1"},
                    {"r_scurvetoestrength", "0.2"},        {"r_scurvetoenumerator", "0.02"}, {"r_scurvetoedenominator", "0.3"}};
    }

    double Curve(const std::array<bo1::Vec4, 3>& c, const double h)
    {
        return ((h * (c[1][0] * h + c[1][1]) + c[1][2]) / (h * (c[0][0] * h + c[0][1]) + c[0][2]) + c[2][0]) * c[2][1];
    }
}

TEST_CASE("BO1's blur weights cover the kernel once and sit between texels", "[visions][bo1]")
{
    const auto blur = bo1::BlurConstants(1.75);
    const double sum = std::accumulate(blur.weights0.begin(), blur.weights0.end(), 0.) + std::accumulate(blur.weights1.begin(), blur.weights1.end(), 0.);
    // sub_72F9E0 normalises by twice the taps: each pair is drawn on both sides
    CHECK(sum * 2 == Catch::Approx(1).margin(1e-6));
    CHECK(blur.offsets0[0] > 0);
    CHECK(blur.offsets0[0] < 1);
    CHECK(blur.offsets0[1] > 2);
    CHECK(blur.offsets0[1] < 3);
    // a radius up to 1 is sigma 1, past 3 is sigma 3
    CHECK(bo1::BlurConstants(0.25).weights0 == bo1::BlurConstants(1).weights0);
    CHECK(bo1::BlurConstants(9).weights0 == bo1::BlurConstants(3).weights0);
}

TEST_CASE("BO1's remap constants follow the vision's breakpoints and gammas", "[visions][bo1]")
{
    auto fields = KinoLikeVision();
    fields["r_bloomcurvebreakpoint"] = "0.5 0.5 0.5 0.5";
    fields["r_bloomcurvelogamma"] = "0 2 2 2";
    const auto p = bo1::RemapConstants(bo1::ReadBloom(fields));
    // colorScale.w 0 and tintScale.w 1: the ramp runs from 0 to 4 of 32
    CHECK(p[1][0] == Catch::Approx(8));
    CHECK(p[1][1] == Catch::Approx(0));
    CHECK(p[1][2] == Catch::Approx(0.25));
    // the breakpoint 0.5 is 2 of 32
    CHECK(p[2][0] == Catch::Approx(16));
    CHECK(p[3][0] == Catch::Approx(32. / 30));
    CHECK(p[4][0] == Catch::Approx(-(32. / 30) / 16));
    CHECK(p[7][0] == Catch::Approx(1. / 16));
    CHECK(p[8][0] == Catch::Approx(30. / 32));
    // a zero low gamma .x reads as 0.1 for every channel
    CHECK(p[5][1] == Catch::Approx(10));
}

TEST_CASE("BO1's apply constants map black to 0 and the white point to 1", "[visions][bo1]")
{
    const auto c = bo1::ApplyConstants(bo1::ReadGrade(NeutralFilm()).curve);
    CHECK(Curve(c, 0) == Catch::Approx(0).margin(1e-9));
    CHECK(Curve(c, 8) == Catch::Approx(1));
    CHECK(Curve(c, 2) < Curve(c, 4));
}

TEST_CASE("a BO1 vision streaks along each axis whose tint is not 0", "[visions][bo1]")
{
    auto fields = KinoLikeVision();
    CHECK_FALSE(bo1::StreakDrawn(bo1::ReadBloom(fields).streakX));
    fields["r_bloomstreakxtint"] = "0.0211 0 0";
    const auto bloom = bo1::ReadBloom(fields);
    CHECK(bo1::StreakDrawn(bloom.streakX));
    CHECK_FALSE(bo1::StreakDrawn(bloom.streakY));
}

TEST_CASE("BO1's streak remap scales the luminance weights by the input range", "[visions][bo1]")
{
    const auto y = bo1::RemapStreakConstants(bo1::ReadBloom(KinoStreaks()).streakY);
    CHECK(y[0][0] == Catch::Approx(0.0561));
    CHECK(y[0][3] == Catch::Approx(1 / 1.0371));
    CHECK(y[1] == bo1::Vec4{0, 1, 0, 0});
    // an empty input range opens to 2^-11
    auto fields = KinoStreaks();
    fields["r_bloomstreakxlevels1"] = "0.5 0.5 0.25 1";
    const auto x = bo1::RemapStreakConstants(bo1::ReadBloom(fields).streakX);
    CHECK(x[0][0] == Catch::Approx(0.0842 * 2048));
    CHECK(x[1][0] == Catch::Approx(-1024));
    CHECK(x[1][1] == Catch::Approx(0.75));
    CHECK(x[1][2] == Catch::Approx(0.25));
}

TEST_CASE("BO1's streak taps pair texels of falling weight and fade the tint outwards", "[visions][bo1]")
{
    auto fields = KinoStreaks();
    fields["r_bloomstreakxinnertint"] = "1 0 0";
    fields["r_bloomstreakxoutertint"] = "0 0 1";
    const auto s = bo1::StreakConstants(bo1::ReadBloom(fields).streakX);
    // texels 0 and 1 weigh 1 and 0.9: one tap of 1.9 at 0.9 / 1.9 texels
    CHECK(s.taps[0][0] == Catch::Approx(1.9));
    CHECK(s.taps[0][2] == 0);
    CHECK(s.taps[0][3] == Catch::Approx(0.9 / 1.9));
    CHECK(s.taps[15][3] > 30);
    CHECK(s.taps[15][3] < 31);
    CHECK(s.taps[15][0] + s.taps[15][1] + s.taps[15][2] < s.taps[14][0] + s.taps[14][1] + s.taps[14][2]);
    // pair k is k sixteenths from inner to outer
    const double w8 = std::pow(0.9, 16) + std::pow(0.9, 17);
    CHECK(s.taps[8][0] == Catch::Approx(w8 * 0.5).epsilon(1e-5));
    CHECK(s.taps[8][2] == Catch::Approx(w8 * 0.5).epsilon(1e-5));
    CHECK(s.control == bo1::Vec4{0.8491, 0.8491, 0.8491, 1});
    CHECK(s.tint[0] == Catch::Approx(0.0211 * 0.125));
    CHECK(s.tint[3] == 1);
}

TEST_CASE("BO1's post programs compile as T6's bloom passes and the vision overlay", "[visions][bo1]")
{
    const bo1::Programs programs(Fixture());
    const auto chain = bo1::PostChainHlsl(programs, bo1::ReadBloom(KinoLikeVision()));
    for (const auto* pass : {&chain.downsample, &chain.convolution, &chain.blurX, &chain.blurY, &chain.combine, &chain.apply})
        CHECK_FALSE(w2b::shaders::CompileHlsl(*pass, "ps_5_0").empty());
    CHECK(chain.combine.find("bo1_streak_") == std::string::npos);
    // the overlay's film runs bloom_apply_ldr, then postfx_color
    std::string source;
    for (const auto& line : bo1::OverlayFilmHlsl(programs, bo1::ReadGrade(NeutralFilm())))
        source += line + "\n";
    CHECK(source.find("bo1_apply(") != std::string::npos);
    CHECK(source.find("bo1_postfx(") != std::string::npos);
    source += "float4 main(float4 pos : SV_Position) : SV_Target0 { return float4(film(pos.xyz / 1000.0), 1.0); }\n";
    CHECK_FALSE(w2b::shaders::CompileHlsl(source, "ps_5_0").empty());
}

TEST_CASE("BO1's streaks are drawn in the combine pass after the blur", "[visions][bo1]")
{
    const bo1::Programs programs(Fixture());
    const auto combine = bo1::PostChainHlsl(programs, bo1::ReadBloom(KinoStreaks())).combine;
    CHECK(combine.find("bo1_streak_x(") != std::string::npos);
    CHECK(combine.find("bo1_streak_y(") != std::string::npos);
    CHECK(combine.find("blurred_at(uv)") < combine.find("streak_x(uv)"));
    CHECK(combine.find("streak_x(uv)") < combine.find("streak_y(uv)"));
    CHECK_FALSE(w2b::shaders::CompileHlsl(combine, "ps_5_0").empty());
    // a streak whose remap divides by levels0.w = 0 has no value to draw
    auto fields = KinoStreaks();
    fields["r_bloomstreakxlevels0"] = "0.0842 0.0842 0.0842 0";
    CHECK_THROWS(bo1::PostChainHlsl(programs, bo1::ReadBloom(fields)));
}

TEST_CASE("a BO1 program without a value for one of its constants is refused", "[visions][bo1]")
{
    const bo1::Programs programs(Fixture());
    CHECK_THROWS(programs.Translate("bloom_smooth_a", "ps", "smooth", {}, {{"s0", "fetch"}}));
    CHECK_THROWS(programs.Translate("bloom_smooth_a", "ps", "smooth", {{"c5", "0"}, {"c6", "0"}}, {}));
}
