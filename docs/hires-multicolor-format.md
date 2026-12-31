# Storing hires multicolor: IFF ILBM with extension chunks

Status: **experiment on the branch `feature/hires-multicolor`.** The library can write and read the files
(`write_hires_ilbm()`, `read_hires_ilbm()` in `aic/hires_ilbm.hpp`, tests in `tests/test_hires.cpp`); `convert()` and
`renderHAM --mode hires-multicolor -o` write them, the GUI does not use them yet. Nothing is released, and the layout may still change
(there is a version number for that). The sizes and viewer figures below were measured on the two test
pictures of Amiga_OCS_tests.

## What has to be stored

Everything a `HiresFrame` holds, because a player needs all of it:

* per line: the mode (16 colours with 4 bitplanes, or 3 bitplanes with reloads), the colours of the registers at
  the start of the line, and for 3-bitplane lines which register is reloaded with which colour in which
  32-pixel slot, and the slot offset (2 or 18);
* per pixel: the register it uses (this is what the bitplanes of an ILBM hold anyway);
* per band of 8 raster lines: the four sprite windows and the 15 sprite colours;
* per sprite pixel: its value 0..15.

PCHG cannot do this. It changes palettes between lines, has no notion of a change in the middle of a
line, and its flags and compression field are defined by its specification, so meaning cannot be added
to it without breaking the readers that follow that specification.

## Options considered

| | Option | Verdict |
|---|---|---|
| A | Put the extra data into PCHG (new flags, new change records) | No: readers that follow the specification would misread it. |
| B | A new FORM type of its own (`FORM HMCB`) | Clean, but no viewer shows anything, and every tool needs new code just to open it. |
| C | A side file next to a plain ILBM | The two get separated. |
| D | **`FORM ILBM` with extra chunks** | **Chosen.** IFF tells a reader to skip chunks it does not know, so every ILBM viewer still opens the file; a reader that knows the chunks shows the real thing. The chunk IDs are local to FORM ILBM. |
| E | A dump of the Copper list and the sprite data | Not a picture file, depends on a player that does not exist, and the Copper budget is not modelled. |

If an incompatible change is ever needed, IFF's rule applies: change the chunk ID (or the FORM type). The
header chunk carries a version for the compatible changes.

## The file

```
FORM ILBM
  BMHD   width x height, 4 planes, as for Dynamic HiRes
  CMAP   16 colours: the colours line 0 starts with (nibbles repeated, as the PCHG writer does)
  CAMG   HIRES (and LACE for an interlaced picture)
  PCHG   the colours every other line starts with, as changes (only if any line changes its colours)
  HMCH   header of the extension (20 bytes)
  HMLN   one record per line: mode, start colours, reloads
  HMSB   sprite bands: windows and colours          (only with sprites)
  HMSP   sprite pixels                              (only with sprites)
  BODY   4 bitplanes: for every pixel the REGISTER it uses
```

All numbers are big-endian, all fields are 16 or 32 bits wide on even offsets, and the chunks other than BODY
have an even size by construction, so they need no pad byte. A writer puts the extension chunks before BODY (IFF
wants properties before the data); a reader accepts any order, and skips chunks it does not know (ANNO, ...).
CMAP and PCHG are for other viewers; the reader does not use them. A chunk that appears twice makes the file invalid.

The chunk IDs (`HM` for hires multicolor) are **not registered**, which was decided for now. The registry at
wiki.amigaos.net (last updated 2012) lists nothing that starts with `HM` and says new IDs should be registered with
the AmigaOS team, even if the specification stays private; that is a step to take before the format is published.

## What a viewer that does not know the chunks shows

