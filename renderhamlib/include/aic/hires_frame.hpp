// SPDX-License-Identifier: MIT
// Copyright (c) 2026 rawbit (@ravvbit). AI-generated with Claude (Anthropic) under human direction; see README.md.
#pragma once
// aic/hires_frame.hpp
//
// EXPERIMENTAL (branch feature/hires-multicolor): the result of the "Dynamic HiRes" and the "hires
// multicolor" modes, ways to show more than 16 colours in a picture (and, in the second, more than
// 16 per line) in the HiRes resolution of an OCS Amiga without HAM. The
// idea and the hardware numbers come from https://github.com/MacGyver4B/Amiga_OCS_tests (MIT, see
// THIRD_PARTY_NOTICES.md); this file only describes the data, the encoder is in hires_encoder.hpp.
//
// What the hardware does, and what is modelled here:
//   * Every line has its own colour table. The copper loads it between the lines, so a line can
//     show 16 colours (4 bitplanes) out of the 4096 of the OCS palette. With only this, the
//     picture is what is known as "Dynamic HiRes" (DigiView 4.0) and all 16 registers are free.
//     The multicolor mode keeps register 0 the same in every line (it also colours the border),
//     because the tricks below need it that way: see HiresFrame::common_background.
//   * A line with only 3 bitplanes uses 8 registers, and the copper can reload one of them every
//     32 pixels while the line is drawn - up to 28 colours in one line. (Not produced yet.)
//   * Four attached sprites add 15 more colours in a few places. (Not produced yet.)
// A pixel stores which of the line's colour values it shows; what is loaded into which register
// at which position is the schedule of the line, and does not matter for decoding the picture.

#include <array>
#include <cstdint>
#include <vector>

#include "aic/image.hpp"
#include "aic/palette.hpp"

namespace aic {

enum class HiresLineMode : uint8_t {
    Planes4,  // 16 colours, loaded between the lines
    Planes3,  // 8 registers at the start, reloaded in the line (up to 28 colours)
};

struct HiresLine {
    HiresLineMode mode = HiresLineMode::Planes4;
    // The colour values the line can show. Planes4: entries 0..15 are the 16 registers (entry 0 is
    // the background colour). Planes3: entries 0..7 are the registers at the start, 8..27 the
    // values that are loaded later.
    std::array<AmigaColor, 32> colors{};
};

struct HiresFrame {
    int width = 0;
    int height = 0;
    // true (hires multicolor): register 0 is `background` in every line. false (Dynamic HiRes): all
    // 16 registers of a line are free and `background` is not used.
    bool common_background = true;
    AmigaColor background;
    std::vector<HiresLine> lines;
    // width*height, per pixel the index into lines[y].colors.
    std::vector<uint8_t> pixels;
};

// The picture as the Amiga shows it (every colour a 12-bit value, converted like AmigaColor::to_srgb).
Image decode_hires(const HiresFrame& frame);

// Colour counts, to compare with other conversions: the most colours any one line shows, the mean
// per line, and the number of different colours in the whole picture.
struct HiresStats {
    int max_colors_per_line = 0;
    double mean_colors_per_line = 0.0;
    int colors_in_picture = 0;
};
HiresStats hires_stats(const HiresFrame& frame);

}  // namespace aic
