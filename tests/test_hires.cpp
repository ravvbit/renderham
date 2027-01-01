// SPDX-License-Identifier: MIT
// Copyright (c) 2026-2027 rawbit (@ravvbit). AI-generated with Claude (Anthropic) under human direction; see README.md.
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
//  * hires multicolor may use 3-bitplane lines with a register reloaded every 32 pixels: every frame
//    it makes passes hires_frame_problems() (what the hardware could not do), a picture of 20 colour
//    bars shows more than 16 colours in a line, and the slot offsets follow the raster line;
//  * sprites (level 3): the band layout (8 raster lines, 16 image lines interlaced, the last raster line
//    free), hires_frame_problems() knows every rule, the encoder's frames pass it, sprite pixels are
//    low-resolution pairs inside the windows, and a picture with many colours per line gets better;
//  * the optimiser: it lowers its objective, leaves the structure of the frame (modes, reloads, windows) as it
//    is, and the frame stays valid; palettes stay as they were when they must (strict PCHG, no colour
//    refinement); deterministic; cancelling works;
//  * Dynamic HiRes is saved as an IFF ILBM with a PCHG chunk, and a parser written here from the
//    specification (not from the writer) reads back exactly the picture that was encoded, with
//    and without ByteRun1 and with and without interlace;
//  * the pipeline and the command line accept the modes with a width of 640 only, and both modes
//    can be saved; a saved hires multicolor file reads back as the frame that was previewed.
#include <algorithm>
#include <array>
#include <cmath>
#include <cstdio>
#include <cstdlib>
#include <filesystem>
#include <system_error>
#include <fstream>
#include <functional>
#include <cstring>
#include <iterator>
#include <set>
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

// 20 bars of 32 pixels, each a different colour of the 12-bit palette: more than the 16 colours a
// line can have, but never more than 2 bars in a 32-pixel slot.
Image bars_picture(int width, int height) {
    Image img(width, height);
    for (int y = 0; y < height; ++y)
        for (int x = 0; x < width; ++x) {
            const int k = (x / 32) % 20;
            // k and k + 16 must differ, or the picture would have only 16 colours
            const AmigaColor c{static_cast<uint8_t>(k % 16), static_cast<uint8_t>((k / 16) * 8 + 3),
                               static_cast<uint8_t>((k * 5 + 1) % 16)};
            img.at(x, y) = c.to_srgb();
        }
    return img;
}

HiresFrame encode_planes3(const Image& img, bool lace = false, const char* ditherer = "floyd-steinberg") {
    auto diffuser = Registry<IErrorDiffuser>::instance().create(ditherer);
    HiresEncoderOptions o;
    o.common_background = true;
    o.allow_planes3 = true;
    o.lace = lace;
    return HiresEncoder(*diffuser, o).encode(img);
}

HiresFrame encode_limited(const Image& img, int max_changes, int line_group, bool common_background = false) {
    auto diffuser = Registry<IErrorDiffuser>::instance().create("floyd-steinberg");
    HiresEncoderOptions o;
    o.common_background = common_background;
    o.max_changes_per_line = max_changes;
    o.line_group = line_group;
    return HiresEncoder(*diffuser, o).encode(img);
}

