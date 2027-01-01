// SPDX-License-Identifier: MIT
// Copyright (c) 2026 rawbit (@ravvbit). AI-generated with Claude (Anthropic) under human direction; see README.md.
// HAM6 must stay what it was. The hires modes share the pipeline, the ditherers and
// the user interface with HAM6, and whoever adds to them must not change one bit of a HAM6 picture.
//
// Two layers:
//  1. A platform-independent promise: the settings of the hires modes (ConversionOptions::hires_*,
//     the profile's optimiser rounds) do nothing to a HAM6 conversion, and a conversion is repeatable.
//  2. Fixed fingerprints of the IFF files of 14 conversions (different ditherers, strengths, profiles, lookahead,
//     colour focus, sizes, crop, quantizer, anchor, ...), made by the library of `main` before the hires modes
//     existed (FNV-1a of the bytes of each file). They are only checked when RENDERHAM_HAM6_FINGERPRINTS is set in
//     the environment, and only on Linux x86-64: a float result differs in the last bit from one compiler or C
//     library to the next (the fingerprints hold on Ubuntu and Debian with GCC 11 to 13, and do not on Fedora and
//     Arch with their newer toolchains, where the test failed although layer 1 passed), and a different pixel
//     somewhere would fail the test without HAM6 having changed. A test that breaks for the people who package
//     the program is worse than none, so it is a check for whoever touches the pipeline:
//         RENDERHAM_HAM6_FINGERPRINTS=1 ctest -R ham6_unchanged --output-on-failure
//     The CI job "check" (ubuntu-24.04) sets it, so a change of HAM6 output there turns the build red.
//
// To make the fingerprints again (from a checkout of main, which has no hires_* fields: the test then leaves
// layer 1 out): RENDERHAM_PRINT_HASHES=1 ./test_ham6_unchanged
#include <cstdint>
#include <cstdio>
#include <cstdlib>
#include <filesystem>
#include <fstream>
#include <functional>
#include <iterator>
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

const std::string kInput = std::string(RENDERHAM_TESTDATA) + "/test_input.png";       // 640x400
const std::string kStress = std::string(RENDERHAM_TESTDATA) + "/center_stress.png";  // 640x512

uint64_t fnv1a(const std::vector<uint8_t>& bytes) {
    uint64_t h = 1469598103934665603ull;
    for (uint8_t b : bytes) {
        h ^= b;
        h *= 1099511628211ull;
    }
    return h;
}

std::vector<uint8_t> read_file(const std::string& path) {
    std::ifstream in(path, std::ios::binary);
    return std::vector<uint8_t>(std::istreambuf_iterator<char>(in), std::istreambuf_iterator<char>());
}

struct Case {
    const char* name;
    const char* input;  // kInput or kStress
    std::function<void(ConversionOptions&)> set;
    uint64_t hash;  // made by main; 0 = not filled in yet
};

std::vector<Case> cases() {
    auto crop = [](const char* text) {
        std::string err;
        return parse_crop_spec(text, &err);
    };
    return {
        {"default", kInput.c_str(), [](ConversionOptions&) {}, 0x533c1f9a091738f8ull},
        {"atkinson", kStress.c_str(), [](ConversionOptions& o) { o.ditherer_name = "atkinson"; }, 0xc310fd46264c51e0ull},
        {"bayer 60 %", kInput.c_str(), [](ConversionOptions& o) { o.ditherer_name = "bayer"; o.dither_strength = 0.6f; }, 0x4d6206ffda7d916eull},
        {"blue-noise", kInput.c_str(), [](ConversionOptions& o) { o.ditherer_name = "blue-noise"; }, 0x52b94b6f1e015302ull},
        {"jarvis 40 %", kStress.c_str(), [](ConversionOptions& o) { o.ditherer_name = "jarvis-judice-ninke"; o.dither_strength = 0.4f; }, 0x60533df0cf3fae9dull},
        {"no dither", kInput.c_str(), [](ConversionOptions& o) { o.ditherer_name = "none"; }, 0xb5712c1ec22be602ull},
        {"profile best", kInput.c_str(), [](ConversionOptions& o) { apply_quality_profile(quality_profile(QualityProfile::Best), &o); }, 0xd7d9cadbba27f091ull},
        {"lookahead 3", kStress.c_str(), [](ConversionOptions& o) { o.lookahead = 3; }, 0x8d3d06d6f95bced6ull},
        {"focus center, chroma 0.6", kInput.c_str(), [](ConversionOptions& o) { o.importance_name = "center"; o.chroma_weight = 0.6f; }, 0xdb563a5ec9bf4519ull},
        {"320x512 fill", kStress.c_str(), [](ConversionOptions& o) { o.target_height = 512; o.fit_mode = FitMode::Fill; }, 0x98b5f8e964c9e3a3ull},
        {"crop 60 %", kInput.c_str(), [crop](ConversionOptions& o) { o.crop = crop("60%x60%+10%+10%"); o.fit_mode = FitMode::Fill; }, 0xf86c068e92edac47ull},
        {"median-cut", kInput.c_str(), [](ConversionOptions& o) { o.quantizer_name = "median-cut"; }, 0xe6ba0b8d052186a3ull},
        {"anchor, bayer, line start", kStress.c_str(), [](ConversionOptions& o) { o.anchor_dither_to_source = true; o.ditherer_name = "bayer"; o.line_start_modify = true; }, 0x22690c725db0cf87ull},
        {"colour correction, no compression", kInput.c_str(), [](ConversionOptions& o) {
             o.color_correction.gamma = 1.3f;
             o.color_correction.saturation = 1.2f;
             o.compress = false;
         }, 0x67af937b2881b946ull},
    };
}

