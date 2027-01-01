// SPDX-License-Identifier: MIT
// Copyright (c) 2026 rawbit (@ravvbit). AI-generated with Claude (Anthropic) under human direction; see README.md.
#pragma once
// aic/ham_maps.hpp
//
// Two diagnostic images for judging and tuning a conversion (ham_convert
// offers the same pair; the legend below follows its documented one).
//
//   HAM map    one pixel per HAM6 pixel showing WHICH operation produced it:
//                black = Select (a palette color)   red   = Modify red
//                green = Modify green               blue  = Modify blue
//              Long runs of one color are cheap HAM; dense flicker between
//              the Modify colors marks the areas that will fringe.
//   Structure map (hires modes, make_hires_map)  the picture dimmed, with
//              what the encoder made of it laid over it:
//                green line  = its 16 colours differ from the line above in 1..7 registers (what a
//                              PCHG viewer handles, kPchgPolicyMaxChanges)
//                red line    = in 8 or more (outside of what the PCHG specification advises)
//                blue line   = a line of 3 bitplanes (hires multicolor: reloads every 32 pixels)
//                grey line   = no change; orange pixels = a sprite shows its colour there
//   Error map  grayscale; brightness = OKLab distance between the canvas the
//              encoder was given and what HAM6 actually reproduced, linear
//              from black (exact) to white (kErrorMapFullScale or worse). The
//              scale is FIXED, not normalized per image, so maps of different
//              settings - or different images - are directly comparable.

#include "aic/ham6_encoder.hpp"
#include "aic/hires_frame.hpp"
#include "aic/ilbm_writer.hpp"
#include "aic/image.hpp"

namespace aic {

// OKLab distance that maps to full white in the error map. Typical mean
// error is ~0.01-0.02, the worst 1% of pixels ~0.05-0.07.
constexpr float kErrorMapFullScale = 0.10f;

Image make_ham_map(const HAM6Frame& frame);

// The structure map of a hires frame (legend above), the size of the frame; empty for an empty frame.
// How many registers a line changes counts like a PCHG chunk does: against the colours the registers
// held in the line above, where a line of 3 bitplanes leaves registers 8..15 as they were.
Image make_hires_map(const HiresFrame& frame);

// Returns an empty Image if the two sizes differ (or either is empty).
Image make_error_map(const Image& reference, const Image& decoded);

}  // namespace aic