**There is no fallback picture** (decided): BODY is the real playfield and the file holds nothing twice. A viewer reads
BMHD, CMAP, CAMG, PCHG and BODY, and only those. In the lines of 16 colours it shows the right picture. A line of 3 bitplanes
is drawn with the colours its registers have at the *start* of the line, so every later reload is missing, and the
sprites are missing as well. Under a sprite pixel the file holds the register whose start colour is nearest to the sprite's,
which is the best a viewer without sprites can do. Measured on the two test pictures (640x480, interlaced, default optimiser,
hires multicolor with sprites; renderHAM's own figures against the original picture, SSIM larger is better):

| picture | the real picture | what a viewer without the chunks shows |
|---|---|---|
| bergsee | err 0.0221, SSIM 0.930 | err 0.0680, SSIM 0.575 |
| coupe | err 0.0202, SSIM 0.886 | err 0.0964, SSIM 0.546 |

So such a viewer shows a picture, but with wrong colours in the 3-bitplane lines. A file written from a frame without
any 3-bitplane line and without sprites (Dynamic HiRes) is shown right. The alternative that was considered and not
taken: BODY and PCHG hold a 16-colour re-encoding of the real picture (measured SSIM 0.906 and 0.855) and the real
playfield goes into a chunk of its own (`HMBD`); the file would be about twice as big. Bit 2 of the HMCH flags is
kept free for it.

## Chunks

### HMCH, 20 bytes

| offset | type | field |
|---|---|---|
| 0 | u16 | version, 1 |
| 2 | u16 | flags: bit 0 interlaced (must equal CAMG); bit 1 register 0 is the same in every line (`common_background`); the others 0 (bit 2 is reserved, see above) |
| 4 | u16 | width (must equal BMHD) |
| 6 | u16 | height (must equal BMHD) |
| 8 | u16 | image lines per sprite band: 0 = no sprites, otherwise 8, or 16 if interlaced |
| 10 | u16 | background colour `$0RGB` (if bit 1 is set, otherwise 0) |
| 12 | u16 | timing: 0 = PAL (slot offsets 2 and 18). Everything else is reserved: the numbers are PAL numbers |
| 14 | u16 x3 | reserved, 0 |

A reader rejects a file with a higher version, with flags it does not know, or with timing or reserved fields it does not know.
Width and height are 1 to 8192.

### HMLN, one record per line, line 0 first

| field | type | |
|---|---|---|
| flags | u16 | bit 0: 3-bitplane line (otherwise 4 bitplanes); bit 1: slot offset 18 (otherwise 2; 3-bitplane lines only); the others 0 |
| mask | u16 | bit r (r = 0 is the lowest bit): register r gets a new start colour. For a 3-bitplane line only bits 0..7. If bit 1 of the HMCH flags is set, bit 0 is never set |
| colours | u16 per set bit, register order | `$0RGB`, the top 4 bits 0 |
| reload mask | u32 | **3-bitplane lines only.** Bit b-1: slot b (1..20) reloads a register. Slot 20 only exists with offset 18 |
| reloads | u16 per set bit, slot order | **3-bitplane lines only.** Bits 12..14: the register (1..7), bit 15: 0, bits 0..11: the colour `$0RGB` |

The start palette of a line is the start palette of the line above with the changes of the mask; before line
0 all 16 registers are `$000`, and with `common_background` register 0 is the background colour of HMCH instead.
The registers 8..15 of a 3-bitplane line are not used by that line; they keep the value they had, so the next
line's changes are counted from them. (This is the palette the line *starts* with. What the registers hold after the
reloads of the line, which is what the Copper has to change at the next line, is derived from it.) The chunk has
exactly the size of its records.

### HMSB, sprite bands (only if image lines per band is not 0)

`height / band lines` records (a band that is not complete has no sprites), 38 bytes each:

| field | type | |
|---|---|---|
| x | i16 x4 | left edge of the four windows in HiRes pixels, even, 0..width-32, windows do not overlap; -1 = the window is not used |
| colours | u16 x15 | `$0RGB` of the sprite values 1..15 (registers 17..31) |

### HMSP, sprite pixels (only with HMSB)

