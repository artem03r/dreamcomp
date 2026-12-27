// Clean-room 2x/4x edge-directed UI texture upscaler tests.
#include <cstdint>
#include <vector>

#include "dream/render/upscale.h"

#include "doctest.h"

namespace {

using dream::render::upscale_ui_rgba;
using u32 = std::uint32_t;

constexpr u32 rgba(u32 r, u32 g, u32 b, u32 a) {
    return (r & 0xFFu) | ((g & 0xFFu) << 8) | ((b & 0xFFu) << 16) | ((a & 0xFFu) << 24);
}
constexpr u32 px_r(u32 p) { return p & 0xFFu; }
constexpr u32 px_g(u32 p) { return (p >> 8) & 0xFFu; }
constexpr u32 px_b(u32 p) { return (p >> 16) & 0xFFu; }
constexpr u32 px_a(u32 p) { return (p >> 24) & 0xFFu; }

}  // namespace

TEST_CASE("upscale: 2x and 4x dimensions and invalid inputs") {
    constexpr u32 kW = 8, kH = 8;
    std::vector<u32> src(kW * kH, rgba(120, 180, 240, 255));
    std::vector<u32> dst;

    upscale_ui_rgba(src.data(), kW, kH, 2u, dst);
    REQUIRE(dst.size() == (kW * 2u) * (kH * 2u));
    for (u32 p : dst)
        CHECK(p == rgba(120, 180, 240, 255));

    upscale_ui_rgba(src.data(), kW, kH, 4u, dst);
    REQUIRE(dst.size() == (kW * 4u) * (kH * 4u));
    for (u32 p : dst)
        CHECK(p == rgba(120, 180, 240, 255));

    upscale_ui_rgba(nullptr, kW, kH, 2u, dst);
    CHECK(dst.empty());

    upscale_ui_rgba(src.data(), 0, kH, 2u, dst);
    CHECK(dst.empty());

    upscale_ui_rgba(src.data(), kW, kH, 3u, dst);
    CHECK(dst.empty());
}

TEST_CASE("upscale: premultiplied alpha zero-bleed from transparent magenta") {
    // White glyph block surrounded by transparent magenta padding (alpha == 0).
    constexpr u32 kW = 8, kH = 8;
    constexpr u32 kTransMagenta = rgba(255, 0, 255, 0);
    constexpr u32 kWhite = rgba(255, 255, 255, 255);

    std::vector<u32> src(kW * kH, kTransMagenta);
    for (u32 y = 2; y < 6; ++y)
        for (u32 x = 2; x < 6; ++x)
            src[y * kW + x] = kWhite;

    for (u32 scale : {2u, 4u}) {
        std::vector<u32> dst;
        upscale_ui_rgba(src.data(), kW, kH, scale, dst);
        REQUIRE(dst.size() == static_cast<std::size_t>(kW * scale) * (kH * scale));

        u32 opaque_count = 0;
        for (u32 p : dst) {
            if (px_a(p) > 0u) {
                ++opaque_count;
                // Zero magenta leakage: green channel must stay pure white (255), matching R and B.
                CHECK(px_r(p) == 255u);
                CHECK(px_g(p) == 255u);
                CHECK(px_b(p) == 255u);
                CHECK(px_a(p) == 255u);  // binary 1-bit punch-through alpha stays crisp
            }
        }
        CHECK(opaque_count == 16u * scale * scale);
    }
}

TEST_CASE("upscale: smooth ARGB4444 alpha gradients preserve intermediate values without bleed") {
    constexpr u32 kW = 8, kH = 8;
    constexpr u32 kTransMagenta = rgba(255, 0, 255, 0);
    std::vector<u32> src(kW * kH, kTransMagenta);
    for (u32 y = 1; y < 7; ++y) {
        for (u32 x = 1; x < 7; ++x) {
            const u32 a = (x == 1 || x == 6 || y == 1 || y == 6) ? 128u : 255u;
            src[y * kW + x] = rgba(240, 240, 240, a);
        }
    }

    std::vector<u32> dst;
    upscale_ui_rgba(src.data(), kW, kH, 2u, dst);
    REQUIRE(dst.size() == (kW * 2u) * (kH * 2u));

    bool saw_intermediate_alpha = false;
    for (u32 p : dst) {
        const u32 a = px_a(p);
        if (a > 0u && a < 255u)
            saw_intermediate_alpha = true;
        if (a > 0u) {
            CHECK(px_r(p) == 240u);
            CHECK(px_g(p) == 240u);
            CHECK(px_b(p) == 240u);
        }
    }
    CHECK(saw_intermediate_alpha);
}

