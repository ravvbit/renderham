// SPDX-License-Identifier: MIT
// Copyright (c) 2026 rawbit (@ravvbit). AI-generated with Claude (Anthropic) under human direction; see README.md.
#pragma once
// aic/crop.hpp
//
// Optional pre-scaling crop step: ImageMagick-style "WxH+X+Y" geometry.
// Each of the four components can independently be given as an
// absolute pixel count or as a percentage of the corresponding source
// dimension (trailing '%'), e.g. "320x200+10+5", "50%x50%+25%+25%", or
// mixed like "640x50%+0+10%". Always applied before resize_image (see
// pipeline.cpp): crop first, then fit/fill/stretch onto the target
// canvas.

#include <optional>
#include <string>

#include "aic/image.hpp"

namespace aic {

// One geometry component: either an absolute pixel value, or a
// percentage of the relevant source dimension.
struct CropValue {
    float value = 0.f;  // pixels, or a percent number (25 means 25%)
    bool is_percent = false;
};

struct CropSpec {
    CropValue width, height;  // box size
    CropValue x, y;           // box offset from the source's top-left corner
};

// Parses "WxH+X+Y". W/H must be positive; X/Y always carry an explicit
// sign, matching ImageMagick geometry syntax ("+10+5", "-10+0", ...) -
// here that sign simply shifts the box left/up/right/down from the
// top-left corner (NOT ImageMagick's "measured from the opposite edge"
// reading for negative offsets, which was judged more confusing than
// useful for this tool). Returns nullopt and fills error_out on
// malformed input.
std::optional<CropSpec> parse_crop_spec(const std::string& text, std::string* error_out = nullptr);

// A crop box in whole source pixels. May reach past any edge of the source.
struct CropBox {
    int x = 0, y = 0;
    int width = 0, height = 0;
};

// Resolves a CropSpec against a source of the given size - percentages become pixels,
// everything is rounded to whole pixels - exactly as crop_image() does. nullopt if the
// box has no area. (Exposed so that callers can know where a crop came from in the
// source, see ConversionOptions::anchor_dither_to_source.)
std::optional<CropBox> resolve_crop_box(int src_width, int src_height, const CropSpec& spec);

// Resolves percentages against src's actual dimensions. The box is NOT
// clamped to the source bounds - it may extend past any edge, or even
// fall entirely outside the source image (needed so an animation
// keyframe sequence can "wander into" or "wander out of" frame: a
// crop box starting or ending partially/fully outside the source).
// Any output pixel with no corresponding source pixel is filled with
// `fill_color` instead. Returns nullopt only if the resolved box has
// non-positive width/height.
std::optional<Image> crop_image(const Image& src, const CropSpec& spec, RGBf fill_color = {},
                                 std::string* error_out = nullptr);

// Integer scaling: a crop box whose width and height are whole multiples of the target
// resolution's width and height. The sides are chosen separately (snap_to_multiple), or with one
// common factor (snap_to_integer_scale: `factor` x target_width by `factor` x target_height, the
// ratio of the target). Scaled to the target with Stretch - or with Fit/Fill and a common factor
// - every target pixel stands for one block of source pixels and sits at the middle of it, so
// the sampling grid is the same everywhere in the picture. (The resampling filter still looks
// beyond the block; this is about where the target pixels land, not about averaging exactly one
// block.) Fit and Fill scale both sides by the same amount, so with different factors only one
// side of the box matches the target.
struct IntegerScaleBox {
    int factor = 1;
    int width = 0, height = 0;
};

// Which side of the box the user is changing, and so decides the factor.
enum class IntegerScaleDriver {
    Width,   // the factor follows the requested width (the height is only derived)
    Height,  // the factor follows the requested height
    Larger,  // the factor follows the side that asks for the bigger box (a corner drag)
};

// The box of the nearest whole multiple of the target size (halves round up) for the requested
// box size, which may be fractional. The factor is at least 1: a box smaller than the target
// would have to be scaled up, which is not an integer reduction. A request that is not a
// finite number, or a target without area, gives factor 1 (and the target's own size).
IntegerScaleBox snap_to_integer_scale(double requested_width, double requested_height, int target_width,
                                       int target_height, IntegerScaleDriver driver);

// One side of the box on its own: the nearest whole multiple of `unit` (the target's width or
// height) for the requested length, halves rounding up, at least 1 x `unit`. Width and height
// of the crop box are snapped separately this way unless the aspect ratio is locked, so the box
// can be 200x50 for a target of 100x50. A request that is not a finite number gives `unit`; a
// `unit` below 1 gives 0.
int snap_to_multiple(double requested, int unit);

}  // namespace aic
