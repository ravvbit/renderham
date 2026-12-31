// SPDX-License-Identifier: MIT
// Copyright (c) 2026 rawbit (@ravvbit). AI-generated with Claude (Anthropic) under human direction; see README.md.
#pragma once
// aic/hires_ilbm.hpp
//
// EXPERIMENTAL (branch feature/hires-multicolor): a HiresFrame (hires multicolor or Dynamic HiRes, see
// hires_frame.hpp) as an IFF ILBM file and back. The layout is described in docs/hires-multicolor-format.md:
//
//   FORM ILBM
//     BMHD, CMAP, CAMG   an ordinary 640-wide HiRes picture of 4 bitplanes; BODY holds the REGISTER each pixel uses
//     PCHG               the colours each line starts with, for other viewers (only if a line changes them)
//     HMCH               header of the extension (version, flags, sprite band height, background colour)
//     HMLN               per line: mode, start colours, reloads of a 3-bitplane line
//     HMSB, HMSP         the sprite windows and colours of each band, and the sprite pixels (only with sprites)
//     BODY
//
// A viewer that does not know HMCH shows the picture with the colours each line STARTS with: right in the lines of
// 16 colours, wrong after the first reload of a line of 3 bitplanes, and without the sprites. There is no fallback
// picture. The chunk IDs are not registered.
//
// The reader accepts only files this writer could have made: it rebuilds the HiresFrame and then runs
// hires_frame_problems(), and a file with a problem is refused with its message.

#include <cstddef>
#include <cstdint>
#include <string>
#include <vector>

#include "aic/hires_frame.hpp"
#include "aic/ilbm_writer.hpp"

namespace aic {

struct HiresIlbmOptions {
    bool compress = true;  // ByteRun1 for BODY (the other chunks are never compressed)
};

// The file as bytes. The frame must be one the hardware could show (hires_frame_problems() is empty). The two
// HiRes pixels of a sprite pixel hide the playfield, so the register stored for them is free: it is the one whose
// start colour is nearest to the sprite's, which is what a viewer without the sprites shows best. The interlace
// flag of the file is frame.lace. `pchg_out` (optional) tells what went into PCHG (the colours the lines start
// with; a Dynamic HiRes picture needs up to 15 changes per line, see PchgInfo). Returns false and writes error_out
// on failure.
bool build_hires_ilbm(const HiresFrame& frame, const HiresIlbmOptions& opts, std::vector<uint8_t>* out,
                      std::string* error_out = nullptr, PchgInfo* pchg_out = nullptr);

bool write_hires_ilbm(const HiresFrame& frame, const std::string& path, const HiresIlbmOptions& opts = {},
                      std::string* error_out = nullptr, PchgInfo* pchg_out = nullptr);

// Reads such a file back. Pixels under a sprite get the value of their register; everything else is as it was written
// (also see docs/hires-multicolor-format.md, "Reading it back"). Returns false and writes error_out if the data is not
// a file of this format, is cut off, is inconsistent, or describes a picture the hardware could not show; `out` is
// left alone then.
bool parse_hires_ilbm(const uint8_t* data, size_t size, HiresFrame* out, std::string* error_out = nullptr);
bool read_hires_ilbm(const std::string& path, HiresFrame* out, std::string* error_out = nullptr);

}  // namespace aic
