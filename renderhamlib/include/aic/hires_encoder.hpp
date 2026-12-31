// SPDX-License-Identifier: MIT
// Copyright (c) 2026 rawbit (@ravvbit). AI-generated with Claude (Anthropic) under human direction; see README.md.
#pragma once
// aic/hires_encoder.hpp
//
// EXPERIMENTAL (branch feature/hires-multicolor): converts a canvas into a HiresFrame, see
// hires_frame.hpp for the idea and the data. Step by step:
//   1. Per line, 16 colours (or 15 plus the common background colour, see common_background) are
//      fitted to the pixels of that line and the few lines around it (weighted k-means in OKLab,
//      started from the line above, so the colours move slowly from line to line). This is the
//      "Dynamic HiRes" level: 16 of 4096 colours per line.
//   2. The line is dithered with the same error diffusers as the HAM6 encoder, choosing among its
//      16 colours.
// Optionally the palettes are kept within what the PCHG file format allows (max_changes_per_line,
// line_group), see HiresEncoderOptions.
// Hires multicolor adds more (allow_planes3, allow_sprites): lines of 3 bitplanes with a register
// reloaded every 32 pixels, and four attached sprites per band of lines; see the options.

#include <functional>
#include <utility>

#include "aic/dither.hpp"
#include "aic/hires_frame.hpp"
#include "aic/hires_optimizer.hpp"
#include "aic/image.hpp"
#include "aic/importance.hpp"

namespace aic {

struct HiresEncoderOptions {
    // nullptr = every pixel counts the same.
    const IImportanceMap* importance = nullptr;
    // The same perceptual weighting as in the HAM6 encoder (chroma against luminance).
    PerceptualWeights weights;
    // true: register 0 is one colour for the whole picture (the hires multicolor mode needs that).
    // false: Dynamic HiRes, every line may choose all 16 of its colours.
    bool common_background = true;
    // Lines on each side of a line whose pixels also shape its palette (0 = the line alone).
    int window_radius = 3;
    // Hires multicolor level 2: besides the 16-colour lines, offer lines of 3 bitplanes with
    // one register reloaded in every 32-pixel slot (hires_frame.hpp, up to 28 colours in a line) and
    // use them where they lower the error clearly. Needs common_background and line_group 1.
    bool allow_planes3 = false;
    // Hires multicolor level 3: four attached sprites per band of 8 raster lines (hires_frame.hpp) take
    // over the places where the playfield colours are worst. Needs allow_planes3. The picture is
    // encoded twice: once without sprites, to see where the error is, and once with them.
    bool allow_sprites = false;
    // A sprite pixel replaces the playfield where its error is below this multiple of the playfield's
    // (before dithering). Above 1 on purpose: the playfield's palettes then no longer have to serve those
    // pixels, and on the two test pictures 1.5 to 2 gave the best figures (0.8 and 10 were worse).
    float sprite_margin = 1.5f;
    // After the encoder: rounds of the optimiser (hires_optimizer.hpp), 0 = none. Pixels are always
    // refined; the colours of the lines only if the palettes are free (not with max_changes_per_line or
    // line_group above 1).
    int optimize_passes = 0;
    // The blur the optimiser works for (horizontal sigma in pixels) and the weight of the plain per-pixel error
    // next to the blurred one. On the two test pictures a small blur with a large detail weight gave
    // the best figures and the cleanest pictures; a larger sigma (1.0 and up) dithers more, which suits a CRT
    // (and, with detail 0.1, makes the "blurred error" very small but the picture grainy).
    float optimize_sigma = 0.5f;
    float optimize_detail = 2.0f;
    // A 3-bitplane line is used if its error is below this fraction of the 16-colour line's
    // (the reference project uses 0.9 to save copper time; here 1.0 gave the better pictures).
    float planes3_margin = 1.0f;
    // The picture is interlaced: the copper of a PAL line is half a slot out of step on every other
    // *raster* line, and an interlaced picture has two image lines per raster line.
    bool lace = false;
    // At most this many registers may change their colour from one palette to the next (0 = no
    // limit). The registers that gain the most are the ones that change. 7 is what the PCHG
    // specification allows.
    int max_changes_per_line = 0;
    // This many lines in a row share one palette (1 = every line has its own). 2 keeps the
    // changes on the even lines of an interlaced picture, which is all that PCHG allows.
    int line_group = 1;
    // Called once per line with the fraction done; false stops the conversion (OperationCancelled,
    // declared in ham6_encoder.hpp).
    std::function<bool(float fraction)> progress;
};

class HiresEncoder {
public:
    HiresEncoder(IErrorDiffuser& diffuser, HiresEncoderOptions options = {})
        : diffuser_(diffuser), options_(std::move(options)) {}

    HiresFrame encode(const Image& image) const;

private:
    IErrorDiffuser& diffuser_;
    HiresEncoderOptions options_;
};

}  // namespace aic
