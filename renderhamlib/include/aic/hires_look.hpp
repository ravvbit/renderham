// SPDX-License-Identifier: MIT
// Copyright (c) 2026 rawbit (@ravvbit). AI-generated with Claude (Anthropic) under human direction; see README.md.
#pragma once
// aic/hires_look.hpp
//
// EXPERIMENTAL (branch feature/hires-multicolor): the "look" of the hires modes, one number that sets the two
// values of the optimiser (hires_optimizer.hpp) that decide how much the picture is dithered:
//
//   blur sigma   how far the optimiser looks around a pixel (ConversionOptions::hires_blur_sigma, pixels)
//   detail       how much the plain error of a single pixel counts next to the blurred one
//                (ConversionOptions::hires_detail)
//
// Both act in the same direction: a small blur and a large detail weight give a sharp picture with little
// dither noise, a larger blur and a small detail weight dither more. Three pairs are named, and the look is
// the number that runs through them:
//
//   0  sharp       the default of the library. The best mean error and SSIM, a coarser blurred error.
//   1  flat panel  about what the LCD version of Amiga_OCS_tests produces (its figures, measured with the
//                  quality figures of this library, are in docs/hires-multicolor.md).
//   2  crt         about what its CRT version produces: a lot of dither noise that a tube blends.
//
// Between two stations the blur changes linearly and the detail weight geometrically (a factor, not a
// difference, is what a weight is about). The pairs do not lie on a straight line, the numbers in between
// are a sensible way from one to the next, not a measured curve. The command line (--look) and the GUI
// (the look slider) both use this, so both end at the same pair.

#include <string>
#include <vector>

namespace aic {

constexpr float kHiresLookSharp = 0.f;
constexpr float kHiresLookFlatPanel = 1.f;
constexpr float kHiresLookCrt = 2.f;
constexpr float kHiresLookMax = kHiresLookCrt;

// A station of the look.
struct HiresLookInfo {
    const char* key;   // the name on the command line: "sharp", "flat", "crt"
    const char* name;  // for people (English; a GUI translates it itself): "Sharp"
    float look;        // its place on the scale: 0, 1, 2
    float blur_sigma;
    float detail;
};

// The stations, in order of their look.
const std::vector<HiresLookInfo>& hires_looks();

// By key; nullptr if there is no such station.
const HiresLookInfo* find_hires_look(const std::string& key);

struct HiresLookValues {
    float blur_sigma = 0.5f;
    float detail = 2.0f;
};

// The blur and the detail weight of a look; a look outside 0..kHiresLookMax counts as the nearest end, and at a
// station the values are exactly the station's.
HiresLookValues hires_look_values(float look);

}  // namespace aic
