// See upscale.h.
#include "dream/render/upscale.h"

#include <algorithm>
#include <cmath>
#include <cstddef>
#include <cstdlib>

namespace dream::render {
namespace {

struct Pixel {
    int r, g, b, a;
};

inline Pixel unpack(std::uint32_t p) noexcept {
    return {
        static_cast<int>(p & 0xFFu),
        static_cast<int>((p >> 8) & 0xFFu),
        static_cast<int>((p >> 16) & 0xFFu),
        static_cast<int>((p >> 24) & 0xFFu),
    };
}

inline std::uint32_t pack(int r, int g, int b, int a) noexcept {
    const auto cr = static_cast<std::uint32_t>(std::clamp(r, 0, 255));
    const auto cg = static_cast<std::uint32_t>(std::clamp(g, 0, 255));
    const auto cb = static_cast<std::uint32_t>(std::clamp(b, 0, 255));
    const auto ca = static_cast<std::uint32_t>(std::clamp(a, 0, 255));
    return cr | (cg << 8) | (cb << 16) | (ca << 24);
}

inline Pixel sample_clamped(const std::uint32_t* src, int w, int h, int x, int y) noexcept {
    const int cx = std::clamp(x, 0, w - 1);
    const int cy = std::clamp(y, 0, h - 1);
    return unpack(src[static_cast<std::size_t>(cy) * static_cast<std::size_t>(w) +
                      static_cast<std::size_t>(cx)]);
}

inline int div_round_nearest(std::int64_t num, std::int64_t den) noexcept {
    if (den <= 0)
        return 0;
    return static_cast<int>((num + den / 2) / den);
}

// Perceptual L1 distance respecting alpha transparency:
// - Two transparent pixels (a == 0) are treated as identical regardless of garbage RGB.
// - Opaque vs transparent is treated as maximum contrast so RGB never compares across cutouts.
inline int pixel_dist(const Pixel& p, const Pixel& q) noexcept {
    if (p.a == 0 && q.a == 0)
        return 0;
    if ((p.a == 0) != (q.a == 0))
        return 4096;
    const int dr = std::abs(p.r - q.r);
    const int dg = std::abs(p.g - q.g);
    const int db = std::abs(p.b - q.b);
    const int da = std::abs(p.a - q.a);
    return 2 * dr + 4 * dg + db + 4 * da;
}

// Similarity threshold for clean diagonal step detection (~22/255 average RGB difference).
constexpr int kSimilarThreshold = 160;
// Sharp contrast edge-stop threshold for the local edge-tangent filter.
constexpr int kEdgeStopThreshold = 320;
constexpr std::int64_t kEdgeStopScale = kEdgeStopThreshold * kEdgeStopThreshold;

inline bool similar(const Pixel& p, const Pixel& q) noexcept {
    return pixel_dist(p, q) <= kSimilarThreshold;
}

bool is_binary_alpha(const std::uint32_t* src, std::size_t count) noexcept {
    for (std::size_t i = 0; i < count; ++i) {
        const std::uint32_t a = (src[i] >> 24) & 0xFFu;
        if (a != 0u && a != 255u)
            return false;
    }
    return true;
}

// Premultiplied-alpha equal-weight average of two pixels (zero RGB bleed from alpha == 0 taps).
inline std::uint32_t blend_premul_half(const Pixel& p, const Pixel& q,
                                       bool binary_alpha) noexcept {
    int a_out = (p.a + q.a + 1) >> 1;
    if (binary_alpha)
        a_out = (a_out >= 128) ? 255 : 0;

    const int asum = p.a + q.a;
    if (asum <= 0)
        return pack(p.r, p.g, p.b, a_out);

    return pack(div_round_nearest(p.a * p.r + q.a * q.r, asum),
                div_round_nearest(p.a * p.g + q.a * q.g, asum),
                div_round_nearest(p.a * p.b + q.a * q.b, asum), a_out);
}

inline std::int64_t edge_stop_scaled(int dist) noexcept {
    if (dist >= kEdgeStopThreshold)
        return 0;
    const std::int64_t t = kEdgeStopThreshold - dist;
    return t * t;  // in [0, kEdgeStopScale]
}

inline std::uint32_t filter_quadrant(const std::uint32_t* src, int w, int h, int x, int y,
                                     int sx, int sy, bool binary_alpha,
                                     const Pixel& c, const Pixel& h_nb, const Pixel& v_nb,
                                     const Pixel& d_nb) noexcept {
    const int dx = sx ? 1 : -1;
    const int dy = sy ? 1 : -1;

    // 1. Clean 45-degree diagonal step detection in the immediate 3x3 neighborhood.
    //    H and V must match each other, differ from C, and not be part of a flat run,
    //    checkerboard, vertical/horizontal bar endcap, or isolated 1x1 pixel.
    if (similar(h_nb, v_nb) && !similar(c, h_nb) && !similar(c, v_nb)) {
        const Pixel h_opp = sample_clamped(src, w, h, x - dx, y);
        const Pixel v_opp = sample_clamped(src, w, h, x, y - dy);
        if (!similar(h_nb, h_opp) && !similar(v_nb, v_opp)) {
            const Pixel d_h = sample_clamped(src, w, h, x + dx, y - dy);
            const Pixel d_v = sample_clamped(src, w, h, x - dx, y + dy);
            // Keep sharp 90-degree outer box corners intact unless the stroke continues diagonally.
            const bool is_box_corner = similar(h_nb, d_h) && similar(v_nb, d_v) &&
                                       similar(h_nb, d_nb) && !similar(c, d_nb);

            if (!is_box_corner) {
                // Reconstruct the H/V diagonal average with premultiplied-alpha weighting.
                const std::uint32_t hv_packed = blend_premul_half(h_nb, v_nb, binary_alpha);
                const Pixel hv = unpack(hv_packed);

                if (binary_alpha) {
                    // For 1-bit punch-through alpha, keep cutouts strictly 0/255:
                    // fill concave transparent pockets with the opaque diagonal pair, and
                    // keep opaque diagonal lines intact (preventing breaks on 1px strokes).
                    if (c.a == 0 && hv.a == 255)
                        return hv_packed;
                    if (c.a == 255 && hv.a == 0)
                        return pack(c.r, c.g, c.b, 255);
                    // Both opaque: smoothly blend the diagonal step across the edge.
                    return blend_premul_half(c, hv, true);
                }
                // Smooth alpha (ARGB4444 / Palette8): symmetric anti-aliased diagonal reconstruction.
                return blend_premul_half(c, hv, false);
            }
        }
    }

    // 2. Transparent pixels that did not fill a diagonal pocket remain untouched so tightly
    //    packed atlas separators never accumulate stray color or alpha.
    if (c.a == 0)
        return pack(c.r, c.g, c.b, 0);

    // 3. Edge-tangent directional filter strictly clamped to the local 2x2 opaque neighborhood
    //    [min, max] with sharp contrast edge-stop (integer fixed-point).
    const std::int64_t sh = edge_stop_scaled(pixel_dist(c, h_nb));
    const std::int64_t sv = edge_stop_scaled(pixel_dist(c, v_nb));
    const std::int64_t sd =
        (edge_stop_scaled(pixel_dist(c, d_nb)) * std::min(sh, sv)) / kEdgeStopScale;

    // Bilinear subpixel weights for quadrant center at (+-0.25, +-0.25), scaled by kEdgeStopScale.
    const std::int64_t ws[4] = {9 * kEdgeStopScale, 3 * sh, 3 * sv, sd};
    const Pixel taps[4] = {c, h_nb, v_nb, d_nb};

    std::int64_t sum_a = 0;
    std::int64_t sum_wa = 0;
    std::int64_t sum_rgb_w = 0;
    std::int64_t sum_r = 0;
    std::int64_t sum_g = 0;
    std::int64_t sum_b = 0;

    int min_r = c.r, max_r = c.r;
    int min_g = c.g, max_g = c.g;
    int min_b = c.b, max_b = c.b;

    for (int i = 0; i < 4; ++i) {
        const std::int64_t w_i = ws[i];
        if (w_i <= 0)
            continue;
        sum_wa += w_i;
        sum_a += w_i * taps[i].a;

        // RGB taps strictly require a > 0 (premultiplied-alpha weighting).
        if (taps[i].a > 0) {
            const std::int64_t pa = w_i * taps[i].a;
            sum_rgb_w += pa;
            sum_r += pa * taps[i].r;
            sum_g += pa * taps[i].g;
            sum_b += pa * taps[i].b;
            min_r = std::min(min_r, taps[i].r);
            max_r = std::max(max_r, taps[i].r);
            min_g = std::min(min_g, taps[i].g);
            max_g = std::max(max_g, taps[i].g);
            min_b = std::min(min_b, taps[i].b);
            max_b = std::max(max_b, taps[i].b);
        }
    }

    const int out_a = binary_alpha ? c.a : div_round_nearest(sum_a, sum_wa);
    if (sum_rgb_w <= 0)
        return pack(c.r, c.g, c.b, out_a);

    const int out_r = std::clamp(div_round_nearest(sum_r, sum_rgb_w), min_r, max_r);
    const int out_g = std::clamp(div_round_nearest(sum_g, sum_rgb_w), min_g, max_g);
    const int out_b = std::clamp(div_round_nearest(sum_b, sum_rgb_w), min_b, max_b);
    return pack(out_r, out_g, out_b, out_a);
}

void upscale_2x_pass(const std::uint32_t* src, std::uint32_t w, std::uint32_t h,
                     std::vector<std::uint32_t>& dst) {
    const int iw = static_cast<int>(w);
    const int ih = static_cast<int>(h);
    const std::size_t dw = static_cast<std::size_t>(w) * 2u;
    const std::size_t dh = static_cast<std::size_t>(h) * 2u;
    dst.resize(dw * dh);

    const bool binary_alpha = is_binary_alpha(src, static_cast<std::size_t>(w) * h);

    for (int y = 0; y < ih; ++y) {
        const std::uint32_t* s_m1 = src + static_cast<std::size_t>(y > 0 ? y - 1 : 0) * w;
        const std::uint32_t* s_0 = src + static_cast<std::size_t>(y) * w;
        const std::uint32_t* s_p1 = src + static_cast<std::size_t>(y + 1 < ih ? y + 1 : ih - 1) * w;
        std::uint32_t* row0 = dst.data() + static_cast<std::size_t>(y * 2) * dw;
        std::uint32_t* row1 = row0 + dw;
        for (int x = 0; x < iw; ++x) {
            const int xm = x > 0 ? x - 1 : 0;
            const int xp = x + 1 < iw ? x + 1 : iw - 1;
            const std::uint32_t c_u32 = s_0[x];
            const std::uint32_t l_u32 = s_0[xm];
            const std::uint32_t r_u32 = s_0[xp];
            const std::uint32_t u_u32 = s_m1[x];
            const std::uint32_t d_u32 = s_p1[x];
            const std::size_t ox = static_cast<std::size_t>(x * 2);

            // Fast path: uniform cardinal cross skips all neighborhood math (covers most UI atlases).
            if (c_u32 == l_u32 && c_u32 == r_u32 && c_u32 == u_u32 && c_u32 == d_u32) {
                row0[ox] = c_u32;
                row0[ox + 1] = c_u32;
                row1[ox] = c_u32;
                row1[ox + 1] = c_u32;
                continue;
            }

            const Pixel c = unpack(c_u32);
            const Pixel l = unpack(l_u32);
            const Pixel r = unpack(r_u32);
            const Pixel u = unpack(u_u32);
            const Pixel d = unpack(d_u32);
            const Pixel ul = unpack(s_m1[xm]);
            const Pixel ur = unpack(s_m1[xp]);
            const Pixel dl = unpack(s_p1[xm]);
            const Pixel dr = unpack(s_p1[xp]);

            row0[ox] = filter_quadrant(src, iw, ih, x, y, 0, 0, binary_alpha, c, l, u, ul);
            row0[ox + 1] = filter_quadrant(src, iw, ih, x, y, 1, 0, binary_alpha, c, r, u, ur);
            row1[ox] = filter_quadrant(src, iw, ih, x, y, 0, 1, binary_alpha, c, l, d, dl);
            row1[ox + 1] = filter_quadrant(src, iw, ih, x, y, 1, 1, binary_alpha, c, r, d, dr);
        }
    }
}

}  // namespace

void upscale_ui_rgba(const std::uint32_t* src, std::uint32_t w, std::uint32_t h,
                     std::uint32_t scale, std::vector<std::uint32_t>& dst) {
    if (!src || w == 0 || h == 0 || (scale != 1u && scale != 2u && scale != 4u)) {
        dst.clear();
        return;
    }

    const std::size_t count = static_cast<std::size_t>(w) * static_cast<std::size_t>(h);
    const bool aliases =
        !dst.empty() && src >= dst.data() && src < dst.data() + dst.size();

    if (scale == 1u) {
        if (aliases) {
            std::vector<std::uint32_t> tmp(src, src + count);
            dst = std::move(tmp);
        } else {
            dst.assign(src, src + count);
        }
        return;
    }

    if (scale == 2u) {
        if (aliases) {
            std::vector<std::uint32_t> tmp;
            upscale_2x_pass(src, w, h, tmp);
            dst = std::move(tmp);
        } else {
            upscale_2x_pass(src, w, h, dst);
        }
        return;
    }

    // scale == 4: two sequential 2x passes.
    std::vector<std::uint32_t> mid;
    upscale_2x_pass(src, w, h, mid);
    upscale_2x_pass(mid.data(), w * 2u, h * 2u, dst);
}

}  // namespace dream::render
