#include "shaders/d3d.h"
#include "shaders/translate.h"

#include <catch2/catch_test_macros.hpp>
#include <catch2/matchers/catch_matchers.hpp>

using namespace w2b;

TEST_CASE("Translate lowers a small pixel program")
{
    const auto result = shaders::Translate("ps_3_0\n"
                                           "def c1, 0.5, 1, 0, 2\n"
                                           "dcl_texcoord v0.xy\n"
                                           "dcl_2d s0\n"
                                           "texld r0, v0, s0\n"
                                           "mad_sat oC0, r0, c0, c1\n",
                                           nullptr);
    // the expected translation of this input
    CHECK(result.hlsl
          == "cbuffer WawBuffer0 : register(b0) { float4 t6_cb0[1]; };\n"
             "static const float4 c1 = float4(0.5, 1.0, 0.0, 2.0);\n"
             "Texture2D<float4> tex_s0 : register(t0);\n"
             "SamplerState samp_s0 : register(s0);\n"
             "struct Input { float2 v0 : TEXCOORD0; };\n"
             "struct Output { float4 oC0 : SV_Target0; };\n"
             "Output main(Input input) {\n"
             "float4 oC0 = 0;\n"
             "float4 r0 = 0;\n"
             "float4 v0 = 0;\n"
             "v0 = float4(input.v0, 0, 0);\n"
             "{ float4 value = tex_s0.Sample(samp_s0, (v0).xy); r0.xyzw = value.xyzw; }\n"
             "{ float4 value = saturate((r0*t6_cb0[0]+c1)); oC0.xyzw = value.xyzw; }\n"
             "Output output;\n"
             "output.oC0 = oC0.xyzw;\n"
             "return output;\n"
             "}\n");
    CHECK(result.report["constants"] == util::Json::array({"c0"}));
    CHECK(result.report["outputs"]["oC0"] == util::Json::array({"SV_Target0", 4}));
}

TEST_CASE("Translate errors carry their messages")
{
    CHECK_THROWS_WITH(shaders::Translate("vs_2_0\n", nullptr), "requires ps_3_0 or vs_3_0 bytecode");
    CHECK_THROWS_WITH(shaders::Translate("ps_3_0\nmov oC0, r9.q\n", nullptr), "unsupported operand r9.q");
    CHECK_THROWS_WITH(shaders::Translate("ps_3_0\nfoo oC0, r0\n", nullptr), "unsupported instruction: foo oC0, r0");
}

TEST_CASE("Translate indexes def literal tables through the vs_3_0 address register")
{
    // BO1 particlecloud: the quad corner (v0.w * 4) picks its UV from a literal table
    const auto result = shaders::Translate("vs_3_0\n"
                                           "def c56, 0, 0, 4, 1\n"
                                           "def c57, 0, 1, -0.5, 0\n"
                                           "def c58, 1, 0, 0, 0\n"
                                           "def c59, 1, 1, 0, 0\n"
                                           "dcl_position v0\n"
                                           "dcl_position o0\n"
                                           "dcl_texcoord o1.xy\n"
                                           "mul r0.w, c56.z, v0.w\n"
                                           "mova a0.w, r0.w\n"
                                           "mov o1.xy, c56[a0.w]\n"
                                           "mov o0, v0\n",
                                           nullptr);
    CHECK(result.hlsl.find("static const float4 waw_rel_c56[4] = { c56, c57, c58, c59 };") != std::string::npos);
    CHECK(result.hlsl.find("a0.w = int4(floor(value + 0.5)).w;") != std::string::npos);
    CHECK(result.hlsl.find("waw_rel_c56[a0.w]") != std::string::npos);
    CHECK_NOTHROW(shaders::CompileHlsl(result.hlsl, "vs_5_0"));
}

TEST_CASE("Translate places hook lines after the named occurrence of an instruction")
{
    const util::Json bindings{{"inputs", {{"v0", {{"semantic", "POSITION0"}, {"width", 4}}}}},
                              {"outputs", {{"o0", {{"semantic", "SV_Position"}, {"width", 4}}}}},
                              {"instruction_hooks", util::Json::array({util::Json{{"line", "add r0, v0, v0"}, {"occurrence", 1}, {"lines", util::Json::array({"r0.w = 7;"})}}})}};
    const auto result = shaders::Translate("vs_3_0\n"
                                           "dcl_position v0\n"
                                           "dcl_position o0\n"
                                           "add r0, v0, v0\n"
                                           "add r0, v0, v0\n"
                                           "mov o0, r0\n",
                                           &bindings);
    const auto hook = result.hlsl.find("r0.w = 7;");
    REQUIRE(hook != std::string::npos);
    const auto firstAdd = result.hlsl.find("r0.xyzw = value.xyzw");
    CHECK(result.hlsl.find("r0.xyzw = value.xyzw", firstAdd + 1) < hook);
    CHECK(result.hlsl.find("o0.xyzw = value.xyzw") > hook);
    CHECK_NOTHROW(shaders::CompileHlsl(result.hlsl, "vs_5_0"));
}

