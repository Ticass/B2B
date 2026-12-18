#include "core/source_game.h"
#include "shaders/d3d.h"
#include "shaders/runtime_contracts.h"
#include "shaders/translate.h"

#include <catch2/catch_test_macros.hpp>
#include <catch2/matchers/catch_matchers.hpp>
#include <catch2/matchers/catch_matchers_floating_point.hpp>

#include <d3d11.h>

#include <array>
#include <cmath>
#include <cstdint>
#include <cstdio>
#include <vector>

#pragma comment(lib, "d3d11.lib")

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

namespace
{
    // a 2x1x1-block model-lighting volume (8x4x4 texels): the outer texels of each block hold distinct grey
    // levels and the 8 inner ones are zero, as T6 leaves them
    constexpr UINT VolumeWidth = 8, VolumeHeight = 4, VolumeDepth = 4;

    bool InnerTexel(const UINT x, const UINT y, const UINT z)
    {
        const auto inner = [](const UINT c) { return c % 4 == 1 || c % 4 == 2; };
        return inner(x) && inner(y) && inner(z);
    }

    std::vector<std::uint8_t> ModelLightingVolume()
    {
        std::vector<std::uint8_t> texels(VolumeWidth * VolumeHeight * VolumeDepth * 4);
        for (UINT z = 0; z < VolumeDepth; ++z)
            for (UINT y = 0; y < VolumeHeight; ++y)
                for (UINT x = 0; x < VolumeWidth; ++x)
                {
                    const auto at = ((z * VolumeHeight + y) * VolumeWidth + x) * 4;
                    const auto level = static_cast<std::uint8_t>(InnerTexel(x, y, z) ? 0 : 20 + (x * 7 + y * 13 + z * 29) % 200);
                    texels[at] = texels[at + 1] = texels[at + 2] = level;
                    texels[at + 3] = 255;
                }
        return texels;
    }

    // BO1's inner value (sub_70CF40): the sqrt of the mean of the outer texels' squares
    double BlockMean(const std::vector<std::uint8_t>& texels, const UINT originX)
    {
        double squares = 0;
        for (UINT z = 0; z < 4; ++z)
            for (UINT y = 0; y < 4; ++y)
                for (UINT x = originX; x < originX + 4; ++x)
                    if (!InnerTexel(x, y, z))
                    {
                        const double level = texels[((z * VolumeHeight + y) * VolumeWidth + x) * 4] / 255.0;
                        squares += level * level;
                    }
        return std::sqrt(squares / 56.0);
    }

    template <typename T>
    struct Releaser
    {
        T* object = nullptr;
        ~Releaser()
        {
            if (object)
                object->Release();
        }
    };

