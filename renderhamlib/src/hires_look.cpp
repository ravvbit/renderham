// SPDX-License-Identifier: MIT
// Copyright (c) 2026 rawbit (@ravvbit). AI-generated with Claude (Anthropic) under human direction; see README.md.
#include "aic/hires_look.hpp"

#include <cmath>

namespace aic {

const std::vector<HiresLookInfo>& hires_looks() {
    // "sharp" must stay equal to the defaults of ConversionOptions (hires_blur_sigma, hires_detail);
    // tests/test_hires.cpp checks it. The other two: see docs/hires-multicolor.md ("The look").
    static const std::vector<HiresLookInfo> looks = {
        {"sharp", "Sharp", kHiresLookSharp, 0.5f, 2.0f},
        {"flat", "Flat panel", kHiresLookFlatPanel, 0.5f, 0.3f},
        {"crt", "CRT", kHiresLookCrt, 1.0f, 0.3f},
    };
    return looks;
}

const HiresLookInfo* find_hires_look(const std::string& key) {
    for (const HiresLookInfo& l : hires_looks())
        if (key == l.key) return &l;
    return nullptr;
}

HiresLookValues hires_look_values(float look) {
    const std::vector<HiresLookInfo>& looks = hires_looks();
    if (!(look > looks.front().look)) return {looks.front().blur_sigma, looks.front().detail};  // also NaN
    if (look >= looks.back().look) return {looks.back().blur_sigma, looks.back().detail};
    for (size_t i = 1; i < looks.size(); ++i) {
        const HiresLookInfo& a = looks[i - 1];
        const HiresLookInfo& b = looks[i];
        if (look > b.look) continue;
        if (look == b.look) return {b.blur_sigma, b.detail};
        const float t = (look - a.look) / (b.look - a.look);
        HiresLookValues v;
        v.blur_sigma = a.blur_sigma + (b.blur_sigma - a.blur_sigma) * t;
        // equal weights stay exactly equal (the exp/log round trip would add noise in the last bit)
        v.detail = a.detail == b.detail ? a.detail : std::exp(std::log(a.detail) * (1.f - t) + std::log(b.detail) * t);
        return v;
    }
    return {looks.back().blur_sigma, looks.back().detail};
}

}  // namespace aic
