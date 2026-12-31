// SPDX-License-Identifier: MIT
// Copyright (c) 2026 rawbit (@ravvbit). AI-generated with Claude (Anthropic) under human direction; see README.md.
#include "aic/hires_frame.hpp"

#include <bitset>

namespace aic {

Image decode_hires(const HiresFrame& frame) {
    Image out(frame.width, frame.height);
    for (int y = 0; y < frame.height; ++y) {
        const HiresLine& line = frame.lines[static_cast<size_t>(y)];
        for (int x = 0; x < frame.width; ++x) {
            const uint8_t index = frame.pixels[static_cast<size_t>(y) * frame.width + x];
            out.at(x, y) = line.colors[index & 31].to_srgb();
        }
    }
    return out;
}

HiresStats hires_stats(const HiresFrame& frame) {
    HiresStats stats;
    std::bitset<4096> in_picture;
    double sum = 0.0;
    for (int y = 0; y < frame.height; ++y) {
        const HiresLine& line = frame.lines[static_cast<size_t>(y)];
        std::bitset<4096> in_line;
        for (int x = 0; x < frame.width; ++x) {
            const uint8_t index = frame.pixels[static_cast<size_t>(y) * frame.width + x];
            const size_t c = static_cast<size_t>(amiga_lut_index(line.colors[index & 31]));
            in_line.set(c);
            in_picture.set(c);
        }
        const int n = static_cast<int>(in_line.count());
        if (n > stats.max_colors_per_line) stats.max_colors_per_line = n;
        sum += n;
    }
    if (frame.height > 0) stats.mean_colors_per_line = sum / frame.height;
    stats.colors_in_picture = static_cast<int>(in_picture.count());
    return stats;
}

}  // namespace aic
