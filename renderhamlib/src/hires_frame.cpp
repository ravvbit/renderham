// SPDX-License-Identifier: MIT
// Copyright (c) 2026 rawbit (@ravvbit). AI-generated with Claude (Anthropic) under human direction; see README.md.
#include "aic/hires_frame.hpp"

#include <algorithm>
#include <array>
#include <bitset>
#include <cstdlib>
#include <functional>
#include <string>

namespace aic {

SpriteLine sprite_line_role(const HiresFrame& frame, int y) {
    const int band = frame.sprite_band_lines;
    if (band <= 0 || y < 0 || y >= frame.height) return SpriteLine::None;
    if (y / band >= static_cast<int>(frame.sprite_bands.size())) return SpriteLine::None;
    const int step = frame.lace ? 2 : 1;
    const int local = y % band;
    return local >= band - step ? SpriteLine::Free : SpriteLine::Covered;
}

std::array<AmigaColor, kPlanes3Registers> planes3_end_colors(const HiresLine& line) {
    std::array<AmigaColor, kPlanes3Registers> out;
    for (int r = 0; r < kPlanes3Registers; ++r) out[static_cast<size_t>(r)] = line.colors[static_cast<size_t>(r)];
    for (int b = 1; b <= kPlanes3MaxSlot; ++b)
        if (line.reload[static_cast<size_t>(b)] != 0)
            out[line.reload[static_cast<size_t>(b)] & 7] = line.colors[static_cast<size_t>(kPlanes3Registers - 1 + b)];
    return out;
}

AmigaColor hires_pixel_color(const HiresFrame& frame, int x, int y) {
    const size_t p = static_cast<size_t>(y) * frame.width + x;
    if (!frame.sprite_pixels.empty() && frame.sprite_pixels[p] != 0) {
        const int band = y / frame.sprite_band_lines;
        return frame.sprite_bands[static_cast<size_t>(band)].colors[frame.sprite_pixels[p] & 15];
    }
    return frame.lines[static_cast<size_t>(y)].colors[frame.pixels[p] & 31];
}

namespace {

// The sprite checks of hires_frame_problems().
void check_sprites(const HiresFrame& frame, const std::function<void(int, const std::string&)>& add,
                   std::vector<std::string>& problems) {
    const size_t pixel_count = static_cast<size_t>(frame.width) * static_cast<size_t>(frame.height);
    if (frame.sprite_band_lines == 0) {
        if (!frame.sprite_pixels.empty() || !frame.sprite_bands.empty())
            problems.push_back("there are sprite data, but the sprite band height is 0");
        return;
    }
    if (frame.sprite_band_lines != sprite_band_lines(frame.lace)) {
        problems.push_back("the sprite band height is " + std::to_string(frame.sprite_band_lines) + ", not " +
                           std::to_string(sprite_band_lines(frame.lace)));
        return;
    }
    if (frame.sprite_bands.size() != static_cast<size_t>(frame.height / frame.sprite_band_lines) ||
        frame.sprite_pixels.size() != pixel_count) {
        problems.push_back("the sprite tables do not match the picture size");
        return;
    }
    const int step = frame.lace ? 2 : 1;
    for (size_t k = 0; k < frame.sprite_bands.size(); ++k) {
        const SpriteBand& band = frame.sprite_bands[k];
        const int y0 = static_cast<int>(k) * frame.sprite_band_lines;
        for (int s = 0; s < kSpriteCount; ++s) {
            const int x = band.x[static_cast<size_t>(s)];
            if (x == -1) continue;
            if (x < 0 || x % 2 != 0 || x + kSpriteWidth > frame.width)
                add(y0, "sprite " + std::to_string(s) + " is at x = " + std::to_string(x) + " (must be even and inside the picture)");
            for (int t = s + 1; t < kSpriteCount; ++t) {
                const int u = band.x[static_cast<size_t>(t)];
                if (u != -1 && std::abs(u - x) < kSpriteWidth)
                    add(y0, "sprites " + std::to_string(s) + " and " + std::to_string(t) + " overlap");
            }
        }
    }
    for (int y = 0; y < frame.height; ++y) {
        const SpriteLine role = sprite_line_role(frame, y);
        const SpriteBand* band = role == SpriteLine::None ? nullptr : &frame.sprite_bands[static_cast<size_t>(y / frame.sprite_band_lines)];
        const uint8_t* srow = &frame.sprite_pixels[static_cast<size_t>(y) * frame.width];
        for (int x = 0; x < frame.width; ++x) {
            if (srow[x] == 0) continue;
            if (srow[x] > kSpriteColors) { add(y, "sprite value " + std::to_string(srow[x]) + " at pixel " + std::to_string(x)); break; }
            if (role == SpriteLine::None || role == SpriteLine::Free) { add(y, "a sprite pixel in a line that has no sprites"); break; }
            bool inside = false;
            for (int s = 0; s < kSpriteCount; ++s) {
                const int sx = band->x[static_cast<size_t>(s)];
                if (sx >= 0 && x >= sx && x < sx + kSpriteWidth) inside = true;
            }
            if (!inside) { add(y, "a sprite pixel at " + std::to_string(x) + " outside the sprite windows"); break; }
            if ((x ^ 1) >= frame.width || srow[x ^ 1] != srow[x]) { add(y, "the two HiRes pixels of the sprite pixel at " + std::to_string(x & ~1) + " differ (sprites are low-resolution)"); break; }
        }
        if (role == SpriteLine::Free) {
            const HiresLine& line = frame.lines[static_cast<size_t>(y)];
            const HiresLine& above = frame.lines[static_cast<size_t>(y - step)];
            if (line.mode != above.mode) {
                add(y, "a line without sprites (it loads their colours) has no copper time left to switch between 3 and 4 bitplanes");
            } else if (line.mode == HiresLineMode::Planes4) {
                for (int c = 0; c < 16; ++c)
                    if (!(line.colors[static_cast<size_t>(c)] == above.colors[static_cast<size_t>(c)])) {
                        add(y, "a line without sprites has no copper time left to change register " + std::to_string(c));
                        break;
                    }
            } else {
                const auto end = planes3_end_colors(above);
                for (int r = 0; r < kPlanes3Registers; ++r)
                    if (!(line.colors[static_cast<size_t>(r)] == end[static_cast<size_t>(r)])) {
                        add(y, "a line without sprites has no copper time left to change register " + std::to_string(r));
                        break;
                    }
                for (int b = 1; b <= kPlanes3MaxSlot; ++b)
                    if (line.reload[static_cast<size_t>(b)] != 0) {
                        add(y, "a line without sprites has no copper time left to reload registers");
                        break;
                    }
            }
        }
    }
}

}  // namespace

std::vector<std::string> hires_frame_problems(const HiresFrame& frame) {
    std::vector<std::string> problems;
    auto add = [&](int y, const std::string& what) {
        if (problems.size() < 20) problems.push_back("line " + std::to_string(y) + ": " + what);
    };
    if (frame.lines.size() != static_cast<size_t>(frame.height) ||
        frame.pixels.size() != static_cast<size_t>(frame.width) * static_cast<size_t>(frame.height)) {
        problems.push_back("the sizes of the line and pixel tables do not match the picture size");
        return problems;
    }
    for (int y = 0; y < frame.height; ++y) {
        const HiresLine& line = frame.lines[static_cast<size_t>(y)];
        const uint8_t* row = &frame.pixels[static_cast<size_t>(y) * frame.width];
        if (frame.common_background && !(line.colors[0] == frame.background))
            add(y, "register 0 is not the background colour");
        const uint8_t* srow = frame.sprite_pixels.size() == frame.pixels.size() ? &frame.sprite_pixels[static_cast<size_t>(y) * frame.width] : nullptr;
        if (line.mode == HiresLineMode::Planes4) {
            for (int x = 0; x < frame.width; ++x)
                if (row[x] >= 16 && !(srow && srow[x])) { add(y, "pixel " + std::to_string(x) + " names register " + std::to_string(row[x])); break; }
            continue;
        }
        // Planes3: follow the registers along the line.
        if (line.slot_offset != 2 && line.slot_offset != 18) { add(y, "the slot offset is not 2 or 18"); continue; }
        const int last = planes3_last_reload_slot(line.slot_offset);
        bool schedule_ok = true;
        for (int b = 1; b <= kPlanes3MaxSlot; ++b) {
            const int r = line.reload[static_cast<size_t>(b)];
            if (r == 0) continue;
            if (r > 7) { add(y, "slot " + std::to_string(b) + " reloads register " + std::to_string(r)); schedule_ok = false; }
            else if (b > last) { add(y, "slot " + std::to_string(b) + " does not exist on this line"); schedule_ok = false; }
        }
        if (!schedule_ok) continue;
        std::array<int, kPlanes3Registers> value{};  // the value id each register holds
        for (int r = 0; r < kPlanes3Registers; ++r) value[static_cast<size_t>(r)] = r;
        int slot = 0;
        for (int x = 0; x < frame.width; ++x) {
            const int s = std::min(planes3_slot_of(x, line.slot_offset), kPlanes3MaxSlot);
            while (slot < s) {
                ++slot;
                const int r = line.reload[static_cast<size_t>(slot)];
                if (r) value[static_cast<size_t>(r)] = kPlanes3Registers - 1 + slot;
            }
            if (srow && srow[x]) continue;  // a sprite covers the pixel: the playfield is not seen
            const bool slot_start = x == planes3_slot_start(s, line.slot_offset) && s > 0;
            const int index = row[x];
            int holder = -1;
            for (int r = 0; r < kPlanes3Registers; ++r)
                if (value[static_cast<size_t>(r)] == index) holder = r;
            if (holder < 0) {
                add(y, "pixel " + std::to_string(x) + " shows value " + std::to_string(index) + ", which no register holds there");
                break;
            }
            if (slot_start && line.reload[static_cast<size_t>(s)] && holder == line.reload[static_cast<size_t>(s)]) {
                add(y, "pixel " + std::to_string(x) + " uses register " + std::to_string(holder) + ", which is reloaded at this pixel");
                break;
            }
        }
    }
    check_sprites(frame, add, problems);
    return problems;
}

Image decode_hires(const HiresFrame& frame) {
    Image out(frame.width, frame.height);
    for (int y = 0; y < frame.height; ++y) {
        for (int x = 0; x < frame.width; ++x) out.at(x, y) = hires_pixel_color(frame, x, y).to_srgb();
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
            const size_t c = static_cast<size_t>(amiga_lut_index(hires_pixel_color(frame, x, y)));
            in_line.set(c);
            in_picture.set(c);
            if (!frame.sprite_pixels.empty() && frame.sprite_pixels[static_cast<size_t>(y) * frame.width + x]) ++stats.sprite_pixels;
        }
        if (line.mode == HiresLineMode::Planes3) ++stats.planes3_lines;
        const int n = static_cast<int>(in_line.count());
        if (n > stats.max_colors_per_line) stats.max_colors_per_line = n;
        sum += n;
    }
    if (frame.height > 0) stats.mean_colors_per_line = sum / frame.height;
    stats.colors_in_picture = static_cast<int>(in_picture.count());
    return stats;
}

}  // namespace aic
