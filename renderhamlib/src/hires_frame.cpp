// SPDX-License-Identifier: MIT
// Copyright (c) 2026 rawbit (@ravvbit). AI-generated with Claude (Anthropic) under human direction; see README.md.
#include "aic/hires_frame.hpp"

#include <algorithm>
#include <array>
#include <bitset>
#include <string>

namespace aic {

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
        if (line.mode == HiresLineMode::Planes4) {
            for (int x = 0; x < frame.width; ++x)
                if (row[x] >= 16) { add(y, "pixel " + std::to_string(x) + " names register " + std::to_string(row[x])); break; }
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
    return problems;
}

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
