// SPDX-License-Identifier: MIT
// Copyright (c) 2026 rawbit (@ravvbit). AI-generated with Claude (Anthropic) under human direction; see README.md.
// Tests for the experimental hires modes (aic/hires_frame.hpp, aic/hires_encoder.hpp,
// DisplayMode::HiresMulticolor and DisplayMode::DynamicHires).
//
// What must hold whatever the picture looks like:
//  * the frame is what the hardware can show: every pixel names one of the line's colours, all
//    colour values are 12-bit, register 0 is the same background colour in every line (multicolor;
//    in Dynamic HiRes all 16 are free), and a 4-bitplane line has at most 16 colours;
//  * decode_hires shows exactly the colour each pixel names, hires_stats counts them right;
//  * the encoder is deterministic, can be cancelled, and reproduces a flat picture closely;
//  * a picture that needs more than 16 colours in total is shown with more than 16 in the picture,
//    which is the point of the mode (per line palettes);
//  * Dynamic HiRes (register 0 free) is no worse than the multicolor encoder on the same picture;
//  * the pipeline and the command line accept the modes with a width of 640 only, and cannot save them yet.
#include <cmath>
#include <cstdio>
#include <cstdlib>
#include <filesystem>
#include <set>
#include <string>

#include "aic/aic.hpp"

using namespace aic;

