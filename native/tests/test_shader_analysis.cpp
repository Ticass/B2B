// Shader listing analysis (shaders/runtime_analysis.cpp) and added code constants (shaders/runtime_contracts.cpp).
#include "shaders/runtime_analysis.h"
#include "shaders/runtime_contracts.h"

#include <catch2/catch_test_macros.hpp>

using namespace w2b::shaders::runtime;

TEST_CASE("a register's read components follow each op's channels")
{
    // mul reads per written channel, dp3 three components, rcp one
    CHECK(ReadComponents("vs_3_0\nmul r0.xy, c4, v0\n", "c4") == std::set<char>{'x', 'y'});
    CHECK(ReadComponents("vs_3_0\nmul r0.xy, c4.zwxy, v0\n", "c4") == std::set<char>{'z', 'w'});
    CHECK(ReadComponents("vs_3_0\ndp3 r0.x, c4, v0\n", "c4") == std::set<char>{'x', 'y', 'z'});
    CHECK(ReadComponents("vs_3_0\nrcp r0.x, c4.w\n", "c4") == std::set<char>{'w'});
    CHECK(ReadComponents("vs_3_0\nmov r0, c5\n", "c4").empty());
}

TEST_CASE("a register named where reads are not followed counts as fully read")
{
    CHECK(ReadComponents("ps_3_0\ntexkill c4\n", "c4") == std::set<char>{'x', 'y', 'z', 'w'});
}

TEST_CASE("outputs are tainted through the components that carry a source")
{
    const std::string listing = "vs_3_0\n"
                                "mul r0.xy, c4, v0\n"
                                "mov o0.x, r0.y\n"
                                "mov o0.y, r0.z\n";
    CHECK(TaintedOutputs(listing, {"c4"}) == std::set<std::pair<std::string, char>>{{"o0", 'x'}});
}

namespace
{
    w2b::shaders::T6TechniqueSet StockSet(std::vector<w2b::shaders::T6PassArg> args)
    {
        w2b::shaders::T6Pass pass;
        pass.args = std::move(args);
        pass.stableArgCount = static_cast<long long>(pass.args.size());
        w2b::shaders::T6Technique technique;
        technique.passes.push_back(pass);
        w2b::shaders::T6TechniqueSet set;
        set.techniques.push_back({false, technique});
        return set;
    }

    // T6's depthFromClip (CONST_SRC_CODE_DEPTH_FROM_CLIP 0x42), one row: index | firstRow << 16 | rowCount << 24
    constexpr long long DEPTH_FROM_CLIP = 0x42 | 1LL << 24;
}

TEST_CASE("a code constant the native programs lack goes where stock T6 passes keep it")
{
    const auto layout = CodeLayoutOf({StockSet({{1, 288, 16, 3, DEPTH_FROM_CLIP}, {1, 256, 16, 3, 62 | 1LL << 24}})});
    w2b::shaders::T6Pass pass;
    pass.args = {{0, 0, 64, 3, 0xD5 | 4LL << 24}};
    pass.perPrimArgCount = 1;
    const auto bound = AddedCodeConstant(pass, layout, 3, "depthFromClip", 0);
    REQUIRE(bound);
    CHECK((*bound)["buffer"] == 1);
    CHECK((*bound)["index"] == 18);
    // per-object in T6's table: after the per-primitive argument, in the per-object group
    REQUIRE(pass.args.size() == 2);
    CHECK(pass.args[1] == w2b::shaders::T6PassArg{1, 288, 16, 3, DEPTH_FROM_CLIP});
    CHECK(pass.perObjArgCount == 1);
    // a second register reading it shares the argument
    CHECK(AddedCodeConstant(pass, layout, 3, "depthFromClip", 0) == bound);
    CHECK(pass.args.size() == 2);
}

TEST_CASE("a code constant no stock pass binds takes a row no stock pass writes")
{
    const auto layout = CodeLayoutOf({StockSet({{2, 0, 32, 3, 25 | 2LL << 24}, {2, 48, 16, 3, 80 | 1LL << 24}})});
    w2b::shaders::T6Pass pass;
    const auto bound = AddedCodeConstant(pass, layout, 3, "depthFromClip", 0);
    REQUIRE(bound);
    CHECK((*bound)["buffer"] == 2);
    CHECK((*bound)["index"] == 2);
    CHECK(pass.args == std::vector<w2b::shaders::T6PassArg>{{2, 32, 16, 3, DEPTH_FROM_CLIP}});
}

TEST_CASE("a source code constant T6 has no counterpart for is not bound")
{
    const auto layout = CodeLayoutOf({StockSet({{2, 0, 16, 3, 25 | 1LL << 24}})});
    w2b::shaders::T6Pass pass;
    CHECK_FALSE(AddedCodeConstant(pass, layout, 3, "noSuchEngineConstant", 0));
    CHECK_FALSE(AddedCodeConstant(pass, layout, 3, "depthFromClip", 1));
    CHECK(pass.args.empty());
}

TEST_CASE("a value several outputs carry is rooted where it is last written before its verbatim copy")
{
    // BO1 effect_zfeather_add: fog visibility (from c20) goes to o3.w verbatim and into o1.w scaled
    const std::string listing = "vs_3_0\n"
                                "mad r0.w, c20.w, v0.z, c20.x\n"
                                "exp r0.w, r0.w\n"
                                "mad r0.w, r0.w, -c65.w, r1.z\n"
                                "mul r0.z, v1.w, c12.x\n"
                                "mul o1.w, r0.w, r0.z\n"
                                "mov o3.w, r0.w\n";
    const auto outputs = TaintedOutputs(listing, {"c20"});
    REQUIRE(outputs == std::set<std::pair<std::string, char>>{{"o1", 'w'}, {"o3", 'w'}});
    const auto root = FindValueRoot(listing, outputs, {"c20"});
    REQUIRE(root);
    CHECK(root->line == "mad r0.w, r0.w, -c65.w, r1.z");
    CHECK(root->occurrence == 0);
    CHECK(root->reg == "r0");
    CHECK(root->component == 'w');
    // a source read after the root would bypass the replaced value
    CHECK_FALSE(FindValueRoot(listing + "mov o2.x, c20.y\n", outputs, {"c20"}));
}

TEST_CASE("a code uniform kept inside a row binds through a swizzle of that row")
{
    // T6 extraCamParam: a float at cb0 offset 2260 (row 141 .y); BO1 reads it as c21.x
    const w2b::shaders::T6Pass pass;
    const auto bound = SubRowUniform(pass, Field{0, 2260, 4}, 0, {'x'});
    REQUIRE(bound);
    CHECK((*bound)["expr"] == "t6_cb0[141].yzww");
    CHECK((*bound)["uses"] == Json::array({Json::array({0, 141})}));
    // two components cannot come from a one-float field
    CHECK_FALSE(SubRowUniform(pass, Field{0, 2260, 4}, 0, {'x', 'y'}));
    // per-object rows hold only what the pass copies there
    CHECK_FALSE(SubRowUniform(pass, Field{1, 292, 4}, 0, {'x'}));
}
