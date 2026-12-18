#include "shaders/d3d.h"
#include "shaders/runtime_contracts.h"
#include "shaders/translate.h"

#include <catch2/catch_test_macros.hpp>
#include <catch2/matchers/catch_matchers_floating_point.hpp>

#include <d3d11.h>
#include <wrl/client.h>

#include <array>
#include <cstring>
#include <map>
#include <string>
#include <vector>

#pragma comment(lib, "d3d11.lib")

using namespace w2b;
using Microsoft::WRL::ComPtr;
using Float4 = std::array<float, 4>;

namespace
{
    // T6 code constant rows (t6zm name table 0xd1e1a0) as one buffer, slot 0
    const std::map<std::string, int> T6_LIGHT_ROWS{
        {"lightPosition", 0}, {"lightDiffuse", 1}, {"lightSpotDir", 2}, {"lightSpotFactors", 3}, {"lightAttenuation", 4},
        {"lightFallOffA", 5}, {"lightFallOffB", 6}, {"lightSpotMatrix0", 7}, {"lightSpotMatrix1", 8}, {"lightSpotMatrix2", 9},
        {"lightSpotMatrix3", 10}, {"lightSpotAABB", 11}, {"lightConeControl1", 12}, {"lightConeControl2", 13}, {"lightSpotCookieSlideControl", 14}};

    shaders::runtime::LightCodeRow Row(const std::string& field)
    {
        const int row = T6_LIGHT_ROWS.at(field);
        return {"t6_cb0[" + std::to_string(row) + "]", util::Json::array({0, row})};
    }

    // Kino's primary light 29 (type 2, radius 200, aAbB (0.75, 1, 0.75, 1), falloff (0, 200, 0, 0), angle.w 1,
    // cookieControl0 (0, 0, 1, 1)) as StagePrimaryLights stages it, in the rows t6zm sub_784740 fills for it
    std::array<Float4, 15> Light29Rows(const float attenuationRow)
    {
        std::array<Float4, 15> rows{};
        rows[2] = {0.0f, 0.0f, -1.0f, attenuationRow};
        rows[3] = {0.5f, 0.0f, 0.5f, 1.0f};
        rows[5] = {-4.0f, -4.0f, 1.0f, -0.005f};
        rows[6] = {4.0f, 4.0f, 0.0f, 1.0f};
        rows[7] = {1.5f, 0.0f, 0.0f, 0.0f};
        rows[8] = {0.0f, 1.5f, 0.0f, 0.0f};
        rows[9] = {0.2f, -0.5f, 0.8f, 30.0f};
        rows[11] = {4.0f / 3.0f, 1.0f, 4.0f / 3.0f, 1.0f};
        rows[12] = {2.0f, -0.5f, 1.0f, 1.0f};
        rows[14] = {0.0f, 0.5f, 0.5f, 0.0f};
        return rows;
    }

    // runs `mov oC0, c0` with c0 bound to `constant` over the buffer `rows`; returns oC0
    Float4 Evaluate(const util::Json& constant, const std::array<Float4, 15>& rows, const std::vector<std::array<double, 4>>& attenuations)
    {
        util::Json bindings{{"outputs", {{"oC0", {{"semantic", "SV_Target0"}, {"width", 4}}}}}, {"constants", {{"c0", constant}}}};
        if (!attenuations.empty())
            bindings["tables"][std::string(shaders::runtime::BLACK_OPS_ATTENUATION_TABLE)] = attenuations;
        const auto pixel = shaders::CompileHlsl(shaders::Translate("ps_3_0\nmov oC0, c0\n", &bindings).hlsl, "ps_5_0");
        const auto vertex = shaders::CompileHlsl("float4 main(uint id : SV_VertexID) : SV_Position { return float4(id == 2 ? 3 : -1, id == 1 ? 3 : -1, 0, 1); }",
                                                 "vs_5_0");

        ComPtr<ID3D11Device> device;
        ComPtr<ID3D11DeviceContext> context;
        const D3D_FEATURE_LEVEL level = D3D_FEATURE_LEVEL_11_0;
        REQUIRE(SUCCEEDED(D3D11CreateDevice(nullptr, D3D_DRIVER_TYPE_WARP, nullptr, 0, &level, 1, D3D11_SDK_VERSION, &device, nullptr, &context)));
        ComPtr<ID3D11VertexShader> vs;
        ComPtr<ID3D11PixelShader> ps;
        REQUIRE(SUCCEEDED(device->CreateVertexShader(vertex.data(), vertex.size(), nullptr, &vs)));
        REQUIRE(SUCCEEDED(device->CreatePixelShader(pixel.data(), pixel.size(), nullptr, &ps)));

        const D3D11_BUFFER_DESC bufferDesc{sizeof(rows), D3D11_USAGE_IMMUTABLE, D3D11_BIND_CONSTANT_BUFFER, 0, 0, 0};
        const D3D11_SUBRESOURCE_DATA bufferData{rows.data(), 0, 0};
        ComPtr<ID3D11Buffer> buffer;
        REQUIRE(SUCCEEDED(device->CreateBuffer(&bufferDesc, &bufferData, &buffer)));

        const D3D11_TEXTURE2D_DESC targetDesc{1, 1, 1, 1, DXGI_FORMAT_R32G32B32A32_FLOAT, {1, 0}, D3D11_USAGE_DEFAULT, D3D11_BIND_RENDER_TARGET, 0, 0};
        ComPtr<ID3D11Texture2D> target;
        ComPtr<ID3D11RenderTargetView> targetView;
        REQUIRE(SUCCEEDED(device->CreateTexture2D(&targetDesc, nullptr, &target)));
        REQUIRE(SUCCEEDED(device->CreateRenderTargetView(target.Get(), nullptr, &targetView)));
        const D3D11_VIEWPORT viewport{0, 0, 1, 1, 0, 1};
        context->RSSetViewports(1, &viewport);
        context->OMSetRenderTargets(1, targetView.GetAddressOf(), nullptr);
        context->IASetPrimitiveTopology(D3D11_PRIMITIVE_TOPOLOGY_TRIANGLELIST);
        context->VSSetShader(vs.Get(), nullptr, 0);
        context->PSSetShader(ps.Get(), nullptr, 0);
        context->PSSetConstantBuffers(0, 1, buffer.GetAddressOf());
        context->Draw(3, 0);

        auto stagingDesc = targetDesc;
        stagingDesc.Usage = D3D11_USAGE_STAGING;
        stagingDesc.BindFlags = 0;
        stagingDesc.CPUAccessFlags = D3D11_CPU_ACCESS_READ;
        ComPtr<ID3D11Texture2D> staging;
        REQUIRE(SUCCEEDED(device->CreateTexture2D(&stagingDesc, nullptr, &staging)));
        context->CopyResource(staging.Get(), target.Get());
        D3D11_MAPPED_SUBRESOURCE mapped{};
        REQUIRE(SUCCEEDED(context->Map(staging.Get(), 0, D3D11_MAP_READ, 0, &mapped)));
        Float4 out{};
        std::memcpy(out.data(), mapped.pData, sizeof(out));
        context->Unmap(staging.Get(), 0);
        return out;
    }