    // runs the pixel program on WARP for one pixel whose TEXCOORD0 is `uvw`; returns its red channel
    float RunVolumeRead(const std::string& pixelProgram, const std::vector<std::uint8_t>& texels, const std::array<float, 3> uvw)
    {
        Releaser<ID3D11Device> device;
        Releaser<ID3D11DeviceContext> context;
        const D3D_FEATURE_LEVEL level = D3D_FEATURE_LEVEL_11_0;
        REQUIRE(SUCCEEDED(D3D11CreateDevice(nullptr, D3D_DRIVER_TYPE_WARP, nullptr, 0, &level, 1, D3D11_SDK_VERSION, &device.object, nullptr,
                                            &context.object)));
        char vertexSource[256];
        std::snprintf(vertexSource, sizeof(vertexSource),
                      "struct Out { float4 t : TEXCOORD0; float4 p : SV_Position; };\n"
                      "Out main(uint id : SV_VertexID) { Out o; o.p = float4(id == 2 ? 3 : -1, id == 1 ? 3 : -1, 0, 1); "
                      "o.t = float4(%.9g, %.9g, %.9g, 0); return o; }\n",
                      uvw[0], uvw[1], uvw[2]);
        const auto vertexCode = shaders::CompileHlsl(vertexSource, "vs_5_0");
        const auto pixelCode = shaders::CompileHlsl(pixelProgram, "ps_5_0");
        Releaser<ID3D11VertexShader> vs;
        Releaser<ID3D11PixelShader> ps;
        REQUIRE(SUCCEEDED(device.object->CreateVertexShader(vertexCode.data(), vertexCode.size(), nullptr, &vs.object)));
        REQUIRE(SUCCEEDED(device.object->CreatePixelShader(pixelCode.data(), pixelCode.size(), nullptr, &ps.object)));

        const D3D11_TEXTURE3D_DESC volumeDesc{VolumeWidth, VolumeHeight, VolumeDepth, 1, DXGI_FORMAT_R8G8B8A8_UNORM, D3D11_USAGE_IMMUTABLE,
                                              D3D11_BIND_SHADER_RESOURCE, 0, 0};
        const D3D11_SUBRESOURCE_DATA volumeData{texels.data(), VolumeWidth * 4, VolumeWidth * VolumeHeight * 4};
        Releaser<ID3D11Texture3D> volume;
        Releaser<ID3D11ShaderResourceView> view;
        REQUIRE(SUCCEEDED(device.object->CreateTexture3D(&volumeDesc, &volumeData, &volume.object)));
        REQUIRE(SUCCEEDED(device.object->CreateShaderResourceView(volume.object, nullptr, &view.object)));
        D3D11_SAMPLER_DESC samplerDesc{};
        samplerDesc.Filter = D3D11_FILTER_MIN_MAG_MIP_LINEAR;
        samplerDesc.AddressU = samplerDesc.AddressV = samplerDesc.AddressW = D3D11_TEXTURE_ADDRESS_CLAMP;
        samplerDesc.MaxLOD = D3D11_FLOAT32_MAX;
        Releaser<ID3D11SamplerState> sampler;
        REQUIRE(SUCCEEDED(device.object->CreateSamplerState(&samplerDesc, &sampler.object)));

        const D3D11_TEXTURE2D_DESC targetDesc{1, 1, 1, 1, DXGI_FORMAT_R32G32B32A32_FLOAT, {1, 0}, D3D11_USAGE_DEFAULT, D3D11_BIND_RENDER_TARGET, 0, 0};
        Releaser<ID3D11Texture2D> target;
        Releaser<ID3D11RenderTargetView> targetView;
        REQUIRE(SUCCEEDED(device.object->CreateTexture2D(&targetDesc, nullptr, &target.object)));
        REQUIRE(SUCCEEDED(device.object->CreateRenderTargetView(target.object, nullptr, &targetView.object)));
        const D3D11_VIEWPORT viewport{0, 0, 1, 1, 0, 1};
        context.object->RSSetViewports(1, &viewport);
        context.object->OMSetRenderTargets(1, &targetView.object, nullptr);
        context.object->IASetPrimitiveTopology(D3D11_PRIMITIVE_TOPOLOGY_TRIANGLELIST);
        context.object->VSSetShader(vs.object, nullptr, 0);
        context.object->PSSetShader(ps.object, nullptr, 0);
        context.object->PSSetShaderResources(0, 1, &view.object);
        context.object->PSSetSamplers(0, 1, &sampler.object);
        context.object->Draw(3, 0);

        auto stagingDesc = targetDesc;
        stagingDesc.Usage = D3D11_USAGE_STAGING;
        stagingDesc.BindFlags = 0;
        stagingDesc.CPUAccessFlags = D3D11_CPU_ACCESS_READ;
        Releaser<ID3D11Texture2D> staging;
        REQUIRE(SUCCEEDED(device.object->CreateTexture2D(&stagingDesc, nullptr, &staging.object)));
        context.object->CopyResource(staging.object, target.object);
        D3D11_MAPPED_SUBRESOURCE mapped{};
        REQUIRE(SUCCEEDED(context.object->Map(staging.object, 0, D3D11_MAP_READ, 0, &mapped)));
        const float red = static_cast<const float*>(mapped.pData)[0];
        context.object->Unmap(staging.object, 0);
        return red;
    }

