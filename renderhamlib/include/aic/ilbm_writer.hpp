// SPDX-License-Identifier: MIT
// Copyright (c) 2026 rawbit (@ravvbit). AI-generated with Claude (Anthropic) under human direction; see README.md.
#pragma once
// aic/ilbm_writer.hpp
//
// Writes a standard IFF ILBM file (FORM/ILBM: BMHD, CMAP, CAMG, BODY)
// with the CAMG viewport-mode HAM bit set, so any existing Amiga ILBM
// viewer (Deluxe Paint, Multiview, etc.) can load it without knowing
// anything about this project.

#include <string>

#include "aic/hires_frame.hpp"

#include "aic/ham6_encoder.hpp"

namespace aic {

struct IlbmWriteOptions {
    bool compress = true;  // ByteRun1 (IFF's standard RLE)
    bool lace = false;     // sets CAMG's LACE (interlace) viewport-mode bit
};

// Returns true on success; writes error_out on failure.
bool write_ham6_ilbm(const HAM6Frame& frame, const std::string& path,
                      const IlbmWriteOptions& opts = {}, std::string* error_out = nullptr);

// EXPERIMENTAL: what write_hires_pchg_ilbm() put into the PCHG chunk.
struct PchgInfo {
    int changed_lines = 0;       // lines with at least one palette change
    int max_changes = 0;         // the most changes on a single line
    int total_changes = 0;
    // Lines of an interlaced picture with a change on an odd line. The specification only allows
    // changes on even lines there, so a program has to build one Copper list per field to show them.
    int odd_laced_line_changes = 0;
    bool chunk_written = false;  // false if no line changes its palette (then it is a plain ILBM)
};

// The most palette changes per line the PCHG specification allows a writer to save: "Under the
// current Amiga hardware and system software, you should never generate more than 7 (seven)
// changes per line." A Dynamic HiRes picture needs up to 15, so it is outside of it.
constexpr int kPchgPolicyMaxChanges = 7;

// EXPERIMENTAL: a Dynamic HiRes picture (4 bitplanes, HiRes) as an IFF ILBM with a PCHG chunk (line by
// line palette changes, Sebastiano Vigna's specification, uncompressed 12-bit form): CMAP holds the
// palette of line 0, PCHG the changes from line 1 onwards. Only lines of 16 colours (HiresLineMode::
// Planes4). Every line keeps its own palette, also in an interlaced picture (opts.lace), where that
// means changes on odd lines too, which the specification does not allow (see PchgInfo). opts.compress
// applies to BODY. Returns true on success; writes error_out on failure.
bool write_hires_pchg_ilbm(const HiresFrame& frame, const std::string& path, const IlbmWriteOptions& opts = {},
                           std::string* error_out = nullptr, PchgInfo* info_out = nullptr);

}  // namespace aic
