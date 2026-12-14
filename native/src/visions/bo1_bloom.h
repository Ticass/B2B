#pragma once
// BO1's (T5) post chain (BlackOps.exe sub_730700) on T6's bloom passes. BO1 draws
//   bloom_downsample_ldr  scene RT6 -> RT25 (W/2)     tex^2 * 0.125
//   resample_final        RT25 -> RT26 (W/4)          bilinear 2x2
//   downsample_convolution RT26 -> RT27 (W/8)         9-tap tent
//   bloom_remap           RT27 -> RT28                sub_72D670's constants
//   bloom_blur_x, _y      RT28 -> RT29 -> RT28        sub_72F9E0's Gaussian pairs, r_bloomBlurRadius
//   bloom_remap_streak    RT27 -> RT30                per axis, when its tint is not 0 (sub_72DD10)
//   bloom_streak_x, _y    (RT30, bloom) -> bloom      32 taps along the axis, added to the bloom
//   bloom_smooth_a        RT28 -> RT29                4-tap smooth
//   bloom_apply_ldr       (RT29, RT6) -> RT3          h = 64 bloom + 8 scene^2, the S-curve (sub_72FD20)
//   postfx_color          RT6 -> frame                the three film zones (sub_72FE40)
// The programs are BO1's own (shader_bin of the zone that defines the technique set), translated to SM5
// and called from one T6 pixel shader per T6 pass. Every BO1 bloom target is a UNORM format (D3DFMT 36,
// A8R8G8B8 for RT28; sub_71F880), so each pass output is clamped where BO1's was.
// T6's non-HQ chain (t6zm.exe sub_7666C0) draws downsample scene -> RT38, convolution RT38 -> RT40 and
// RT40 -> RT42, blur_y RT40 -> RT43, blur_x RT43 -> RT42, combine_hilo (RT40, RT42) -> RT41, blur_y RT41 -> RT40,
// blur_x RT40 -> RT41, then apply. The streaks read BO1's RT27 (the convolution before the remap) after the blur,
// and RT40 holds it last in combine_hilo, so that pass runs remap, both blurs and both streaks; T6's blur passes
// after it copy.

#include "bo1_film.h"
#include "core/text.h"

#include <array>
#include <filesystem>
#include <map>
#include <string>
#include <vector>

namespace w2b::visions::bo1
{
    using Vec4 = std::array<double, 4>;

    // the r_bloom* fields BO1's chain reads (sub_6C3130 copies them from the vision into the frame struct)
    struct Bloom
    {
        Vec4 tintWeights{}, colorScale{}, tintScale{}, curveBreakpoint{}, loGamma{}, hiGamma{};
        double blurRadius = 0;
        // r_bloomStreakX* and Y*: sub_72DD10 reads them at 0x3734 and 0x3788 of the frame's vision
        struct Streak
        {
            Vec4 levels0{}, levels1{};
            std::array<double, 3> innerTint{}, outerTint{};
            Vec4 tintControl{};
            std::array<double, 3> tint{};

            bool operator==(const Streak&) const = default;
        };
        Streak streakX, streakY;

        bool operator==(const Bloom&) const = default;
    };

    Bloom ReadBloom(const util::Json& fields);
    // sub_72DD10 (0x72E012, 0x72ECFD): an axis streaks when its tint sum is not 0
    bool StreakDrawn(const Bloom::Streak& streak);

    // sub_72DD10: bloom_remap_streak's c5, c6 (postFxControl0, 1)
    std::array<Vec4, 2> RemapStreakConstants(const Bloom::Streak& streak);
    // sub_72DD10: bloom_streak_x/y's c5, c6 (hdrControl0, 1) and the 16 tap pairs (postFxControl0..F):
    // .xyz the pair's weight times its tint, .w its offset in source texels
    struct StreakTaps
    {
        Vec4 control{}, tint{};
        std::array<Vec4, 16> taps{};
    };
    StreakTaps StreakConstants(const Bloom::Streak& streak);

    // sub_72D670: postFxControl0..8 for bloom_remap (c5..c11, c20, c21)
    std::array<Vec4, 9> RemapConstants(const Bloom& bloom);
    // sub_72D670: postFxControlE, F for bloom_blur_y (c7, c8)
    std::array<Vec4, 2> BlurScaleConstants(const Bloom& bloom);

    // sub_72F9E0: the blur's pair offsets (postFxControl0, 1, in source texels) and weights (2, 3)
    struct Blur
    {
        Vec4 offsets0{}, offsets1{}, weights0{}, weights1{};
    };
    Blur BlurConstants(double radius);

    // sub_72FD20: bloom_apply_ldr's c5..c7
    std::array<Vec4, 3> ApplyConstants(const SCurve& curve);
    // sub_72FE40: postfx_color's c5..c11, c20..c23
    std::map<std::string, Vec4> PostfxConstants(const Grade& grade);

    // a BO1 program as an HLSL function <entry>(<entry>_Input), and its interface: register -> [semantic, width]
    struct Program
    {
        std::string hlsl;
        util::Json inputs, outputs;
    };

    // BO1's post programs, read from the technique sets of the zone dump that defines them
    class Programs
    {
    public:
        explicit Programs(std::filesystem::path root);
        // the program of a technique set's first pass with its constants bound to expressions and each
        // sampler read through a fetch function float4 f(float2 uv)
        Program Translate(const std::string& techniqueSet, const std::string& stage, const std::string& entry,
                          const std::map<std::string, std::string>& constants, const std::map<std::string, std::string>& fetches) const;

    private:
        std::filesystem::path root;
    };

    // the T6 bloom passes' pixel shaders, each one BO1's passes run in order
    struct PostChain
    {
        std::string downsample, convolution, blurX, blurY, combine, apply;
    };
    PostChain PostChainHlsl(const Programs& programs, const Bloom& bloom);

    // the vision overlay's film(float3 x): bloom_apply_ldr's S-curve of x (the T6 bloom_apply output,
    // sqrt(h / 8)), then postfx_color
    std::vector<std::string> OverlayFilmHlsl(const Programs& programs, const Grade& grade);
} // namespace w2b::visions::bo1
