// SPDX-License-Identifier: MIT
// Copyright (c) 2026 rawbit (@ravvbit). AI-generated with Claude (Anthropic) under human direction; see README.md.
#include "aic/hires_ilbm.hpp"

#include <algorithm>
#include <array>
#include <cstring>
#include <fstream>
#include <iterator>

#include "aic/color_space.hpp"
#include "aic/limits.hpp"
#include "file_path.hpp"
#include "iff_common.hpp"
#include "pchg_chunk.hpp"

namespace aic {
namespace {

constexpr uint16_t kVersion = 1;
constexpr uint16_t kFlagLace = 0x0001;
constexpr uint16_t kFlagCommonBackground = 0x0002;
constexpr uint16_t kKnownFlags = kFlagLace | kFlagCommonBackground;
constexpr size_t kHmchSize = 20;
constexpr size_t kSpriteBandRecord = 8 + 2 * kSpriteColors;  // four x, fifteen colours
constexpr int kPlanes = 4;
constexpr uint32_t kCamgHires = 0x8000u;
constexpr uint32_t kCamgLace = 0x0004u;
constexpr uint32_t kCamgHam = 0x0800u;
constexpr uint32_t kCamgEhb = 0x0080u;
constexpr uint16_t kLineFlagPlanes3 = 0x0001;
constexpr uint16_t kLineFlagOffset18 = 0x0002;
constexpr size_t kMaxFileSize = static_cast<size_t>(256) << 20;

AmigaColor color_of(unsigned word) {
    return AmigaColor{static_cast<uint8_t>(word >> 8 & 15), static_cast<uint8_t>(word >> 4 & 15), static_cast<uint8_t>(word & 15)};
}

// ---- writing ----

double color_distance(const AmigaColor& a, const AmigaColor& b) {
    const OKLab p = srgb_to_oklab(a.to_srgb()), q = srgb_to_oklab(b.to_srgb());
    const double dl = p.L - q.L, da = p.a - q.a, db = p.b - q.b;
    return dl * dl + da * da + db * db;
}

// The register each pixel uses (what BODY holds). A pixel's value in HiresFrame::pixels names a colour of the line; in a
// line of 3 bitplanes, the register that holds that colour at the pixel. Under a sprite the playfield is not seen, any
// register will do: the one whose start colour is nearest to the sprite's is the best guess for a viewer without sprites.
std::vector<uint8_t> registers_of(const HiresFrame& f) {
    const size_t w = static_cast<size_t>(f.width);
    std::vector<uint8_t> regs(w * static_cast<size_t>(f.height));
    for (int y = 0; y < f.height; ++y) {
        const HiresLine& line = f.lines[static_cast<size_t>(y)];
        const bool planes3 = line.mode == HiresLineMode::Planes3;
        const int nreg = planes3 ? kPlanes3Registers : 16;
        std::array<int, kPlanes3Registers> held{};
        for (int r = 0; r < kPlanes3Registers; ++r) held[static_cast<size_t>(r)] = r;
        int slot = 0;
        std::array<int, 16> nearest;
        nearest.fill(-1);
        for (int x = 0; x < f.width; ++x) {
            if (planes3) {
                const int s = std::min(planes3_slot_of(x, line.slot_offset), kPlanes3MaxSlot);
                while (slot < s) {
                    ++slot;
                    const int r = line.reload[static_cast<size_t>(slot)];
                    if (r) held[static_cast<size_t>(r)] = kPlanes3Registers - 1 + slot;
                }
            }
            const size_t i = static_cast<size_t>(y) * w + static_cast<size_t>(x);
            const int sprite = f.sprite_pixels.empty() ? 0 : f.sprite_pixels[i] & 15;
            int reg = -1;
            if (sprite) {
                int& n = nearest[static_cast<size_t>(sprite)];
                if (n < 0) {
                    const AmigaColor& sc = f.sprite_bands[static_cast<size_t>(y / f.sprite_band_lines)].colors[static_cast<size_t>(sprite)];
                    double best = 1e30;
                    for (int r = 0; r < nreg; ++r) {
                        const double d = color_distance(line.colors[static_cast<size_t>(r)], sc);
                        if (d < best) { best = d; n = r; }
                    }
                }
                reg = n;
            } else if (!planes3) {
                reg = f.pixels[i];
            } else {
                for (int r = 0; r < kPlanes3Registers; ++r)
                    if (held[static_cast<size_t>(r)] == f.pixels[i]) reg = r;
            }
            regs[i] = static_cast<uint8_t>(reg < 0 ? 0 : reg);  // reg < 0 cannot happen in a frame without problems
        }
    }
    return regs;
}

// The colours each line starts with, as a viewer that only knows PCHG sees them: a line of 3 bitplanes names registers 0..7 only,
// the others keep the colours of the line above.
std::vector<iff::Palette16> start_palettes(const HiresFrame& f) {
    std::vector<iff::Palette16> out(f.lines.size());
    iff::Palette16 prev{};
    for (size_t y = 0; y < f.lines.size(); ++y) {
        const HiresLine& l = f.lines[y];
        const size_t n = l.mode == HiresLineMode::Planes3 ? kPlanes3Registers : 16;
        out[y] = prev;
        for (size_t r = 0; r < n; ++r) out[y][r] = l.colors[r];
        prev = out[y];
    }
    return out;
}

void put_word(std::vector<uint8_t>& b, unsigned w) { iff::put_u16(b, static_cast<uint16_t>(w)); }

}  // namespace

bool build_hires_ilbm(const HiresFrame& frame, const HiresIlbmOptions& opts, std::vector<uint8_t>* out, std::string* error_out,
                      PchgInfo* pchg_out) {
    auto fail = [&](const std::string& message) {
        if (error_out) *error_out = message;
        return false;
    };
    if (!out) return fail("no output buffer");
    if (frame.width < 1 || frame.height < 1 || frame.width > limits::kMaxDimension || frame.height > limits::kMaxDimension)
        return fail("image size " + std::to_string(frame.width) + "x" + std::to_string(frame.height) + " cannot be stored (1.." +
                    std::to_string(limits::kMaxDimension) + ")");
    if (frame.lines.size() != static_cast<size_t>(frame.height) ||
        frame.pixels.size() != static_cast<size_t>(frame.width) * static_cast<size_t>(frame.height))
        return fail("the hires frame does not match its size");
    const std::vector<std::string> problems = hires_frame_problems(frame);
    if (!problems.empty()) return fail("the hardware could not show this picture: " + problems[0]);

    using namespace iff;

    // ---- the picture a viewer sees: BMHD, CMAP, CAMG, PCHG, BODY (the registers)
    std::vector<uint8_t> bmhd;
    put_u16(bmhd, static_cast<uint16_t>(frame.width));
    put_u16(bmhd, static_cast<uint16_t>(frame.height));
    put_i16(bmhd, 0);
    put_i16(bmhd, 0);
    put_u8(bmhd, kPlanes);
    put_u8(bmhd, 0);                      // masking: mNone
    put_u8(bmhd, opts.compress ? 1 : 0);  // compression: cmpByteRun1
    put_u8(bmhd, 0);
    put_u16(bmhd, 0);
    put_u8(bmhd, 22);  // the usual hint, as for Dynamic HiRes
    put_u8(bmhd, frame.lace ? 22 : 44);
    put_i16(bmhd, static_cast<int16_t>(frame.width));
    put_i16(bmhd, static_cast<int16_t>(frame.height));

    const std::vector<Palette16> palettes = start_palettes(frame);
    std::vector<uint8_t> cmap;
    for (const AmigaColor& c : palettes[0]) {
        auto rep = [](uint8_t v4) -> uint8_t { return static_cast<uint8_t>((v4 << 4) | v4); };
        cmap.push_back(rep(c.r4));
        cmap.push_back(rep(c.g4));
        cmap.push_back(rep(c.b4));
    }
    std::vector<uint8_t> camg;
    put_u32(camg, kCamgHires | (frame.lace ? kCamgLace : 0u));
    PchgInfo info;
    const std::vector<uint8_t> pchg = build_pchg_chunk(palettes, frame.lace, &info);
    if (pchg_out) *pchg_out = info;

    const std::vector<uint8_t> regs = registers_of(frame);
    std::vector<uint8_t> planar = chunky_to_planar(regs, frame.width, frame.height, kPlanes);
    std::vector<uint8_t> body = opts.compress ? byterun1_compress_planar(planar, frame.width, frame.height, kPlanes) : planar;

    // ---- HMCH
    std::vector<uint8_t> hmch;
    put_u16(hmch, kVersion);
    put_u16(hmch, static_cast<uint16_t>((frame.lace ? kFlagLace : 0) | (frame.common_background ? kFlagCommonBackground : 0)));
    put_u16(hmch, static_cast<uint16_t>(frame.width));
    put_u16(hmch, static_cast<uint16_t>(frame.height));
    put_u16(hmch, static_cast<uint16_t>(frame.sprite_band_lines));
    put_word(hmch, frame.common_background ? amiga_word(frame.background) : 0u);
    put_u16(hmch, 0);  // timing: PAL
    for (int i = 0; i < 3; ++i) put_u16(hmch, 0);

    // ---- HMLN
    std::vector<uint8_t> hmln;
    Palette16 base{};
    if (frame.common_background) base[0] = frame.background;
    for (const HiresLine& line : frame.lines) {
        const bool planes3 = line.mode == HiresLineMode::Planes3;
        const size_t nreg = planes3 ? kPlanes3Registers : 16;
        unsigned mask = 0;
        std::vector<unsigned> changed;
        for (size_t r = 0; r < nreg; ++r) {
            if (line.colors[r] == base[r]) continue;
            mask |= 1u << r;
            changed.push_back(amiga_word(line.colors[r]));
            base[r] = line.colors[r];
        }
        put_u16(hmln, static_cast<uint16_t>((planes3 ? kLineFlagPlanes3 : 0) | (planes3 && line.slot_offset == 18 ? kLineFlagOffset18 : 0)));
        put_u16(hmln, static_cast<uint16_t>(mask));
        for (unsigned w : changed) put_word(hmln, w);
        if (planes3) {
            uint32_t reload_mask = 0;
            std::vector<unsigned> reloads;
            for (int b = 1; b <= kPlanes3MaxSlot; ++b) {
                const int r = line.reload[static_cast<size_t>(b)];
                if (r == 0) continue;
                reload_mask |= 1u << (b - 1);
                reloads.push_back(static_cast<unsigned>(r) << 12 | amiga_word(line.colors[static_cast<size_t>(kPlanes3Registers - 1 + b)]));
            }
            put_u32(hmln, reload_mask);
            for (unsigned w : reloads) put_word(hmln, w);
        }
    }

    // ---- HMSB, HMSP
    std::vector<uint8_t> hmsb, hmsp;
    if (frame.sprite_band_lines != 0) {
        for (size_t k = 0; k < frame.sprite_bands.size(); ++k) {
            const SpriteBand& band = frame.sprite_bands[k];
            for (int x : band.x) put_i16(hmsb, static_cast<int16_t>(x));
            for (int v = 1; v <= kSpriteColors; ++v) put_word(hmsb, amiga_word(band.colors[static_cast<size_t>(v)]));
            for (int s = 0; s < kSpriteCount; ++s) {
                const int wx = band.x[static_cast<size_t>(s)];
                if (wx < 0) continue;
                for (int i = 0; i < frame.sprite_band_lines; ++i) {
                    const size_t row = (k * static_cast<size_t>(frame.sprite_band_lines) + static_cast<size_t>(i)) * static_cast<size_t>(frame.width);
                    for (int p = 0; p < kSpriteWidth / 2; p += 2) {
                        const int a = frame.sprite_pixels[row + static_cast<size_t>(wx + 2 * p)] & 15;
                        const int b = frame.sprite_pixels[row + static_cast<size_t>(wx + 2 * p + 2)] & 15;
                        put_u8(hmsp, static_cast<uint8_t>(a << 4 | b));
                    }
                }
            }
        }
    }

    std::vector<uint8_t> form;
    put_id(form, "ILBM");
    put_bytes(form, make_chunk("BMHD", bmhd));
    put_bytes(form, make_chunk("CMAP", cmap));
    put_bytes(form, make_chunk("CAMG", camg));
    if (!pchg.empty()) put_bytes(form, make_chunk("PCHG", pchg));
    put_bytes(form, make_chunk("HMCH", hmch));
    put_bytes(form, make_chunk("HMLN", hmln));
    if (frame.sprite_band_lines != 0) {
        put_bytes(form, make_chunk("HMSB", hmsb));
        put_bytes(form, make_chunk("HMSP", hmsp));
    }
    put_bytes(form, make_chunk("BODY", body));

    out->clear();
    put_id(*out, "FORM");
    put_u32(*out, static_cast<uint32_t>(form.size()));
    put_bytes(*out, form);
    return true;
}

bool write_hires_ilbm(const HiresFrame& frame, const std::string& path, const HiresIlbmOptions& opts, std::string* error_out,
                      PchgInfo* pchg_out) {
    std::vector<uint8_t> file;
    if (!build_hires_ilbm(frame, opts, &file, error_out, pchg_out)) return false;
    std::ofstream out(detail::utf8_path(path), std::ios::binary);
    if (!out) {
        if (error_out) *error_out = "could not open output file: " + path;
        return false;
    }
    out.write(reinterpret_cast<const char*>(file.data()), static_cast<std::streamsize>(file.size()));
    if (!out) {
        if (error_out) *error_out = "write failed for: " + path;
        return false;
    }
    return true;
}

// ---- reading ----

namespace {

struct Chunk {
    const uint8_t* data = nullptr;
    size_t size = 0;
    bool present = false;
};

// Big-endian reads from a chunk, with the bounds checked: once something is read beyond the end, `ok` is false and
// the values are 0.
struct Cursor {
    const uint8_t* p;
    size_t n;
    size_t pos = 0;
    bool ok = true;
    Cursor(const uint8_t* data, size_t size) : p(data), n(size) {}
    bool has(size_t k) const { return n - pos >= k; }
    unsigned u16() {
        if (!has(2)) { ok = false; return 0; }
        const unsigned v = static_cast<unsigned>(p[pos]) << 8 | p[pos + 1];
        pos += 2;
        return v;
    }
    uint32_t u32() {
        const uint32_t hi = u16();
        return hi << 16 | u16();
    }
    bool done() const { return ok && pos == n; }
};

uint32_t be32(const uint8_t* p) { return static_cast<uint32_t>(p[0]) << 24 | static_cast<uint32_t>(p[1]) << 16 | static_cast<uint32_t>(p[2]) << 8 | p[3]; }

// One row of ByteRun1; false if the data ends early or a run goes past the end of the row.
bool unpack_row(const uint8_t*& p, const uint8_t* end, uint8_t* dst, size_t n) {
    size_t o = 0;
    while (o < n) {
        if (p >= end) return false;
        const int c = static_cast<int8_t>(*p++);
        if (c >= 0) {
            const size_t k = static_cast<size_t>(c) + 1;
            if (k > n - o || static_cast<size_t>(end - p) < k) return false;
            std::memcpy(dst + o, p, k);
            p += k;
            o += k;
        } else if (c != -128) {
            const size_t k = static_cast<size_t>(1 - c);
            if (k > n - o || p >= end) return false;
            std::memset(dst + o, *p++, k);
            o += k;
        }
    }
    return true;
}

bool color_word_ok(unsigned w) { return (w & 0xF000u) == 0; }

// BODY -> `rows` rows of row_bytes bytes (plane after plane, line after line). Returns "" or what is wrong.
std::string unpack_body(const Chunk& body, unsigned compression, size_t row_bytes, size_t rows, std::vector<uint8_t>* planar) {
    planar->assign(row_bytes * rows, 0);
    if (compression == 0) {
        if (body.size < planar->size()) return "BODY: the chunk is too short";
        std::memcpy(planar->data(), body.data, planar->size());
        return "";
    }
    const uint8_t* p = body.data;
    const uint8_t* const body_end = body.data + body.size;
    for (size_t r = 0; r < rows; ++r)
        if (!unpack_row(p, body_end, &(*planar)[r * row_bytes], row_bytes))
            return "BODY: the compressed data is cut off or broken in row " + std::to_string(r);
    return "";
}

// The whole file, up to kMaxFileSize.
bool read_all_bytes(const std::string& path, std::vector<uint8_t>* bytes, std::string* error_out) {
    std::ifstream in(detail::utf8_path(path), std::ios::binary | std::ios::ate);
    if (!in) {
        if (error_out) *error_out = "could not open input file: " + path;
        return false;
    }
    const std::streamoff length = in.tellg();
    if (length < 0 || static_cast<unsigned long long>(length) > kMaxFileSize) {
        if (error_out) *error_out = "the file is too large: " + path;
        return false;
    }
    bytes->assign(static_cast<size_t>(length), 0);
    in.seekg(0);
    in.read(reinterpret_cast<char*>(bytes->data()), length);
    if (!in) {
        if (error_out) *error_out = "read failed for: " + path;
        return false;
    }
    return true;
}

}  // namespace

bool parse_hires_ilbm(const uint8_t* data, size_t size, HiresFrame* out, std::string* error_out) {
    auto fail = [&](const std::string& message) {
        if (error_out) *error_out = message;
        return false;
    };
    if (!out) return fail("no output frame");
    if (!data || size < 12 || std::memcmp(data, "FORM", 4) != 0) return fail("not an IFF file");
    const uint32_t form_size = be32(data + 4);
    if (form_size < 4 || form_size > size - 8) return fail("the file is cut off (the FORM is longer than the file)");
    if (std::memcmp(data + 8, "ILBM", 4) != 0) return fail("not an IFF ILBM picture");

    Chunk bmhd, camg, hmch, hmln, hmsb, hmsp, body;
    size_t pos = 12;
    const size_t end = 8 + static_cast<size_t>(form_size);
    while (end - pos >= 8) {
        const uint8_t* id = data + pos;
        const uint32_t csize = be32(id + 4);
        if (csize > end - pos - 8) return fail(std::string("the chunk ") + std::string(reinterpret_cast<const char*>(id), 4) + " is cut off");
        Chunk* target = nullptr;
        if (std::memcmp(id, "BMHD", 4) == 0) target = &bmhd;
        else if (std::memcmp(id, "CAMG", 4) == 0) target = &camg;
        else if (std::memcmp(id, "HMCH", 4) == 0) target = &hmch;
        else if (std::memcmp(id, "HMLN", 4) == 0) target = &hmln;
        else if (std::memcmp(id, "HMSB", 4) == 0) target = &hmsb;
        else if (std::memcmp(id, "HMSP", 4) == 0) target = &hmsp;
        else if (std::memcmp(id, "BODY", 4) == 0) target = &body;
        if (target) {
            if (target->present) return fail(std::string("the chunk ") + std::string(reinterpret_cast<const char*>(id), 4) + " appears twice");
            target->present = true;
            target->data = id + 8;
            target->size = csize;
        }
        pos += 8 + static_cast<size_t>(csize) + (csize & 1u);  // chunks that are not known (CMAP, PCHG, ANNO ...) are skipped
        if (pos > end) break;
    }
    if (!hmch.present) return fail("not a hires multicolor picture (no HMCH chunk)");
    if (!bmhd.present || bmhd.size < 20) return fail("the BMHD chunk is missing or too short");
    if (!hmln.present) return fail("the HMLN chunk is missing");
    if (!body.present) return fail("the BODY chunk is missing");

    // ---- BMHD, CAMG
    const int bm_width = bmhd.data[0] << 8 | bmhd.data[1];
    const int bm_height = bmhd.data[2] << 8 | bmhd.data[3];
    const unsigned planes = bmhd.data[8], masking = bmhd.data[9], compression = bmhd.data[10];
    if (planes != static_cast<unsigned>(kPlanes)) return fail("BMHD: the picture has " + std::to_string(planes) + " bitplanes, not 4");
    if (masking != 0) return fail("BMHD: masking is not supported");
    if (compression > 1) return fail("BMHD: unknown compression " + std::to_string(compression));
    if (camg.present) {
        if (camg.size < 4) return fail("the CAMG chunk is too short");
        const uint32_t mode = be32(camg.data);
        if (!(mode & kCamgHires) || (mode & (kCamgHam | kCamgEhb))) return fail("CAMG: not a plain HiRes picture");
    }

    // ---- HMCH
    if (hmch.size != kHmchSize) return fail("HMCH: the chunk is " + std::to_string(hmch.size) + " bytes, not 20");
    Cursor hc(hmch.data, hmch.size);
    const unsigned version = hc.u16(), flags = hc.u16();
    const int width = static_cast<int>(hc.u16()), height = static_cast<int>(hc.u16());
    const int band_lines = static_cast<int>(hc.u16());
    const unsigned background = hc.u16(), timing = hc.u16();
    const unsigned reserved = hc.u16() | hc.u16() | hc.u16();
    if (version != kVersion) return fail("HMCH: version " + std::to_string(version) + " is not known (this reader knows 1)");
    if (flags & ~static_cast<unsigned>(kKnownFlags)) return fail("HMCH: unknown flags");
    if (timing != 0) return fail("HMCH: unknown timing (only 0 = PAL is defined)");
    if (reserved != 0) return fail("HMCH: the reserved fields are not 0");
    const bool lace = (flags & kFlagLace) != 0;
    const bool common = (flags & kFlagCommonBackground) != 0;
    if (width != bm_width || height != bm_height) return fail("HMCH and BMHD disagree about the size of the picture");
    if (width < 1 || height < 1 || width > limits::kMaxDimension || height > limits::kMaxDimension)
        return fail("image size " + std::to_string(width) + "x" + std::to_string(height) + " is not supported");
    if (camg.present && (((be32(camg.data) & kCamgLace) != 0) != lace)) return fail("HMCH and CAMG disagree about interlace");
    if (!color_word_ok(background) || (!common && background != 0)) return fail("HMCH: bad background colour");
    if (band_lines != 0 && band_lines != sprite_band_lines(lace))
        return fail("HMCH: " + std::to_string(band_lines) + " lines per sprite band, expected " + std::to_string(sprite_band_lines(lace)));
    if ((band_lines != 0) != hmsb.present || (band_lines != 0) != hmsp.present)
        return fail(band_lines != 0 ? "the sprite chunks HMSB and HMSP are missing" : "HMSB or HMSP, but HMCH says there are no sprites");

    HiresFrame f;
    f.width = width;
    f.height = height;
    f.lace = lace;
    f.common_background = common;
    if (common) f.background = color_of(background);
    f.lines.resize(static_cast<size_t>(height));

    // ---- HMLN
    {
        Cursor c(hmln.data, hmln.size);
        std::array<AmigaColor, 16> base{};
        base[0] = f.background;
        for (int y = 0; y < height; ++y) {
            HiresLine& line = f.lines[static_cast<size_t>(y)];
            const unsigned lflags = c.u16(), mask = c.u16();
            const std::string where = "HMLN, line " + std::to_string(y) + ": ";
            if (!c.ok) return fail("HMLN: the chunk ends in line " + std::to_string(y));
            if (lflags & ~static_cast<unsigned>(kLineFlagPlanes3 | kLineFlagOffset18)) return fail(where + "unknown flags");
            const bool planes3 = (lflags & kLineFlagPlanes3) != 0;
            if (!planes3 && (lflags & kLineFlagOffset18)) return fail(where + "a slot offset on a line of 4 bitplanes");
            if (planes3 && (mask & 0xFF00u)) return fail(where + "a line of 3 bitplanes names registers above 7");
            if (common && (mask & 1u)) return fail(where + "register 0 changes, but it is the background colour");
            for (int r = 0; r < 16; ++r) {
                if (!(mask >> r & 1u)) continue;
                const unsigned w = c.u16();
                if (!c.ok) return fail("HMLN: the chunk ends in line " + std::to_string(y));
                if (!color_word_ok(w)) return fail(where + "bad colour word");
                base[static_cast<size_t>(r)] = color_of(w);
            }
            line.mode = planes3 ? HiresLineMode::Planes3 : HiresLineMode::Planes4;
            const size_t nreg = planes3 ? kPlanes3Registers : 16;
            for (size_t r = 0; r < nreg; ++r) line.colors[r] = base[r];
            if (planes3) {
                line.slot_offset = (lflags & kLineFlagOffset18) ? 18 : 2;
                const uint32_t reload_mask = c.u32();
                if (!c.ok) return fail("HMLN: the chunk ends in line " + std::to_string(y));
                if (reload_mask >> kPlanes3MaxSlot) return fail(where + "reloads in a slot above 20");
                for (int b = 1; b <= kPlanes3MaxSlot; ++b) {
                    if (!(reload_mask >> (b - 1) & 1u)) continue;
                    const unsigned w = c.u16();
                    if (!c.ok) return fail("HMLN: the chunk ends in line " + std::to_string(y));
                    const unsigned reg = w >> 12 & 7u;
                    if ((w & 0x8000u) || reg == 0) return fail(where + "bad reload word (the register must be 1..7)");
                    line.reload[static_cast<size_t>(b)] = static_cast<uint8_t>(reg);
                    line.colors[static_cast<size_t>(kPlanes3Registers - 1 + b)] = color_of(w & 0x0FFFu);
                }
            }
        }
        if (!c.done()) return fail("HMLN: the chunk is longer than its " + std::to_string(height) + " lines");
    }

    // ---- HMSB, HMSP
    if (band_lines != 0) {
        const size_t bands = static_cast<size_t>(height / band_lines);
        if (hmsb.size != bands * kSpriteBandRecord) return fail("HMSB: the chunk is " + std::to_string(hmsb.size) + " bytes, expected " + std::to_string(bands * kSpriteBandRecord));
        f.sprite_band_lines = band_lines;
        f.sprite_bands.resize(bands);
        Cursor c(hmsb.data, hmsb.size);
        size_t windows = 0;
        for (size_t k = 0; k < bands; ++k) {
            SpriteBand& band = f.sprite_bands[k];
            for (int s = 0; s < kSpriteCount; ++s) {
                const int x = static_cast<int16_t>(c.u16());
                if (x != -1 && (x < 0 || x % 2 != 0 || x + kSpriteWidth > width))
                    return fail("HMSB: band " + std::to_string(k) + " has a window at x = " + std::to_string(x));
                band.x[static_cast<size_t>(s)] = x;
                if (x >= 0) ++windows;
            }
            for (int v = 1; v <= kSpriteColors; ++v) {
                const unsigned w = c.u16();
                if (!color_word_ok(w)) return fail("HMSB: bad colour word");
                band.colors[static_cast<size_t>(v)] = color_of(w);
            }
        }
        const size_t expected = windows * static_cast<size_t>(band_lines) * (kSpriteWidth / 4);
        if (hmsp.size != expected) return fail("HMSP: the chunk is " + std::to_string(hmsp.size) + " bytes, expected " + std::to_string(expected));
        f.sprite_pixels.assign(static_cast<size_t>(width) * static_cast<size_t>(height), 0);
        const uint8_t* q = hmsp.data;
        for (size_t k = 0; k < bands; ++k)
            for (int s = 0; s < kSpriteCount; ++s) {
                const int wx = f.sprite_bands[k].x[static_cast<size_t>(s)];
                if (wx < 0) continue;
                for (int i = 0; i < band_lines; ++i) {
                    uint8_t* row = &f.sprite_pixels[(k * static_cast<size_t>(band_lines) + static_cast<size_t>(i)) * static_cast<size_t>(width)];
                    for (int p = 0; p < kSpriteWidth / 2; ++p) {
                        const uint8_t v = static_cast<uint8_t>((p % 2 == 0 ? *q >> 4 : *q++) & 15);
                        row[wx + 2 * p] = row[wx + 2 * p + 1] = v;
                    }
                }
            }
    }

    // ---- BODY: the registers
    const size_t row_bytes = static_cast<size_t>(iff::row_bytes_for(width));
    const size_t rows = static_cast<size_t>(height) * kPlanes;
    std::vector<uint8_t> planar;
    {
        const std::string why = unpack_body(body, compression, row_bytes, rows, &planar);
        if (!why.empty()) return fail(why);
    }
    f.pixels.resize(static_cast<size_t>(width) * static_cast<size_t>(height));
    for (int y = 0; y < height; ++y) {
        const HiresLine& line = f.lines[static_cast<size_t>(y)];
        const bool planes3 = line.mode == HiresLineMode::Planes3;
        std::array<int, kPlanes3Registers> held{};
        for (int r = 0; r < kPlanes3Registers; ++r) held[static_cast<size_t>(r)] = r;
        int slot = 0;
        const uint8_t* plane[kPlanes];
        for (int p = 0; p < kPlanes; ++p) plane[p] = &planar[(static_cast<size_t>(y) * kPlanes + static_cast<size_t>(p)) * row_bytes];
        for (int x = 0; x < width; ++x) {
            int reg = 0;
            for (int p = 0; p < kPlanes; ++p) reg |= (plane[p][x >> 3] >> (7 - (x & 7)) & 1) << p;
            int value = reg;
            if (planes3) {
                if (reg >= kPlanes3Registers) return fail("BODY, line " + std::to_string(y) + ": a line of 3 bitplanes uses the fourth bitplane");
                const int s = std::min(planes3_slot_of(x, line.slot_offset), kPlanes3MaxSlot);
                while (slot < s) {
                    ++slot;
                    const int r = line.reload[static_cast<size_t>(slot)];
                    if (r) held[static_cast<size_t>(r)] = kPlanes3Registers - 1 + slot;
                }
                value = held[static_cast<size_t>(reg)];
            }
            f.pixels[static_cast<size_t>(y) * static_cast<size_t>(width) + static_cast<size_t>(x)] = static_cast<uint8_t>(value);
        }
    }

    const std::vector<std::string> problems = hires_frame_problems(f);
    if (!problems.empty()) return fail("the hardware could not show this picture: " + problems[0]);
    *out = std::move(f);
    return true;
}

bool read_hires_ilbm(const std::string& path, HiresFrame* out, std::string* error_out) {
    std::vector<uint8_t> bytes;
    if (!read_all_bytes(path, &bytes, error_out)) return false;
    return parse_hires_ilbm(bytes.data(), bytes.size(), out, error_out);
}

// ---- Dynamic HiRes: an IFF ILBM of 4 bitplanes with a PCHG chunk (what write_hires_pchg_ilbm() makes)

bool parse_hires_pchg_ilbm(const uint8_t* data, size_t size, HiresFrame* out, std::string* error_out) {
    auto fail = [&](const std::string& message) {
        if (error_out) *error_out = message;
        return false;
    };
    if (!out) return fail("no output frame");
    if (!data || size < 12 || std::memcmp(data, "FORM", 4) != 0) return fail("not an IFF file");
    const uint32_t form_size = be32(data + 4);
    if (form_size < 4 || form_size > size - 8) return fail("the file is cut off (the FORM is longer than the file)");
    if (std::memcmp(data + 8, "ILBM", 4) != 0) return fail("not an IFF ILBM picture");

    Chunk bmhd, cmap, camg, pchg, hmch, body;
    size_t pos = 12;
    const size_t end = 8 + static_cast<size_t>(form_size);
    while (end - pos >= 8) {
        const uint8_t* id = data + pos;
        const uint32_t csize = be32(id + 4);
        if (csize > end - pos - 8) return fail(std::string("the chunk ") + std::string(reinterpret_cast<const char*>(id), 4) + " is cut off");
        Chunk* target = nullptr;
        if (std::memcmp(id, "BMHD", 4) == 0) target = &bmhd;
        else if (std::memcmp(id, "CMAP", 4) == 0) target = &cmap;
        else if (std::memcmp(id, "CAMG", 4) == 0) target = &camg;
        else if (std::memcmp(id, "PCHG", 4) == 0) target = &pchg;
        else if (std::memcmp(id, "HMCH", 4) == 0) target = &hmch;
        else if (std::memcmp(id, "BODY", 4) == 0) target = &body;
        if (target) {
            if (target->present) return fail(std::string("the chunk ") + std::string(reinterpret_cast<const char*>(id), 4) + " appears twice");
            target->present = true;
            target->data = id + 8;
            target->size = csize;
        }
        pos += 8 + static_cast<size_t>(csize) + (csize & 1u);
        if (pos > end) break;
    }
    if (hmch.present) return fail("this is a hires multicolor picture (it has an HMCH chunk), not a Dynamic HiRes one");
    if (!bmhd.present || bmhd.size < 20) return fail("the BMHD chunk is missing or too short");
    if (!cmap.present) return fail("the CMAP chunk is missing");
    if (!body.present) return fail("the BODY chunk is missing");

    const int width = bmhd.data[0] << 8 | bmhd.data[1];
    const int height = bmhd.data[2] << 8 | bmhd.data[3];
    const unsigned planes = bmhd.data[8], masking = bmhd.data[9], compression = bmhd.data[10];
    bool lace = false;
    if (camg.present) {
        if (camg.size < 4) return fail("the CAMG chunk is too short");
        const uint32_t mode = be32(camg.data);
        if (mode & (kCamgHam | kCamgEhb)) return fail("CAMG: a HAM or Extra-HalfBrite picture (only Dynamic HiRes and hires multicolor pictures can be shown)");
        if (!(mode & kCamgHires)) return fail("CAMG: not a HiRes picture (only Dynamic HiRes and hires multicolor pictures can be shown)");
        lace = (mode & kCamgLace) != 0;
    }
    if (planes != static_cast<unsigned>(kPlanes)) return fail("BMHD: the picture has " + std::to_string(planes) + " bitplanes, not 4");
    if (masking != 0) return fail("BMHD: masking is not supported");
    if (compression > 1) return fail("BMHD: unknown compression " + std::to_string(compression));
    if (width < 1 || height < 1 || width > limits::kMaxDimension || height > limits::kMaxDimension)
        return fail("image size " + std::to_string(width) + "x" + std::to_string(height) + " is not supported");
    if (cmap.size < 16 * 3) return fail("CMAP: " + std::to_string(cmap.size / 3) + " colours, a picture of 4 bitplanes needs 16");

    // ---- palettes: CMAP is what line 0 starts with, PCHG changes it from line to line
    std::array<AmigaColor, 16> current{};
    for (size_t r = 0; r < 16; ++r)
        current[r] = AmigaColor{static_cast<uint8_t>(cmap.data[r * 3] >> 4), static_cast<uint8_t>(cmap.data[r * 3 + 1] >> 4),
                                static_cast<uint8_t>(cmap.data[r * 3 + 2] >> 4)};
    struct Change { int reg; unsigned word; };
    std::vector<std::vector<Change>> changes(static_cast<size_t>(height));
    if (pchg.present) {
        Cursor c(pchg.data, pchg.size);
        const unsigned comp = c.u16(), flags = c.u16();
        const int start = static_cast<int16_t>(c.u16());
        const int line_count = static_cast<int>(c.u16());
        c.u16(); c.u16(); c.u16(); c.u16();  // ChangedLines, MinReg, MaxReg, MaxChanges: only needed to skip over them
        c.u32();                              // TotalChanges
        if (!c.ok) return fail("PCHG: the chunk is too short");
        if (comp == 1) return fail("PCHG: Huffman-compressed changes are not supported yet");
        if (comp != 0) return fail("PCHG: unknown compression " + std::to_string(comp));
        if (flags & 2u) return fail("PCHG: 32-bit changes (BigLineChanges) are not supported yet");
        if (flags != 1u) return fail("PCHG: unknown flags " + std::to_string(flags) + " (only the 12-bit form is supported)");
        const size_t mask_pos = c.pos;
        const size_t mask_bytes = static_cast<size_t>((line_count + 31) / 32) * 4;
        if (!c.has(mask_bytes)) return fail("PCHG: the line mask runs over the end of the chunk");
        c.pos += mask_bytes;
        for (int i = 0; i < line_count; ++i) {
            if (!(be32(pchg.data + mask_pos + static_cast<size_t>(i / 32) * 4) & (0x80000000u >> (i % 32)))) continue;
            const int line = start + i;
            if (!c.has(2)) return fail("PCHG: the data of line " + std::to_string(line) + " runs over the end of the chunk");
            const unsigned n16 = pchg.data[c.pos], n32 = pchg.data[c.pos + 1];
            c.pos += 2;
            if (line < 0 || line >= height) return fail("PCHG: a change for line " + std::to_string(line) + ", outside the picture");
            if (n32 != 0) return fail("PCHG, line " + std::to_string(line) + ": changes of registers 16 to 31 (a picture of 4 bitplanes has none)");
            for (unsigned k = 0; k < n16; ++k) {
                const unsigned w = c.u16();
                if (!c.ok) return fail("PCHG: the data of line " + std::to_string(line) + " runs over the end of the chunk");
                changes[static_cast<size_t>(line)].push_back({static_cast<int>(w >> 12), w & 0x0FFFu});
            }
        }
        if (!c.done()) return fail("PCHG: the chunk is longer than its changes");
    }

    HiresFrame f;
    f.width = width;
    f.height = height;
    f.lace = lace;
    f.common_background = false;
    f.lines.resize(static_cast<size_t>(height));
    for (int y = 0; y < height; ++y) {
        for (const Change& ch : changes[static_cast<size_t>(y)]) current[static_cast<size_t>(ch.reg)] = color_of(ch.word);
        HiresLine& line = f.lines[static_cast<size_t>(y)];
        line.mode = HiresLineMode::Planes4;
        for (size_t r = 0; r < 16; ++r) line.colors[r] = current[r];
    }

    // ---- BODY: the register of each pixel
    const size_t row_bytes = static_cast<size_t>(iff::row_bytes_for(width));
    std::vector<uint8_t> planar;
    {
        const std::string why = unpack_body(body, compression, row_bytes, static_cast<size_t>(height) * kPlanes, &planar);
        if (!why.empty()) return fail(why);
    }
    f.pixels.assign(static_cast<size_t>(width) * static_cast<size_t>(height), 0);
    for (int y = 0; y < height; ++y) {
        const uint8_t* plane[kPlanes];
        for (int p = 0; p < kPlanes; ++p) plane[p] = &planar[(static_cast<size_t>(y) * kPlanes + static_cast<size_t>(p)) * row_bytes];
        uint8_t* row = &f.pixels[static_cast<size_t>(y) * static_cast<size_t>(width)];
        for (int x = 0; x < width; ++x) {
            int reg = 0;
            for (int p = 0; p < kPlanes; ++p) reg |= (plane[p][x >> 3] >> (7 - (x & 7)) & 1) << p;
            row[x] = static_cast<uint8_t>(reg);
        }
    }

    const std::vector<std::string> problems = hires_frame_problems(f);
    if (!problems.empty()) return fail("the hardware could not show this picture: " + problems[0]);
    *out = std::move(f);
    return true;
}

bool read_hires_pchg_ilbm(const std::string& path, HiresFrame* out, std::string* error_out) {
    std::vector<uint8_t> bytes;
    if (!read_all_bytes(path, &bytes, error_out)) return false;
    return parse_hires_pchg_ilbm(bytes.data(), bytes.size(), out, error_out);
}

namespace {

// Is there a chunk with this ID in the top level of a FORM? (A damaged file just says no; the readers find the fault.)
bool has_chunk(const uint8_t* data, size_t size, const char* id4) {
    if (!data || size < 12 || std::memcmp(data, "FORM", 4) != 0) return false;
    const uint32_t form_size = be32(data + 4);
    if (form_size < 4 || form_size > size - 8) return false;
    size_t pos = 12;
    const size_t end = 8 + static_cast<size_t>(form_size);
    while (end - pos >= 8) {
        const uint32_t csize = be32(data + pos + 4);
        if (csize > end - pos - 8) return false;
        if (std::memcmp(data + pos, id4, 4) == 0) return true;
        pos += 8 + static_cast<size_t>(csize) + (csize & 1u);
        if (pos > end) return false;
    }
    return false;
}

}  // namespace

bool parse_hires_file(const uint8_t* data, size_t size, HiresFrame* out, HiresFileKind* kind_out, std::string* error_out) {
    const bool multicolor = has_chunk(data, size, "HMCH");
    const bool ok = multicolor ? parse_hires_ilbm(data, size, out, error_out) : parse_hires_pchg_ilbm(data, size, out, error_out);
    if (ok && kind_out) *kind_out = multicolor ? HiresFileKind::Multicolor : HiresFileKind::DynamicHires;
    return ok;
}

bool read_hires_file(const std::string& path, HiresFrame* out, HiresFileKind* kind_out, std::string* error_out) {
    std::vector<uint8_t> bytes;
    if (!read_all_bytes(path, &bytes, error_out)) return false;
    return parse_hires_file(bytes.data(), bytes.size(), out, kind_out, error_out);
}

}  // namespace aic
