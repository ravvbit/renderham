// SPDX-License-Identifier: MIT
// Copyright (c) 2026 rawbit (@ravvbit). AI-generated with Claude (Anthropic) under human direction; see README.md.
#pragma once
// INTERNAL (not installed): the PCHG chunk (line by line palette changes), shared by the writers of the hires
// pictures (ilbm_writer.cpp: Dynamic HiRes, hires_ilbm.cpp: hires multicolor).

#include <array>
#include <cstdint>
#include <vector>

#include "aic/ilbm_writer.hpp"
#include "aic/palette.hpp"

namespace aic {
namespace iff {

using Palette16 = std::array<AmigaColor, 16>;

// `$0RGB`, the 12-bit colour word of the Amiga.
uint16_t amiga_word(const AmigaColor& c);

// The PCHG chunk of a picture whose line y shows palettes[y] when it starts: the changes from line 1 on (CMAP holds
// the palette of line 0), uncompressed 12-bit form. Returns an empty vector if no line changes its palette.
// `lace` only decides which changes are counted in info->odd_laced_line_changes.
std::vector<uint8_t> build_pchg_chunk(const std::vector<Palette16>& palettes, bool lace, PchgInfo* info);

}  // namespace iff
}  // namespace aic