    const util::Json VolumeReadBindings{{"inputs", {{"v0", {{"semantic", "TEXCOORD0"}, {"width", 4}}}}},
                                        {"outputs", {{"oC0", {{"semantic", "SV_Target0"}, {"width", 4}}}}},
                                        {"samplers", {{"s11", {{"texture", 0}, {"sampler", 0}, {"block_interior_mean", true}}}}}};
    constexpr const char* VolumeRead = "ps_3_0\n"
                                       "dcl_texcoord v0.xyz\n"
                                       "dcl_volume s11\n"
                                       "texld r0, v0, s11\n"
                                       "mov oC0, r0\n";
}

TEST_CASE("A BO1 model-lighting read at a block centre gets the mean BO1 writes inside the block")
{
    const auto texels = ModelLightingVolume();
    const auto program = shaders::Translate(VolumeRead, &VolumeReadBindings).hlsl;
    // the centre of the first block and of the second: their 8 inner texels, which T6 leaves zero
    CHECK_THAT(RunVolumeRead(program, texels, {2.0f / 8, 0.5f, 0.5f}), Catch::Matchers::WithinAbs(BlockMean(texels, 0), 2e-3));
    CHECK_THAT(RunVolumeRead(program, texels, {6.0f / 8, 0.5f, 0.5f}), Catch::Matchers::WithinAbs(BlockMean(texels, 4), 2e-3));
}

TEST_CASE("A BO1 model-lighting read along a normal lands on the block's face and is left as T6 filters it")
{
    const auto texels = ModelLightingVolume();
    const auto program = shaders::Translate(VolumeRead, &VolumeReadBindings).hlsl;
    // x on the outer layer's texel centre (3.5), y and z at the centre: the four outer texels around it
    double expected = 0;
    for (const UINT y : {1u, 2u})
        for (const UINT z : {1u, 2u})
            expected += texels[((z * VolumeHeight + y) * VolumeWidth + 3) * 4] / 255.0 / 4.0;
    CHECK_THAT(RunVolumeRead(program, texels, {3.5f / 8, 0.5f, 0.5f}), Catch::Matchers::WithinAbs(expected, 2e-3));
}

TEST_CASE("A BO1 model-lighting read gets BO1's texel: T6's palette byte times sqrt(8), without T6's exposure")
{
    const auto texels = ModelLightingVolume();
    auto bindings = VolumeReadBindings;
    bindings["samplers"]["s11"].update(shaders::runtime::ModelLightingScale(true, 20));
    // no constant buffer is bound: a scale that read T6's hdrControl0 row would read zero
    const auto program = shaders::Translate(VolumeRead, &bindings).hlsl;
    const double face = texels[((1 * VolumeHeight + 1) * VolumeWidth + 3) * 4] / 255.0;
    const auto read = RunVolumeRead(program, texels, {3.5f / 8, 1.5f / 4, 1.5f / 4});
    CHECK_THAT(read, Catch::Matchers::WithinAbs(std::sqrt(8.0) * face, 2e-3));
}

TEST_CASE("A WaW model-lighting read folds T6's exposure into the scale")
{
    const auto scale = shaders::runtime::ModelLightingScale(false, 20);
    CHECK(scale.at("rgb_scale").get<std::string>().find("t6_cb0[20].x") != std::string::npos);
    CHECK(scale.at("uses") == util::Json::array({util::Json::array({0, 20})}));
}

