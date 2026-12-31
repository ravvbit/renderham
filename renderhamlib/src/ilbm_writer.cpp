// SPDX-License-Identifier: MIT
// Copyright (c) 2026 rawbit (@ravvbit). AI-generated with Claude (Anthropic) under human direction; see README.md.
#include "aic/ilbm_writer.hpp"
#include "aic/limits.hpp"

#include <algorithm>
#include <cstdint>
#include <fstream>

#include "file_path.hpp"
#include "iff_common.hpp"
#include "pchg_chunk.hpp"

namespace aic {
namespace {

constexpr int kNumPlanes = 6;  // HAM6

}  // namespace

bool write_ham6_ilbm(const HAM6Frame& frame, const std::string& path, const IlbmWriteOptions& opts,
                      std::string* error_out) {
    if (frame.width < 1 || frame.height < 1 || frame.width > limits::kMaxIffDimension ||
        frame.height > limits::kMaxIffDimension) {
        if (error_out)
            *error_out = "image size " + std::to_string(frame.width) + "x" + std::to_string(frame.height) +
                         " cannot be stored (IFF ILBM allows 1.." + std::to_string(limits::kMaxIffDimension) + ")";
        return false;
    }
    if (frame.palette.colors.size() != 16) {
        if (error_out) *error_out = "HAM6 requires an exact 16-color base palette";
        return false;
    }

    using namespace iff;

    std::vector<uint8_t> bmhd;
    put_u16(bmhd, static_cast<uint16_t>(frame.width));
    put_u16(bmhd, static_cast<uint16_t>(frame.height));
    put_i16(bmhd, 0);  // x origin
    put_i16(bmhd, 0);  // y origin
    put_u8(bmhd, kNumPlanes);
    put_u8(bmhd, 0);                      // masking: mNone
    put_u8(bmhd, opts.compress ? 1 : 0);  // compression: cmpByteRun1
    put_u8(bmhd, 0);                      // pad1
    put_u16(bmhd, 0);                     // transparentColor
    // xAspect/yAspect are a cosmetic hint for foreign viewers only - real
    // Amiga hardware doesn't read them - so an approximate lores value is
    // fine here; adjust if a specific target viewer cares.
    put_u8(bmhd, 10);
    put_u8(bmhd, 11);
    put_i16(bmhd, static_cast<int16_t>(frame.width));   // pageWidth
    put_i16(bmhd, static_cast<int16_t>(frame.height));  // pageHeight

    std::vector<uint8_t> cmap;
    cmap.reserve(48);
    for (const auto& c : frame.palette.colors) {
        auto rep = [](uint8_t v4) -> uint8_t { return static_cast<uint8_t>((v4 << 4) | v4); };
        cmap.push_back(rep(c.r4));
        cmap.push_back(rep(c.g4));
        cmap.push_back(rep(c.b4));
    }

    std::vector<uint8_t> camg;
    uint32_t camg_value = 0x00000800u;         // CAMG_HAM
    if (opts.lace) camg_value |= 0x00000004u;  // CAMG_LACE
    put_u32(camg, camg_value);

    std::vector<uint8_t> planar = chunky_to_planar(frame.pixel_codes, frame.width, frame.height, kNumPlanes);
    std::vector<uint8_t> body_data =
        opts.compress ? byterun1_compress_planar(planar, frame.width, frame.height, kNumPlanes) : planar;

    std::vector<uint8_t> form_data;
    put_id(form_data, "ILBM");
    put_bytes(form_data, make_chunk("BMHD", bmhd));
    put_bytes(form_data, make_chunk("CMAP", cmap));
    put_bytes(form_data, make_chunk("CAMG", camg));
    put_bytes(form_data, make_chunk("BODY", body_data));

    std::vector<uint8_t> file;
    put_id(file, "FORM");
    put_u32(file, static_cast<uint32_t>(form_data.size()));
    put_bytes(file, form_data);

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

namespace {

constexpr int kHiresPlanes = 4;
constexpr uint16_t kPchgFlag12Bit = 0x0001;  // PCHGF_12BIT (SmallLineChanges); PCHG_COMP_NONE is 0

}  // namespace

namespace iff {

uint16_t amiga_word(const AmigaColor& c) {
    return static_cast<uint16_t>((c.r4 & 15) << 8 | (c.g4 & 15) << 4 | (c.b4 & 15));
}

// The changes from line 1 onwards, as the specification says for a picture whose CMAP holds the palette of line 0.
std::vector<uint8_t> build_pchg_chunk(const std::vector<Palette16>& palettes, bool lace, PchgInfo* info) {
    const int first_line = 1;
    const int line_count = static_cast<int>(palettes.size()) - first_line;
    std::vector<uint8_t> none;
    if (line_count < 1) return none;

    const size_t mask_longs = static_cast<size_t>((line_count + 31) / 32);
    std::vector<uint32_t> mask(mask_longs, 0u);
    std::vector<uint8_t> line_data;
    int changed = 0, max_changes = 0, total = 0, min_reg = 15, max_reg = 0, odd_laced = 0;
    for (int i = 0; i < line_count; ++i) {
        const Palette16& prev = palettes[static_cast<size_t>(first_line + i - 1)];
        const Palette16& cur = palettes[static_cast<size_t>(first_line + i)];
        std::vector<uint16_t> words;
        for (int r = 0; r < 16; ++r) {
            if (cur[static_cast<size_t>(r)] == prev[static_cast<size_t>(r)]) continue;
            words.push_back(static_cast<uint16_t>(r << 12 | amiga_word(cur[static_cast<size_t>(r)])));
            min_reg = std::min(min_reg, r);
            max_reg = std::max(max_reg, r);
        }
        if (words.empty()) continue;
        mask[static_cast<size_t>(i / 32)] |= 0x80000000u >> (i % 32);  // bit 0 = the first line = MSB
        ++changed;
        if (lace && (first_line + i) % 2 == 1) ++odd_laced;
        total += static_cast<int>(words.size());
        max_changes = std::max(max_changes, static_cast<int>(words.size()));
        put_u8(line_data, static_cast<uint8_t>(words.size()));  // ChangeCount16: registers 0..15
        put_u8(line_data, 0);                                   // ChangeCount32: registers 16..31
        for (uint16_t w : words) put_u16(line_data, w);
    }
    if (info) {
        info->changed_lines = changed;
        info->max_changes = max_changes;
        info->total_changes = total;
        info->odd_laced_line_changes = odd_laced;
        info->chunk_written = changed > 0;
    }
    if (changed == 0) return none;

    std::vector<uint8_t> chunk;
    put_u16(chunk, 0);  // Compression: PCHG_COMP_NONE
    put_u16(chunk, kPchgFlag12Bit);
    put_i16(chunk, static_cast<int16_t>(first_line));  // StartLine
    put_u16(chunk, static_cast<uint16_t>(line_count));
    put_u16(chunk, static_cast<uint16_t>(changed));
    put_u16(chunk, static_cast<uint16_t>(min_reg));
    put_u16(chunk, static_cast<uint16_t>(max_reg));
    put_u16(chunk, static_cast<uint16_t>(max_changes));
    put_u32(chunk, static_cast<uint32_t>(total));
    for (uint32_t m : mask) put_u32(chunk, m);
    put_bytes(chunk, line_data);
    return chunk;
}

}  // namespace iff

bool write_hires_pchg_ilbm(const HiresFrame& frame, const std::string& path, const IlbmWriteOptions& opts,
                           std::string* error_out, PchgInfo* info_out) {
    auto fail = [&](const std::string& message) {
        if (error_out) *error_out = message;
        return false;
    };
    if (frame.width < 1 || frame.height < 1 || frame.width > limits::kMaxIffDimension ||
        frame.height > limits::kMaxIffDimension)
        return fail("image size " + std::to_string(frame.width) + "x" + std::to_string(frame.height) +
                    " cannot be stored (IFF ILBM allows 1.." + std::to_string(limits::kMaxIffDimension) + ")");
    if (frame.lines.size() != static_cast<size_t>(frame.height) ||
        frame.pixels.size() != static_cast<size_t>(frame.width) * static_cast<size_t>(frame.height))
        return fail("the hires frame does not match its size");
    if (frame.sprite_band_lines != 0) return fail("sprites cannot be stored as PCHG");
    for (const HiresLine& line : frame.lines)
        if (line.mode != HiresLineMode::Planes4) return fail("only lines of 16 colours can be stored as PCHG");
    for (uint8_t p : frame.pixels)
        if (p >= 16) return fail("a pixel names a register above 15");

    using namespace iff;

    std::vector<uint8_t> bmhd;
    put_u16(bmhd, static_cast<uint16_t>(frame.width));
    put_u16(bmhd, static_cast<uint16_t>(frame.height));
    put_i16(bmhd, 0);  // x origin
    put_i16(bmhd, 0);  // y origin
    put_u8(bmhd, kHiresPlanes);
    put_u8(bmhd, 0);                      // masking: mNone
    put_u8(bmhd, opts.compress ? 1 : 0);  // compression: cmpByteRun1
    put_u8(bmhd, 0);                      // pad1
    put_u16(bmhd, 0);                     // transparentColor
    // The usual hint (real hardware doesn't read it): HiRes pixels are twice as high as wide
    // without interlace (22:44), as high as wide with it (22:22).
    put_u8(bmhd, 22);
    put_u8(bmhd, opts.lace ? 22 : 44);
    put_i16(bmhd, static_cast<int16_t>(frame.width));   // pageWidth
    put_i16(bmhd, static_cast<int16_t>(frame.height));  // pageHeight

    // CMAP: the palette of line 0 (the specification: CMAP holds the first line, PCHG the changes).
    std::vector<uint8_t> cmap;
    cmap.reserve(48);
    for (int r = 0; r < 16; ++r) {
        const AmigaColor& c = frame.lines[0].colors[static_cast<size_t>(r)];
        auto rep = [](uint8_t v4) -> uint8_t { return static_cast<uint8_t>((v4 << 4) | v4); };
        cmap.push_back(rep(c.r4));
        cmap.push_back(rep(c.g4));
        cmap.push_back(rep(c.b4));
    }

    std::vector<uint8_t> camg;
    uint32_t camg_value = 0x00008000u;         // CAMG_HIRES
    if (opts.lace) camg_value |= 0x00000004u;  // CAMG_LACE
    put_u32(camg, camg_value);

    PchgInfo info;
    std::vector<iff::Palette16> palettes(frame.lines.size());
    for (size_t y = 0; y < frame.lines.size(); ++y)
        for (size_t r = 0; r < 16; ++r) palettes[y][r] = frame.lines[y].colors[r];
    const std::vector<uint8_t> pchg = iff::build_pchg_chunk(palettes, opts.lace, &info);
    if (info_out) *info_out = info;

    std::vector<uint8_t> planar = chunky_to_planar(frame.pixels, frame.width, frame.height, kHiresPlanes);
    std::vector<uint8_t> body_data =
        opts.compress ? byterun1_compress_planar(planar, frame.width, frame.height, kHiresPlanes) : planar;

    std::vector<uint8_t> form_data;
    put_id(form_data, "ILBM");
    put_bytes(form_data, make_chunk("BMHD", bmhd));
    put_bytes(form_data, make_chunk("CMAP", cmap));
    put_bytes(form_data, make_chunk("CAMG", camg));
    if (!pchg.empty()) put_bytes(form_data, make_chunk("PCHG", pchg));
    put_bytes(form_data, make_chunk("BODY", body_data));

    std::vector<uint8_t> file;
    put_id(file, "FORM");
    put_u32(file, static_cast<uint32_t>(form_data.size()));
    put_bytes(file, form_data);

    std::ofstream out(detail::utf8_path(path), std::ios::binary);
    if (!out) return fail("could not open output file: " + path);
    out.write(reinterpret_cast<const char*>(file.data()), static_cast<std::streamsize>(file.size()));
    if (!out) return fail("write failed for: " + path);
    return true;
}


}  // namespace aic
