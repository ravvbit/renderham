// SPDX-License-Identifier: MIT
// Copyright (c) 2026 rawbit (@ravvbit). AI-generated with Claude (Anthropic) under human direction; see README.md.
#include "aic/ham_maps.hpp"

#include <algorithm>
#include <array>
#include <cmath>

namespace aic {

Image make_ham_map(const HAM6Frame& frame) {
    Image map(frame.width, frame.height);
    for (int y = 0; y < frame.height; ++y) {
        for (int x = 0; x < frame.width; ++x) {
            const uint8_t code = frame.pixel_codes[static_cast<size_t>(y) * frame.width + x];
            // Same mode numbering as apply_code() in ham6_encoder.cpp:
            // 0 = Select, 1 = modify blue, 2 = modify red, 3 = modify green.
            switch ((code >> 4) & 3) {
                case 1: map.at(x, y) = RGBf{0.f, 0.f, 1.f}; break;
                case 2: map.at(x, y) = RGBf{1.f, 0.f, 0.f}; break;
                case 3: map.at(x, y) = RGBf{0.f, 1.f, 0.f}; break;
                default: map.at(x, y) = RGBf{0.f, 0.f, 0.f}; break;
            }
        }
    }
    return map;
}

Image make_hires_map(const HiresFrame& frame) {
    if (frame.width <= 0 || frame.height <= 0 || frame.lines.size() != static_cast<size_t>(frame.height)) return Image();
    const Image decoded = decode_hires(frame);
    Image map(frame.width, frame.height);
    const bool has_sprites = frame.sprite_pixels.size() == static_cast<size_t>(frame.width) * frame.height;

    // The 16 registers as the line above left them (all black before line 0, as in the PCHG writer);
    // line 0 is what CMAP holds, so it changes nothing.
    std::array<AmigaColor, 16> held{};

    constexpr float kKeep = 0.6f;  // how much of the picture stays visible under the line's tint
    const RGBf grey{0.15f, 0.15f, 0.15f}, green{0.f, 0.75f, 0.1f}, red{0.9f, 0.05f, 0.05f}, blue{0.1f, 0.3f, 1.f};
    const RGBf orange{1.f, 0.6f, 0.f};
    for (int y = 0; y < frame.height; ++y) {
        const HiresLine& line = frame.lines[static_cast<size_t>(y)];
        const int registers = line.mode == HiresLineMode::Planes3 ? kPlanes3Registers : 16;
        int changes = 0;
        for (int i = 0; i < registers; ++i) {
            const AmigaColor& c = line.colors[static_cast<size_t>(i)];
            AmigaColor& h = held[static_cast<size_t>(i)];
            if (y > 0 && !(c == h)) ++changes;
            h = c;
        }
        RGBf tint = grey;
        if (line.mode == HiresLineMode::Planes3) tint = blue;
        else if (changes > kPchgPolicyMaxChanges) tint = red;
        else if (changes > 0) tint = green;
        for (int x = 0; x < frame.width; ++x) {
            const RGBf p = decoded.at(x, y);
            const bool sprite = has_sprites && frame.sprite_pixels[static_cast<size_t>(y) * frame.width + x] != 0;
            map.at(x, y) = sprite ? p * 0.35f + orange * 0.65f : p * kKeep + tint * (1.f - kKeep);
        }
    }
    return map;
}

Image make_error_map(const Image& reference, const Image& decoded) {
    if (reference.empty() || decoded.empty() || reference.width() != decoded.width() ||
        reference.height() != decoded.height()) {
        return Image();
    }
    Image map(decoded.width(), decoded.height());
    for (int y = 0; y < decoded.height(); ++y) {
        for (int x = 0; x < decoded.width(); ++x) {
            float d = std::sqrt(distance2(srgb_to_oklab(reference.at(x, y)), srgb_to_oklab(decoded.at(x, y))));
            float v = std::min(1.f, d / kErrorMapFullScale);
            map.at(x, y) = RGBf{v, v, v};
        }
    }
    return map;
}

}  // namespace aic
