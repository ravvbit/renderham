// SPDX-License-Identifier: MIT
// Copyright (c) 2026 rawbit (@ravvbit). AI-generated with Claude (Anthropic) under human direction; see README.md.
#pragma once
// aic/hires_optimizer.hpp
//
// EXPERIMENTAL (branch feature/hires-multicolor): improves a HiresFrame after the encoder has made it,
// by direct binary search on what the eye makes of the picture. The encoder chooses line by line; this
// looks at the picture as a whole. What it minimises is the blurred error
//
//     J = sum over all pixels of | G * e |^2  +  detail * sum | e |^2
//
// where e is the difference between what the frame shows and the original (in OKLab, weighted like
// the rest of the encoder, times the square root of the pixel's importance), G is a Gaussian blur (a
// CRT, or an eye at some distance, mixes neighbouring pixels) and `detail` keeps a little of the plain
// per-pixel error. It is the same kind of measure as the "blurred error" of compute_quality_metrics(),
// but with the blur as a setting: a small sigma gives a picture that is sharp and has little dither
// noise (for a flat panel), a large one gives more dithering (for a CRT).
//
// Two kinds of step, in turns, as long as they lower J:
//   * pixels: in random order each pixel (a pair of pixels where a sprite window lies) tries every
//     colour that its line can show there (what the line has at that position: 16 colours, or the 8
//     registers of a 3-bitplane line at that slot without the one that is reloaded at the pixel; and for
//     a sprite pair the 15 sprite colours or any two playfield colours) and takes the best;
//   * colours: every colour of a line (and of a sprite band) tries all 4096 colours and takes the one
//     that lowers J most, taking into account all the pixels that show it. Colours that a line without
//     sprites copies from the line above change together with their source.
// The structure of the frame (which lines have 3 bitplanes, the reloads, the sprite windows) is not changed,
// and the result passes hires_frame_problems() if the input did.
#include <functional>
#include <vector>

#include "aic/color_space.hpp"
#include "aic/hires_frame.hpp"

namespace aic {

struct HiresOptimizerOptions {
    // Rounds; each is one sweep over the pixels and, with refine_colors, one over the colours.
    int passes = 4;
    // Horizontal and vertical sigma of the blur, in pixels. Pixels are as wide as they are tall only in an
    // interlaced picture; without interlace they are twice as tall, so a smaller vertical sigma is right.
    float sigma_x = 0.5f;
    float sigma_y = 0.5f;
    // Weight of the plain per-pixel error next to the blurred one. Large: little dithering, a sharp picture
    // (at infinity the pixels just take their nearest colour); small: more dithering.
    float detail = 2.0f;
    // Also change the colours of the lines (and sprite bands). Not wanted when the palettes have to
    // stay within limits (--strict-pchg).
    bool refine_colors = true;
    PerceptualWeights weights;
    // Called with 0..1 now and then; false: stop (throws OperationCancelled).
    std::function<bool(float)> progress;
};

// J (above, with the blur kernel scaled so that a pixel's own error counts 1) before and after.
struct HiresOptimizerResult {
    double before = 0.0;
    double after = 0.0;
};

// `targets`: the OKLab value of every pixel of the original (width*height), `importance`: the weight of
// every pixel (any scale; only the ratio between pixels counts).
HiresOptimizerResult optimize_hires(HiresFrame& frame, const std::vector<OKLab>& targets, const std::vector<float>& importance,
                    const HiresOptimizerOptions& options);

}  // namespace aic
