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
//     32 pixels while the line is drawn - up to 28 colours in one line.
//   * Four attached sprites add 15 more colours in a few places: see SpriteBand below.
// A pixel stores which of the line's colour values it shows; what is loaded into which register
// at which position is the schedule of the line, and does not matter for decoding the picture.

#include <array>
#include <cstdint>
#include <string>
#include <vector>

#include "aic/image.hpp"
#include "aic/palette.hpp"

namespace aic {

enum class HiresLineMode : uint8_t {
    Planes4,  // 16 colours, loaded between the lines
    Planes3,  // 8 registers at the start, reloaded in the line (up to 28 colours)
};

// Planes3 lines (numbers from Amiga_OCS_tests, PAL): the copper reloads one of the registers 1..7
// before the pixels of a 32-pixel slot are drawn. Slot b (1..20) starts at pixel 32*b - slot_offset,
// where the offset is 2 or 18 because a PAL line takes 227 colour clocks (an odd number), so the free
// running copper is half a slot out of step on every other line. Slot 0 is the start of the line.
// A line with offset 2 has slots 1..19 (the next would begin at pixel 638), a line with 18 has 1..20.
constexpr int kPlanes3Registers = 8;
constexpr int kPlanes3SlotWidth = 32;
constexpr int kPlanes3MaxSlot = 20;
constexpr int kPlanes3Values = kPlanes3Registers + kPlanes3MaxSlot;  // 28 colour values in a line

// The slot a pixel belongs to (0 = before the first reload).
inline int planes3_slot_of(int x, int slot_offset) { return (x + slot_offset) / kPlanes3SlotWidth; }
// The first pixel of slot b.
inline int planes3_slot_start(int b, int slot_offset) { return b <= 0 ? 0 : kPlanes3SlotWidth * b - slot_offset; }
// The last slot that can reload a register on a line with this offset.
inline int planes3_last_reload_slot(int slot_offset) { return slot_offset == 2 ? kPlanes3MaxSlot - 1 : kPlanes3MaxSlot; }

// Sprites (numbers from Amiga_OCS_tests): four attached sprites, i.e. eight DMA channels, show 15
// colours (registers 17..31, the 4-bit value 0 is transparent) in four windows of 32 HiRes pixels. They are
// always low-resolution: one sprite pixel is two HiRes pixels wide, and a window can start at every
// second pixel. A band of kSpriteBandRasterLines raster lines has one set of windows and colours; in
// an interlaced picture a band therefore covers 16 image lines, and every field has sprite data of its
// own (as it has its own copper list), so a sprite line is one image line, not two.
// The last raster line of a band shows no sprite: the sprite DMA needs it to read the control words of the
// next band, and the copper loads the 15 colours of the next band in it, which takes all its free
// copper time. Such a "free" line changes no register and has the mode of the line above it in its field
// (no BPLCON0 write): it shows the colours that line ended with, and a 3-bitplane free line reloads nothing.
constexpr int kSpriteCount = 4;
constexpr int kSpriteWidth = 32;  // HiRes pixels
constexpr int kSpriteColors = 15;
constexpr int kSpriteBandRasterLines = 8;

// Image lines in a band (a picture with fewer lines than that has no sprites).
inline int sprite_band_lines(bool lace) { return kSpriteBandRasterLines * (lace ? 2 : 1); }

struct SpriteBand {
    // Left edge of each of the four windows, in HiRes pixels: even, at least 0, at most width - 32, no
    // two windows overlap. -1: not used.
    std::array<int, kSpriteCount> x{{-1, -1, -1, -1}};
    // colors[v], v = 1..15, is what the sprite value v shows (register 16 + v). colors[0] is not used.
    std::array<AmigaColor, kSpriteColors + 1> colors{};
};

struct HiresLine;
// The colours registers 0..7 hold at the end of a Planes3 line (after its last reload).
std::array<AmigaColor, kPlanes3Registers> planes3_end_colors(const HiresLine& line);

struct HiresLine {
    HiresLineMode mode = HiresLineMode::Planes4;
    // The colour values the line can show. Planes4: entries 0..15 are the 16 registers (entry 0 is
    // the background colour). Planes3: entries 0..7 are the registers at the start (entry 0 is the
    // background colour), entry 7+b is the value that slot b loads.
    std::array<AmigaColor, 32> colors{};
    // Planes3 only. slot_offset is 2 or 18 (see above). reload[b], b = 1..20: the register (1..7;
    // register 0 is never reloaded) that slot b overwrites with colors[7+b], or 0 if the slot does
    // nothing. reload[0] is not used.
    int slot_offset = 0;
    std::array<uint8_t, kPlanes3MaxSlot + 1> reload{};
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
    // The picture is interlaced (two fields): only needed to know how the sprite bands are laid out.
    bool lace = false;
    // Sprites: 0 = none, otherwise the image lines per band (sprite_band_lines(lace)). Only complete
    // bands have sprites: sprite_bands holds height / sprite_band_lines of them.
    int sprite_band_lines = 0;
    std::vector<SpriteBand> sprite_bands;
    // width*height (or empty without sprites): 0 = the pixel shows the playfield, 1..15 = the pixel
    // shows that colour of the sprite band. Both pixels of a low-resolution sprite pixel (x even and
    // x + 1) have the same value; where a sprite pixel is not 0, `pixels` does not matter.
    std::vector<uint8_t> sprite_pixels;
};

// What the sprites do in image line y: None (no sprites there), Covered (windows can show pixels) or
// Free (no sprite, colours of the next band are loaded, no register changes). Lines in a band that is
// not complete are None.
enum class SpriteLine : uint8_t { None, Covered, Free };
SpriteLine sprite_line_role(const HiresFrame& frame, int y);

// What the hardware could not do with this frame, one sentence per problem (an empty list: it can
// show the frame). Checked: sizes; a pixel index names a colour the line has (Planes4: below 16;
// Planes3: the value is in one of the registers at that pixel); reloads only name registers 1..7 and
// slots that exist; the pixel at the start of a slot does not use the register that is reloaded
// there (AGA shows a change one pixel later than OCS/ECS, so the colour at that pixel would depend on
// the chipset); with common_background, register 0 is the background colour in every line.
std::vector<std::string> hires_frame_problems(const HiresFrame& frame);

// The picture as the Amiga shows it (every colour a 12-bit value, converted like AmigaColor::to_srgb).
Image decode_hires(const HiresFrame& frame);

// The colour pixel (x, y) shows: the sprite's if it has one there, else the line's.
AmigaColor hires_pixel_color(const HiresFrame& frame, int x, int y);

// Colour counts, to compare with other conversions: the most colours any one line shows, the mean
// per line, and the number of different colours in the whole picture.
struct HiresStats {
    int planes3_lines = 0;  // lines of 3 bitplanes with reloads
    int sprite_pixels = 0;  // pixels that show a sprite colour
    int max_colors_per_line = 0;
    double mean_colors_per_line = 0.0;
    int colors_in_picture = 0;
};
HiresStats hires_stats(const HiresFrame& frame);

}  // namespace aic