namespace
{
    // runs the pixel program on WARP for one pixel whose TEXCOORD0 is `coord`, with a 2x1 depth texture
    // (left texel `left`, right texel `right`) behind a point comparison sampler that passes when the
    // reference is at least the stored depth; returns its red channel
    float RunShadowRead(const std::string& pixelProgram, const float left, const float right, const std::array<float, 4> coord)
    {
        Releaser<ID3D11Device> device;
        Releaser<ID3D11DeviceContext> context;
        const D3D_FEATURE_LEVEL level = D3D_FEATURE_LEVEL_11_0;
        REQUIRE(SUCCEEDED(D3D11CreateDevice(nullptr, D3D_DRIVER_TYPE_WARP, nullptr, 0, &level, 1, D3D11_SDK_VERSION, &device.object, nullptr,
                                            &context.object)));
        char vertexSource[256];
        std::snprintf(vertexSource, sizeof(vertexSource),
                      "struct Out { float4 t : TEXCOORD0; float4 p : SV_Position; };\n"
                      "Out main(uint id : SV_VertexID) { Out o; o.p = float4(id == 2 ? 3 : -1, id == 1 ? 3 : -1, 0, 1); "
                      "o.t = float4(%.9g, %.9g, %.9g, %.9g); return o; }\n",
                      coord[0], coord[1], coord[2], coord[3]);
        const auto vertexCode = shaders::CompileHlsl(vertexSource, "vs_5_0");
        const auto pixelCode = shaders::CompileHlsl(pixelProgram, "ps_5_0");
        Releaser<ID3D11VertexShader> vs;
        Releaser<ID3D11PixelShader> ps;
        REQUIRE(SUCCEEDED(device.object->CreateVertexShader(vertexCode.data(), vertexCode.size(), nullptr, &vs.object)));
        REQUIRE(SUCCEEDED(device.object->CreatePixelShader(pixelCode.data(), pixelCode.size(), nullptr, &ps.object)));

        const float depths[2] = {left, right};
        const D3D11_TEXTURE2D_DESC depthDesc{2, 1, 1, 1, DXGI_FORMAT_R32_FLOAT, {1, 0}, D3D11_USAGE_IMMUTABLE, D3D11_BIND_SHADER_RESOURCE, 0, 0};
        const D3D11_SUBRESOURCE_DATA depthData{depths, sizeof(depths), 0};
        Releaser<ID3D11Texture2D> depth;
        Releaser<ID3D11ShaderResourceView> view;
        REQUIRE(SUCCEEDED(device.object->CreateTexture2D(&depthDesc, &depthData, &depth.object)));
        REQUIRE(SUCCEEDED(device.object->CreateShaderResourceView(depth.object, nullptr, &view.object)));
        D3D11_SAMPLER_DESC samplerDesc{};
        samplerDesc.Filter = D3D11_FILTER_COMPARISON_MIN_MAG_MIP_POINT;
        samplerDesc.AddressU = samplerDesc.AddressV = samplerDesc.AddressW = D3D11_TEXTURE_ADDRESS_CLAMP;
        samplerDesc.ComparisonFunc = D3D11_COMPARISON_GREATER_EQUAL;
        samplerDesc.MaxLOD = D3D11_FLOAT32_MAX;
        Releaser<ID3D11SamplerState> sampler;
        REQUIRE(SUCCEEDED(device.object->CreateSamplerState(&samplerDesc, &sampler.object)));

        const D3D11_TEXTURE2D_DESC targetDesc{1, 1, 1, 1, DXGI_FORMAT_R32G32B32A32_FLOAT, {1, 0}, D3D11_USAGE_DEFAULT, D3D11_BIND_RENDER_TARGET, 0, 0};
        Releaser<ID3D11Texture2D> target;
        Releaser<ID3D11RenderTargetView> targetView;
        REQUIRE(SUCCEEDED(device.object->CreateTexture2D(&targetDesc, nullptr, &target.object)));
        REQUIRE(SUCCEEDED(device.object->CreateRenderTargetView(target.object, nullptr, &targetView.object)));
        const D3D11_VIEWPORT viewport{0, 0, 1, 1, 0, 1};
        context.object->RSSetViewports(1, &viewport);
        context.object->OMSetRenderTargets(1, &targetView.object, nullptr);
        context.object->IASetPrimitiveTopology(D3D11_PRIMITIVE_TOPOLOGY_TRIANGLELIST);
        context.object->VSSetShader(vs.object, nullptr, 0);
        context.object->PSSetShader(ps.object, nullptr, 0);
        context.object->PSSetShaderResources(0, 1, &view.object);
        context.object->PSSetSamplers(0, 1, &sampler.object);
        context.object->Draw(3, 0);

        auto stagingDesc = targetDesc;
        stagingDesc.Usage = D3D11_USAGE_STAGING;
        stagingDesc.BindFlags = 0;
        stagingDesc.CPUAccessFlags = D3D11_CPU_ACCESS_READ;
        Releaser<ID3D11Texture2D> staging;
        REQUIRE(SUCCEEDED(device.object->CreateTexture2D(&stagingDesc, nullptr, &staging.object)));
        context.object->CopyResource(staging.object, target.object);
        D3D11_MAPPED_SUBRESOURCE mapped{};
        REQUIRE(SUCCEEDED(context.object->Map(staging.object, 0, D3D11_MAP_READ, 0, &mapped)));
        const float red = static_cast<const float*>(mapped.pData)[0];
        context.object->Unmap(staging.object, 0);
        return red;
    }