// The IFF of one conversion; empty on failure.
std::vector<uint8_t> convert_case(const Case& c, const std::function<void(ConversionOptions&)>& extra) {
    ConversionOptions o;
    c.set(o);
    if (extra) extra(o);
    const std::string out = std::string(RENDERHAM_TMPDIR) + "/ham6_unchanged.iff";
    std::error_code ec;
    std::filesystem::remove(out, ec);
    ConversionPipeline pipeline;
    const ConversionResult r = pipeline.convert(c.input, out, o);
    if (!r.success) {
        std::printf("    conversion failed: %s\n", r.error_message.c_str());
        return {};
    }
    std::vector<uint8_t> bytes = read_file(out);
    std::filesystem::remove(out, ec);
    return bytes;
}

}  // namespace

int main() {
    const bool print = std::getenv("RENDERHAM_PRINT_HASHES") != nullptr;
    const std::vector<Case> all = cases();

    if (print) {
        for (const Case& c : all) std::printf("%-36s 0x%016llxull\n", c.name, static_cast<unsigned long long>(fnv1a(convert_case(c, nullptr))));
        return 0;
    }

    std::printf("HAM6 conversions\n");
    for (const Case& c : all) {
        const std::vector<uint8_t> a = convert_case(c, nullptr);
        check(!a.empty() && a == convert_case(c, nullptr), std::string(c.name) + ": the same settings make the same file twice");
#ifdef RENDERHAM_HAS_HIRES
        // Everything that only the hires modes read: the result of a HAM6 conversion does not move.
        const std::vector<uint8_t> b = convert_case(c, [](ConversionOptions& o) {
            o.hires_optimize_passes = 0;
            o.hires_blur_sigma = 3.f;
            o.hires_detail = 0.05f;
            o.hires_sprites = false;
        });
        check(!a.empty() && a == b, std::string(c.name) + ": the hires settings do not change a HAM6 file");
#endif
    }

#if defined(__linux__) && defined(__x86_64__)
    if (std::getenv("RENDERHAM_HAM6_FINGERPRINTS") == nullptr) {
        std::printf("fingerprints (made by main): not checked (set RENDERHAM_HAM6_FINGERPRINTS=1 to check them; they hold on Ubuntu and Debian)\n");
    } else {
        std::printf("fingerprints (made by main)\n");
        for (const Case& c : all) {
            const uint64_t h = fnv1a(convert_case(c, nullptr));
            char want[32], got[32];
            std::snprintf(want, sizeof want, "0x%016llx", static_cast<unsigned long long>(c.hash));
            std::snprintf(got, sizeof got, "0x%016llx", static_cast<unsigned long long>(h));
            check(c.hash != 0 && h == c.hash, std::string(c.name) + ": the file is the one main makes (" + got + (h == c.hash ? "" : ", expected ") + (h == c.hash ? "" : want) + ")");
        }
    }
#else
    std::printf("fingerprints (made by main): not checked on this platform (Linux x86-64 only: a float result may differ in its last bit elsewhere)\n");
#endif

    if (g_failures) {
        std::printf("%d check(s) failed\n", g_failures);
        return 1;
    }
    std::printf("all HAM6 checks passed\n");
    return 0;
}
