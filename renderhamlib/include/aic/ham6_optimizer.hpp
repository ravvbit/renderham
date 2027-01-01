// SPDX-License-Identifier: MIT
// Copyright (c) 2026 rawbit (@ravvbit). AI-generated with Claude (Anthropic) under human direction; see README.md.
#pragma once
// aic/ham6_optimizer.hpp
//
// PROTOTYPE (branch experiment/ham6-optimizer): the direct binary search of the hires optimiser
// (aic/hires_optimizer.hpp), for a HAM6 frame. It improves a frame after the encoder has made it and
// minimises the same quantity
//
//     J = sum over all pixels of | G * e |^2  +  detail * sum | e |^2
//
// (e = what the frame shows minus the original, in OKLab, weighted like the encoder and scaled by the
// square root of the pixel's importance; G a Gaussian blur).
//
// What is different from the hires case is that a pixel of HAM6 does not show a colour of its own. A
// Modify code keeps two of the three channels of the pixel to its left, so changing one code changes the
// colour of every pixel to its right until a Select code (or enough Modify codes) cut the chain. A step
// therefore is not "one pixel takes another colour" but "one code changes, and the pixels after it are
// decoded again" - the change ends where the decoded colour is the one it was before. Two kinds of step:
//   * plain: one pixel takes another of its 64 codes, the codes after it stay;
//   * repair: as plain, and the code of the next pixel is chosen anew as well, so that the chain can
//     meet the old one at once (or soon). Only tried for the best few plain candidates.
// The palette is not touched (the encoder has refined it already), and neither is anything that limits
// a line: the first pixel of a line stays a Select unless line_start_modify is set.
#include <array>
#include <functional>
#include <vector>

#include "aic/color_space.hpp"
#include "aic/ham6_encoder.hpp"

namespace aic {

struct HAM6OptimizerOptions {
    // Sweeps over all pixels, in a random order that is the same every time.
    int passes = 3;
    // Horizontal and vertical sigma of the blur, in pixels of the HAM6 picture (which are wide: twice as
    // wide as a hires pixel, and as tall as a raster line).
    float sigma_x = 0.25f;
    float sigma_y = 0.25f;
    // Weight of the plain per-pixel error next to the blurred one (see hires_optimizer.hpp).
    float detail = 2.0f;
    // 0: plain steps only; n > 0: also the repair step, for the n best plain candidates of every pixel.
    int repair_candidates = 6;
    // After every sweep, also move the 16 colours of the palette: each entry tries one step up and down in each of its
    // three channels, as long as that lowers J (every try decodes the whole frame again). Entries marked in
    // `frozen_colors` (a locked palette, fixed colours) stay as they are.
    bool refine_palette = false;
    std::array<bool, 16> frozen_colors{};
    // A step that would change more pixels than this to the right of its pixel is not taken.
    int max_run = 24;
    // As HAM6EncoderOptions::line_start_modify: the frame may have Modify codes at the start of a line.
    bool line_start_modify = false;
    PerceptualWeights weights;
    // Called with 0..1 now and then; false: stop (throws OperationCancelled).
    std::function<bool(float)> progress;
};

struct HAM6OptimizerResult {
    double before = 0.0;  // J, as above, before and after (the blur kernel scaled so that a pixel's own error counts 1)
    double after = 0.0;
    long moves = 0;       // codes changed
    int palette_changes = 0;  // palette entries moved
};

// `targets`: the OKLab value of every pixel of the original (width*height), `importance`: the weight of every
// pixel (any scale; only the ratio between pixels counts).
HAM6OptimizerResult optimize_ham6(HAM6Frame& frame, const std::vector<OKLab>& targets,
                                  const std::vector<float>& importance, const HAM6OptimizerOptions& options);

}  // namespace aic