namespace
{
    constexpr const char* RELATIVE_UNIFORM_READ = "vs_3_0\n"
                                                  "dcl_position v0\n"
                                                  "dcl_position o0\n"
                                                  "mova a0.x, v0.x\n"
                                                  "mov o0, c8[a0.x]\n";

    util::Json RelativeBindings()
    {
        return util::Json{{"inputs", {{"v0", {{"semantic", "POSITION0"}, {"width", 4}}}}},
                          {"outputs", {{"o0", {{"semantic", "SV_Position"}, {"width", 4}}}}},
                          {"constants", {{"c8", {{"buffer", 2}, {"index", 10}}}, {"c9", {{"buffer", 2}, {"index", 11}}}}}};
    }
} // namespace

TEST_CASE("Translate reports relative reads of uniform arrays for the contract to bind")
{
    const auto result = shaders::Translate(RELATIVE_UNIFORM_READ, nullptr);
    CHECK(result.report["relative_constants"] == util::Json::array({"c8"}));
}

TEST_CASE("Translate indexes the bound rows of a uniform array read relatively")
{
    auto bindings = RelativeBindings();
    bindings["relative_rows"]["c8"] = 2;
    const auto result = shaders::Translate(RELATIVE_UNIFORM_READ, &bindings);
    CHECK(result.hlsl.find("float4 waw_rel_c8[2] = { t6_cb2[10], t6_cb2[11] };") != std::string::npos);
    CHECK_NOTHROW(shaders::CompileHlsl(result.hlsl, "vs_5_0"));
}

TEST_CASE("Translate refuses relative reads of uniforms whose rows are not bound")
{
    const auto bindings = RelativeBindings();
    CHECK_THROWS_WITH(shaders::Translate(RELATIVE_UNIFORM_READ, &bindings), "relative addressing into uniform constants: c8");
}

TEST_CASE("Translate reads ps_3_0 vPos as the pixel's top-left corner")
{
    // D3D9 vPos holds integer window coordinates; D3D10 SV_Position.xy is the pixel centre
    const auto result = shaders::Translate("ps_3_0\n"
                                           "dcl vPos.xy\n"
                                           "mul oC0, vPos.xyxy, c0\n",
                                           nullptr);
    CHECK(result.report["inputs"]["vPos"] == util::Json::array({"SV_Position", 4}));
    CHECK(result.hlsl.find("struct Input { float4 vPos : SV_Position; };") != std::string::npos);
    CHECK(result.hlsl.find("vPos = float4(vPos.xy - 0.5, 0, 0);") != std::string::npos);
    CHECK_NOTHROW(shaders::CompileHlsl(result.hlsl, "ps_5_0"));
}

TEST_CASE("A named entry is a callable function whose samplers read through fetch functions")
{
    const util::Json bindings{{"entry", "bo1_pass"},
                              {"inputs", {{"v0", {{"semantic", "TEXCOORD0"}, {"width", 2}}}}},
                              {"outputs", {{"oC0", {{"semantic", "SV_Target0"}, {"width", 4}}}}},
                              {"constants", {{"c0", {{"expr", "float4(1, 2, 3, 4)"}}}}},
                              {"samplers", {{"s0", {{"texture", 0}, {"sampler", 0}, {"fetch", "fetch_source"}}}}}};
    const auto result = shaders::Translate("ps_3_0\n"
                                           "def c1, 0.5, 1, 0, 2\n"
                                           "dcl_texcoord v0.xy\n"
                                           "dcl_2d s0\n"
                                           "texld r0, v0, s0\n"
                                           "mad_sat oC0, r0, c0, c1\n",
                                           &bindings);
    CHECK(result.hlsl.find("bo1_pass_Output bo1_pass(bo1_pass_Input input) {") != std::string::npos);
    CHECK(result.hlsl.find("fetch_source(") != std::string::npos);
    // the literals stay inside the function, so two programs can share one module
    CHECK(result.hlsl.find("static const float4 c1") == std::string::npos);
    const auto module = "float4 fetch_source(float2 uv) { return float4(uv, 0, 1); }\n" + result.hlsl +
                        "float4 main(float4 pos : SV_Position) : SV_Target0 { bo1_pass_Input i; i.v0 = pos.xy; return bo1_pass(i).oC0; }\n";
    CHECK_FALSE(shaders::CompileHlsl(module, "ps_5_0").empty());
}