    const util::Json ShadowReadBindings{{"inputs", {{"v0", {{"semantic", "TEXCOORD0"}, {"width", 4}}}}},
                                        {"outputs", {{"oC0", {{"semantic", "SV_Target0"}, {"width", 4}}}}},
                                        {"samplers", {{"s2", {{"texture", 0}, {"sampler", 0}, {"depth_compare", true}}}}}};
}

TEST_CASE("A BO1 shadow map read returns the native comparison, projected for texldp")
{
    const auto program = shaders::Translate("ps_3_0\ndcl_texcoord v0\ndcl_2d s2\ntexldp r0, v0, s2\nmov oC0, r0\n", &ShadowReadBindings).hlsl;
    // coordinate (0.5, 0.5, 0.6, 2): the left texel (u 0.25) against a reference of 0.3
    CHECK(RunShadowRead(program, 0.2f, 0.9f, {0.5f, 0.5f, 0.6f, 2.0f}) == 1.0f);
    CHECK(RunShadowRead(program, 0.4f, 0.0f, {0.5f, 0.5f, 0.6f, 2.0f}) == 0.0f);
}

TEST_CASE("A BO1 shadow map read through texldl compares with the coordinate's z")
{
    const auto program = shaders::Translate("ps_3_0\ndcl_texcoord v0\ndcl_2d s2\ntexldl r0, v0, s2\nmov oC0, r0\n", &ShadowReadBindings).hlsl;
    // the right texel (u 0.75) against a reference of 0.5; w is the lod
    CHECK(RunShadowRead(program, 0.9f, 0.4f, {0.75f, 0.5f, 0.5f, 0.0f}) == 1.0f);
    CHECK(RunShadowRead(program, 0.0f, 0.6f, {0.75f, 0.5f, 0.5f, 0.0f}) == 0.0f);
}

TEST_CASE("BO1 compares its shadow maps in hardware and WaW reads the depth")
{
    CHECK(source_game::BlackOps().programReads.shadowMap == source_game::ShadowMapRead::HardwareCompare);
    CHECK(source_game::WorldAtWar().programReads.shadowMap == source_game::ShadowMapRead::DepthTexel);
}

TEST_CASE("A block interior is refused for a sampler that is not a volume")
{
    const util::Json bindings{{"inputs", {{"v0", {{"semantic", "TEXCOORD0"}, {"width", 4}}}}},
                              {"outputs", {{"oC0", {{"semantic", "SV_Target0"}, {"width", 4}}}}},
                              {"samplers", {{"s0", {{"texture", 0}, {"sampler", 0}, {"block_interior_mean", true}}}}}};
    CHECK_THROWS_WITH(shaders::Translate("ps_3_0\ndcl_texcoord v0.xy\ndcl_2d s0\ntexld r0, v0, s0\nmov oC0, r0\n", &bindings),
                      "a block interior needs a volume sampler: s0/2d");
}

TEST_CASE("BO1 fills the inside of its model-lighting blocks and WaW does not")
{
    CHECK(source_game::BlackOps().programReads.modelLightingInterior == source_game::ModelLightingInterior::SampleMean);
    CHECK(source_game::WorldAtWar().programReads.modelLightingInterior == source_game::ModelLightingInterior::Unfilled);
    CHECK(source_game::BlackOps().modelLookup.cornerTrace == source_game::ModelCornerTrace::EveryCornerOnce);
    CHECK(source_game::WorldAtWar().modelLookup.cornerTrace == source_game::ModelCornerTrace::MarkedCornersTwice);
    CHECK(source_game::BlackOps().modelLookup.spotReach == source_game::SpotLightReach::RadiusOverCosOuter);
    CHECK(source_game::WorldAtWar().modelLookup.spotReach == source_game::SpotLightReach::Radius);
}