TEST_CASE("upscale: clean 45-degree diagonal step is smoothly reconstructed") {
    // Upper-left solid white triangle (x + y <= 5) over transparent black.
    constexpr u32 kW = 8, kH = 8;
    constexpr u32 kTrans = rgba(0, 0, 0, 0);
    constexpr u32 kWhite = rgba(255, 255, 255, 255);

    std::vector<u32> src(kW * kH, kTrans);
    for (u32 y = 0; y < kH; ++y)
        for (u32 x = 0; x < kW; ++x)
            if (x + y <= 5u)
                src[y * kW + x] = kWhite;

    std::vector<u32> dst;
    upscale_ui_rgba(src.data(), kW, kH, 2u, dst);
    const u32 dw = kW * 2u;
    REQUIRE(dst.size() == dw * dw);

    // Concave pocket at src (4,2) top-left subpixel -> dst (8,4) must be reconstructed white,
    // turning the jagged staircase into a smooth 45-degree line.
    CHECK(dst[4u * dw + 8u] == kWhite);
    CHECK(dst[6u * dw + 6u] == kWhite);
    CHECK(dst[8u * dw + 4u] == kWhite);
    // Pixels well outside the diagonal must stay transparent.
    CHECK(px_a(dst[4u * dw + 9u]) == 0u);
    CHECK(px_a(dst[6u * dw + 7u]) == 0u);
    CHECK(px_a(dst[8u * dw + 5u]) == 0u);

    // Opaque-vs-opaque diagonal (white over dark blue) must produce anti-aliased blending.
    constexpr u32 kDark = rgba(0, 0, 80, 255);
    std::vector<u32> solid(kW * kH, kDark);
    for (u32 y = 0; y < kH; ++y)
        for (u32 x = 0; x < kW; ++x)
            if (x + y <= 5u)
                solid[y * kW + x] = kWhite;

    upscale_ui_rgba(solid.data(), kW, kH, 2u, dst);
    const u32 edge = dst[4u * dw + 8u];
    CHECK(px_r(edge) > 0u);
    CHECK(px_r(edge) < 255u);
    CHECK(px_b(edge) > 80u);
    CHECK(px_b(edge) < 255u);
}

TEST_CASE("upscale: tightly packed 2-glyph atlas has zero cross-glyph bleed") {
    // Red glyph on columns 1..3, 1-pixel transparent separator on column 4,
    // blue glyph on columns 5..7.
    constexpr u32 kW = 9, kH = 8;
    constexpr u32 kTrans = rgba(0, 0, 0, 0);
    constexpr u32 kRed = rgba(255, 0, 0, 255);
    constexpr u32 kBlue = rgba(0, 0, 255, 255);

    std::vector<u32> src(kW * kH, kTrans);
    for (u32 y = 1; y < 7; ++y) {
        for (u32 x = 1; x <= 3; ++x)
            src[y * kW + x] = kRed;
        for (u32 x = 5; x <= 7; ++x)
            src[y * kW + x] = kBlue;
    }

    for (u32 scale : {2u, 4u}) {
        std::vector<u32> dst;
        upscale_ui_rgba(src.data(), kW, kH, scale, dst);
        const u32 dw = kW * scale;
        const u32 dh = kH * scale;
        REQUIRE(dst.size() == dw * dh);

        // Separator column 4 must stay completely transparent across all rows.
        for (u32 y = 0; y < dh; ++y) {
            for (u32 x = 4u * scale; x < 5u * scale; ++x) {
                CHECK(px_a(dst[y * dw + x]) == 0u);
            }
            // Left glyph region must contain zero blue channel.
            for (u32 x = 0; x < 4u * scale; ++x) {
                if (px_a(dst[y * dw + x]) > 0u) {
                    CHECK(px_r(dst[y * dw + x]) == 255u);
                    CHECK(px_g(dst[y * dw + x]) == 0u);
                    CHECK(px_b(dst[y * dw + x]) == 0u);
                }
            }
            // Right glyph region must contain zero red channel.
            for (u32 x = 5u * scale; x < dw; ++x) {
                if (px_a(dst[y * dw + x]) > 0u) {
                    CHECK(px_r(dst[y * dw + x]) == 0u);
                    CHECK(px_g(dst[y * dw + x]) == 0u);
                    CHECK(px_b(dst[y * dw + x]) == 255u);
                }
            }
        }
    }
}
