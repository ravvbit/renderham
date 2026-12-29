// SPDX-License-Identifier: MIT
// Copyright (c) 2026 rawbit (@ravvbit). AI-generated with Claude (Anthropic) under human direction; see README.md.
// Tests for aic::snap_to_multiple and aic::snap_to_integer_scale (aic/crop.hpp): the crop box of
// the GUI's "Integer scaling only" option, whose width and height are whole multiples of the
// target resolution's width and height - set separately, or with one common factor while the
// aspect ratio is locked.
//
// Two parts: the arithmetic (which factor a requested size gives, the edge cases), and a check
// against the real pipeline - a picture of alternating blocks, cropped to the snapped box and
// scaled to the target, must show every block on its own target pixel, so the pixels line up
// with the blocks at every factor (and, with Stretch, at different factors for width and height).
#include <cmath>
#include <cstdio>
#include <limits>
#include <string>
#include <utility>

#include "aic/aic.hpp"

using namespace aic;

namespace {

int g_failures = 0;

void check(bool ok, const std::string& what) {
    std::printf("  %s  %s\n", ok ? "OK  " : "FAIL", what.c_str());
    if (!ok) ++g_failures;
}

std::string describe(const IntegerScaleBox& b) {
    return std::to_string(b.factor) + "x -> " + std::to_string(b.width) + "x" + std::to_string(b.height);
}

void expect_box(double w, double h, int tw, int th, IntegerScaleDriver driver, int factor, const std::string& what) {
    const IntegerScaleBox b = snap_to_integer_scale(w, h, tw, th, driver);
    const bool ok = b.factor == factor && b.width == factor * tw && b.height == factor * th;
    check(ok, what + "  (" + describe(b) + ")");
}

void test_arithmetic() {
    std::printf("arithmetic\n");
    const auto W = IntegerScaleDriver::Width;
    const auto H = IntegerScaleDriver::Height;
    const auto L = IntegerScaleDriver::Larger;

    // The example of the feature request: target 100x50.
    expect_box(100, 50, 100, 50, W, 1, "exact 1x stays");
    expect_box(200, 100, 100, 50, W, 2, "exact 2x stays");
    expect_box(300, 150, 100, 50, H, 3, "exact 3x stays (height driven)");

    // Nearest multiple, halves round up.
    expect_box(149, 0, 100, 50, W, 1, "1.49 rounds down");
    expect_box(150, 0, 100, 50, W, 2, "1.50 rounds up");
    expect_box(0, 249, 100, 50, H, 5, "4.98 height factor rounds to 5");

    // The driver decides which side counts.
    expect_box(290, 140, 100, 50, W, 3, "width 2.9 -> 3");
    expect_box(210, 160, 100, 50, W, 2, "width driver ignores the height (2.1 -> 2)");
    expect_box(210, 160, 100, 50, H, 3, "height driver ignores the width (3.2 -> 3)");
    expect_box(210, 160, 100, 50, L, 3, "larger driver takes the bigger factor (2.1 vs 3.2)");
    expect_box(410, 60, 100, 50, L, 4, "larger driver, the other way round (4.1 vs 1.2)");

    // Never below the target size.
    expect_box(10, 5, 100, 50, W, 1, "a box smaller than the target becomes 1x");
    expect_box(0, 0, 100, 50, L, 1, "an empty request becomes 1x");
    expect_box(-300, -300, 100, 50, L, 1, "a negative request becomes 1x");

    // Targets that are not 2:1.
    expect_box(640, 512, 320, 256, W, 2, "PAL lores 2x");
    expect_box(960, 1536, 320, 512, H, 3, "interlaced target 320x512, 3x");

    // Edge cases: the result is still a usable box.
    {
        const IntegerScaleBox b = snap_to_integer_scale(std::numeric_limits<double>::quiet_NaN(), 10, 100, 50,
                                                        IntegerScaleDriver::Width);
        check(b.factor == 1 && b.width == 100 && b.height == 50, "NaN request -> 1x  (" + describe(b) + ")");
    }
    {
        const IntegerScaleBox b = snap_to_integer_scale(std::numeric_limits<double>::infinity(), 10, 100, 50,
                                                        IntegerScaleDriver::Width);
        check(b.factor == 1 && b.width == 100 && b.height == 50, "infinite request -> 1x  (" + describe(b) + ")");
    }
    {
        const IntegerScaleBox b = snap_to_integer_scale(100, 100, 0, 50, IntegerScaleDriver::Width);
        check(b.factor == 1 && b.width == 0 && b.height == 50, "target without area -> 1x of the target");
    }
    {
        const IntegerScaleBox b = snap_to_integer_scale(1e30, 1e30, 4096, 4096, IntegerScaleDriver::Larger);
        check(b.factor == 65536 && b.width == 65536 * 4096, "huge request is limited and does not overflow  (" +
                                                               describe(b) + ")");
    }

    // For every width, the result is a whole multiple and has the shape of the target.
    bool all_multiples = true;
    int previous_factor = 0;
    bool monotonic = true;
    for (int w = 1; w <= 2000; ++w) {
        const IntegerScaleBox b = snap_to_integer_scale(w, 0, 100, 50, IntegerScaleDriver::Width);
        if (b.width % 100 != 0 || b.height % 50 != 0 || b.width / 100 != b.height / 50 || b.factor < 1)
            all_multiples = false;
        if (b.factor < previous_factor) monotonic = false;
        previous_factor = b.factor;
    }
    check(all_multiples, "widths 1..2000: always a whole multiple of 100x50 with one factor");
    check(monotonic, "widths 1..2000: the factor never decreases with a growing request");

    // Each side on its own (the box of a free ratio): 200x50 is a box for a target of 100x50.
    check(snap_to_multiple(200, 100) == 200 && snap_to_multiple(50, 50) == 50, "snap_to_multiple: exact multiples stay");
    check(snap_to_multiple(149, 100) == 100 && snap_to_multiple(150, 100) == 200,
          "snap_to_multiple: 1.49 rounds down, 1.50 rounds up");
    check(snap_to_multiple(0, 100) == 100 && snap_to_multiple(-30, 100) == 100,
          "snap_to_multiple: at least one times the unit");
    check(snap_to_multiple(std::numeric_limits<double>::quiet_NaN(), 50) == 50 &&
              snap_to_multiple(std::numeric_limits<double>::infinity(), 50) == 50,
          "snap_to_multiple: a request that is no number gives the unit");
    check(snap_to_multiple(1e12, 64) == 65536 * 64, "snap_to_multiple: a huge request is limited");
    check(snap_to_multiple(100, 0) == 0 && snap_to_multiple(100, -5) == 0, "snap_to_multiple: no unit, no size");
    {
        bool all_multiples = true, monotonic = true;
        int last = 0;
        for (int w = 1; w <= 2000; ++w) {
            const int v = snap_to_multiple(w, 37);
            if (v % 37 != 0 || v < 37) all_multiples = false;
            if (v < last) monotonic = false;
            last = v;
        }
        check(all_multiples, "lengths 1..2000: always a whole multiple of 37, at least 37");
        check(monotonic, "lengths 1..2000: never decreases with a growing request");
    }
    {
        // The two sides do not depend on each other.
        const int w = snap_to_multiple(310, 100);
        const int h = snap_to_multiple(60, 50);
        check(w == 300 && h == 50, "target 100x50, request 310x60 -> 300x50  (" + std::to_string(w) + "x" +
                                       std::to_string(h) + ")");
    }
}

// A source of alternating light and dark blocks, `block_w` pixels wide and `block_h` tall, `cols` x
// `rows` of them, with `border` pixels of mid-grey around it.
Image block_source(int cols, int rows, int block_w, int block_h, int border) {
    Image img(cols * block_w + 2 * border, rows * block_h + 2 * border);
    for (int y = 0; y < img.height(); ++y)
        for (int x = 0; x < img.width(); ++x) img.at(x, y) = RGBf{0.5f, 0.5f, 0.5f};
    for (int by = 0; by < rows; ++by)
        for (int bx = 0; bx < cols; ++bx) {
            const float v = ((bx + by) % 2 == 0) ? 1.f : 0.f;
            for (int y = 0; y < block_h; ++y)
                for (int x = 0; x < block_w; ++x)
                    img.at(border + bx * block_w + x, border + by * block_h + y) = RGBf{v, v, v};
        }
    return img;
}

// True when the checkerboard of blocks of the (already cropped) picture comes out of the scaling
// with every target pixel on the side of its own block: light blocks above the middle between light
// and dark, dark ones below it. The resampling happens in linear light, so the middle is compared
// there (0.5 in linear light is not 0.5 in sRGB).
bool every_pixel_shows_its_block(const Image& cropped, int target_w, int target_h, FitMode mode) {
    ResizeOptions ro;
    ro.target_width = target_w;
    ro.target_height = target_h;
    ro.mode = mode;
    const Image out = resize_image(cropped, ro);
    for (int y = 0; y < target_h; ++y)
        for (int x = 0; x < target_w; ++x) {
            const bool light = ((x + y) % 2 == 0);
            const float v = srgb_to_linear(out.at(x, y)).r;
            if (light ? v <= 0.5f : v >= 0.5f) return false;
        }
    return true;
}

void test_pipeline_alignment() {
    std::printf("pipeline alignment\n");
    const int target_w = 12, target_h = 8;
    const int border_x = 7, border_y = 3;  // the box sits at an odd place of a larger, grey-bordered source
    for (const FitMode mode : {FitMode::Stretch, FitMode::Fit, FitMode::Fill}) {
        const char* mode_name = mode == FitMode::Stretch ? "stretch" : (mode == FitMode::Fit ? "fit" : "fill");
        for (int factor = 1; factor <= 4; ++factor) {
            // One block of the source per target pixel, `factor` pixels wide and tall.
            const Image blocks = block_source(target_w, target_h, factor, factor, 0);
            Image big(blocks.width() + 2 * border_x, blocks.height() + 2 * border_y);
            for (int y = 0; y < big.height(); ++y)
                for (int x = 0; x < big.width(); ++x) big.at(x, y) = RGBf{0.5f, 0.5f, 0.5f};
            for (int y = 0; y < blocks.height(); ++y)
                for (int x = 0; x < blocks.width(); ++x) big.at(border_x + x, border_y + y) = blocks.at(x, y);

            const IntegerScaleBox box = snap_to_integer_scale(factor * target_w, factor * target_h, target_w, target_h,
                                                              IntegerScaleDriver::Width);
            CropSpec spec;
            spec.width = {static_cast<float>(box.width), false};
            spec.height = {static_cast<float>(box.height), false};
            spec.x = {static_cast<float>(border_x), false};
            spec.y = {static_cast<float>(border_y), false};
            const auto cropped = crop_image(big, spec);
            const bool ok = cropped.has_value() && cropped->width() == box.width &&
                            cropped->height() == box.height &&
                            every_pixel_shows_its_block(*cropped, target_w, target_h, mode);
            check(ok, std::string(mode_name) + ", factor " + std::to_string(factor) +
                          ": every target pixel shows its own block");
        }
    }

    // Width and height with different factors (a free ratio): with Stretch both sides of the box are
    // scaled onto the target on their own, so every pixel must still show its block, whose width
    // and height are the two factors.
    for (const auto& [fx, fy] : {std::pair{1, 3}, std::pair{3, 1}, std::pair{2, 5}, std::pair{4, 2}, std::pair{1, 1}}) {
        const Image blocks = block_source(target_w, target_h, fx, fy, 0);
        Image big(blocks.width() + 2 * border_x, blocks.height() + 2 * border_y);
        for (int y = 0; y < big.height(); ++y)
            for (int x = 0; x < big.width(); ++x) big.at(x, y) = RGBf{0.5f, 0.5f, 0.5f};
        for (int y = 0; y < blocks.height(); ++y)
            for (int x = 0; x < blocks.width(); ++x) big.at(border_x + x, border_y + y) = blocks.at(x, y);

        // The box as the GUI snaps it from a request that is a little off on both sides.
        CropSpec spec;
        spec.width = {static_cast<float>(snap_to_multiple(fx * target_w + 3, target_w)), false};
        spec.height = {static_cast<float>(snap_to_multiple(fy * target_h - 2, target_h)), false};
        spec.x = {static_cast<float>(border_x), false};
        spec.y = {static_cast<float>(border_y), false};
        const auto cropped = crop_image(big, spec);
        const bool ok = cropped.has_value() && cropped->width() == fx * target_w &&
                        cropped->height() == fy * target_h &&
                        every_pixel_shows_its_block(*cropped, target_w, target_h, FitMode::Stretch);
        check(ok, "stretch, factors " + std::to_string(fx) + " x " + std::to_string(fy) +
                      ": every target pixel shows its own block");
    }

    // Control: the same check must be able to fail. Thirteen blocks across scaled onto twelve
    // target pixels (a box that is no multiple of the target) drift against the pixels.
    {
        const Image drifting = block_source(target_w + 1, target_h, 2, 2, 0);
        check(!every_pixel_shows_its_block(drifting, target_w, target_h, FitMode::Stretch),
              "control: 13 blocks on 12 target pixels do not line up");
    }
}

}  // namespace

int main() {
    test_arithmetic();
    test_pipeline_alignment();
    if (g_failures != 0) {
        std::printf("%d check(s) FAILED\n", g_failures);
        return 1;
    }
    std::printf("all checks passed\n");
    return 0;
}
