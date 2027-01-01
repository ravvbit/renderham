// SPDX-License-Identifier: MIT
// Copyright (c) 2026 rawbit (@ravvbit). AI-generated with Claude (Anthropic) under human direction; see README.md.
// The prototype of the HAM6 optimiser (aic/ham6_optimizer.hpp): what it keeps, and that its books are right.
#include <cmath>
#include <cstdio>
#include <string>
#include <vector>

#include "aic/aic.hpp"

using namespace aic;

namespace {

int g_failures = 0;

void check(bool ok, const std::string& what) {
    std::printf("  %s  %s\n", ok ? "OK  " : "FAIL", what.c_str());
    if (!ok) ++g_failures;
}

const std::string kInput = std::string(RENDERHAM_TESTDATA) + "/test_input.png";

std::vector<OKLab> targets_of(const Image& canvas) {
    std::vector<OKLab> t(static_cast<size_t>(canvas.width()) * canvas.height());
    for (int y = 0; y < canvas.height(); ++y)
        for (int x = 0; x < canvas.width(); ++x) t[static_cast<size_t>(y) * canvas.width() + x] = srgb_to_oklab(canvas.at(x, y));
    return t;
}

}  // namespace

int main() {
    ConversionOptions o;
    o.keep_canvas = true;
    ConversionPipeline pipeline;
    const PreviewResult base = pipeline.preview(kInput, o);
    check(base.success, "the plain HAM6 conversion works");
    if (!base.success) return 1;
    const std::vector<OKLab> targets = targets_of(base.canvas);
    const std::vector<float> importance(targets.size(), 1.0f);

    HAM6OptimizerOptions oo;
    oo.passes = 2;
    oo.repair_candidates = 2;
    oo.sigma_x = 0.5f;
    oo.sigma_y = 0.5f;
    oo.detail = 0.5f;

    HAM6Frame a = base.frame;
    const HAM6OptimizerResult ra = optimize_ham6(a, targets, importance, oo);
    check(ra.after < ra.before, "J goes down");
    check(ra.moves > 0, "some codes change");

    // The books: J as the optimiser kept it step by step equals J worked out anew from the frame it made.
    HAM6OptimizerOptions none = oo;
    none.passes = 0;
    HAM6Frame a_copy = a;
    const HAM6OptimizerResult fresh = optimize_ham6(a_copy, targets, importance, none);
    check(std::fabs(fresh.before - ra.after) <= 1e-4 * fresh.before, "J kept step by step equals J worked out again (" + std::to_string(ra.after) + " / " + std::to_string(fresh.before) + ")");
    check(a_copy.pixel_codes == a.pixel_codes, "zero passes change nothing");

    // Deterministic.
    HAM6Frame b = base.frame;
    optimize_ham6(b, targets, importance, oo);
    check(b.pixel_codes == a.pixel_codes, "the same settings make the same frame");

    // The format: 6-bit codes, the first pixel of a line is a Select, the palette is the encoder's.
    bool codes_ok = true, start_ok = true;
    for (size_t i = 0; i < a.pixel_codes.size(); ++i) {
        if (a.pixel_codes[i] > 63) codes_ok = false;
        if (i % static_cast<size_t>(a.width) == 0 && (a.pixel_codes[i] >> 4) != 0) start_ok = false;
    }
    check(codes_ok, "all codes are 6 bits");
    check(start_ok, "the first pixel of every line is a Select");
    bool palette_same = true;
    for (size_t i = 0; i < 16; ++i)
        if (!(a.palette.colors[i] == base.frame.palette.colors[i])) palette_same = false;
    check(palette_same, "the palette is not touched without refine_palette");

    // A palette step: J does not go up, and frozen entries stay.
    HAM6OptimizerOptions with_palette = oo;
    with_palette.refine_palette = true;
    for (size_t i = 0; i < 16; i += 2) with_palette.frozen_colors[i] = true;
    HAM6Frame c = base.frame;
    const HAM6OptimizerResult rc = optimize_ham6(c, targets, importance, with_palette);
    check(rc.after <= rc.before, "J goes down with the palette step too");
    bool frozen_same = true;
    for (size_t i = 0; i < 16; i += 2)
        if (!(c.palette.colors[i] == base.frame.palette.colors[i])) frozen_same = false;
    check(frozen_same, "frozen palette entries stay");
    HAM6OptimizerOptions with_palette_none = with_palette;
    with_palette_none.passes = 0;
    HAM6Frame c_copy = c;
    const HAM6OptimizerResult cf = optimize_ham6(c_copy, targets, importance, with_palette_none);
    check(std::fabs(cf.before - rc.after) <= 1e-4 * cf.before, "the books are right with the palette step as well");

    // Through the pipeline: off by default, and on it lowers the mean error of a sharp look.
    ConversionOptions on = o;
    on.ham6_optimize_passes = 2;
    on.ham6_repair_candidates = 2;
    const PreviewResult opt = pipeline.preview(kInput, on);
    check(opt.success && base.frame.pixel_codes == pipeline.preview(kInput, o).frame.pixel_codes, "without ham6_optimize_passes the frame is the encoder's");
    check(opt.success && opt.mean_oklab_error < base.mean_oklab_error, "the pipeline option lowers the mean error (" + std::to_string(opt.mean_oklab_error) + " < " + std::to_string(base.mean_oklab_error) + ")");

    if (g_failures) {
        std::printf("%d check(s) failed\n", g_failures);
        return 1;
    }
    std::printf("all HAM6 optimiser checks passed\n");
    return 0;
}