For every band, for every window that is used (window order), for every image line of the band (including
the line that is free; it must be all 0): 8 bytes, the 16 sprite pixels of that line, left to right, two per
byte, high nibble first. A sprite pixel is two HiRes pixels wide (x and x+1 from the window's left edge, twice per pixel),
the value 0 is transparent. 4 used windows in 30 bands of 16 lines are 15 360 bytes. The sprite lines are image lines, also when interlaced:
each field has sprite data of its own. HMCH says "sprites" if and only if HMSB and HMSP are there; a writer leaves both out for a
frame without sprites.

### BODY

The same layout as every ILBM BODY, with the ByteRun1 compression of BMHD if it asks for it (per plane row): for each line 4 plane
rows, plane 0 first. A pixel is the **register** it uses, not a colour: 0..15 in a 4-bitplane line, 0..7 in a 3-bitplane line (plane 3 is
all 0). Where a sprite pixel is not 0, the playfield is not seen and any register will do.

## Reading it back into a `HiresFrame`

* Every line gets its colour table: 4 bitplanes, the 16 start colours; 3 bitplanes, the 8 start colours, `reload[b]` and slot offset, and `colors[7+b]`
  from the reload words, as `HiresLine` has them already.
* A pixel's register is turned into the value the line's table names for it: in a 3-bitplane line the register's
  start value (`r`), or `7+b` if slot `b` is the last reload of that register at or before the pixel's slot. This is
  one-to-one, so writing and reading lose nothing. A 4-bitplane pixel is its register. (A pixel under a sprite comes back with
  the value of the register the writer chose for it, which is the only thing that is not as it was.)
* The sprite bands and the sprite pixels are copied (both HiRes pixels of a sprite pixel get the value).
* Then `hires_frame_problems()` runs, and a file with a problem is refused with its message. That is the whole
  validation of what the hardware can show: window positions, free lines, register 0, slots that exist, and the rule that the first pixel of a
  slot does not use the register that is reloaded there (for pixels not under a sprite). The reader itself checks the chunk sizes, the
  flags, the version, the reserved fields, that BMHD, CAMG and HMCH agree, and that a 3-bitplane line does not use the fourth bitplane.
  The writer refuses a frame with a problem in the same way.

## What the file does not say, and a player must work out

The Copper list: at every line the registers that differ between what the line above left in them (its start
colours with its reloads) and what this line starts with; the switch between 3 and 4 bitplanes; the reloads at the slot starts; the sprite
pointers, control words and the 15 colours of the next band in the free line. The horizontal offset between sprite and playfield (the
reference uses a start value of 0x80 for its display window) is not verified and is not in the file. The Copper time budget of a line is
not modelled by the encoder, so a player may meet a line with more writes than the Copper can do; the format does not stop that, and
a model of the budget would be a constraint of the encoder (and a new rule in `hires_frame_problems()`), not a change of this layout.
The one thing that may need a new version is the free line: if its Copper time is used for reloads, the line would be a 3-bitplane line
with reloads and a sprite flag, and the layout already holds reloads on every 3-bitplane line.

## Sizes

Measured on the two test pictures (640x480, interlaced, two sweeps of the optimiser), with ByteRun1:

| picture | hires multicolor with sprites | without sprites | Dynamic HiRes in this format | Dynamic HiRes with PCHG only |
|---|---|---|---|---|
| bergsee | 176 KB | 156 KB | 162 KB | 154 KB |
| coupe | 128 KB | 111 KB | 109 KB | 102 KB |

Of the 176 KB of bergsee, HMLN is 15 KB, HMSB 1 KB, HMSP 15 KB and PCHG about 7 KB; BODY is the rest (137 KB). A 3-bitplane line costs 47 to 56
bytes in HMLN (these pictures), a 4-bitplane line 12 to 16. Neither HMLN nor HMSP is compressed in version 1; a flag could add ByteRun1 later.

## Tests

`tests/test_hires.cpp` writes and reads every kind of frame the encoder makes (Dynamic HiRes, 3-bitplane lines, sprites, interlaced) and
hand-made ones, with and without ByteRun1, and checks that the frame comes back and that a reader written from this document (inside
the test, not using the library) sees the same colour in every pixel. It checks that BMHD, CMAP, CAMG, PCHG and BODY of a frame of 4-bitplane lines are
byte for byte those of the PCHG writer, that unknown chunks are skipped, that about thirty kinds of damaged files are refused with their
message (and that the frame handed in is left alone), that 600 files with flipped bits and every file cut off are answered without a
crash, and that the writer refuses a frame the hardware could not show. `convert()` and the command line tool are tested too: the file they
save reads back as the frame the preview showed (with and without sprites, ByteRun1, interlace and optimiser) and decodes to the preview PNG.

## Decisions (project owner)

1. No fallback picture: BODY is the real playfield.
2. The chunk IDs stay unregistered for now.
3. Sprites are part of version 1, and optional: a frame without sprites has no HMSB and no HMSP.

## What is next

1. Done: `-o` for `--mode hires-multicolor` (`convert()` writes this format). Left out on purpose: this format as an option for
   `dynamic-hires`. Such a file would be about 5 % bigger than the PCHG-only one (162 against 154 KB on bergsee) and hold nothing
   more; the PCHG file is what every viewer shows. (The library now has a reader for PCHG files too, `read_hires_pchg_ilbm()`,
   so a program can read either kind back with `read_hires_file()`.)
2. Done: reading the files in the GUI (opening one shows what a player will show; `docs/hires-gui.md`).
3. The player itself, which is not part of this.
4. One thing to weigh before it: after the optimiser the 3-bitplane lines add +0.002 to +0.006 SSIM and the sprites +0.002 to +0.003 to Dynamic HiRes (see
   `hires-multicolor.md`), and Dynamic HiRes can be stored today. The player is what shows whether the extra colours are worth it on a real Amiga.
