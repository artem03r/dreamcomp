// Clean-room edge-directed 2x/4x RGBA8888 UI texture upscaler (GPLv2).
//
// Designed for Dreamcast 2D UI sheets, font atlases, logos, and portraits decoded to RGBA8888
// (little-endian uint32_t: R in bits 0..7, G in 8..15, B in 16..23, A in 24..31). Uses
// premultiplied-alpha weighting so transparent padding pixels (often black or magenta in
// ARGB1555/Palette4 sheets) never bleed RGB into opaque edges, 3x3 diagonal step reconstruction
// for crisp curves, and a local edge-tangent clamped directional filter elsewhere.
#pragma once

#include <cstdint>
#include <vector>

namespace dream::render {

// Upscales an RGBA8888 image of size `w x h` by `scale` (supported: 1, 2, or 4; 4x executes two
// 2x passes). Output is written row-major into `dst` with size `(w * scale) * (h * scale)`.
// If `src` is null, `w == 0`, `h == 0`, or `scale` is unsupported, `dst` is cleared.
void upscale_ui_rgba(const std::uint32_t* src, std::uint32_t w, std::uint32_t h,
                     std::uint32_t scale, std::vector<std::uint32_t>& dst);

}  // namespace dream::render