    Float4 Constant(const std::string& name, const bool spot, const std::array<Float4, 15>& rows, const std::vector<std::array<double, 4>>& attenuations = {})
    {
        const auto constant = shaders::runtime::BlackOpsLightConstant(name, spot, Row, attenuations);
        REQUIRE(constant.has_value());
        return Evaluate(*constant, rows, attenuations);
    }

    void CheckClose(const Float4& actual, const Float4& expected)
    {
        for (size_t i = 0; i < 4; i++)
            CHECK_THAT(actual[i], Catch::Matchers::WithinAbs(expected[i], 1e-4));
    }
}

// the expected values are BO1's own: the constants BlackOps.exe drew light 29 with, captured in game
TEST_CASE("BO1 spot constants rebuilt from T6's rows equal the values BO1 draws with")
{
    const auto rows = Light29Rows(0.0f);
    CheckClose(Constant("lightFallOffA", true, rows), {1.0f, -4.0f, -4.0f, -0.005f});
    CheckClose(Constant("lightFallOffB", true, rows), {0.0f, 4.0f, 4.0f, 1.0f});
    CheckClose(Constant("lightSpotAABB", true, rows), {0.75f, 1.0f, 0.75f, 1.0f});
    CheckClose(Constant("lightConeControl1", true, rows), {2.0f, -0.5f, 1.0f, 1.0f});
    CheckClose(Constant("lightConeControl2", true, rows), {0.5625f, 1.0f, -2.0f, 3.0f});
    CheckClose(Constant("lightSpotCookieSlideControl", true, rows), {0.5f, 0.0f, 0.0f, 0.5f});
    CheckClose(Constant("lightSpotFactors", true, rows), {0.5f, 0.0f, 0.5f, 1.0f});
}

TEST_CASE("BO1 lightAttenuation reads the row the light's dAttenuation indexes")
{
    const std::vector<std::array<double, 4>> attenuations{{1.000015287891, 0.0, 0.0, 1.0}, {1.000015287891, 0.01, 0.0001, 0.0}};
    CheckClose(Constant("lightAttenuation", true, Light29Rows(0.0f), attenuations), {1.0000153f, 0.0f, 0.0f, 1.0f});
    CheckClose(Constant("lightAttenuation", true, Light29Rows(1.0f), attenuations), {1.0000153f, 0.01f, 0.0001f, 0.0f});
    CHECK_THROWS(shaders::runtime::BlackOpsLightConstant("lightAttenuation", true, Row, {}));
}

TEST_CASE("BO1 spot matrix columns come from T6's three columns and the light's falloff")
{
    const auto rows = Light29Rows(0.0f);
    CheckClose(Constant("lightSpotMatrix0", true, rows), rows[7]);
    CheckClose(Constant("lightSpotMatrix1", true, rows), rows[8]);
    CheckClose(Constant("lightSpotMatrix3", true, rows), rows[9]);
    // BlackOps.exe sub_66C300 with near = max(falloff.x, 0.001), far = falloff.y = 200
    const float scale = 200.0f / (200.0f - 0.001f);
    const auto& column3 = rows[9];
    CheckClose(Constant("lightSpotMatrix2", true, rows), {scale * column3[0], scale * column3[1], scale * column3[2], scale * column3[3] - scale * 0.001f});
}

TEST_CASE("A BO1 omni light's falloff packs both remapped ends in lightFallOffA")
{
    // BlackOps.exe sub_740020, type 3: (v54, v55, v14, v56)
    CheckClose(Constant("lightFallOffA", false, Light29Rows(0.0f)), {1.0f, -0.005f, 0.0f, 1.0f});
}

TEST_CASE("Constants both setters fill alike are left to the common bindings")
{
    CHECK_FALSE(shaders::runtime::BlackOpsLightConstant("lightDiffuse", true, Row, {}).has_value());
    CHECK_FALSE(shaders::runtime::BlackOpsLightConstant("lightSpotFactors", false, Row, {}).has_value());
}