namespace {

int g_failures = 0;

void check(bool ok, const std::string& what) {
    std::printf("  %s  %s\n", ok ? "OK  " : "FAIL", what.c_str());
    if (!ok) ++g_failures;
}

// A picture with a different colour scheme in every band of 8 lines: far more than 16 colours
// in the whole picture, but few in each line - the case per-line palettes are made for.
Image banded_picture(int width, int height) {
    Image img(width, height);
    for (int y = 0; y < height; ++y) {
        const int band = y / 8;
        const float hue = std::fmod(band * 0.137f, 1.0f);
        for (int x = 0; x < width; ++x) {
            const float t = static_cast<float>(x) / width;
            img.at(x, y) = RGBf{0.2f + 0.7f * std::fabs(std::sin(6.2832f * (hue + t * 0.25f))),
                                0.2f + 0.7f * std::fabs(std::sin(6.2832f * (hue + 0.33f + t * 0.25f))),
                                0.2f + 0.7f * std::fabs(std::sin(6.2832f * (hue + 0.66f + t * 0.25f)))};
        }
    }
    return img;
}

Image flat_picture(int width, int height, RGBf c) {
    Image img(width, height);
    for (int y = 0; y < height; ++y)
        for (int x = 0; x < width; ++x) img.at(x, y) = c;
    return img;
}

HiresFrame encode(const Image& img, const char* ditherer = "floyd-steinberg",
                  std::function<bool(float)> progress = nullptr, bool common_background = true) {
    auto diffuser = Registry<IErrorDiffuser>::instance().create(ditherer);
    HiresEncoderOptions o;
    o.progress = std::move(progress);
    o.common_background = common_background;
    return HiresEncoder(*diffuser, o).encode(img);
}

void test_decode_and_stats() {
    std::printf("decode and statistics\n");
    HiresFrame f;
    f.width = 4;
    f.height = 2;
    f.background = AmigaColor{1, 2, 3};
    f.lines.resize(2);
    f.lines[0].colors[0] = f.background;
    f.lines[0].colors[1] = AmigaColor{15, 0, 0};
    f.lines[0].colors[2] = AmigaColor{0, 15, 0};
    f.lines[1].colors[0] = f.background;
    f.lines[1].colors[1] = AmigaColor{0, 0, 15};
    f.pixels = {0, 1, 2, 1, /* line 1: */ 0, 0, 1, 1};
    const Image img = decode_hires(f);
    check(img.width() == 4 && img.height() == 2, "decoded size");
    check(img.at(1, 0).r == 1.f && img.at(1, 0).g == 0.f, "pixel (1,0) is the line's colour 1, red");
    check(img.at(2, 0).g == 1.f && img.at(2, 0).r == 0.f, "pixel (2,0) is the line's colour 2, green");
    check(img.at(2, 1).b == 1.f && img.at(2, 1).r == 0.f, "the same index means another colour in the next line");
    check(img.at(0, 1).r == AmigaColor{1, 2, 3}.to_srgb().r, "colour 0 is the background");

    const HiresStats s = hires_stats(f);
    check(s.max_colors_per_line == 3, "most colours in a line: 3 (background, red, green)");
    check(std::fabs(s.mean_colors_per_line - 2.5) < 1e-9, "mean colours per line: 2.5");
    check(s.colors_in_picture == 4, "colours in the picture: 4 (background, red, green, blue)");
}

void test_encoder_invariants() {
    std::printf("encoder invariants\n");
    const Image img = banded_picture(640, 96);
    const HiresFrame f = encode(img);
    check(f.width == 640 && f.height == 96 && f.lines.size() == 96 && f.pixels.size() == 640u * 96u, "frame sizes");

    bool index_ok = true, bg_ok = true, depth_ok = true, mode_ok = true;
    for (int y = 0; y < f.height; ++y) {
        const HiresLine& line = f.lines[static_cast<size_t>(y)];
        if (line.mode != HiresLineMode::Planes4) mode_ok = false;
        if (!(line.colors[0] == f.background)) bg_ok = false;
        for (int c = 0; c < 32; ++c) {
            const AmigaColor& a = line.colors[static_cast<size_t>(c)];
            if (a.r4 > 15 || a.g4 > 15 || a.b4 > 15) depth_ok = false;
        }
        for (int x = 0; x < f.width; ++x)
            if (f.pixels[static_cast<size_t>(y) * f.width + x] >= 16) index_ok = false;
    }
    check(mode_ok, "all lines are 4-bitplane lines (the only kind produced so far)");
    check(index_ok, "every pixel names one of the 16 registers");
    check(bg_ok, "register 0 is the background colour in every line");
    check(depth_ok, "all colour values are 12-bit");

    const HiresStats s = hires_stats(f);
    check(s.max_colors_per_line <= 16, "no line shows more than 16 colours (" + std::to_string(s.max_colors_per_line) + ")");
    check(s.colors_in_picture > 16, "per-line palettes give more than 16 colours in the picture (" +
                                        std::to_string(s.colors_in_picture) + ")");

    // The decoded picture must be what the pixel indices say, and not far from the original.
    const Image decoded = decode_hires(f);
    double sum = 0.0;
    for (int y = 0; y < f.height; ++y)
        for (int x = 0; x < f.width; ++x)
            sum += std::sqrt(distance2(srgb_to_oklab(img.at(x, y)), srgb_to_oklab(decoded.at(x, y))));
    const double mean = sum / (f.width * f.height);
    check(mean < 0.06, "mean OKLab error of the banded picture is small (" + std::to_string(mean) + ")");
    check(f.common_background, "the multicolor frame says register 0 is common");

    const HiresFrame g = encode(img);
    check(g.pixels == f.pixels, "the same picture gives the same result twice");
}

double mean_error(const Image& original, const HiresFrame& f) {
    const Image decoded = decode_hires(f);
    double sum = 0.0;
    for (int y = 0; y < f.height; ++y)
        for (int x = 0; x < f.width; ++x)
            sum += std::sqrt(distance2(srgb_to_oklab(original.at(x, y)), srgb_to_oklab(decoded.at(x, y))));
    return sum / (f.width * f.height);
}

void test_dynamic_hires() {
    std::printf("dynamic hires (register 0 free)\n");
    const Image img = banded_picture(640, 96);
    const HiresFrame d = encode(img, "floyd-steinberg", nullptr, /*common_background=*/false);
    const HiresFrame m = encode(img);
    check(!d.common_background, "the frame says register 0 is not common");

    bool index_ok = true, depth_ok = true, mode_ok = true;
    std::set<int> register0;
    for (int y = 0; y < d.height; ++y) {
        const HiresLine& line = d.lines[static_cast<size_t>(y)];
        if (line.mode != HiresLineMode::Planes4) mode_ok = false;
        const AmigaColor& c0 = line.colors[0];
        register0.insert(c0.r4 * 256 + c0.g4 * 16 + c0.b4);
        for (int c = 0; c < 32; ++c) {
            const AmigaColor& a = line.colors[static_cast<size_t>(c)];
            if (a.r4 > 15 || a.g4 > 15 || a.b4 > 15) depth_ok = false;
        }
        for (int x = 0; x < d.width; ++x)
            if (d.pixels[static_cast<size_t>(y) * d.width + x] >= 16) index_ok = false;
    }
    check(mode_ok && index_ok && depth_ok, "4-bitplane lines, indices below 16, 12-bit colours");
    check(register0.size() > 1, "register 0 changes from line to line (" + std::to_string(register0.size()) + " values)");
    const HiresStats s = hires_stats(d);
    check(s.max_colors_per_line <= 16, "no line shows more than 16 colours (" + std::to_string(s.max_colors_per_line) + ")");
    check(s.colors_in_picture > 16, "more than 16 colours in the picture (" + std::to_string(s.colors_in_picture) + ")");

    const double ed = mean_error(img, d), em = mean_error(img, m);
    check(ed < 0.06, "mean OKLab error is small (" + std::to_string(ed) + ")");
    check(ed <= em * 1.02, "no worse than with a common register 0 (" + std::to_string(ed) + " against " + std::to_string(em) + ")");

    const HiresFrame again = encode(img, "floyd-steinberg", nullptr, false);
    check(again.pixels == d.pixels, "the same picture gives the same result twice");

    const RGBf c{0.8f, 0.3f, 0.5f};
    const Image flat = flat_picture(640, 32, c);
    check(mean_error(flat, encode(flat, "floyd-steinberg", nullptr, false)) < 0.03, "a flat picture is reproduced closely");
}

void test_flat_and_cancel() {
    std::printf("flat picture, ditherers, cancel\n");
    const RGBf c{0.8f, 0.3f, 0.5f};
    const Image img = flat_picture(640, 32, c);
    const HiresFrame f = encode(img);
    const Image decoded = decode_hires(f);
    double worst = 0.0;
    for (int y = 0; y < f.height; ++y)
        for (int x = 0; x < f.width; ++x)
            worst = std::max(worst, static_cast<double>(std::sqrt(distance2(srgb_to_oklab(c), srgb_to_oklab(decoded.at(x, y))))));
    check(worst < 0.06, "a flat picture is reproduced closely, even pixel by pixel (worst " + std::to_string(worst) + ")");

    for (const char* name : {"none", "bayer", "atkinson", "sierra-lite"}) {
        if (!Registry<IErrorDiffuser>::instance().contains(name)) continue;
        const HiresFrame h = encode(banded_picture(640, 32), name);
        check(hires_stats(h).max_colors_per_line <= 16, std::string("ditherer ") + name + ": at most 16 colours per line");
    }

    bool cancelled = false;
    try {
        encode(img, "floyd-steinberg", [](float fraction) { return fraction < 0.25f; });
    } catch (const OperationCancelled&) {
        cancelled = true;
    }
    check(cancelled, "the progress callback can stop the conversion");
}

void test_pipeline() {
    std::printf("pipeline\n");
    const Image src = banded_picture(640, 64);
    ConversionPipeline pipeline;
    ConversionOptions o;
    o.display_mode = DisplayMode::HiresMulticolor;
    o.target_width = 640;
    o.target_height = 64;
    o.fit_mode = FitMode::Stretch;
    PreviewResult pv = pipeline.preview_source(src, o);
    check(pv.success, "preview succeeds at width 640");
    check(pv.decoded.width() == 640 && pv.decoded.height() == 64, "decoded size");
    check(pv.hires_frame.lines.size() == 64 && pv.frame.pixel_codes.empty(), "a HiresFrame, no HAM6 frame");
    check(pv.hires_stats.max_colors_per_line <= 16 && pv.hires_stats.colors_in_picture > 16, "statistics are filled in");
    check(pv.mean_oklab_error > 0.0 && pv.mean_oklab_error < 0.06, "mean error reported");

    ConversionOptions bad = o;
    bad.target_width = 320;
    check(!validate_options(bad).empty(), "width 320 is rejected");
    bad = o;
    bad.target_height = 1024;
    check(!validate_options(bad).empty(), "height 1024 is rejected");
    ConversionOptions dyn = o;
    dyn.display_mode = DisplayMode::DynamicHires;
    PreviewResult dv = pipeline.preview_source(src, dyn);
    check(dv.success && !dv.hires_frame.common_background, "Dynamic HiRes: preview succeeds, register 0 not common");
    check(dv.hires_stats.max_colors_per_line <= 16 && dv.decoded.width() == 640, "Dynamic HiRes: statistics and size");
    dyn.target_width = 320;
    check(!validate_options(dyn).empty(), "Dynamic HiRes: width 320 is rejected");
    check(pv.hires_frame.common_background, "multicolor: register 0 common");
    ConversionOptions ham = o;
    ham.display_mode = DisplayMode::Ham6;
    ham.target_width = 320;
    check(validate_options(ham).empty(), "the same size is fine in HAM6 mode");

    ConversionOptions cancel = o;
    cancel.progress = [](float f) { return f < 0.2f; };
    PreviewResult cv = pipeline.preview_source(src, cancel);
    check(!cv.success && cv.cancelled, "cancel gives PreviewResult::cancelled");

    const std::string src_png = std::string(RENDERHAM_TMPDIR) + "/hires_src.png";
    const std::string out_iff = std::string(RENDERHAM_TMPDIR) + "/hires_out.iff";
    std::filesystem::remove(out_iff);
    src.save_png(src_png);
    ConversionResult cr = pipeline.convert(src_png, out_iff, o);
    check(!cr.success && cr.error_message.find("cannot be saved") != std::string::npos, "convert() says it cannot save yet");
    check(!std::filesystem::exists(out_iff), "and writes no file");
    ConversionOptions dyn_save = o;
    dyn_save.display_mode = DisplayMode::DynamicHires;
    ConversionResult dr = pipeline.convert(src_png, out_iff, dyn_save);
    check(!dr.success && dr.error_message.find("cannot be saved") != std::string::npos && !std::filesystem::exists(out_iff),
          "convert() refuses Dynamic HiRes too");
}

int run(const std::string& args, std::string* output) {
    std::string cmd = std::string("\"") + RENDERHAM_CLI + "\" " + args + " 2>&1";
#ifdef _WIN32
    // _popen() runs "cmd.exe /c <cmd>", and cmd.exe strips the first and the last quote of a line
    // that has several quoted parts; an extra pair around the whole command keeps them.
    cmd = "\"" + cmd + "\"";
    FILE* p = _popen(cmd.c_str(), "r");
#else
    FILE* p = popen(cmd.c_str(), "r");
#endif
    if (!p) return -1;
    char buf[512];
    output->clear();
    while (std::fgets(buf, sizeof buf, p)) *output += buf;
#ifdef _WIN32
    return _pclose(p);
#else
    return (pclose(p) >> 8) & 0xff;
#endif
}

void test_cli() {
    std::printf("command line\n");
    const std::string in = std::string(RENDERHAM_TMPDIR) + "/hires_src.png";
    const std::string preview = std::string(RENDERHAM_TMPDIR) + "/hires_preview.png";
    std::filesystem::remove(preview);
    std::string out;
    int rc = run("--mode hires-multicolor -i \"" + in + "\" --preview \"" + preview + "\" --height 64 --fit stretch", &out);
    check(rc == 0 && out.find("colors per line") != std::string::npos, "--mode hires-multicolor with --preview works");
    check(std::filesystem::exists(preview), "the preview file exists");
    auto img = Image::load(preview);
    check(img && img->width() == 640 && img->height() == 64, "the preview is 640x64");

    rc = run("--mode hires-multicolor -i \"" + in + "\"", &out);
    check(rc == 1 && out.find("--preview") != std::string::npos, "without --preview it refuses");
    rc = run("--mode hires-multicolor -i \"" + in + "\" -o \"" + std::string(RENDERHAM_TMPDIR) + "/x.iff\" --preview \"" + preview + "\"", &out);
    check(rc == 1 && out.find("cannot save") != std::string::npos, "with --output it refuses");
    rc = run("--mode hires-multicolor -i \"" + in + "\" --preview \"" + preview + "\" --width 320", &out);
    check(rc == 1 && out.find("640") != std::string::npos, "--width 320 is refused with the reason");
    rc = run("--mode nonsense -i \"" + in + "\" -o x.iff", &out);
    check(rc == 1 && out.find("unknown --mode") != std::string::npos && out.find("dynamic-hires") != std::string::npos,
          "an unknown mode is refused and the modes are named");

    std::filesystem::remove(preview);
    rc = run("--mode dynamic-hires -i \"" + in + "\" --preview \"" + preview + "\" --height 64 --fit stretch", &out);
    check(rc == 0 && out.find("(dynamic-hires,") != std::string::npos && std::filesystem::exists(preview),
          "--mode dynamic-hires with --preview works");
    rc = run("--mode dynamic-hires -i \"" + in + "\"", &out);
    check(rc == 1 && out.find("--preview") != std::string::npos, "dynamic-hires without --preview refuses");
    rc = run("--mode dynamic-hires -i \"" + in + "\" -o \"" + std::string(RENDERHAM_TMPDIR) + "/x.iff\" --preview \"" + preview + "\"", &out);
    check(rc == 1 && out.find("cannot save") != std::string::npos, "dynamic-hires with --output refuses");
}

}  // namespace

int main() {
    test_decode_and_stats();
    test_encoder_invariants();
    test_dynamic_hires();
    test_flat_and_cancel();
    test_pipeline();
    test_cli();
    if (g_failures) {
        std::printf("%d check(s) failed\n", g_failures);
        return 1;
    }
    std::printf("all hires checks passed\n");
    return 0;
}