// How many registers differ between line y and the line above it.
int register_changes(const HiresFrame& f, int y) {
    int n = 0;
    for (int c = 0; c < 16; ++c)
        if (!(f.lines[static_cast<size_t>(y)].colors[static_cast<size_t>(c)] == f.lines[static_cast<size_t>(y - 1)].colors[static_cast<size_t>(c)])) ++n;
    return n;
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

// ---- A reader for what write_hires_pchg_ilbm() produces, written from the PCHG specification
// (PCHG.guide) and the IFF ILBM format, so that it does not share the writer's mistakes.

uint32_t be32(const std::vector<uint8_t>& b, size_t o) {
    return static_cast<uint32_t>(b[o]) << 24 | static_cast<uint32_t>(b[o + 1]) << 16 | static_cast<uint32_t>(b[o + 2]) << 8 | b[o + 3];
}
uint16_t be16(const std::vector<uint8_t>& b, size_t o) { return static_cast<uint16_t>(b[o] << 8 | b[o + 1]); }

// Removes a file; never throws (on Windows, remove() of a file that is still open is an error, which must not end the test).
void remove_file(const std::string& path) {
    std::error_code ec;
    std::filesystem::remove(path, ec);
}

struct ParsedIlbm {
    bool ok = false;
    std::string why;
    int width = 0, height = 0, planes = 0, compression = -1;
    uint32_t camg = 0;
    std::vector<std::array<uint8_t, 3>> cmap;  // 8-bit values as stored
    bool has_pchg = false;
    std::vector<uint8_t> pchg, body;
    std::vector<std::vector<AmigaColor>> palettes;  // per line, after applying CMAP and PCHG
    std::vector<uint8_t> indices;                   // per pixel
    // header fields of PCHG as stored
    int p_compression = -1, p_flags = -1, p_start = 0, p_lines = 0, p_changed = 0, p_min = 0, p_max = 0, p_maxchg = 0;
    uint32_t p_total = 0;
    int parsed_changed = 0, parsed_max = 0, parsed_total = 0;
    std::vector<int> change_lines;  // the lines that have changes in PCHG
};

ParsedIlbm parse_ilbm(const std::string& path) {
    ParsedIlbm r;
    std::ifstream in(path, std::ios::binary);
    std::vector<uint8_t> f((std::istreambuf_iterator<char>(in)), std::istreambuf_iterator<char>());
    if (f.size() < 12 || std::string(f.begin(), f.begin() + 4) != "FORM" || std::string(f.begin() + 8, f.begin() + 12) != "ILBM") {
        r.why = "not a FORM ILBM";
        return r;
    }
    if (be32(f, 4) + 8 != f.size()) { r.why = "FORM size does not match the file size"; return r; }
    size_t pos = 12;
    while (pos + 8 <= f.size()) {
        const std::string id(f.begin() + static_cast<long>(pos), f.begin() + static_cast<long>(pos) + 4);
        const size_t size = be32(f, pos + 4);
        const size_t data = pos + 8;
        if (data + size > f.size()) { r.why = "chunk " + id + " runs over the end"; return r; }
        std::vector<uint8_t> d(f.begin() + static_cast<long>(data), f.begin() + static_cast<long>(data + size));
        if (id == "BMHD") {
            r.width = be16(d, 0); r.height = be16(d, 2); r.planes = d[8]; r.compression = d[10];
        } else if (id == "CMAP") {
            for (size_t i = 0; i + 2 < d.size(); i += 3) r.cmap.push_back({d[i], d[i + 1], d[i + 2]});
        } else if (id == "CAMG") {
            r.camg = be32(d, 0);
        } else if (id == "PCHG") {
            r.has_pchg = true;
            r.pchg = d;
        } else if (id == "BODY") {
            r.body = d;
        }
        pos = data + size + (size & 1);
    }
    if (r.width < 1 || r.height < 1 || r.planes != 4 || r.cmap.size() != 16 || r.body.empty()) { r.why = "headers incomplete"; return r; }

    // BODY -> planar bytes
    const int row_bytes = ((r.width + 15) / 16) * 2;
    const size_t want = static_cast<size_t>(row_bytes) * r.planes * r.height;
    std::vector<uint8_t> planar;
    if (r.compression == 0) {
        planar = r.body;
    } else if (r.compression == 1) {
        size_t i = 0;
        while (i < r.body.size() && planar.size() < want) {
            const int n = static_cast<int8_t>(r.body[i++]);
            if (n >= 0) {
                for (int k = 0; k <= n && i < r.body.size(); ++k) planar.push_back(r.body[i++]);
            } else if (n != -128) {
                if (i >= r.body.size()) break;
                planar.insert(planar.end(), static_cast<size_t>(1 - n), r.body[i++]);
            }
        }
    } else {
        r.why = "unknown compression";
        return r;
    }
    if (planar.size() != want) { r.why = "BODY has " + std::to_string(planar.size()) + " bytes, wanted " + std::to_string(want); return r; }
    r.indices.assign(static_cast<size_t>(r.width) * r.height, 0);
    for (int y = 0; y < r.height; ++y)
        for (int p = 0; p < r.planes; ++p) {
            const size_t row = (static_cast<size_t>(y) * r.planes + p) * row_bytes;
            for (int x = 0; x < r.width; ++x)
                if (planar[row + x / 8] & (0x80 >> (x % 8))) r.indices[static_cast<size_t>(y) * r.width + x] |= static_cast<uint8_t>(1 << p);
        }

    // palettes: CMAP is line 0, then the PCHG changes
    std::vector<AmigaColor> current(16);
    for (size_t i = 0; i < 16; ++i)
        current[i] = AmigaColor{static_cast<uint8_t>(r.cmap[i][0] >> 4), static_cast<uint8_t>(r.cmap[i][1] >> 4), static_cast<uint8_t>(r.cmap[i][2] >> 4)};
    std::vector<std::vector<std::pair<int, uint16_t>>> changes(static_cast<size_t>(r.height));
    if (r.has_pchg) {
        const auto& c = r.pchg;
        if (c.size() < 20) { r.why = "PCHG too short"; return r; }
        r.p_compression = be16(c, 0); r.p_flags = be16(c, 2);
        r.p_start = static_cast<int16_t>(be16(c, 4)); r.p_lines = be16(c, 6); r.p_changed = be16(c, 8);
        r.p_min = be16(c, 10); r.p_max = be16(c, 12); r.p_maxchg = be16(c, 14); r.p_total = be32(c, 16);
        if (r.p_compression != 0 || r.p_flags != 1) { r.why = "unexpected PCHG compression or flags"; return r; }
        const size_t mask_longs = static_cast<size_t>((r.p_lines + 31) / 32);
        size_t o = 20 + mask_longs * 4;
        if (o > c.size()) { r.why = "PCHG mask runs over the end"; return r; }
        int set_bits = 0;
        for (int i = 0; i < r.p_lines; ++i) {
            if (!(be32(c, 20 + static_cast<size_t>(i / 32) * 4) & (0x80000000u >> (i % 32)))) continue;
            ++set_bits;
            if (o + 2 > c.size()) { r.why = "PCHG line data runs over the end"; return r; }
            const int n16 = c[o], n32 = c[o + 1];
            o += 2;
            const int line = r.p_start + i;
            if (line < 0 || line >= r.height) { r.why = "PCHG names a line outside the picture"; return r; }
            for (int k = 0; k < n16 + n32; ++k) {
                if (o + 2 > c.size()) { r.why = "PCHG change runs over the end"; return r; }
                const uint16_t w = be16(c, o);
                o += 2;
                const int reg = (w >> 12) + (k >= n16 ? 16 : 0);
                changes[static_cast<size_t>(line)].push_back({reg, static_cast<uint16_t>(w & 0x0fff)});
            }
            r.change_lines.push_back(line);
            r.parsed_max = std::max(r.parsed_max, n16 + n32);
            r.parsed_total += n16 + n32;
        }
        r.parsed_changed = set_bits;
        if (o != c.size()) { r.why = "PCHG has bytes left over"; return r; }
    }
    for (int y = 0; y < r.height; ++y) {
        for (const auto& ch : changes[static_cast<size_t>(y)]) {
            if (ch.first >= 16) { r.why = "a change names register 16 or above"; return r; }
            current[static_cast<size_t>(ch.first)] = AmigaColor{static_cast<uint8_t>(ch.second >> 8 & 15),
                                                                static_cast<uint8_t>(ch.second >> 4 & 15),
                                                                static_cast<uint8_t>(ch.second & 15)};
        }
        r.palettes.push_back(current);
    }
    r.ok = true;
    return r;
}

// Does the parsed file show exactly the colours of the frame, pixel by pixel?
bool same_picture(const ParsedIlbm& p, const HiresFrame& f) {
    if (!p.ok || p.width != f.width || p.height != f.height) return false;
    for (int y = 0; y < f.height; ++y)
        for (int x = 0; x < f.width; ++x) {
            const size_t i = static_cast<size_t>(y) * f.width + x;
            const AmigaColor& a = p.palettes[static_cast<size_t>(y)][p.indices[i]];
            const AmigaColor& b = f.lines[static_cast<size_t>(y)].colors[f.pixels[i]];
            if (!(a == b)) return false;
        }
    return true;
}

void test_pchg_file() {
    std::printf("PCHG file\n");
    const std::string dir = RENDERHAM_TMPDIR;
    const Image img = banded_picture(640, 96);
    const HiresFrame f = encode(img, "floyd-steinberg", nullptr, /*common_background=*/false);

    for (const bool compress : {true, false}) {
        const std::string path = dir + (compress ? "/pchg_rle.iff" : "/pchg_raw.iff");
        IlbmWriteOptions o;
        o.compress = compress;
        std::string err;
        PchgInfo info;
        check(write_hires_pchg_ilbm(f, path, o, &err, &info), std::string("writes the file (") + (compress ? "ByteRun1" : "uncompressed") + ") " + err);
        const ParsedIlbm p = parse_ilbm(path);
        check(p.ok, "the file parses: " + p.why);
        check(p.width == 640 && p.height == 96 && p.planes == 4, "BMHD: 640x96, 4 bitplanes");
        check((p.camg & 0x8000u) != 0 && (p.camg & 0x4u) == 0, "CAMG: HIRES, not LACE");
        check(p.has_pchg, "there is a PCHG chunk");
        check(same_picture(p, f), "CMAP + PCHG + BODY give exactly the encoded picture");
        check(p.p_start == 1 && p.p_lines == 95, "StartLine 1, LineCount 95 (CMAP holds line 0)");
        check(p.p_changed == p.parsed_changed && p.p_changed == info.changed_lines, "ChangedLines is the number of set mask bits");
        check(p.p_maxchg == p.parsed_max && p.p_maxchg == info.max_changes, "MaxChanges is right (" + std::to_string(p.p_maxchg) + ")");
        check(static_cast<int>(p.p_total) == p.parsed_total && p.parsed_total == info.total_changes, "TotalChanges is right (" + std::to_string(p.parsed_total) + ")");
        check(info.odd_laced_line_changes == 0, "no odd-line changes are counted without interlace");
        check(p.p_min >= 0 && p.p_max <= 15 && p.p_min <= p.p_max, "MinReg and MaxReg are in range");
    }

    // changes are only the registers that differ: far fewer than 16 per line, and none where a
    // line repeats the one above
    {
        PchgInfo info;
        std::string err;
        IlbmWriteOptions o;
        write_hires_pchg_ilbm(f, dir + "/pchg_info.iff", o, &err, &info);
        check(info.total_changes < 16 * 95, "only the changed registers are stored (" + std::to_string(info.total_changes) + " of " + std::to_string(16 * 95) + ")");
    }

    // interlaced: every line keeps its own palette, so there are changes on odd lines too
    {
        const std::string path = dir + "/pchg_lace.iff";
        IlbmWriteOptions o;
        o.lace = true;
        PchgInfo info;
        std::string err;
        check(write_hires_pchg_ilbm(f, path, o, &err, &info), "an interlaced picture is written too " + err);
        const ParsedIlbm p = parse_ilbm(path);
        check(p.ok && (p.camg & 0x8000u) != 0 && (p.camg & 0x4u) != 0, "CAMG: HIRES and LACE");
        check(same_picture(p, f), "every line keeps its own palette in the interlaced file");
        check(info.odd_laced_line_changes > 0, "the changes on odd lines are counted (" + std::to_string(info.odd_laced_line_changes) + ")");
    }

    // a picture whose lines all share one palette needs no PCHG chunk at all
    {
        const RGBf c{0.2f, 0.6f, 0.4f};
        HiresFrame flat = encode(flat_picture(640, 16, c), "floyd-steinberg", nullptr, false);
        for (auto& line : flat.lines) line = flat.lines[0];  // identical palettes
        const std::string path = dir + "/pchg_flat.iff";
        PchgInfo info;
        std::string err;
        check(write_hires_pchg_ilbm(flat, path, {}, &err, &info), "a frame without palette changes is written " + err);
        const ParsedIlbm p = parse_ilbm(path);
        check(p.ok && !p.has_pchg && !info.chunk_written && same_picture(p, flat), "no PCHG chunk, and the picture is still right");
    }

    // refusals leave no file
    {
        const std::string path = dir + "/pchg_bad.iff";
        remove_file(path);
        HiresFrame bad = f;
        bad.lines[3].mode = HiresLineMode::Planes3;
        std::string err;
        check(!write_hires_pchg_ilbm(bad, path, {}, &err) && !err.empty() && !std::filesystem::exists(path), "a 3-bitplane line is refused, no file");
    }
}

void test_strict_pchg() {
    std::printf("strict PCHG (change budget, line groups)\n");
    const Image img = banded_picture(640, 96);
    const HiresFrame free_frame = encode(img, "floyd-steinberg", nullptr, false);
    const HiresFrame s1 = encode_limited(img, 7, 1);
    bool within = true, valid = true;
    int worst = 0;
    for (int y = 1; y < s1.height; ++y) {
        const int n = register_changes(s1, y);
        worst = std::max(worst, n);
        if (n > 7) within = false;
    }
    for (int y = 0; y < s1.height; ++y)
        for (int x = 0; x < s1.width; ++x)
            if (s1.pixels[static_cast<size_t>(y) * s1.width + x] >= 16) valid = false;
    check(within, "no line changes more than 7 registers (most: " + std::to_string(worst) + ")");
    check(valid && hires_stats(s1).max_colors_per_line <= 16, "indices below 16, at most 16 colours per line");
    int free_worst = 0;
    for (int y = 1; y < free_frame.height; ++y) free_worst = std::max(free_worst, register_changes(free_frame, y));
    check(free_worst > 7, "the same picture needs more than 7 without the limit (" + std::to_string(free_worst) + ")");
    const double e_free = mean_error(img, free_frame), e_strict = mean_error(img, s1);
    check(e_strict < 0.08, "the error stays small (" + std::to_string(e_strict) + " against " + std::to_string(e_free) + " free)");
    check(encode_limited(img, 7, 1).pixels == s1.pixels, "deterministic");

    // a limit that can never bind (16 registers) costs next to nothing; the colours of the next line
    // start from the colours really on screen, so it is not bit for bit the unlimited result
    const double e16 = mean_error(img, encode_limited(img, 16, 1));
    check(e16 <= e_free * 1.05 + 0.001, "a limit of 16 is as good as none (" + std::to_string(e16) + " against " + std::to_string(e_free) + ")");

    // interlaced: two lines share a palette, so changes happen on even lines only
    const HiresFrame s2 = encode_limited(img, 7, 2);
    bool pairs = true, even_only = true, within2 = true;
    for (int y = 1; y < s2.height; ++y) {
        const int n = register_changes(s2, y);
        if (y % 2 == 1 && n != 0) pairs = false;
        if (y % 2 == 1 && n != 0) even_only = false;
        if (n > 7) within2 = false;
    }
    check(pairs && even_only, "lines 2k and 2k+1 share one palette");
    check(within2, "and no more than 7 registers change between pairs");
    check(mean_error(img, s2) < 0.09, "the error stays small with line pairs (" + std::to_string(mean_error(img, s2)) + ")");

    // an odd number of lines: the last group has one line
    const Image odd = banded_picture(640, 33);
    const HiresFrame so = encode_limited(odd, 7, 2);
    check(so.height == 33 && hires_stats(so).max_colors_per_line <= 16, "an odd number of lines works with line pairs");

    // with a common register 0 (multicolor) it holds too
    const HiresFrame sc = encode_limited(img, 7, 1, /*common_background=*/true);
    bool bg_ok = true;
    for (const HiresLine& line : sc.lines) if (!(line.colors[0] == sc.background)) bg_ok = false;
    check(bg_ok, "register 0 stays the background colour with a change budget");

    // through the file: PCHG's own figures and lines
    const std::string dir = RENDERHAM_TMPDIR;
    for (const bool lace : {false, true}) {
        const HiresFrame f = lace ? s2 : s1;
        IlbmWriteOptions o;
        o.lace = lace;
        PchgInfo info;
        std::string err;
        const std::string path = dir + (lace ? "/strict_lace.iff" : "/strict.iff");
        check(write_hires_pchg_ilbm(f, path, o, &err, &info), std::string("strict file written (") + (lace ? "interlaced" : "not interlaced") + ") " + err);
        const ParsedIlbm p = parse_ilbm(path);
        check(p.ok && same_picture(p, f), "and it shows the encoded picture");
        check(info.max_changes <= kPchgPolicyMaxChanges && p.p_maxchg <= kPchgPolicyMaxChanges, "MaxChanges is within the policy (" + std::to_string(p.p_maxchg) + ")");
        check(info.odd_laced_line_changes == 0, "no changes on odd lines");
        bool even = true;
        if (lace) for (int line : p.change_lines) if (line % 2 != 0) even = false;
        check(even, "every line with changes is even in the interlaced file");
    }
}

// A hand-built Planes3 line: the register state is tracked by hires_frame_problems().
HiresFrame planes3_frame(int slot_offset) {
    HiresFrame f;
    f.width = 640;
    f.height = 1;
    f.common_background = true;
    f.background = AmigaColor{1, 2, 3};
    f.lines.resize(1);
    f.pixels.assign(640, 1);
    HiresLine& line = f.lines[0];
    line.mode = HiresLineMode::Planes3;
    line.slot_offset = slot_offset;
    for (int i = 0; i < 28; ++i) line.colors[static_cast<size_t>(i)] = AmigaColor{static_cast<uint8_t>(i % 16), 0, 0};
    line.colors[0] = f.background;
    return f;
}

bool has_problem(const HiresFrame& f, const std::string& text) {
    for (const std::string& p : hires_frame_problems(f))
        if (p.find(text) != std::string::npos) return true;
    return false;
}

std::string first_problem(const HiresFrame& f) {
    const std::vector<std::string> p = hires_frame_problems(f);
    return p.empty() ? std::string() : ": " + p[0];
}

void test_planes3_validator() {
    std::printf("3-bitplane lines: what the hardware can show\n");
    HiresFrame f = planes3_frame(18);
    check(hires_frame_problems(f).empty(), "a plain 3-bitplane line is fine");
    check(planes3_slot_of(13, 18) == 0 && planes3_slot_of(14, 18) == 1 && planes3_slot_start(1, 18) == 14 &&
              planes3_slot_start(20, 18) == 622 && planes3_slot_start(19, 2) == 606,
          "slot geometry: slot 1 starts at pixel 14 (offset 18), slot 20 at 622, slot 19 at 606 (offset 2)");

    f.lines[0].reload[1] = 3;  // slot 1 rewrites register 3 with value 8
    check(hires_frame_problems(f).empty(), "a reload on its own is fine");
    f.pixels[20] = 8;
    check(hires_frame_problems(f).empty(), "a pixel after the reload may use the new value");
    f.pixels[20] = 3;
    check(has_problem(f, "no register holds"), "the old value of a reloaded register is gone");
    f.pixels[20] = 9;
    check(has_problem(f, "no register holds"), "a value of a later slot is not there yet");
    f.pixels[20] = 1;
    f.pixels[14] = 8;
    check(has_problem(f, "reloaded at this pixel"), "the first pixel of a slot may not use the register that is reloaded");
    f.pixels[14] = 4;
    check(hires_frame_problems(f).empty(), "but it may use another register");
    f.pixels[5] = 8;
    check(has_problem(f, "no register holds"), "a new value is not there before its slot starts");
    f.pixels[5] = 1;

    f.lines[0].reload[1] = 8;
    check(has_problem(f, "reloads register 8"), "only registers 1..7 can be reloaded");
    f.lines[0].reload[1] = 0;
    f.lines[0].reload[20] = 2;
    HiresFrame g = planes3_frame(2);
    g.lines[0].reload[20] = 2;
    check(hires_frame_problems(f).empty() && has_problem(g, "does not exist"), "slot 20 exists with offset 18 but not with offset 2");
    g.lines[0].reload[20] = 0;
    g.lines[0].reload[19] = 2;
    check(hires_frame_problems(g).empty(), "slot 19 exists with offset 2");
    g.lines[0].slot_offset = 5;
    check(has_problem(g, "slot offset"), "the slot offset must be 2 or 18");
    g = planes3_frame(18);
    g.lines[0].colors[0] = AmigaColor{9, 9, 9};
    check(has_problem(g, "background"), "register 0 must be the background colour");

    HiresFrame h;
    h.width = 4; h.height = 1; h.lines.resize(1); h.pixels.assign(4, 0);
    h.pixels[2] = 16;
    check(has_problem(h, "names register 16"), "a 4-bitplane line cannot name register 16");
}

void test_planes3_encoder() {
    std::printf("hires multicolor: 3-bitplane lines\n");
    const Image bars = bars_picture(640, 64);
    const HiresFrame f = encode_planes3(bars);
    const std::vector<std::string> problems = hires_frame_problems(f);
    check(problems.empty(), "the frame is one the hardware could show" + std::string(problems.empty() ? "" : ": " + problems[0]));
    const HiresStats s = hires_stats(f);
    check(s.planes3_lines > 48, "most lines of the bar picture are 3-bitplane lines (" + std::to_string(s.planes3_lines) + " of 64)");
    check(s.max_colors_per_line > 16 && s.max_colors_per_line <= 28, "a line shows more than 16 colours (" + std::to_string(s.max_colors_per_line) + ", at most 28)");
    const double e3 = mean_error(bars, f), e4 = mean_error(bars, encode(bars));
    check(e3 < e4 * 0.7, "and the picture is much closer to the original than with 16 colours (" + std::to_string(e3) + " against " + std::to_string(e4) + ")");

    // slot offsets follow the raster line: lines alternate 2/18, in pairs when interlaced
    bool plain_ok = true, lace_ok = true;
    const HiresFrame fl = encode_planes3(bars, /*lace=*/true);
    for (int y = 0; y < f.height; ++y) {
        if (f.lines[static_cast<size_t>(y)].mode == HiresLineMode::Planes3 && f.lines[static_cast<size_t>(y)].slot_offset != (y % 2 == 0 ? 2 : 18)) plain_ok = false;
        if (fl.lines[static_cast<size_t>(y)].mode == HiresLineMode::Planes3 && fl.lines[static_cast<size_t>(y)].slot_offset != ((y / 2) % 2 == 0 ? 2 : 18)) lace_ok = false;
    }
    check(plain_ok, "without interlace the offset alternates from line to line");
    check(lace_ok && hires_frame_problems(fl).empty(), "with interlace it alternates every second line, and the frame is fine");
    check(encode_planes3(bars).pixels == f.pixels, "deterministic");

    // other pictures: whatever the mix of lines, the frame must be valid
    for (const Image& img : {banded_picture(640, 48), flat_picture(640, 16, RGBf{0.4f, 0.5f, 0.6f})}) {
        const HiresFrame g = encode_planes3(img);
        check(hires_frame_problems(g).empty(), "another picture gives a valid frame, too");
        check(hires_stats(g).max_colors_per_line <= 28, "never more than 28 colours in a line");
    }
    check(hires_stats(encode_planes3(flat_picture(640, 16, RGBf{0.4f, 0.5f, 0.6f}))).planes3_lines == 0, "a flat picture needs no 3-bitplane lines");

    // Dynamic HiRes never produces them, also not for the bar picture
    check(hires_stats(encode(bars, "floyd-steinberg", nullptr, false)).planes3_lines == 0, "Dynamic HiRes makes no 3-bitplane lines");

    // such a frame cannot be saved as PCHG
    const std::string path = std::string(RENDERHAM_TMPDIR) + "/planes3.iff";
    remove_file(path);
    std::string err;
    check(!write_hires_pchg_ilbm(f, path, {}, &err) && !std::filesystem::exists(path), "a frame with 3-bitplane lines is not written as PCHG");

    // through the pipeline
    ConversionPipeline pipeline;
    ConversionOptions o;
    o.display_mode = DisplayMode::HiresMulticolor;
    o.target_width = 640;
    o.target_height = 64;
    o.fit_mode = FitMode::Stretch;
    const PreviewResult pv = pipeline.preview_source(bars, o);
    check(pv.success && pv.hires_stats.planes3_lines > 0 && hires_frame_problems(pv.hires_frame).empty(), "the pipeline preview uses them too, and the frame is valid");
    o.display_mode = DisplayMode::DynamicHires;
    check(pipeline.preview_source(bars, o).hires_stats.planes3_lines == 0, "the Dynamic HiRes preview does not");
}

// 40 cells of 16 pixels per line, 4 lines high, each a colour of its own (a pseudo-random one):
// no line can show them all, and the playfield cannot get them right even with reloads.
Image cells_picture(int width, int height) {
    Image img(width, height);
    for (int y = 0; y < height; ++y)
        for (int x = 0; x < width; ++x) {
            uint32_t h = static_cast<uint32_t>((y / 4) * 1000 + x / 16) * 2654435761u;
            h ^= h >> 15;
            img.at(x, y) = AmigaColor{static_cast<uint8_t>(h & 15), static_cast<uint8_t>((h >> 4) & 15), static_cast<uint8_t>((h >> 8) & 15)}.to_srgb();
        }
    return img;
}

HiresFrame encode_sprites(const Image& img, bool lace = false, bool sprites = true) {
    auto diffuser = Registry<IErrorDiffuser>::instance().create("floyd-steinberg");
    HiresEncoderOptions o;
    o.common_background = true;
    o.allow_planes3 = true;
    o.allow_sprites = sprites;
    o.lace = lace;
    return HiresEncoder(*diffuser, o).encode(img);
}

// A frame by hand: `lines` lines of 640 pixels, no sprite pixels yet, all lines Planes4 with the same palette.
HiresFrame sprite_frame(int lines, bool lace) {
    HiresFrame f;
    f.width = 640;
    f.height = lines;
    f.lace = lace;
    f.common_background = true;
    f.background = AmigaColor{1, 2, 3};
    f.lines.resize(static_cast<size_t>(lines));
    for (HiresLine& l : f.lines)
        for (int c = 0; c < 16; ++c) l.colors[static_cast<size_t>(c)] = c == 0 ? f.background : AmigaColor{static_cast<uint8_t>(c), 0, 0};
    f.pixels.assign(static_cast<size_t>(640) * lines, 0);
    f.sprite_band_lines = sprite_band_lines(lace);
    f.sprite_bands.resize(static_cast<size_t>(lines / f.sprite_band_lines));
    f.sprite_pixels.assign(static_cast<size_t>(640) * lines, 0);
    for (SpriteBand& b : f.sprite_bands) {
        b.x = {{0, 64, 200, 608}};
        for (int v = 1; v <= 15; ++v) b.colors[static_cast<size_t>(v)] = AmigaColor{0, static_cast<uint8_t>(v), static_cast<uint8_t>(15 - v)};
    }
    return f;
}

void set_sprite(HiresFrame& f, int x, int y, int value) {
    f.sprite_pixels[static_cast<size_t>(y) * f.width + x] = f.sprite_pixels[static_cast<size_t>(y) * f.width + x + 1] = static_cast<uint8_t>(value);
}

void test_sprite_validator() {
    std::printf("sprites: what the hardware can show\n");
    // layout
    HiresFrame f = sprite_frame(24, false);  // 3 bands of 8 raster lines
    check(f.sprite_band_lines == 8 && sprite_band_lines(true) == 16, "a band is 8 raster lines, 16 image lines interlaced");
    check(sprite_line_role(f, 6) == SpriteLine::Covered && sprite_line_role(f, 7) == SpriteLine::Free && sprite_line_role(f, 8) == SpriteLine::Covered &&
              sprite_line_role(f, 23) == SpriteLine::Free,
          "without interlace the last line of a band is free");
    HiresFrame fl = sprite_frame(48, true);
    check(sprite_line_role(fl, 13) == SpriteLine::Covered && sprite_line_role(fl, 14) == SpriteLine::Free && sprite_line_role(fl, 15) == SpriteLine::Free &&
              sprite_line_role(fl, 16) == SpriteLine::Covered,
          "interlaced, the last two image lines (one raster line in each field) are free");
    HiresFrame fp = sprite_frame(27, false);
    check(sprite_line_role(fp, 24) == SpriteLine::None && sprite_line_role(fp, 26) == SpriteLine::None && hires_frame_problems(fp).empty(),
          "lines of a band that is not complete have no sprites" + first_problem(fp));
    check(hires_frame_problems(f).empty(), "a frame with sprite bands and no sprite pixel is fine");

    // sprite pixels
    set_sprite(f, 0, 2, 5);
    set_sprite(f, 30, 2, 15);
    set_sprite(f, 64, 6, 1);
    set_sprite(f, 66, 10, 7);
    set_sprite(f, 608, 17, 3);
    check(hires_frame_problems(f).empty(), "sprite pixels inside the windows are fine" + first_problem(f));
    check(hires_pixel_color(f, 0, 2) == f.sprite_bands[0].colors[5] && hires_pixel_color(f, 1, 2) == f.sprite_bands[0].colors[5] &&
              hires_pixel_color(f, 2, 2) == f.lines[2].colors[0] && hires_pixel_color(f, 66, 10) == f.sprite_bands[1].colors[7],
          "a pixel shows the sprite colour of its band where there is a sprite, else the line's colour");
    const Image dec = decode_hires(f);
    check(dec.at(30, 2).r == f.sprite_bands[0].colors[15].to_srgb().r && dec.at(30, 2).g == f.sprite_bands[0].colors[15].to_srgb().g, "decode_hires shows sprite colours");
    check(hires_stats(f).sprite_pixels == 10, "hires_stats counts the sprite pixels (two per sprite pixel)");

    auto problem_with = [&](HiresFrame g, const std::string& text) { return has_problem(g, text); };
    { HiresFrame g = f; set_sprite(g, 40, 3, 4); check(problem_with(g, "outside the sprite windows"), "a sprite pixel needs a window"); }
    { HiresFrame g = f; set_sprite(g, 96, 3, 4); check(problem_with(g, "outside the sprite windows"), "a window is 32 pixels wide"); }
    { HiresFrame g = f; set_sprite(g, 64, 7, 4); check(problem_with(g, "no sprites"), "no sprite pixel in a free line"); }
    { HiresFrame g = f; g.sprite_pixels[static_cast<size_t>(3) * 640 + 71] = 4; check(problem_with(g, "differ"), "a sprite pixel is two HiRes pixels wide"); }
    { HiresFrame g = f; set_sprite(g, 0, 3, 16); check(problem_with(g, "sprite value"), "sprite values go up to 15"); }
    { HiresFrame g = f; g.sprite_bands[0].x[1] = 65; check(problem_with(g, "even"), "a window starts on an even pixel"); }
    { HiresFrame g = f; g.sprite_bands[0].x[3] = 609; check(problem_with(g, "even"), "and inside the picture"); }
    { HiresFrame g = f; g.sprite_bands[0].x[3] = 640 - 30; check(problem_with(g, "inside the picture"), "also at the right edge"); }
    { HiresFrame g = f; g.sprite_bands[0].x[1] = 20; check(problem_with(g, "overlap"), "windows may not overlap"); }
    { HiresFrame g = f; g.sprite_bands[0].x[1] = 32; check(!problem_with(g, "overlap"), "but may touch"); }
    { HiresFrame g = f; g.sprite_bands.pop_back(); check(problem_with(g, "tables"), "one band per complete band of lines"); }
    { HiresFrame g = f; g.sprite_band_lines = 16; check(problem_with(g, "band height"), "the band height follows the interlace"); }

    // the free line
    HiresFrame g = f;
    g.lines[7].colors[3] = AmigaColor{9, 9, 9};
    check(problem_with(g, "register 3"), "a free line may not change a register");
    g = f;
    g.lines[7].mode = HiresLineMode::Planes3;
    g.lines[7].slot_offset = 18;
    check(problem_with(g, "switch between"), "nor switch between 3 and 4 bitplanes");
    g = f;
    g.lines[6].mode = g.lines[7].mode = HiresLineMode::Planes3;
    g.lines[6].slot_offset = 2; g.lines[7].slot_offset = 18;
    for (int r = 0; r < 8; ++r) g.lines[6].colors[static_cast<size_t>(r)] = g.lines[7].colors[static_cast<size_t>(r)] = r == 0 ? g.background : AmigaColor{static_cast<uint8_t>(r), 1, 0};
    g.lines[6].colors[7 + 4] = AmigaColor{6, 6, 6};
    g.lines[6].reload[4] = 2;  // register 2 ends with (6, 6, 6)
    check(problem_with(g, "register 2"), "a 3-bitplane free line must show the colours the line above ended with");
    g.lines[7].colors[2] = AmigaColor{6, 6, 6};
    check(hires_frame_problems(g).empty(), "with those colours it is fine" + first_problem(g));
    g.lines[7].reload[5] = 3;
    check(problem_with(g, "reload"), "and it reloads nothing");
    check(planes3_end_colors(g.lines[6])[2] == AmigaColor{6, 6, 6} && planes3_end_colors(g.lines[6])[1] == AmigaColor{1, 1, 0}, "planes3_end_colors: the value of the last reload, else the starting colour");
    // interlaced: the free line copies the line two above, not the one above
    g = fl;
    g.lines[14].colors[2] = AmigaColor{9, 9, 9};
    check(problem_with(g, "register 2"), "interlaced, the free line is compared with the line two above (same field)");
    g = fl;
    g.lines[13].colors[2] = AmigaColor{9, 9, 9};
    check(has_problem(g, "line 15:") && !has_problem(g, "line 14:"), "line 14 does not care what line 13 (the other field) has, line 15 does");

    // a Planes3 line below sprites: the pixels the sprites cover need no valid value
    g = sprite_frame(16, false);
    g.lines[2].mode = HiresLineMode::Planes3;
    g.lines[2].slot_offset = 2;
    g.pixels[static_cast<size_t>(2) * 640 + 70] = 20;
    check(problem_with(g, "no register holds"), "a playfield pixel must still be valid ...");
    set_sprite(g, 70, 2, 1);
    check(hires_frame_problems(g).empty(), "... unless a sprite covers it");

    // not stored as PCHG
    const std::string path = std::string(RENDERHAM_TMPDIR) + "/sprites.iff";
    remove_file(path);
    std::string err;
    check(!write_hires_pchg_ilbm(sprite_frame(16, false), path, {}, &err) && !std::filesystem::exists(path) && err.find("sprites") != std::string::npos,
          "a frame with sprites is not written as PCHG");
}

void test_sprite_encoder() {
    std::printf("hires multicolor: sprites\n");
    const Image cells = cells_picture(640, 64);
    const HiresFrame f = encode_sprites(cells);
    const std::vector<std::string> problems = hires_frame_problems(f);
    check(problems.empty(), "the frame is one the hardware could show" + std::string(problems.empty() ? "" : ": " + problems[0]));
    check(f.sprite_band_lines == 8 && f.sprite_bands.size() == 8 && !f.lace, "8 bands of 8 lines");
    const HiresStats s = hires_stats(f);
    check(s.sprite_pixels > 2000, "sprites show a good part of this picture (" + std::to_string(s.sprite_pixels) + " pixels)");
    check(s.max_colors_per_line > 28 && s.max_colors_per_line <= 28 + kSpriteColors, "a line shows more than 28 colours now (" + std::to_string(s.max_colors_per_line) + ", at most 43)");
    const HiresFrame none = encode_sprites(cells, false, /*sprites=*/false);
    check(none.sprite_band_lines == 0 && none.sprite_pixels.empty() && hires_stats(none).sprite_pixels == 0, "without allow_sprites there are none");
    const double e_with = mean_error(cells, f), e_without = mean_error(cells, none);
    check(e_with < e_without * 0.95, "and the picture gets closer to the original (" + std::to_string(e_with) + " against " + std::to_string(e_without) + ")");
    check(encode_sprites(cells).sprite_pixels == f.sprite_pixels && encode_sprites(cells).pixels == f.pixels, "deterministic");

    // interlaced: bands of 16 image lines, each field has its own sprite lines
    const Image cells_lace = cells_picture(640, 64);
    const HiresFrame fl = encode_sprites(cells_lace, /*lace=*/true);
    check(hires_frame_problems(fl).empty() && fl.lace && fl.sprite_band_lines == 16 && fl.sprite_bands.size() == 4, "interlaced: 4 bands of 16 lines, and a valid frame");
    bool odd = false, even = false;
    for (int y = 0; y < 14; ++y)
        for (int x = 0; x < 640; ++x)
            if (fl.sprite_pixels[static_cast<size_t>(y) * 640 + x]) (y % 2 ? odd : even) = true;
    check(odd && even, "both fields have sprite pixels in a band");

    // a picture that is not a whole number of bands: the rest has no sprites, and fewer than a band has none at all
    const HiresFrame fp = encode_sprites(cells_picture(640, 70));
    bool rest = false;
    for (int y = 64; y < 70; ++y)
        for (int x = 0; x < 640; ++x) rest |= fp.sprite_pixels[static_cast<size_t>(y) * 640 + x] != 0;
    check(hires_frame_problems(fp).empty() && fp.sprite_bands.size() == 8 && !rest, "lines of an incomplete band have none");
    const HiresFrame tiny = encode_sprites(cells_picture(640, 6));
    check(tiny.sprite_band_lines == 0 && hires_frame_problems(tiny).empty(), "a picture of fewer lines than a band has no sprites");

    // other pictures: valid frames, and sprites that stay inside their rules
    for (const Image& img : {banded_picture(640, 48), flat_picture(640, 40, RGBf{0.4f, 0.5f, 0.6f}), bars_picture(640, 40)}) {
        const HiresFrame g = encode_sprites(img);
        check(hires_frame_problems(g).empty(), "another picture gives a valid frame, too");
    }
    // Dynamic HiRes has none
    check(encode(cells, "floyd-steinberg", nullptr, false).sprite_band_lines == 0, "Dynamic HiRes has no sprites");

    // through the pipeline
    ConversionPipeline pipeline;
    ConversionOptions o;
    o.display_mode = DisplayMode::HiresMulticolor;
    o.target_width = 640;
    o.target_height = 64;
    o.fit_mode = FitMode::Stretch;
    PreviewResult pv = pipeline.preview_source(cells, o);
    check(pv.success && pv.hires_stats.sprite_pixels > 0 && hires_frame_problems(pv.hires_frame).empty(), "the pipeline preview uses sprites, and the frame is valid");
    o.hires_sprites = false;
    pv = pipeline.preview_source(cells, o);
    check(pv.success && pv.hires_stats.sprite_pixels == 0 && pv.hires_frame.sprite_band_lines == 0, "hires_sprites = false leaves them out");
    o.hires_sprites = true;
    o.display_mode = DisplayMode::DynamicHires;
    check(pipeline.preview_source(cells, o).hires_stats.sprite_pixels == 0, "Dynamic HiRes does not use them");
}

HiresFrame encode_optimized(const Image& img, int passes, bool planes3, bool sprites, bool lace = false, bool common = true,
                            float sigma = 0.5f, float detail = 2.0f) {
    auto diffuser = Registry<IErrorDiffuser>::instance().create("floyd-steinberg");
    HiresEncoderOptions o;
    o.common_background = common;
    o.allow_planes3 = planes3;
    o.allow_sprites = sprites;
    o.lace = lace;
    o.optimize_passes = passes;
    o.optimize_sigma = sigma;
    o.optimize_detail = detail;
    return HiresEncoder(*diffuser, o).encode(img);
}

bool same_structure(const HiresFrame& a, const HiresFrame& b) {
    if (a.lines.size() != b.lines.size() || a.sprite_band_lines != b.sprite_band_lines || a.sprite_bands.size() != b.sprite_bands.size()) return false;
    for (size_t y = 0; y < a.lines.size(); ++y)
        if (a.lines[y].mode != b.lines[y].mode || a.lines[y].slot_offset != b.lines[y].slot_offset || a.lines[y].reload != b.lines[y].reload) return false;
    for (size_t k = 0; k < a.sprite_bands.size(); ++k)
        if (a.sprite_bands[k].x != b.sprite_bands[k].x) return false;
    return true;
}

// 16 lines of 3 bitplanes with two sprite bands, so lines 7 and 15 are free lines of 3 bitplanes (they show the end colours of
// lines 6 and 14, where register 3 is reloaded in slot 5). No sprite pixels.
HiresFrame planes3_free_frame() {
    HiresFrame f = sprite_frame(16, false);
    for (int y = 0; y < 16; ++y) {
        HiresLine& l = f.lines[static_cast<size_t>(y)];
        l.mode = HiresLineMode::Planes3;
        l.slot_offset = y % 2 == 0 ? 2 : 18;
        for (int r = 1; r < 8; ++r) l.colors[static_cast<size_t>(r)] = AmigaColor{static_cast<uint8_t>(r * 2), static_cast<uint8_t>(15 - r * 2), static_cast<uint8_t>(r)};
        const bool source = y == 6 || y == 14;
        if (source) {  // register 3 is reloaded in slot 5; its pixels use the new value (id 12) from there on
            l.reload[5] = 3;
            l.colors[12] = AmigaColor{9, 9, 1};
        }
        const bool free_line = y == 7 || y == 15;
        if (free_line) {
            l.colors = f.lines[static_cast<size_t>(y - 1)].colors;
            const auto end = planes3_end_colors(f.lines[static_cast<size_t>(y - 1)]);
            for (int r = 0; r < 8; ++r) l.colors[static_cast<size_t>(r)] = end[static_cast<size_t>(r)];
            for (int b = 8; b < 28; ++b) l.colors[static_cast<size_t>(b)] = AmigaColor{};
        }
        for (int x = 0; x < 640; ++x) {
            int v = (x / 8 + y) % 8;
            if (!free_line && v == 3) v = 4;  // the other lines never use register 3 (it is reloaded in some)
            f.pixels[static_cast<size_t>(y) * 640 + x] = static_cast<uint8_t>(v);
        }
    }
    return f;
}

Image planes3_free_target() {
    Image target(640, 16);
    for (int y = 0; y < 16; ++y)
        for (int x = 0; x < 640; ++x)
            target.at(x, y) = RGBf{static_cast<float>((x * 7 + y * 13) % 64) / 63.f, static_cast<float>((x * 3 + y * 5) % 50) / 49.f, static_cast<float>((x + y * 11) % 40) / 39.f};
    return target;
}

void test_optimizer() {
    std::printf("optimiser\n");
    const Image cells = cells_picture(640, 64);
    const Image banded = banded_picture(640, 64);

    // the objective goes down, the frame stays valid, and its structure is the encoder's
    for (int variant = 0; variant < 4; ++variant) {
        const bool planes3 = variant != 0, sprites = variant >= 2, lace = variant == 3;
        const Image& img = variant == 1 ? banded : cells;
        const std::string what = std::string(variant == 0 ? "Dynamic HiRes" : variant == 1 ? "multicolor" : variant == 2 ? "multicolor with sprites" : "interlaced multicolor with sprites");
        const HiresFrame plain = encode_optimized(img, 0, planes3, sprites, lace, planes3);
        const HiresFrame opt = encode_optimized(img, 4, planes3, sprites, lace, planes3);
        check(hires_frame_problems(opt).empty(), what + ": the optimised frame is one the hardware could show" + first_problem(opt));
        check(same_structure(plain, opt), what + ": modes, reloads and sprite windows are as the encoder made them");
        check(mean_error(img, opt) < mean_error(img, plain), what + ": closer to the original (" + std::to_string(mean_error(img, opt)) + " against " + std::to_string(mean_error(img, plain)) + ")");
        bool background_ok = true;
        for (const HiresLine& l : opt.lines) background_ok &= !planes3 || l.colors[0] == opt.background;
        check(background_ok, what + ": register 0 is still the background colour");
    }

    // the numbers: J falls, also with the blur of a CRT
    {
        HiresFrame f = encode_optimized(banded, 0, true, false);
        std::vector<OKLab> targets(static_cast<size_t>(640) * 64);
        for (int y = 0; y < 64; ++y)
            for (int x = 0; x < 640; ++x) targets[static_cast<size_t>(y) * 640 + x] = srgb_to_oklab(banded.at(x, y));
        const std::vector<float> importance(targets.size(), 1.0f);
        HiresOptimizerOptions oo;
        oo.sigma_x = oo.sigma_y = 1.0f;
        oo.detail = 0.1f;
        const HiresOptimizerResult r = optimize_hires(f, targets, importance, oo);
        check(r.after < r.before * 0.8, "J falls by a good margin (" + std::to_string(r.before) + " -> " + std::to_string(r.after) + ")");
        check(hires_frame_problems(f).empty(), "and the frame is still valid");
        HiresFrame g = encode_optimized(banded, 0, true, false);
        oo.passes = 0;
        const HiresOptimizerResult z = optimize_hires(g, targets, importance, oo);
        check(z.after == z.before && g.pixels == encode_optimized(banded, 0, true, false).pixels, "no rounds: nothing changes");
        // importance 0 everywhere but a corner: the rest is left alone enough that the corner is served better
        HiresFrame h = encode_optimized(banded, 0, true, false);
        std::vector<float> corner(targets.size(), 0.f);
        for (int y = 0; y < 8; ++y)
            for (int x = 0; x < 64; ++x) corner[static_cast<size_t>(y) * 640 + x] = 1.f;
        oo.passes = 4;
        const HiresOptimizerResult c = optimize_hires(h, targets, corner, oo);
        check(c.after < c.before, "with an importance map it works too");
    }

    // free lines of 3 bitplanes: they show the colours their line above ended with, register 0 included, whatever the
    // optimiser does to the colours of the line above (the end value of register 0 is 0, not "the last empty slot")
    {
        HiresFrame f = planes3_free_frame();
        const Image target = planes3_free_target();
        const std::string before = first_problem(f);
        check(hires_frame_problems(f).empty(), "the frame with 3-bitplane free lines is valid to begin with" + before);
        std::vector<OKLab> targets(static_cast<size_t>(640) * 16);
        for (int y = 0; y < 16; ++y)
            for (int x = 0; x < 640; ++x) targets[static_cast<size_t>(y) * 640 + x] = srgb_to_oklab(target.at(x, y));
        HiresOptimizerOptions oo;
        optimize_hires(f, targets, std::vector<float>(targets.size(), 1.f), oo);
        check(hires_frame_problems(f).empty(), "the optimiser leaves the free lines of 3 bitplanes as the hardware has them" + first_problem(f));
        check(f.lines[7].colors[0] == f.background && f.lines[15].colors[0] == f.background, "register 0 of a free line is still the background colour");
        check(f.lines[7].colors[3] == f.lines[6].colors[12] && f.lines[15].colors[3] == f.lines[14].colors[12],
              "a register that the line above reloaded shows the reloaded colour in the free line, also after it was refined");
    }

    // colours of a line change only when allowed
    {
        const HiresFrame plain = encode_optimized(banded, 0, false, false, false, false);
        HiresFrame g = plain;
        std::vector<OKLab> targets(static_cast<size_t>(640) * 64);
        for (int y = 0; y < 64; ++y)
            for (int x = 0; x < 640; ++x) targets[static_cast<size_t>(y) * 640 + x] = srgb_to_oklab(banded.at(x, y));
        HiresOptimizerOptions oo;
        oo.refine_colors = false;
        optimize_hires(g, targets, std::vector<float>(targets.size(), 1.f), oo);
        bool same = true;
        for (size_t y = 0; y < g.lines.size(); ++y) same &= g.lines[y].colors == plain.lines[y].colors;
        check(same && g.pixels != plain.pixels, "refine_colors = false: the palettes stay, the pixels change");
        HiresFrame h = plain;
        oo.refine_colors = true;
        optimize_hires(h, targets, std::vector<float>(targets.size(), 1.f), oo);
        bool changed = false;
        for (size_t y = 0; y < h.lines.size(); ++y) changed |= h.lines[y].colors != plain.lines[y].colors;
        check(changed, "refine_colors = true: palettes change");
    }

    // strict PCHG: the palettes must not move, so the 7-changes rule holds after the optimiser too
    {
        auto strict = [&](int passes) {
            auto diffuser = Registry<IErrorDiffuser>::instance().create("floyd-steinberg");
            HiresEncoderOptions o;
            o.common_background = false;
            o.max_changes_per_line = 7;
            o.line_group = 1;
            o.optimize_passes = passes;
            return HiresEncoder(*diffuser, o).encode(banded);
        };
        const HiresFrame a = strict(0), b = strict(4);
        bool same = true;
        for (size_t y = 0; y < a.lines.size(); ++y) same &= a.lines[y].colors == b.lines[y].colors;
        check(same && mean_error(banded, b) < mean_error(banded, a), "strict PCHG: the palettes are untouched and the picture still gets better");
    }

    check(encode_optimized(cells, 3, true, true).pixels == encode_optimized(cells, 3, true, true).pixels &&
              encode_optimized(cells, 3, true, true).sprite_pixels == encode_optimized(cells, 3, true, true).sprite_pixels,
          "deterministic");

    // cancel while it optimises
    {
        auto diffuser = Registry<IErrorDiffuser>::instance().create("floyd-steinberg");
        HiresEncoderOptions o;
        o.optimize_passes = 4;
        o.progress = [](float t) { return t < 0.8f; };
        bool cancelled = false;
        try { HiresEncoder(*diffuser, o).encode(banded); } catch (const OperationCancelled&) { cancelled = true; }
        check(cancelled, "cancelling during the optimiser stops the encoder");
    }

    // pipeline: on by default, off with 0
    {
        ConversionPipeline pipeline;
        ConversionOptions o;
        o.display_mode = DisplayMode::HiresMulticolor;
        o.target_width = 640;
        o.target_height = 64;
        o.fit_mode = FitMode::Stretch;
        const PreviewResult on = pipeline.preview_source(cells, o);
        o.hires_optimize_passes = 0;
        const PreviewResult off = pipeline.preview_source(cells, o);
        check(on.success && off.success && on.mean_oklab_error < off.mean_oklab_error && hires_frame_problems(on.hires_frame).empty(),
              "the pipeline optimises by default, and --optimize 0 turns it off");
        ConversionOptions bad = o;
        bad.hires_optimize_passes = -1;
        bad.hires_blur_sigma = -1.f;
        PreviewResult br = pipeline.preview_source(cells, bad);
        check(br.success, "nonsense values of the optimiser options do not break it");
    }
}

// ---- the file format (hires_ilbm.hpp, docs/hires-multicolor-format.md) ----

struct RawChunk {
    std::string id;
    std::vector<uint8_t> data;
};

uint32_t rd32(const std::vector<uint8_t>& b, size_t pos) {
    return static_cast<uint32_t>(b[pos]) << 24 | static_cast<uint32_t>(b[pos + 1]) << 16 | static_cast<uint32_t>(b[pos + 2]) << 8 | b[pos + 3];
}

// The chunks of the FORM ILBM, in order (the pad bytes dropped).
std::vector<RawChunk> split_chunks(const std::vector<uint8_t>& file) {
    std::vector<RawChunk> out;
    size_t pos = 12;
    const size_t end = 8 + rd32(file, 4);
    while (pos + 8 <= end) {
        RawChunk c;
        c.id.assign(reinterpret_cast<const char*>(&file[pos]), 4);
        const size_t n = rd32(file, pos + 4);
        c.data.assign(file.begin() + static_cast<std::ptrdiff_t>(pos + 8), file.begin() + static_cast<std::ptrdiff_t>(pos + 8 + n));
        out.push_back(std::move(c));
        pos += 8 + n + (n & 1);
    }
    return out;
}

std::vector<uint8_t> join_chunks(const std::vector<RawChunk>& chunks) {
    std::vector<uint8_t> body = {'I', 'L', 'B', 'M'};
    for (const RawChunk& c : chunks) {
        body.insert(body.end(), c.id.begin(), c.id.end());
        const uint32_t n = static_cast<uint32_t>(c.data.size());
        for (int s = 24; s >= 0; s -= 8) body.push_back(static_cast<uint8_t>(n >> s));
        body.insert(body.end(), c.data.begin(), c.data.end());
        if (n & 1) body.push_back(0);
    }
    std::vector<uint8_t> file = {'F', 'O', 'R', 'M'};
    const uint32_t n = static_cast<uint32_t>(body.size());
    for (int s = 24; s >= 0; s -= 8) file.push_back(static_cast<uint8_t>(n >> s));
    file.insert(file.end(), body.begin(), body.end());
    return file;
}

RawChunk* find_chunk(std::vector<RawChunk>& chunks, const std::string& id) {
    for (RawChunk& c : chunks)
        if (c.id == id) return &c;
    return nullptr;
}

std::vector<uint8_t> build_file(const HiresFrame& f, bool compress = true) {
    std::vector<uint8_t> bytes;
    std::string err;
    HiresIlbmOptions o;
    o.compress = compress;
    if (!build_hires_ilbm(f, o, &bytes, &err)) {
        std::printf("  (build_hires_ilbm: %s)\n", err.c_str());
        bytes.clear();
    }
    return bytes;
}

bool parse_ok(const std::vector<uint8_t>& bytes, HiresFrame* out = nullptr, std::string* err = nullptr) {
    HiresFrame tmp;
    return parse_hires_ilbm(bytes.data(), bytes.size(), out ? out : &tmp, err);
}

bool same_colors(const AmigaColor& a, const AmigaColor& b) { return a == b; }

// The two frames show the same picture and have the same structure. What may differ: the value of a pixel under a sprite
// (the writer picks the register for a viewer without sprites), entries of the colour tables that nothing uses.
std::string frame_difference(const HiresFrame& a, const HiresFrame& b) {
    if (a.width != b.width || a.height != b.height) return "size";
    if (a.lace != b.lace || a.common_background != b.common_background) return "lace or common_background";
    if (a.common_background && !same_colors(a.background, b.background)) return "background";
    if (a.sprite_band_lines != b.sprite_band_lines || a.sprite_bands.size() != b.sprite_bands.size() || a.sprite_pixels != b.sprite_pixels) return "sprite layout or pixels";
    for (size_t k = 0; k < a.sprite_bands.size(); ++k) {
        if (a.sprite_bands[k].x != b.sprite_bands[k].x) return "sprite window of band " + std::to_string(k);
        for (int v = 1; v <= kSpriteColors; ++v)
            if (!same_colors(a.sprite_bands[k].colors[static_cast<size_t>(v)], b.sprite_bands[k].colors[static_cast<size_t>(v)])) return "sprite colour of band " + std::to_string(k);
    }
    for (int y = 0; y < a.height; ++y) {
        const HiresLine& l = a.lines[static_cast<size_t>(y)];
        const HiresLine& m = b.lines[static_cast<size_t>(y)];
        const std::string where = "line " + std::to_string(y) + ": ";
        if (l.mode != m.mode) return where + "mode";
        const size_t n = l.mode == HiresLineMode::Planes3 ? 8 : 16;
        for (size_t r = 0; r < n; ++r)
            if (!same_colors(l.colors[r], m.colors[r])) return where + "colour of register " + std::to_string(r);
        if (l.mode == HiresLineMode::Planes3) {
            if (l.slot_offset != m.slot_offset) return where + "slot offset";
            for (int s = 1; s <= kPlanes3MaxSlot; ++s) {
                if (l.reload[static_cast<size_t>(s)] != m.reload[static_cast<size_t>(s)]) return where + "reload of slot " + std::to_string(s);
                if (l.reload[static_cast<size_t>(s)] && !same_colors(l.colors[static_cast<size_t>(7 + s)], m.colors[static_cast<size_t>(7 + s)])) return where + "reload colour of slot " + std::to_string(s);
            }
        }
        for (int x = 0; x < a.width; ++x) {
            const size_t i = static_cast<size_t>(y) * a.width + x;
            if (!a.sprite_pixels.empty() && a.sprite_pixels[i]) continue;
            if (a.pixels[i] != b.pixels[i]) return where + "pixel " + std::to_string(x);
        }
    }
    return "";
}

// ---- a reader written from the document, not from the library ----
//
// Returns the colour of every pixel (4 bits per gun) as the document says a player has to work it out.
struct RefPicture {
    bool ok = false;
    std::string why;
    int width = 0, height = 0;
    std::vector<std::array<int, 3>> rgb;
};

RefPicture reference_read(const std::vector<uint8_t>& f) {
    RefPicture pic;
    auto be16 = [&](const std::vector<uint8_t>& d, size_t o) { return static_cast<int>(d[o]) << 8 | d[o + 1]; };
    auto word_rgb = [](int w) { return std::array<int, 3>{w >> 8 & 15, w >> 4 & 15, w & 15}; };
    std::vector<RawChunk> chunks = split_chunks(f);
    auto get = [&](const char* id) -> const std::vector<uint8_t>* {
        for (const RawChunk& c : chunks)
            if (c.id == id) return &c.data;
        return nullptr;
    };
    const auto *bmhd = get("BMHD"), *hmch = get("HMCH"), *hmln = get("HMLN"), *body = get("BODY"), *hmsb = get("HMSB"), *hmsp = get("HMSP");
    if (!bmhd || !hmch || !hmln || !body) { pic.why = "chunk missing"; return pic; }
    const int W = be16(*bmhd, 0), H = be16(*bmhd, 2), compression = (*bmhd)[10];
    const int flags = be16(*hmch, 2), band_lines = be16(*hmch, 8);
    const bool common = (flags & 2) != 0;
    pic.width = W;
    pic.height = H;

    // BODY: per line 4 plane rows, plane 0 first, ByteRun1 per row
    const size_t rb = static_cast<size_t>((W + 15) / 16 * 2);
    std::vector<std::vector<uint8_t>> rows;
    {
        size_t pos = 0;
        for (int i = 0; i < H * 4; ++i) {
            std::vector<uint8_t> row;
            if (compression == 0) {
                row.assign(body->begin() + static_cast<std::ptrdiff_t>(pos), body->begin() + static_cast<std::ptrdiff_t>(pos + rb));
                pos += rb;
            } else {
                while (row.size() < rb) {
                    const int c = static_cast<int8_t>((*body)[pos++]);
                    if (c >= 0) {
                        for (int k = 0; k <= c; ++k) row.push_back((*body)[pos++]);
                    } else if (c != -128) {
                        for (int k = 0; k < 1 - c; ++k) row.push_back((*body)[pos]);
                        ++pos;
                    }
                }
            }
            rows.push_back(row);
        }
    }

    // sprites: HMSB then HMSP
    std::vector<int> sprite(static_cast<size_t>(W) * H, 0);
    std::vector<std::array<std::array<int, 3>, 16>> band_colors;
    if (band_lines) {
        const int bands = H / band_lines;
        size_t q = 0;
        for (int k = 0; k < bands; ++k) {
            std::array<int, 4> x{};
            for (int s = 0; s < 4; ++s) x[static_cast<size_t>(s)] = static_cast<int16_t>(be16(*hmsb, static_cast<size_t>(38 * k + 2 * s)));
            std::array<std::array<int, 3>, 16> cols{};
            for (int v = 1; v <= 15; ++v) cols[static_cast<size_t>(v)] = word_rgb(be16(*hmsb, static_cast<size_t>(38 * k + 8 + 2 * (v - 1))));
            band_colors.push_back(cols);
            for (int s = 0; s < 4; ++s) {
                if (x[static_cast<size_t>(s)] < 0) continue;
                for (int i = 0; i < band_lines; ++i)
                    for (int byte = 0; byte < 8; ++byte, ++q) {
                        const int hi = (*hmsp)[q] >> 4, lo = (*hmsp)[q] & 15;
                        const size_t y = static_cast<size_t>(k * band_lines + i);
                        const int x0 = x[static_cast<size_t>(s)] + 4 * byte;  // two sprite pixels = four HiRes pixels
                        for (int d = 0; d < 2; ++d) sprite[y * W + static_cast<size_t>(x0 + d)] = hi;
                        for (int d = 2; d < 4; ++d) sprite[y * W + static_cast<size_t>(x0 + d)] = lo;
                    }
            }
        }
    }

    // lines
    pic.rgb.resize(static_cast<size_t>(W) * H);
    std::array<std::array<int, 3>, 16> pal{};
    if (common) pal[0] = word_rgb(be16(*hmch, 10));
    size_t pos = 0;
    for (int y = 0; y < H; ++y) {
        const int lflags = be16(*hmln, pos), mask = be16(*hmln, pos + 2);
        pos += 4;
        for (int r = 0; r < 16; ++r)
            if (mask >> r & 1) { pal[static_cast<size_t>(r)] = word_rgb(be16(*hmln, pos)); pos += 2; }
        std::array<std::array<int, 3>, 16> reg = pal;
        std::vector<std::array<int, 3>> reload_colour(21);
        std::vector<int> reload_reg(21, 0);
        const bool planes3 = lflags & 1;
        const int offset = (lflags & 2) ? 18 : 2;
        if (planes3) {
            const uint32_t rm = static_cast<uint32_t>(be16(*hmln, pos)) << 16 | static_cast<uint32_t>(be16(*hmln, pos + 2));
            pos += 4;
            for (int b = 1; b <= 20; ++b)
                if (rm >> (b - 1) & 1) {
                    const int w = be16(*hmln, pos);
                    pos += 2;
                    reload_reg[static_cast<size_t>(b)] = w >> 12 & 7;
                    reload_colour[static_cast<size_t>(b)] = word_rgb(w & 0xFFF);
                }
        }
        int next = 1;
        for (int x = 0; x < W; ++x) {
            if (planes3)
                while (next <= 20 && 32 * next - offset <= x) {
                    if (reload_reg[static_cast<size_t>(next)]) reg[static_cast<size_t>(reload_reg[static_cast<size_t>(next)])] = reload_colour[static_cast<size_t>(next)];
                    ++next;
                }
            int r = 0;
            for (int p = 0; p < 4; ++p) r |= (rows[static_cast<size_t>(y * 4 + p)][static_cast<size_t>(x / 8)] >> (7 - x % 8) & 1) << p;
            const int sp = sprite[static_cast<size_t>(y) * W + x];
            pic.rgb[static_cast<size_t>(y) * W + x] = sp ? band_colors[static_cast<size_t>(y / band_lines)][static_cast<size_t>(sp)] : reg[static_cast<size_t>(r)];
        }
        // the registers 8..15 of a line of 3 bitplanes keep their colours (pal is not touched by the reloads)
    }
    pic.ok = true;
    return pic;
}

std::string reference_difference(const HiresFrame& f, const std::vector<uint8_t>& file) {
    const RefPicture pic = reference_read(file);
    if (!pic.ok) return pic.why;
    if (pic.width != f.width || pic.height != f.height) return "size";
    for (int y = 0; y < f.height; ++y)
        for (int x = 0; x < f.width; ++x) {
            const AmigaColor c = hires_pixel_color(f, x, y);
            const auto& g = pic.rgb[static_cast<size_t>(y) * f.width + x];
            if (c.r4 != g[0] || c.g4 != g[1] || c.b4 != g[2]) return "pixel " + std::to_string(x) + "," + std::to_string(y);
        }
    return "";
}

void test_hires_ilbm() {
    std::printf("hires ILBM file (write, read)\n");

    // frames of every kind the encoder makes, and the hand-made one
    struct Sample { std::string name; HiresFrame frame; };
    std::vector<Sample> samples;
    const Image cells = cells_picture(640, 64), banded = banded_picture(640, 64);
    samples.push_back({"Dynamic HiRes", encode_optimized(cells, 0, false, false, false, false)});
    samples.push_back({"Dynamic HiRes, optimised", encode_optimized(banded, 2, false, false, false, false)});
    samples.push_back({"hires multicolor, 3-bitplane lines", encode_optimized(banded, 0, true, false)});
    samples.push_back({"hires multicolor with sprites", encode_optimized(cells, 2, true, true)});
    samples.push_back({"interlaced hires multicolor with sprites", encode_optimized(cells, 2, true, true, true)});
    samples.push_back({"hand-made 3-bitplane free lines", planes3_free_frame()});
    {
        HiresFrame f = planes3_free_frame();
        for (int x = 64; x < 64 + 32; ++x) set_sprite(f, x & ~1, 2, 1 + (x / 2) % 15);
        for (int x = 608; x < 640; x += 2) set_sprite(f, x, 12, 15);
        samples.push_back({"hand-made, with sprite pixels", f});
    }
    {
        HiresFrame f = sprite_frame(40, false);  // lines of 4 bitplanes with sprite pixels, 5 bands
        for (int y = 0; y < 40; ++y)
            for (int x = 0; x < 640; ++x) f.pixels[static_cast<size_t>(y) * 640 + x] = static_cast<uint8_t>((x / 3 + y) % 16);
        for (int x = 0; x < 32; x += 2) set_sprite(f, x, 1, 1 + x / 2 % 15);
        f.sprite_bands[1].x = {{-1, 100, -1, 300}};
        for (int x = 100; x < 132; x += 2) set_sprite(f, x, 9, 7);
        samples.push_back({"hand-made, 4 bitplanes with sprites", f});
    }

    for (const Sample& s : samples) {
        check(hires_frame_problems(s.frame).empty(), s.name + ": the sample is a valid frame" + first_problem(s.frame));
        for (int compress = 0; compress < 2; ++compress) {
            const std::string what = s.name + (compress ? ", ByteRun1" : ", uncompressed");
            const std::vector<uint8_t> file = build_file(s.frame, compress != 0);
            std::string err;
            HiresFrame back;
            const bool ok = !file.empty() && parse_ok(file, &back, &err);
            check(ok, what + ": it reads back" + (ok ? "" : ": " + err));
            if (!ok) continue;
            check(frame_difference(s.frame, back).empty(), what + ": the same frame comes back (" + frame_difference(s.frame, back) + ")");
            check(hires_frame_problems(back).empty(), what + ": and it is one the hardware can show");
            const Image a = decode_hires(s.frame), b = decode_hires(back);
            bool same = true;
            for (int y = 0; y < a.height() && same; ++y)
                for (int x = 0; x < a.width(); ++x)
                    if (!(a.at(x, y).r == b.at(x, y).r && a.at(x, y).g == b.at(x, y).g && a.at(x, y).b == b.at(x, y).b)) { same = false; break; }
            check(same, what + ": the picture is the same, pixel for pixel");
            check(reference_difference(s.frame, file).empty(), what + ": a reader written from the document sees the same picture (" + reference_difference(s.frame, file) + ")");
        }
    }

    // the file is an ordinary HiRes ILBM: what a viewer reads
    {
        const HiresFrame& f = samples[3].frame;
        std::vector<RawChunk> chunks = split_chunks(build_file(f, true));
        std::vector<std::string> ids;
        for (const RawChunk& c : chunks) ids.push_back(c.id);
        const std::vector<std::string> want = {"BMHD", "CMAP", "CAMG", "PCHG", "HMCH", "HMLN", "HMSB", "HMSP", "BODY"};
        check(ids == want, "the chunks are BMHD CMAP CAMG PCHG HMCH HMLN HMSB HMSP BODY, in this order");
        const RawChunk* bmhd = find_chunk(chunks, "BMHD");
        const RawChunk* camg = find_chunk(chunks, "CAMG");
        check(bmhd && bmhd->data.size() == 20 && bmhd->data[8] == 4 && bmhd->data[10] == 1 && camg && camg->data.size() == 4 && rd32(camg->data, 0) == 0x8000u,
              "BMHD says 4 bitplanes and ByteRun1, CAMG says HiRes");
        const RawChunk* hmch = find_chunk(chunks, "HMCH");
        check(hmch && hmch->data.size() == 20 && hmch->data[0] == 0 && hmch->data[1] == 1, "HMCH is 20 bytes, version 1");
        const std::vector<uint8_t> nosprites = build_file(samples[2].frame, true);
        std::vector<RawChunk> c2 = split_chunks(nosprites);
        check(!find_chunk(c2, "HMSB") && !find_chunk(c2, "HMSP"), "a frame without sprites has no sprite chunks");
    }
    {
        // interlace: CAMG has LACE, HMCH bit 0, 16 image lines per sprite band
        std::vector<RawChunk> c = split_chunks(build_file(samples[4].frame, true));
        const std::vector<uint8_t>& h = find_chunk(c, "HMCH")->data;
        check(rd32(find_chunk(c, "CAMG")->data, 0) == 0x8004u && (h[3] & 1) == 1 && h[8] == 0 && h[9] == 16, "interlaced: CAMG HIRES|LACE, HMCH bit 0 and 16 lines per sprite band");
        const std::vector<uint8_t>& h2 = find_chunk(c, "HMCH")->data;
        check((h2[3] & 2) == 2, "register 0 is common to all lines: HMCH bit 1");
        std::vector<RawChunk> d = split_chunks(build_file(samples[0].frame, true));
        check((find_chunk(d, "HMCH")->data[3] & 2) == 0 && find_chunk(d, "HMCH")->data[10] == 0 && find_chunk(d, "HMCH")->data[11] == 0, "Dynamic HiRes: no common register 0, background 0");
    }

    // PCHG, CMAP, CAMG and BMHD are what write_hires_pchg_ilbm() writes for a frame of 4-bitplane lines; BODY too (the registers are the pixels)
    {
        const HiresFrame& f = samples[1].frame;
        const std::string path = std::string(RENDERHAM_TMPDIR) + "/dynamic_for_comparison.iff";
        IlbmWriteOptions wo;
        wo.compress = false;
        wo.lace = f.lace;
        std::string err;
        const bool wrote = write_hires_pchg_ilbm(f, path, wo, &err);
        std::vector<uint8_t> old;
        {
            std::ifstream in(path, std::ios::binary);  // closed before the file is removed: Windows cannot remove an open file
            old.assign(std::istreambuf_iterator<char>(in), std::istreambuf_iterator<char>());
        }
        remove_file(path);
        check(wrote && !old.empty(), "the Dynamic HiRes file of write_hires_pchg_ilbm() for comparison" + err);
        std::vector<RawChunk> a = split_chunks(old), b = split_chunks(build_file(f, false));
        bool same = true;
        for (const char* id : {"BMHD", "CMAP", "CAMG", "PCHG", "BODY"}) {
            const RawChunk *x = find_chunk(a, id), *y = find_chunk(b, id);
            if (!x || !y || x->data != y->data) { same = false; std::printf("    (%s differs)\n", id); }
        }
        check(same, "for 4-bitplane lines the picture chunks are the same as those of write_hires_pchg_ilbm (BMHD, CMAP, CAMG, PCHG, BODY)");
    }

    // a viewer that only knows PCHG: the colours the lines start with; lines of 3 bitplanes keep registers 8..15 of the line above
    {
        const HiresFrame& f = samples[2].frame;  // has 3-bitplane lines
        int p3 = 0;
        for (const HiresLine& l : f.lines) p3 += l.mode == HiresLineMode::Planes3;
        PchgInfo info;
        std::vector<uint8_t> bytes;
        std::string err;
        check(build_hires_ilbm(f, {}, &bytes, &err, &info) && p3 > 0 && info.chunk_written && info.total_changes > 0,
              "a PCHG chunk is written for the start colours, and its figures are reported (" + std::to_string(info.total_changes) + " changes, at most " + std::to_string(info.max_changes) + ")");
    }

    // pixels under a sprite: the stored register is the one whose start colour is nearest to the sprite's
    {
        HiresFrame f = sprite_frame(16, false);
        for (int x = 0; x < 640; ++x) f.pixels[static_cast<size_t>(3) * 640 + x] = static_cast<uint8_t>(x % 16);
        for (int x = 0; x < 32; x += 2) set_sprite(f, x, 3, 1 + (x / 2) % 15);
        HiresFrame back;
        std::string err;
        const bool ok = parse_ok(build_file(f), &back, &err);
        bool nearest = ok;
        for (int x = 0; x < 32 && ok; ++x) {
            const AmigaColor sc = f.sprite_bands[0].colors[static_cast<size_t>(1 + (x / 2) % 15)];
            auto dist = [&](const AmigaColor& c) {
                const OKLab p = srgb_to_oklab(c.to_srgb()), q = srgb_to_oklab(sc.to_srgb());
                return (p.L - q.L) * (p.L - q.L) + (p.a - q.a) * (p.a - q.a) + (p.b - q.b) * (p.b - q.b);
            };
            const int got = back.pixels[static_cast<size_t>(3) * 640 + x];
            for (int r = 0; r < 16; ++r)
                if (dist(f.lines[3].colors[static_cast<size_t>(r)]) < dist(f.lines[3].colors[static_cast<size_t>(got)]) - 1e-12) nearest = false;
        }
        check(ok && nearest, "under a sprite pixel the file holds the register with the colour nearest to the sprite's" + (ok ? std::string() : err));
    }

    // unknown chunks are skipped, wherever they are
    {
        const std::vector<uint8_t> file = build_file(samples[3].frame);
        std::vector<RawChunk> chunks = split_chunks(file);
        chunks.insert(chunks.begin() + 1, RawChunk{"ANNO", {'h', 'i', '!'}});  // odd length: pad byte
        chunks.insert(chunks.end() - 1, RawChunk{"ZZZZ", {1, 2, 3, 4}});
        chunks.push_back(RawChunk{"(c) ", {'x'}});
        HiresFrame back;
        std::string err;
        const bool ok = parse_ok(join_chunks(chunks), &back, &err);
        check(ok && frame_difference(samples[3].frame, back).empty(), "chunks of other programs (ANNO, an unknown one, after BODY too) are skipped" + err);
        // CMAP and PCHG are for other viewers only: the reader does not need them
        std::vector<RawChunk> bare;
        for (const RawChunk& c : split_chunks(file))
            if (c.id != "CMAP" && c.id != "PCHG") bare.push_back(c);
        check(parse_ok(join_chunks(bare), &back, &err) && frame_difference(samples[3].frame, back).empty(), "CMAP and PCHG are not needed to read the file");
    }

    // files that are not good
    {
        const std::vector<uint8_t> good = build_file(samples[3].frame, false);
        auto refused = [&](const std::string& what, const std::vector<uint8_t>& bytes, const std::string& message_part) {
            HiresFrame back;
            back.width = 123;  // must stay as it is
            std::string err;
            const bool ok = parse_hires_ilbm(bytes.data(), bytes.size(), &back, &err);
            check(!ok && back.width == 123 && err.find(message_part) != std::string::npos, "refused: " + what + (ok ? "" : " (" + err + ")"));
        };
        auto mutate = [&](const std::string& id, const std::function<void(std::vector<uint8_t>&)>& fn) {
            std::vector<RawChunk> chunks = split_chunks(good);
            fn(find_chunk(chunks, id)->data);
            return join_chunks(chunks);
        };
        refused("nothing", {}, "not an IFF");
        refused("not a FORM", {'L', 'I', 'S', 'T', 0, 0, 0, 4, 'I', 'L', 'B', 'M'}, "not an IFF");
        {
            std::vector<uint8_t> b = good;
            b[8] = 'P';
            refused("a FORM of another type", b, "not an IFF ILBM");
        }
        {
            std::vector<uint8_t> b = good;
            b.resize(b.size() - 10);
            refused("a file that is cut off", b, "cut off");
        }
        {
            std::vector<RawChunk> chunks = split_chunks(good);
            std::vector<RawChunk> keep;
            for (const RawChunk& c : chunks)
                if (c.id != "HMCH") keep.push_back(c);
            refused("a plain HiRes picture (no HMCH)", join_chunks(keep), "no HMCH");
        }
        for (const char* gone : {"HMLN", "BODY", "BMHD", "HMSB", "HMSP"}) {
            std::vector<RawChunk> chunks = split_chunks(good), keep;
            for (const RawChunk& c : chunks)
                if (c.id != gone) keep.push_back(c);
            refused(std::string("without ") + gone, join_chunks(keep), "");
        }
        for (const char* twice : {"HMLN", "HMCH", "BODY", "HMSP"}) {
            std::vector<RawChunk> chunks = split_chunks(good);
            chunks.insert(chunks.begin() + 5, *find_chunk(chunks, twice));
            refused(std::string(twice) + " twice", join_chunks(chunks), "twice");
        }
        refused("version 2", mutate("HMCH", [](auto& d) { d[1] = 2; }), "version");
        refused("unknown flags", mutate("HMCH", [](auto& d) { d[3] |= 0x40; }), "flags");
        refused("a timing other than PAL", mutate("HMCH", [](auto& d) { d[13] = 1; }), "timing");
        refused("reserved fields that are not 0", mutate("HMCH", [](auto& d) { d[19] = 1; }), "reserved");
        refused("a size that BMHD does not have", mutate("HMCH", [](auto& d) { d[5] = 32; }), "disagree");
        refused("interlace that CAMG does not have", mutate("HMCH", [](auto& d) { d[3] |= 1; }), "interlace");
        refused("7 lines per sprite band", mutate("HMCH", [](auto& d) { d[9] = 7; }), "sprite band");
        refused("no sprites in HMCH but sprite chunks", mutate("HMCH", [](auto& d) { d[9] = 0; }), "no sprites");
        refused("HMCH that is too short", mutate("HMCH", [](auto& d) { d.pop_back(); d.pop_back(); }), "HMCH");
        refused("HMLN one word short", mutate("HMLN", [](auto& d) { d.resize(d.size() - 2); }), "HMLN");
        refused("HMLN one word too long", mutate("HMLN", [](auto& d) { d.push_back(0); d.push_back(0); }), "HMLN");
        refused("HMLN with unknown line flags", mutate("HMLN", [](auto& d) { d[1] |= 0x80; }), "flags");
        refused("a change of register 0 with a common background", mutate("HMLN", [](auto& d) { d[3] |= 1; }), "register 0");
        refused("HMSB of the wrong size", mutate("HMSB", [](auto& d) { d.resize(d.size() - 38); }), "HMSB");
        refused("HMSB with a window at an odd x", mutate("HMSB", [](auto& d) { d[1] = 1; }), "window");
        refused("HMSB with a window outside the picture", mutate("HMSB", [](auto& d) { d[0] = 0x02; d[1] = 0x80; }), "window");
        refused("HMSP of the wrong size", mutate("HMSP", [](auto& d) { d.resize(d.size() - 8); }), "HMSP");
        refused("BODY that is too short", mutate("BODY", [](auto& d) { d.resize(d.size() - 100); }), "BODY");
        refused("a sprite pixel in a free line", mutate("HMSP", [](auto& d) { d[7 * 8] = 0x11; }), "hardware");
        // a bit in the fourth bitplane of a 3-bitplane line
        {
            const HiresFrame& f = samples[2].frame;
            int y3 = -1;
            for (int y = 0; y < f.height && y3 < 0; ++y)
                if (f.lines[static_cast<size_t>(y)].mode == HiresLineMode::Planes3) y3 = y;
            std::vector<RawChunk> chunks = split_chunks(build_file(f, false));
            const size_t rb = 80;
            find_chunk(chunks, "BODY")->data[(static_cast<size_t>(y3) * 4 + 3) * rb + 5] = 0x10;
            refused("a 3-bitplane line that uses the fourth bitplane", join_chunks(chunks), "fourth bitplane");
        }
        // a line that breaks a rule of the hardware: register 0 reloaded is a format error, the first pixel of a slot using the reloaded register is not
        {
            HiresFrame f = planes3_free_frame();
            std::vector<RawChunk> chunks = split_chunks(build_file(f, false));
            // line 6: reload of slot 5 names register 3; make the pixel at the start of slot 5 (x = 32*5-2 = 158 on this even line) use register 3
            const size_t rb = 80;
            std::vector<uint8_t>& body = find_chunk(chunks, "BODY")->data;
            const size_t y = 6;
            const int x = 32 * 5 - f.lines[y].slot_offset;
            for (int p = 0; p < 4; ++p) {
                uint8_t& byte = body[(y * 4 + static_cast<size_t>(p)) * rb + static_cast<size_t>(x / 8)];
                const uint8_t bit = static_cast<uint8_t>(0x80 >> (x % 8));
                byte = static_cast<uint8_t>(p < 2 ? byte | bit : byte & ~bit);  // register 3 = planes 0 and 1
            }
            refused("the first pixel of a slot with the register that is reloaded there", join_chunks(chunks), "reloaded");
        }
    }

    // bit flips and cut-off files: always an answer, never a crash, and what is accepted is a picture the hardware can show
    {
        const std::vector<uint8_t> good = build_file(samples[6].frame, true);
        uint32_t seed = 12345;
        auto next = [&]() { seed = seed * 1664525u + 1013904223u; return seed >> 8; };
        int accepted = 0, refused_n = 0;
        bool all_valid = true;
        for (int i = 0; i < 600; ++i) {
            std::vector<uint8_t> b = good;
            const int flips = 1 + i % 3;
            for (int k = 0; k < flips; ++k) b[next() % b.size()] ^= static_cast<uint8_t>(1u << (next() % 8));
            HiresFrame back;
            if (parse_hires_ilbm(b.data(), b.size(), &back, nullptr)) {
                ++accepted;
                all_valid &= hires_frame_problems(back).empty();
            } else {
                ++refused_n;
            }
        }
        check(all_valid && refused_n > 0, "600 files with flipped bits: " + std::to_string(accepted) + " accepted (all valid frames), " + std::to_string(refused_n) + " refused");
        int cut_ok = 0;
        for (size_t n = 0; n < good.size(); n += 1 + n / 40) {
            HiresFrame back;
            if (parse_hires_ilbm(good.data(), n, &back, nullptr)) ++cut_ok;
        }
        check(cut_ok == 0, "no file that is cut off is accepted");
    }

    // the writer refuses what the hardware cannot show, and sizes that do not fit
    {
        std::vector<uint8_t> bytes;
        std::string err;
        HiresFrame bad = samples[3].frame;
        bad.lines[3].colors[0] = AmigaColor{1, 1, 1};
        check(!build_hires_ilbm(bad, {}, &bytes, &err) && err.find("hardware") != std::string::npos && bytes.empty(), "a frame with a problem is not written (" + err + ")");
        HiresFrame small = samples[0].frame;
        small.pixels.pop_back();
        check(!build_hires_ilbm(small, {}, &bytes, &err), "a frame whose tables do not match its size is not written");
        check(!build_hires_ilbm(HiresFrame{}, {}, &bytes, &err), "an empty frame is not written");
    }

    // files
    {
        const std::string path = std::string(RENDERHAM_TMPDIR) + "/multicolor_roundtrip.iff";
        std::string err;
        PchgInfo info;
        check(write_hires_ilbm(samples[4].frame, path, {}, &err, &info) && std::filesystem::exists(path) && info.chunk_written, "write_hires_ilbm writes a file" + err);
        HiresFrame back;
        check(read_hires_ilbm(path, &back, &err) && frame_difference(samples[4].frame, back).empty(), "read_hires_ilbm reads it back" + err);
        std::vector<uint8_t> bytes;
        {
            std::ifstream in(path, std::ios::binary);  // closed before the file is removed: Windows cannot remove an open file
            bytes.assign(std::istreambuf_iterator<char>(in), std::istreambuf_iterator<char>());
        }
        check(bytes.size() >= 12 && rd32(bytes, 4) + 8 == bytes.size() && std::memcmp(bytes.data(), "FORM", 4) == 0 && std::memcmp(&bytes[8], "ILBM", 4) == 0, "the FORM size is the size of the file");
        remove_file(path);
        check(!read_hires_ilbm(path, &back, &err) && err.find("could not open") != std::string::npos, "reading a file that is not there is refused");
        check(!write_hires_ilbm(samples[0].frame, std::string(RENDERHAM_TMPDIR) + "/no-such-dir/x.iff", {}, &err) && err.find("could not open") != std::string::npos,
              "writing into a folder that is not there is refused");
        // a Dynamic HiRes file of write_hires_pchg_ilbm is a plain ILBM for this reader
        const std::string old = std::string(RENDERHAM_TMPDIR) + "/old_dynamic.iff";
        IlbmWriteOptions wo;
        check(write_hires_pchg_ilbm(samples[0].frame, old, wo, &err) && !read_hires_ilbm(old, &back, &err) && err.find("no HMCH") != std::string::npos,
              "a file from write_hires_pchg_ilbm (no HMCH) is refused as not hires multicolor");
        remove_file(old);
    }
}

// ---- the structure map (ham_maps.hpp) ----

// ---- reading a Dynamic HiRes file (PCHG): read_hires_pchg_ilbm(), read_hires_file() ----

bool parse_pchg_ok(const std::vector<uint8_t>& bytes, HiresFrame* out = nullptr, std::string* err = nullptr) {
    HiresFrame tmp;
    return parse_hires_pchg_ilbm(bytes.data(), bytes.size(), out ? out : &tmp, err);
}

std::vector<uint8_t> read_bytes(const std::string& path) {
    std::ifstream in(path, std::ios::binary);
    return std::vector<uint8_t>((std::istreambuf_iterator<char>(in)), std::istreambuf_iterator<char>());
}

void put_be16(std::vector<uint8_t>& b, size_t pos, unsigned v) {
    b[pos] = static_cast<uint8_t>(v >> 8);
    b[pos + 1] = static_cast<uint8_t>(v);
}

void test_pchg_reader() {
    std::printf("reading a Dynamic HiRes (PCHG) file\n");
    const std::string dir = RENDERHAM_TMPDIR;

    // what the writer makes comes back, and the independent parser of this test sees the same picture in the file
    struct Sample { std::string name; HiresFrame frame; };
    std::vector<Sample> samples;
    samples.push_back({"banded, 96 lines", encode(banded_picture(640, 96), "floyd-steinberg", nullptr, false)});
    samples.push_back({"cells, optimised", encode_optimized(cells_picture(640, 64), 2, false, false, false, false)});
    {
        HiresFrame lace = encode(banded_picture(640, 64), "floyd-steinberg", nullptr, false);
        lace.lace = true;
        samples.push_back({"interlaced", lace});
    }
    {
        HiresFrame flat = encode(flat_picture(640, 16, RGBf{0.2f, 0.6f, 0.4f}), "floyd-steinberg", nullptr, false);
        for (auto& line : flat.lines) line = flat.lines[0];  // no palette change at all: no PCHG chunk
        samples.push_back({"flat, no PCHG chunk", flat});
    }
    for (const Sample& smp : samples) {
        for (const bool compress : {true, false}) {
            const std::string what = smp.name + (compress ? ", ByteRun1" : ", uncompressed");
            const std::string path = dir + "/pchg_reader.iff";
            IlbmWriteOptions wo;
            wo.compress = compress;
            wo.lace = smp.frame.lace;
            std::string err;
            check(write_hires_pchg_ilbm(smp.frame, path, wo, &err), what + ": the file is written " + err);
            HiresFrame back;
            check(read_hires_pchg_ilbm(path, &back, &err), what + ": it reads back: " + err);
            check(frame_difference(smp.frame, back).empty(), what + ": the same frame comes back (" + frame_difference(smp.frame, back) + ")");
            check(hires_frame_problems(back).empty() && back.sprite_band_lines == 0 && back.sprite_pixels.empty(), what + ": a frame the hardware can show, without sprites");
            check(same_picture(parse_ilbm(path), back), what + ": the parser written from the specification sees the same picture");
            HiresFrame any;
            HiresFileKind kind = HiresFileKind::Multicolor;
            check(read_hires_file(path, &any, &kind, &err) && kind == HiresFileKind::DynamicHires && frame_difference(smp.frame, any).empty(),
                  what + ": read_hires_file() finds out that it is Dynamic HiRes");
        }
    }

    // hires multicolor and Dynamic HiRes are told apart by the HMCH chunk
    {
        const HiresFrame mc = encode_optimized(banded_picture(640, 32), 0, true, false);
        const std::vector<uint8_t> file = build_file(mc, true);
        std::string err;
        check(!parse_pchg_ok(file, nullptr, &err) && err.find("multicolor") != std::string::npos, "a hires multicolor file is refused by the PCHG reader: " + err);
        HiresFrame back;
        HiresFileKind kind = HiresFileKind::DynamicHires;
        check(parse_hires_file(file.data(), file.size(), &back, &kind, &err) && kind == HiresFileKind::Multicolor && frame_difference(mc, back).empty(),
              "read_hires_file() reads it as hires multicolor " + err);
        const HiresFrame& dyn = samples[0].frame;
        std::vector<uint8_t> dfile;
        {
            const std::string path = dir + "/pchg_for_multicolor_reader.iff";
            write_hires_pchg_ilbm(dyn, path);
            dfile = read_bytes(path);
        }
        check(!parse_ok(dfile, nullptr, &err) && !err.empty(), "the multicolor reader refuses a Dynamic HiRes file: " + err);
        // a Dynamic HiRes frame in the multicolor format (build_hires_ilbm) is a multicolor file with a PCHG chunk, and is read as one
        const std::vector<uint8_t> both = build_file(dyn, true);
        check(parse_hires_file(both.data(), both.size(), &back, &kind, &err) && kind == HiresFileKind::Multicolor, "a Dynamic HiRes frame saved in the multicolor format is read as such");
    }

    // a file that another program could write: StartLine 0 with a change on line 0, the mask over two longs
    {
        HiresFrame f = samples[0].frame;
        f.lines.resize(40);
        f.height = 40;
        f.pixels.resize(640u * 40u);
        for (int y = 0; y < 40; ++y) f.lines[static_cast<size_t>(y)].colors = f.lines[0].colors;  // one palette; the file changes it by hand
        const std::string path = dir + "/pchg_hand.iff";
        write_hires_pchg_ilbm(f, path);
        std::vector<RawChunk> chunks = split_chunks(read_bytes(path));
        check(!find_chunk(chunks, "PCHG"), "(the frame without palette changes has no PCHG chunk)");
        // line 0: register 3 = $123; line 33: register 5 = $FA0 and register 3 = $456
        std::vector<uint8_t> pchg(20, 0);
        put_be16(pchg, 0, 0);
        put_be16(pchg, 2, 1);
        put_be16(pchg, 4, 0);
        put_be16(pchg, 6, 40);
        pchg.resize(20 + 8, 0);
        pchg[20] |= 0x80;        // line 0
        pchg[20 + 4] |= 0x40;    // line 33 = bit 1 of the second long
        auto add16 = [&](unsigned v) { pchg.push_back(static_cast<uint8_t>(v >> 8)); pchg.push_back(static_cast<uint8_t>(v)); };
        pchg.push_back(1); pchg.push_back(0); add16(3u << 12 | 0x123);
        pchg.push_back(2); pchg.push_back(0); add16(5u << 12 | 0xFA0); add16(3u << 12 | 0x456);
        chunks.insert(chunks.begin() + 3, RawChunk{"PCHG", pchg});
        chunks.insert(chunks.begin() + 1, RawChunk{"ANNO", {'h', 'i', '!'}});  // a chunk it does not know, of odd length
        const std::vector<uint8_t> file = join_chunks(chunks);
        HiresFrame back;
        std::string err;
        check(parse_pchg_ok(file, &back, &err), "a PCHG chunk that starts at line 0 is read: " + err);
        const bool ok = back.height == 40 && back.lines[0].colors[3] == AmigaColor{1, 2, 3} && back.lines[32].colors[3] == AmigaColor{1, 2, 3} &&
                        back.lines[33].colors[3] == AmigaColor{4, 5, 6} && back.lines[33].colors[5] == AmigaColor{15, 10, 0} &&
                        back.lines[39].colors[5] == AmigaColor{15, 10, 0} && back.lines[32].colors[5] == f.lines[0].colors[5] &&
                        back.lines[10].colors[7] == f.lines[0].colors[7];
        check(ok, "a change applies from its own line on, and only to the registers it names");
        check(!back.lace && !back.common_background, "no CAMG interlace bit: not interlaced");
    }

    // refusals, each with a message, and the frame is left alone
    {
        const HiresFrame& f = samples[0].frame;
        const std::string path = dir + "/pchg_ref.iff";
        IlbmWriteOptions wo;
        wo.compress = false;
        write_hires_pchg_ilbm(f, path, wo);
        const std::vector<uint8_t> good = read_bytes(path);
        const std::vector<RawChunk> chunks = split_chunks(good);
        check(parse_pchg_ok(good), "(the reference file is read)");

        auto refused = [&](const std::string& what, const std::vector<uint8_t>& bytes, const std::string& word) {
            HiresFrame keep = samples[1].frame, probe = keep;
            std::string err;
            const bool ok = parse_hires_pchg_ilbm(bytes.data(), bytes.size(), &probe, &err);
            check(!ok && err.find(word) != std::string::npos, what + ": refused, saying \"" + word + "\" (" + (ok ? "accepted" : err) + ")");
            check(frame_difference(keep, probe).empty(), what + ": the frame is not touched");
        };
        auto patched = [&](const std::string& id, const std::function<void(std::vector<uint8_t>&)>& fn) {
            std::vector<RawChunk> c = chunks;
            fn(find_chunk(c, id)->data);
            return join_chunks(c);
        };

        refused("PCHG with Huffman compression", patched("PCHG", [](std::vector<uint8_t>& d) { put_be16(d, 0, 1); }), "Huffman");
        refused("PCHG with an unknown compression", patched("PCHG", [](std::vector<uint8_t>& d) { put_be16(d, 0, 7); }), "unknown compression");
        refused("PCHG with 32-bit changes", patched("PCHG", [](std::vector<uint8_t>& d) { put_be16(d, 2, 2); }), "32-bit");
        refused("PCHG with unknown flags", patched("PCHG", [](std::vector<uint8_t>& d) { put_be16(d, 2, 0); }), "unknown flags");
        refused("PCHG that starts above the picture", patched("PCHG", [](std::vector<uint8_t>& d) { put_be16(d, 4, 0xFFFF); }), "outside the picture");
        refused("PCHG that starts below the picture", patched("PCHG", [](std::vector<uint8_t>& d) { put_be16(d, 4, 90); }), "outside the picture");
        refused("PCHG too short for its header", patched("PCHG", [](std::vector<uint8_t>& d) { d.resize(12); }), "too short");
        refused("PCHG cut off in the middle of the line data", patched("PCHG", [](std::vector<uint8_t>& d) { d.resize(d.size() - 3); }), "over the end");
        refused("PCHG with bytes after the changes", patched("PCHG", [](std::vector<uint8_t>& d) { d.push_back(0); d.push_back(0); }), "longer than its changes");
        refused("PCHG that names more lines than it has mask for", patched("PCHG", [](std::vector<uint8_t>& d) { put_be16(d, 6, 65535); }), "line mask");
        refused("PCHG that changes registers 16 to 31", patched("PCHG", [](std::vector<uint8_t>& d) {
                    // the first changed line: ChangeCount32 = 1 (and the count of its words grows with it, so the size stays right)
                    const size_t line_count = static_cast<size_t>(d[6]) << 8 | d[7];
                    const size_t first = 20 + (line_count + 31) / 32 * 4;
                    d[first + 1] = 1;
                    d.push_back(0); d.push_back(0);
                }), "registers 16 to 31");
        refused("CAMG with HAM", patched("CAMG", [](std::vector<uint8_t>& d) { put_be16(d, 2, 0x8800); }), "HAM");
        refused("CAMG without HIRES", patched("CAMG", [](std::vector<uint8_t>& d) { put_be16(d, 2, 0); }), "not a HiRes");
        refused("5 bitplanes", patched("BMHD", [](std::vector<uint8_t>& d) { d[8] = 5; }), "bitplanes");
        refused("a mask plane", patched("BMHD", [](std::vector<uint8_t>& d) { d[9] = 1; }), "masking");
        refused("an unknown BODY compression", patched("BMHD", [](std::vector<uint8_t>& d) { d[10] = 2; }), "compression");
        refused("width 0", patched("BMHD", [](std::vector<uint8_t>& d) { put_be16(d, 0, 0); }), "not supported");
        refused("a CMAP of 8 colours", patched("CMAP", [](std::vector<uint8_t>& d) { d.resize(24); }), "CMAP");
        refused("a BODY that is too short", patched("BODY", [](std::vector<uint8_t>& d) { d.resize(d.size() - 100); }), "BODY");
        {
            std::vector<RawChunk> c = chunks;
            c.erase(c.begin() + 1);  // CMAP
            refused("no CMAP", join_chunks(c), "CMAP");
        }
        {
            std::vector<RawChunk> c = chunks;
            c.push_back(c.back());
            refused("two BODY chunks", join_chunks(c), "twice");
        }
        {
            IlbmWriteOptions ro;
            ro.compress = true;
            write_hires_pchg_ilbm(f, path, ro);
            std::vector<RawChunk> c = split_chunks(read_bytes(path));
            std::vector<uint8_t>& b = find_chunk(c, "BODY")->data;
            b.resize(b.size() / 2);
            refused("a ByteRun1 BODY that ends early", join_chunks(c), "BODY");
        }
        refused("a file cut off in the middle", std::vector<uint8_t>(good.begin(), good.begin() + static_cast<std::ptrdiff_t>(good.size() / 2)), "cut off");
        refused("something that is not IFF", std::vector<uint8_t>(64, 'x'), "not an IFF");
        refused("an empty file", std::vector<uint8_t>(), "not an IFF");
        {
            std::vector<uint8_t> notilbm = good;
            notilbm[8] = '8'; notilbm[9] = 'S'; notilbm[10] = 'V'; notilbm[11] = 'X';
            refused("an IFF that is not an ILBM", notilbm, "not an IFF ILBM");
        }
        std::string err;
        HiresFrame nothing;
        check(!read_hires_pchg_ilbm(dir + "/there_is_no_such_file.iff", &nothing, &err) && !err.empty(), "a missing file is reported: " + err);
        check(!read_hires_file(dir + "/there_is_no_such_file.iff", &nothing, nullptr, &err) && !err.empty(), "a missing file is reported by read_hires_file() too");
        check(!parse_hires_pchg_ilbm(good.data(), good.size(), nullptr, &err), "no output frame is refused, not crashed on");

        // a HAM6 file of this program is a picture the viewer cannot show: it says so
        {
            HAM6Frame ham;
            ham.width = 32;
            ham.height = 4;
            ham.palette.colors.assign(16, AmigaColor{});
            ham.pixel_codes.assign(32u * 4u, 0);
            const std::string hp = dir + "/ham_for_pchg_reader.iff";
            std::string werr;
            if (write_ham6_ilbm(ham, hp, {}, &werr)) {
                const std::vector<uint8_t> hb = read_bytes(hp);
                refused("a HAM6 picture", hb, "HAM");
            } else {
                check(false, "(a HAM6 file for the refusal test) " + werr);
            }
        }
    }
}

void test_hires_map() {
    std::printf("structure map\n");
    // 16 lines of 16 pixels, all of colour 1 (a mid grey), only the palettes differ from line to line:
    //   0 the first palette          1 the same palette (no change)          2 registers 2..4 change (3)
    //   3 registers 8..15 change (8) 4 a line of 3 bitplanes                 5 registers 0..7 as in line 4 and
    //   registers 8..15 as in line 3 (what a line of 3 bitplanes leaves alone: no change); 6.. as line 5.
    // Two bands of 8 lines for the sprite pixel in line 2.
    constexpr int kH = 16;
    HiresFrame f;
    f.width = 16;
    f.height = kH;
    f.common_background = false;
    f.lines.resize(kH);
    f.pixels.assign(16 * kH, 1);
    auto base = [](int i) { return AmigaColor{static_cast<uint8_t>(i), static_cast<uint8_t>(15 - i), 8}; };
    for (int y = 0; y < kH; ++y)
        for (int i = 0; i < 16; ++i) f.lines[static_cast<size_t>(y)].colors[static_cast<size_t>(i)] = base(i);
    for (int y = 0; y < kH; ++y) f.lines[static_cast<size_t>(y)].colors[1] = AmigaColor{8, 8, 8};
    for (int i = 2; i <= 4; ++i)
        for (int y = 2; y < kH; ++y) f.lines[static_cast<size_t>(y)].colors[static_cast<size_t>(i)] = AmigaColor{15, 0, static_cast<uint8_t>(i)};
    for (int i = 8; i < 16; ++i)
        for (int y = 3; y < kH; ++y) f.lines[static_cast<size_t>(y)].colors[static_cast<size_t>(i)] = AmigaColor{static_cast<uint8_t>(15 - i), 3, 3};
    f.lines[4].mode = HiresLineMode::Planes3;  // colors[8..] of a 3-bitplane line are not registers
    f.lines[4].slot_offset = 2;
    f.sprite_band_lines = sprite_band_lines(false);
    f.sprite_bands.resize(kH / f.sprite_band_lines);
    for (SpriteBand& band : f.sprite_bands) band.colors[5] = AmigaColor{15, 8, 0};
    f.sprite_pixels.assign(16 * kH, 0);
    f.sprite_pixels[static_cast<size_t>(2) * 16 + 3] = 5;

    const Image map = make_hires_map(f);
    const Image decoded = decode_hires(f);
    check(map.width() == 16 && map.height() == kH, "the map has the size of the frame");
    check(make_hires_map(HiresFrame{}).empty(), "an empty frame gives an empty map");
    HiresFrame wrong = f;
    wrong.lines.pop_back();
    check(make_hires_map(wrong).empty(), "so does a frame whose lines do not match its height");

    auto grey = [&](int y) {
        const RGBf c = map.at(8, y);
        return std::fabs(c.r - c.g) < 0.01f && std::fabs(c.g - c.b) < 0.01f;
    };
    check(grey(0) && grey(1) && grey(5), "lines without a change are grey (first line, same palette, registers 8..15 carried over a 3-bitplane line)");
    check(map.at(8, 1).r < decoded.at(8, 1).r && map.at(8, 1).r > 0.f, "and the picture is dimmed, not hidden");
    const RGBf g2 = map.at(8, 2), r3 = map.at(8, 3), b4 = map.at(8, 4);
    check(g2.g > g2.r + 0.2f && g2.g > g2.b + 0.2f, "3 changes: green");
    check(r3.r > r3.g + 0.2f && r3.r > r3.b + 0.2f, "8 changes (more than the 7 that PCHG advises): red");
    check(b4.b > b4.r + 0.2f && b4.b > b4.g + 0.2f, "a line of 3 bitplanes: blue");
    const RGBf sp = map.at(3, 2), next = map.at(4, 2);
    check(sp.r > sp.g + 0.1f && sp.g > sp.b + 0.2f, "a sprite pixel: orange");
    check(next.g > next.r + 0.2f, "its neighbour keeps the colour of the line (green)");
    HiresFrame seven = f;  // 7 changes: still green
    seven.lines[3].colors[15] = seven.lines[2].colors[15];
    const RGBf g7 = make_hires_map(seven).at(8, 3);
    check(g7.g > g7.r + 0.2f, "7 changes: still green");

    // real frames, both modes: the size of the picture, deterministic, and not the plain picture
    const Image src = banded_picture(640, 64);
    ConversionPipeline pipeline;
    for (const DisplayMode m : {DisplayMode::DynamicHires, DisplayMode::HiresMulticolor}) {
        ConversionOptions o;
        o.display_mode = m;
        o.target_width = 640;
        o.target_height = 64;
        o.fit_mode = FitMode::Stretch;
        o.hires_optimize_passes = 0;
        const PreviewResult pv = pipeline.preview_source(src, o);
        const Image a = make_hires_map(pv.hires_frame), b = make_hires_map(pv.hires_frame);
        bool same = a.width() == 640 && a.height() == 64 && b.width() == 640;
        bool differs = false;
        for (int y = 0; same && y < 64; ++y)
            for (int x = 0; x < 640; ++x) {
                if (a.at(x, y).r != b.at(x, y).r || a.at(x, y).g != b.at(x, y).g || a.at(x, y).b != b.at(x, y).b) same = false;
                if (a.at(x, y).r != pv.decoded.at(x, y).r) differs = true;
            }
        check(pv.success && same && differs, std::string("the map of a converted picture (") + (m == DisplayMode::DynamicHires ? "Dynamic HiRes" : "hires multicolor") + ") has its size and is repeatable");
    }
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
    check(pv.hires_stats.max_colors_per_line > 0 && pv.hires_stats.max_colors_per_line <= 28 + kSpriteColors && pv.hires_stats.colors_in_picture > 16,
          "statistics are filled in");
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
    remove_file(out_iff);
    src.save_png(src_png);

    // Hires multicolor is saved with the extension chunks, and reading the file gives back exactly the
    // previewed frame: as it is, without the sprites, without ByteRun1, interlaced.
    PreviewResult mprev = pipeline.preview(src_png, o);  // from the same PNG, not the float picture
    ConversionResult cr = pipeline.convert(src_png, out_iff, o);
    check(cr.success && std::filesystem::exists(out_iff), "convert() saves hires multicolor (" + cr.error_message + ")");
    check(cr.hires_stats.max_colors_per_line == mprev.hires_stats.max_colors_per_line && cr.lace == mprev.lace &&
              cr.mean_oklab_error == mprev.mean_oklab_error,
          "ConversionResult carries the colour counts, the interlace decision and the error");
    {
        HiresFrame back;
        std::string err;
        const bool ok = read_hires_ilbm(out_iff, &back, &err);
        check(ok && mprev.success && frame_difference(mprev.hires_frame, back).empty(),
              "the saved file reads back as the previewed frame (" + err + frame_difference(mprev.hires_frame, back) + ")");
        check(back.common_background && back.sprite_band_lines != 0 && cr.hires_stats.planes3_lines > 0 && cr.hires_stats.sprite_pixels > 0,
              "and the picture does use 3-bitplane lines and sprites");
    }
    struct MulticolorVariant {
        const char* what;
        bool sprites, compress, lace;
        int optimize;
    };
    for (const MulticolorVariant v : {MulticolorVariant{"without sprites", false, true, false, 4},
                                       MulticolorVariant{"without ByteRun1", true, false, false, 4},
                                       MulticolorVariant{"interlaced", true, true, true, 4},
                                       MulticolorVariant{"without the optimiser", true, true, false, 0}}) {
        ConversionOptions mo = o;
        mo.hires_sprites = v.sprites;
        mo.compress = v.compress;
        mo.lace = v.lace;
        mo.hires_optimize_passes = v.optimize;
        const std::string var_iff = std::string(RENDERHAM_TMPDIR) + "/hires_variant.iff";
        remove_file(var_iff);
        ConversionResult vr = pipeline.convert(src_png, var_iff, mo);
        PreviewResult vp = pipeline.preview(src_png, mo);
        HiresFrame back;
        std::string err;
        const bool ok = vr.success && read_hires_ilbm(var_iff, &back, &err);
        check(ok && vp.success && frame_difference(vp.hires_frame, back).empty() && back.lace == v.lace && vr.lace == v.lace &&
                  (back.sprite_band_lines != 0) == v.sprites,
              std::string("hires multicolor ") + v.what + ": the file reads back as the previewed frame (" + vr.error_message + err + ")");
    }
    {
        // the same picture compressed and not: the file gets bigger without ByteRun1, but the frame is the same
        ConversionOptions raw = o;
        raw.compress = false;
        const std::string raw_iff = std::string(RENDERHAM_TMPDIR) + "/hires_raw.iff";
        check(pipeline.convert(src_png, raw_iff, raw).success &&
                  std::filesystem::file_size(raw_iff) > std::filesystem::file_size(out_iff),
              "ByteRun1 makes the file smaller");
    }
    check(!pipeline.convert(src_png, std::string(RENDERHAM_TMPDIR) + "/no-such-dir/x.iff", o).success,
          "an unwritable path fails for hires multicolor too");

    // Dynamic HiRes can be saved: IFF ILBM with PCHG, and the file shows what the preview shows.
    ConversionOptions dyn_save = o;
    dyn_save.display_mode = DisplayMode::DynamicHires;
    ConversionResult dr = pipeline.convert(src_png, out_iff, dyn_save);
    check(dr.success && std::filesystem::exists(out_iff), "convert() saves Dynamic HiRes (" + dr.error_message + ")");
    check(dr.pchg.chunk_written && dr.pchg.total_changes > 0 && dr.hires_stats.max_colors_per_line <= 16,
          "ConversionResult carries the PCHG figures and the colour counts");
    PreviewResult dprev = pipeline.preview(src_png, dyn_save);  // from the same PNG, not the float picture
    const ParsedIlbm dp = parse_ilbm(out_iff);
    check(dprev.success && dp.ok && same_picture(dp, dprev.hires_frame), "the saved file is exactly the previewed frame");

    // interlace: forced here (64 lines would be auto-off); the file says LACE and keeps every palette
    ConversionOptions dyn_lace = dyn_save;
    dyn_lace.lace = true;
    const std::string lace_iff = std::string(RENDERHAM_TMPDIR) + "/hires_lace.iff";
    ConversionResult lr = pipeline.convert(src_png, lace_iff, dyn_lace);
    const ParsedIlbm lp = parse_ilbm(lace_iff);
    check(lr.success && lr.lace && lp.ok && (lp.camg & 0x4u) != 0 && lr.pchg.odd_laced_line_changes > 0,
          "an interlaced Dynamic HiRes picture is saved with LACE and odd-line changes counted");
    check(same_picture(lp, pipeline.preview(src_png, dyn_lace).hires_frame), "and shows the previewed frame");

    // strict PCHG through the pipeline: within the limits, also when interlace is forced
    for (const bool lace : {false, true}) {
        ConversionOptions st = dyn_save;
        st.strict_pchg = true;
        st.lace = lace;
        const std::string st_iff = std::string(RENDERHAM_TMPDIR) + "/hires_strict.iff";
        ConversionResult sr = pipeline.convert(src_png, st_iff, st);
        const ParsedIlbm sp = parse_ilbm(st_iff);
        check(sr.success && sp.ok && sr.pchg.max_changes <= kPchgPolicyMaxChanges && sr.pchg.odd_laced_line_changes == 0,
              std::string("strict PCHG via convert(), ") + (lace ? "interlaced" : "not interlaced") + ": within the limits");
        check(same_picture(sp, pipeline.preview(src_png, st).hires_frame), "and the file is the previewed frame");
    }
    ConversionOptions bad_strict = o;  // hires multicolor
    bad_strict.strict_pchg = true;
    check(!validate_options(bad_strict).empty(), "strict PCHG is refused for hires multicolor");
    bad_strict.display_mode = DisplayMode::Ham6;
    bad_strict.target_width = 320;
    check(!validate_options(bad_strict).empty(), "and for HAM6");

    // an unwritable path fails cleanly
    ConversionResult br = pipeline.convert(src_png, std::string(RENDERHAM_TMPDIR) + "/no-such-dir/x.iff", dyn_save);
    check(!br.success && br.error_message.find("failed to write") != std::string::npos, "an unwritable path is reported");
}

// ---- the look (hires_look.hpp) and the detail weight ----

void test_look_and_detail() {
    std::printf("look and detail\n");
    const ConversionOptions defaults;

    // the stations
    const std::vector<HiresLookInfo>& looks = hires_looks();
    check(looks.size() == 3 && looks[0].look == kHiresLookSharp && looks[1].look == kHiresLookFlatPanel && looks[2].look == kHiresLookCrt &&
              kHiresLookMax == kHiresLookCrt,
          "three stations, at 0, 1 and 2");
    check(std::string(looks[0].key) == "sharp" && std::string(looks[1].key) == "flat" && std::string(looks[2].key) == "crt", "their keys are sharp, flat, crt");
    check(looks[0].blur_sigma == defaults.hires_blur_sigma && looks[0].detail == defaults.hires_detail,
          "sharp is the default of ConversionOptions, so an untouched conversion is the sharp look");
    for (const HiresLookInfo& l : looks) {
        const HiresLookValues v = hires_look_values(l.look);
        check(v.blur_sigma == l.blur_sigma && v.detail == l.detail, std::string(l.key) + ": the values at its place are exactly its own");
        check(find_hires_look(l.key) == &l, std::string(l.key) + ": found by its key");
        check(l.blur_sigma >= 0.f && l.blur_sigma <= 5.f && l.detail >= 0.f && l.detail <= 100.f, std::string(l.key) + ": inside what --blur and --detail accept");
    }
    check(find_hires_look("") == nullptr && find_hires_look("Flat") == nullptr && find_hires_look("lcd") == nullptr, "an unknown or differently spelled key is not found");
    // the way between: more blur, less detail weight, never the other way round; linear blur, geometric detail
    {
        bool blur_rises = true, detail_falls = true;
        float prev_blur = -1.f, prev_detail = 1e9f;
        for (int i = 0; i <= 200; ++i) {
            const HiresLookValues v = hires_look_values(i / 100.f);
            if (v.blur_sigma < prev_blur) blur_rises = false;
            if (v.detail > prev_detail) detail_falls = false;
            prev_blur = v.blur_sigma;
            prev_detail = v.detail;
        }
        check(blur_rises && detail_falls, "from sharp to CRT the blur never falls and the detail weight never rises");
        const HiresLookValues mid = hires_look_values(1.5f);
        check(std::fabs(mid.blur_sigma - (looks[1].blur_sigma + looks[2].blur_sigma) / 2.f) < 1e-6f &&
                  std::fabs(mid.detail - std::sqrt(looks[1].detail * looks[2].detail)) < 1e-5f,
              "half way between flat and CRT: the mean of the blurs, the geometric mean of the detail weights");
    }
    {
        const HiresLookValues below = hires_look_values(-3.f), above = hires_look_values(9.f), nan = hires_look_values(std::nanf(""));
        check(below.blur_sigma == looks[0].blur_sigma && below.detail == looks[0].detail && above.blur_sigma == looks[2].blur_sigma &&
                  above.detail == looks[2].detail && nan.blur_sigma == looks[0].blur_sigma && nan.detail == looks[0].detail,
              "a look outside the scale (or NaN) counts as the nearest end, NaN as sharp");
    }

    // the profiles carry the number of optimiser rounds of the hires modes
    {
        const auto& profiles = quality_profiles();
        check(profiles[0].hires_optimize_passes == 2 && profiles[1].hires_optimize_passes == 4 && profiles[2].hires_optimize_passes == 8,
              "fast, standard, best are 2, 4 and 8 rounds");
        check(quality_profile(QualityProfile::Standard).hires_optimize_passes == defaults.hires_optimize_passes, "standard is the default number of rounds");
        ConversionOptions o;
        apply_quality_profile(quality_profile(QualityProfile::Best), &o);
        check(o.hires_optimize_passes == 8, "applying a profile sets the rounds");
        check(matching_quality_profile(o) == QualityProfile::Best, "and the profile is still recognised");
        o.hires_optimize_passes = 3;
        check(matching_quality_profile(o) == QualityProfile::Best, "the rounds do not take part in recognising a profile (HAM6 has none)");
    }

    // the detail weight reaches the optimiser, and only with the optimiser
    const Image cells = cells_picture(640, 64);
    ConversionPipeline pipeline;
    ConversionOptions o;
    o.display_mode = DisplayMode::HiresMulticolor;
    o.target_width = 640;
    o.target_height = 64;
    o.fit_mode = FitMode::Stretch;
    o.hires_blur_sigma = 1.0f;
    o.hires_detail = 2.0f;
    const PreviewResult strict_detail = pipeline.preview_source(cells, o);
    o.hires_detail = 0.2f;
    const PreviewResult loose_detail = pipeline.preview_source(cells, o);
    check(strict_detail.success && loose_detail.success && hires_frame_problems(loose_detail.hires_frame).empty(), "both detail weights give a valid frame");
    check(strict_detail.decoded.width() == loose_detail.decoded.width() && strict_detail.hires_frame.pixels != loose_detail.hires_frame.pixels,
          "a different detail weight gives a different picture");
    check(loose_detail.mean_oklab_error > strict_detail.mean_oklab_error,
          "a small detail weight dithers more: the error of the single pixels is larger (" + std::to_string(loose_detail.mean_oklab_error) + " against " +
              std::to_string(strict_detail.mean_oklab_error) + ")");
    o.hires_optimize_passes = 0;
    const PreviewResult off_a = pipeline.preview_source(cells, o);
    o.hires_detail = 5.0f;
    o.hires_blur_sigma = 2.0f;
    const PreviewResult off_b = pipeline.preview_source(cells, o);
    check(off_a.success && off_b.success && off_a.hires_frame.pixels == off_b.hires_frame.pixels && off_a.hires_frame.lines.size() == off_b.hires_frame.lines.size(),
          "without the optimiser neither the blur nor the detail weight changes anything");

    // the same numbers through the look: the default conversion is the sharp look
    {
        ConversionOptions a;
        a.display_mode = DisplayMode::HiresMulticolor;
        a.target_width = 640;
        a.target_height = 64;
        a.fit_mode = FitMode::Stretch;
        ConversionOptions b = a;
        const HiresLookValues sharp = hires_look_values(kHiresLookSharp);
        b.hires_blur_sigma = sharp.blur_sigma;
        b.hires_detail = sharp.detail;
        check(pipeline.preview_source(cells, a).hires_frame.pixels == pipeline.preview_source(cells, b).hires_frame.pixels,
              "the sharp look gives the picture of an untouched conversion");
    }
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
    remove_file(preview);
    std::string out;
    int rc = run("--mode hires-multicolor -i \"" + in + "\" --preview \"" + preview + "\" --height 64 --fit stretch", &out);
    check(rc == 0 && out.find("colors per line") != std::string::npos, "--mode hires-multicolor with --preview works");
    check(std::filesystem::exists(preview), "the preview file exists");
    auto img = Image::load(preview);
    check(img && img->width() == 640 && img->height() == 64, "the preview is 640x64");

    rc = run("--mode hires-multicolor -i \"" + in + "\" --preview \"" + preview + "\" --height 64 --fit stretch --optimize 0 --no-sprites", &out);
    check(rc == 0 && out.find("sprite pixels: 0") != std::string::npos, "--optimize 0 and --no-sprites are accepted");
    rc = run("--mode hires-multicolor -i \"" + in + "\" --preview \"" + preview + "\" --height 64 --fit stretch --optimize 2 --blur 1.0", &out);
    check(rc == 0 && out.find("colors per line") != std::string::npos, "--optimize 2 --blur 1.0 are accepted");
    rc = run("--mode hires-multicolor -i \"" + in + "\" --preview \"" + preview + "\" --blur 9", &out);
    check(rc == 1, "--blur 9 is refused");
    {
        const std::string base = "--mode hires-multicolor -i \"" + in + "\" --preview \"" + preview + "\" --height 64 --fit stretch ";
        rc = run(base, &out);
        check(rc == 0 && out.find("optimiser: 4 rounds, blur 0.5, detail 2") != std::string::npos, "the status line names the optimiser and its two values");
        rc = run(base + "--optimize 0", &out);
        check(rc == 0 && out.find("dither=floyd-steinberg") != std::string::npos && out.find("optimiser:") == std::string::npos,
              "without the optimiser it names the ditherer instead");
        rc = run(base + "--look flat", &out);
        check(rc == 0 && out.find("blur 0.5, detail 0.3") != std::string::npos, "--look flat: blur 0.5, detail 0.3");
        rc = run(base + "--look crt", &out);
        check(rc == 0 && out.find("blur 1, detail 0.3") != std::string::npos, "--look crt: blur 1, detail 0.3");
        rc = run(base + "--look sharp", &out);
        check(rc == 0 && out.find("blur 0.5, detail 2") != std::string::npos, "--look sharp: the defaults");
        rc = run(base + "--look 1.5", &out);
        check(rc == 0 && out.find("blur 0.75, detail 0.3") != std::string::npos, "--look 1.5: the way between flat and CRT (" + out.substr(0, 160) + ")");
        rc = run(base + "--look flat --blur 1.5", &out);
        check(rc == 0 && out.find("blur 1.5, detail 0.3") != std::string::npos, "--blur given too wins over the look ...");
        rc = run(base + "--blur 1.5 --look flat", &out);
        check(rc == 0 && out.find("blur 1.5, detail 0.3") != std::string::npos, "... wherever it stands");
        rc = run(base + "--detail 1 --look crt", &out);
        check(rc == 0 && out.find("blur 1, detail 1") != std::string::npos, "--detail given too wins over the look");
        rc = run(base + "--detail 0.05", &out);
        check(rc == 0 && out.find("detail 0.05") != std::string::npos, "--detail 0.05 is accepted");
        rc = run(base + "--profile fast", &out);
        check(rc == 0 && out.find("optimiser: 2 rounds") != std::string::npos, "--profile fast in a hires mode: 2 rounds");
        rc = run(base + "--profile best", &out);
        check(rc == 0 && out.find("optimiser: 8 rounds") != std::string::npos, "--profile best: 8 rounds");
        rc = run(base + "--optimize 3 --profile best", &out);
        check(rc == 0 && out.find("optimiser: 3 rounds") != std::string::npos, "--optimize given too wins over the profile, in either order");
        rc = run(base + "--look sideways", &out);
        check(rc == 1 && out.find("--look expects") != std::string::npos && out.find("sharp") != std::string::npos && out.find("crt") != std::string::npos,
              "--look sideways is refused and the looks are named");
        rc = run(base + "--look 3", &out);
        check(rc == 1 && out.find("--look expects") != std::string::npos, "--look 3 is refused");
        rc = run(base + "--look -0.5", &out);
        check(rc == 1 && out.find("--look expects") != std::string::npos, "--look -0.5 is refused");
        rc = run(base + "--look 1x", &out);
        check(rc == 1 && out.find("--look expects") != std::string::npos, "--look 1x is refused");
        rc = run(base + "--detail -1", &out);
        check(rc == 1, "--detail -1 is refused");
        rc = run(base + "--detail 101", &out);
        check(rc == 1, "--detail 101 is refused");
        rc = run(base + "--detail nonsense", &out);
        check(rc == 1, "--detail nonsense is refused");

        // the look and its two values make the same file
        const std::string fa = std::string(RENDERHAM_TMPDIR) + "/cli_look_a.iff", fb = std::string(RENDERHAM_TMPDIR) + "/cli_look_b.iff";
        remove_file(fa);
        remove_file(fb);
        const std::string src = "--mode hires-multicolor -i \"" + in + "\" --height 64 --fit stretch ";
        const int ra = run(src + "--look flat -o \"" + fa + "\"", &out);
        const int rb = run(src + "--blur 0.5 --detail 0.3 -o \"" + fb + "\"", &out);
        const std::vector<uint8_t> ba = read_bytes(fa), bb = read_bytes(fb);
        check(ra == 0 && rb == 0 && !ba.empty() && ba == bb, "--look flat makes the file of --blur 0.5 --detail 0.3");
        remove_file(fa);
        remove_file(fb);
    }
    rc = run("--mode hires-multicolor -i \"" + in + "\"", &out);
    check(rc == 1 && out.find("--output or --preview") != std::string::npos, "without --output and --preview it refuses");
    {
        const std::string strict_iff = std::string(RENDERHAM_TMPDIR) + "/cli_strict.iff";
        remove_file(strict_iff);
        rc = run("--mode dynamic-hires --strict-pchg -i \"" + in + "\" -o \"" + strict_iff + "\" --height 64 --fit stretch", &out);
        check(rc == 0 && out.find("within the limits") != std::string::npos && out.find("warning") == std::string::npos,
              "--strict-pchg saves without a warning");
        const ParsedIlbm sp = parse_ilbm(strict_iff);
        check(sp.ok && sp.p_maxchg <= 7, "and the file keeps to 7 changes per line");
        rc = run("-i \"" + in + "\" -o \"" + strict_iff + "\" --strict-pchg", &out);
        check(rc == 1 && out.find("strict PCHG") != std::string::npos, "--strict-pchg without dynamic-hires is refused");
    }
    {
        const std::string mc_iff = std::string(RENDERHAM_TMPDIR) + "/cli_multicolor.iff";
        remove_file(mc_iff);
        remove_file(preview);
        rc = run("--mode hires-multicolor -i \"" + in + "\" -o \"" + mc_iff + "\" --preview \"" + preview + "\" --height 64 --fit stretch", &out);
        check(rc == 0 && out.find("HMCH") != std::string::npos && out.find("PCHG:") == std::string::npos && std::filesystem::exists(mc_iff) &&
                  std::filesystem::exists(preview),
              "hires-multicolor with --output saves the file (and the preview if asked) and says what is in it");
        HiresFrame back;
        std::string err;
        check(read_hires_ilbm(mc_iff, &back, &err) && back.width == 640 && back.lines.size() == 64 && back.common_background &&
                  back.sprite_band_lines != 0,
              "the CLI file reads back: 640x64, common background, sprites (" + err + ")");
        // what the file decodes to is what the preview PNG shows
        auto pimg = Image::load(preview);
        const Image dec = decode_hires(back);
        bool same = pimg && pimg->width() == dec.width() && pimg->height() == dec.height();
        for (int y = 0; same && y < dec.height(); ++y)
            for (int x = 0; same && x < dec.width(); ++x) {
                const RGBf a = pimg->at(x, y), b = dec.at(x, y);  // the PNG has 8 bits per channel
                same = std::fabs(a.r - b.r) < 1.5f / 255 && std::fabs(a.g - b.g) < 1.5f / 255 && std::fabs(a.b - b.b) < 1.5f / 255;
            }
        check(same, "and it decodes to the picture of the preview PNG");
        rc = run("--mode hires-multicolor -i \"" + in + "\" -o \"" + mc_iff + "\" --height 64 --fit stretch --no-sprites --no-compress", &out);
        HiresFrame nosp;
        check(rc == 0 && read_hires_ilbm(mc_iff, &nosp, &err) && nosp.sprite_band_lines == 0, "--no-sprites leaves the sprite chunks out of the file");
        rc = run("--mode hires-multicolor -i \"" + in + "\" -o \"" + std::string(RENDERHAM_TMPDIR) + "/no-such-dir/x.iff\" --height 64 --fit stretch", &out);
        check(rc == 1 && out.find("failed to write") != std::string::npos, "an unwritable output path is reported");
    }
    rc = run("--mode hires-multicolor -i \"" + in + "\" --preview \"" + preview + "\" --width 320", &out);
    check(rc == 1 && out.find("640") != std::string::npos, "--width 320 is refused with the reason");
    rc = run("--mode nonsense -i \"" + in + "\" -o x.iff", &out);
    check(rc == 1 && out.find("unknown --mode") != std::string::npos && out.find("dynamic-hires") != std::string::npos,
          "an unknown mode is refused and the modes are named");

    remove_file(preview);
    rc = run("--mode dynamic-hires -i \"" + in + "\" --preview \"" + preview + "\" --height 64 --fit stretch", &out);
    check(rc == 0 && out.find("(dynamic-hires,") != std::string::npos && std::filesystem::exists(preview),
          "--mode dynamic-hires with --preview works");
    rc = run("--mode dynamic-hires -i \"" + in + "\"", &out);
    check(rc == 1 && out.find("--output or --preview") != std::string::npos, "dynamic-hires without --output and --preview refuses");
    const std::string cli_iff = std::string(RENDERHAM_TMPDIR) + "/cli_dynamic.iff";
    remove_file(cli_iff);
    rc = run("--mode dynamic-hires -i \"" + in + "\" -o \"" + cli_iff + "\" --height 64 --fit stretch", &out);
    check(rc == 0 && out.find("PCHG:") != std::string::npos && std::filesystem::exists(cli_iff), "dynamic-hires with --output saves an IFF and reports the PCHG figures");
    const ParsedIlbm cp = parse_ilbm(cli_iff);
    check(cp.ok && cp.has_pchg && cp.width == 640 && cp.height == 64, "the CLI file parses: 640x64 with PCHG");
}

}  // namespace

int main() {
    test_decode_and_stats();
    test_encoder_invariants();
    test_dynamic_hires();
    test_pchg_file();
    test_strict_pchg();
    test_planes3_validator();
    test_planes3_encoder();
    test_sprite_validator();
    test_sprite_encoder();
    test_optimizer();
    test_hires_ilbm();
    test_pchg_reader();
    test_hires_map();
    test_flat_and_cancel();
    test_pipeline();
    test_look_and_detail();
    test_cli();
    if (g_failures) {
        std::printf("%d check(s) failed\n", g_failures);
        return 1;
    }
    std::printf("all hires checks passed\n");
    return 0;
}
