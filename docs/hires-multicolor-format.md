# Storing hires multicolor: IFF ILBM with extension chunks (draft)

Status: **design draft, nothing of it is implemented.** It belongs to the experiment on the branch
`feature/hires-multicolor` (see `hires-multicolor.md`). Names, numbers and layouts below are proposals;
the sizes and the viewer figures were measured with a scratch program on the two test pictures.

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
| D | **`FORM ILBM` with extra chunks** | **Proposed.** IFF tells a reader to skip chunks it does not know, so every ILBM viewer still opens the file and shows a picture; a reader that knows the chunks shows the real thing. The chunk IDs are local to FORM ILBM. |
| E | A dump of the Copper list and the sprite data | Not a picture file, depends on a player that does not exist, and the Copper budget is not modelled. |

If an incompatible change is ever needed, IFF's rule applies: change the chunk ID (or the FORM type). The
header chunk carries a version for the compatible changes.

## The file

```
FORM ILBM
  BMHD   640 x height, 4 planes, as for Dynamic HiRes
  CMAP   16 colours, the first line of the picture a viewer shows (nibbles repeated, as the PCHG writer does)
  CAMG   HIRES (and LACE for an interlaced picture)
  PCHG   palette changes of the picture a viewer shows (only if any line changes)
  HMCH   header of the extension (20 bytes)
  HMLN   one record per line: mode, start colours, reloads
  HMSB   sprite bands: windows and colours          (only with sprites)
  HMSP   sprite pixels                              (only with sprites)
  HMBD   the real playfield, as bitplanes           (not if BODY already is the real playfield)
  BODY   the picture a viewer shows
```

The extension chunks come before BODY (IFF wants properties before the data), `BODY` and `HMBD` are
the big ones. All numbers are big-endian, all fields are 16 or 32 bits wide on even offsets, and the chunks
other than HMBD have an even size by construction, so they need no pad byte. The chunk IDs
(`HM` for hires multicolor) are **not registered**. The registry at wiki.amigaos.net (last updated 2012) lists
nothing that starts with `HM` and says new IDs should be registered with the AmigaOS team, even if the
specification stays private; that is a step for the project to decide on, not one this draft takes.

## What a viewer that does not know the chunks shows

This decides what `BODY` and `PCHG` should contain. A viewer reads BMHD, CMAP, CAMG, PCHG and BODY, and only those.
If BODY simply held the real registers, a 3-bitplane line would be drawn with the colours its registers
have at the *start* of the line, and every later reload would be missing; sprites would be missing as well.
Measured on the two test pictures (640x480, interlaced, default optimiser, hires multicolor with sprites; renderHAM's own
figures against the original picture; SSIM larger is better):

| picture | the real picture | BODY = real registers, palette from the start of each line | same, with the best single colour per register | BODY = a 16-colour re-encoding of the real picture |
|---|---|---|---|---|
| bergsee | err 0.0221, SSIM 0.930 | err 0.0747, SSIM 0.532 | err 0.0513, SSIM 0.628 | err 0.0257, SSIM 0.906 |
| coupe | err 0.0202, SSIM 0.886 | err 0.1140, SSIM 0.470 | err 0.0655, SSIM 0.539 | err 0.0231, SSIM 0.855 |

("Best single colour": for every register of a 3-bitplane line the colour it shows for most pixels, and for a pixel under a sprite the
register whose colour is nearest to the sprite's. The re-encoding is the Dynamic HiRes encoder applied to the
decoded picture, with the optimiser on.) So there are two ways to write BODY, chosen with a flag in HMCH:

* **With a fallback (proposed default).** BODY and PCHG hold a Dynamic HiRes picture that is the closest 16 colours per line
  get to the real one. Any viewer, also on a PC, shows a good picture (SSIM 0.906 and 0.855 against 0.930 and 0.886). The real playfield
  goes into `HMBD`. The file is about twice as big (see Sizes). If the fallback is meant for viewers that follow the PCHG
  specification, it can be encoded with the `--strict-pchg` rules; the extension is not affected by this.
* **Without a fallback.** BODY is the real playfield and there is no HMBD. Smaller, and a player reads the same
  planes either way, but a viewer shows a visibly wrong picture in the 3-bitplane lines and the sprite areas.

A refinement for later: lines that are 4-bitplane lines without a sprite pixel can keep their real BODY row in the fallback, and HMBD
holds only the other lines. With sprites this saves little (on bergsee 420 of 480 lines have sprite pixels
or are 3-bitplane lines), without sprites it saves half or more of HMBD (206 of 480 lines on bergsee). Not worth a second layout in version 1.

## Chunks

### HMCH, 20 bytes

| offset | type | field |
|---|---|---|
| 0 | u16 | version, 1 |
| 2 | u16 | flags: bit 0 interlaced (must equal CAMG); bit 1 register 0 is the same in every line (`common_background`); bit 2 BODY is the real playfield, no HMBD; the others 0 |
| 4 | u16 | width (must equal BMHD) |
| 6 | u16 | height (must equal BMHD) |
| 8 | u16 | image lines per sprite band: 0 = no sprites, otherwise 8, or 16 if interlaced |
| 10 | u16 | background colour `$0RGB` (if bit 1 is set, otherwise 0) |
| 12 | u16 | timing: 0 = PAL (slot offsets 2 and 18). Everything else is reserved: the numbers are PAL numbers |
| 14 | u16 x3 | reserved, 0 |

A reader rejects a file with a higher version, with flags it does not know, or with timing it does not know.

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
reloads of the line, which is what the Copper has to change at the next line, is derived from it.)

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
each field has sprite data of its own.

### HMBD, the real playfield (unless HMCH flag bit 2)

The same layout as BODY (including the ByteRun1 compression of BMHD, per plane row): for each line 4 plane rows, plane 0 first. A pixel is
the **register** it uses, not a colour: 0..15 in a 4-bitplane line, 0..7 in a 3-bitplane line (plane 3 is all 0). Where a sprite pixel
is not 0, the playfield is not seen and any register will do; a writer should take the one whose colour is nearest to the sprite's, which
helps a viewer without the sprites.

## Reading it back into a `HiresFrame`

* Every line gets its colour table: 4 bitplanes, the 16 start colours; 3 bitplanes, the 8 start colours, `reload[b]` and slot offset, and `colors[7+b]`
  from the reload words, as `HiresLine` has them already.
* A pixel's register is turned into the value the line's table names for it: in a 3-bitplane line the register's
  start value (`r`), or `7+b` if slot `b` is the last reload of that register at or before the pixel's slot. This is
  one-to-one, so writing and reading lose nothing. A 4-bitplane pixel is its register.
* The sprite bands and the sprite pixels are copied (both HiRes pixels of a sprite pixel get the value).
* Then `hires_frame_problems()` runs, and a file with a problem is refused with its message. That is the whole
  validation: window positions, free lines, register 0, slots that exist, and the rule that the first pixel of a
  slot does not use the register that is reloaded there (for pixels not under a sprite).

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

Measured on the two test pictures (640x480, interlaced, default options), ByteRun1 sizes computed for each plane row,
the PCHG chunk estimated from the changes between the lines of the fallback.

| picture | HMCH + HMLN + HMSB + HMSP | HMBD (ByteRun1) | BODY of the fallback | PCHG of the fallback | whole file with fallback | without fallback |
|---|---|---|---|---|---|---|
| bergsee | about 32 KB (HMLN 15, HMSB 1, HMSP 15) | 137 KB | about 146 KB | about 7 KB | about 320 KB | about 175 KB |
| coupe | about 30 KB (HMLN 13, HMSB 1, HMSP 15) | 94 KB | about 97 KB | about 5 KB | about 225 KB | about 130 KB |

(A Dynamic HiRes file with PCHG is about 154 KB and 102 KB. "Without fallback" includes a PCHG chunk of about the same size as the fallback's.) A 3-bitplane line costs 47 to 56 bytes in HMLN (these pictures), a
4-bitplane line 12 to 16. Neither HMLN nor HMSP is compressed in version 1; a flag could add ByteRun1 later.

## Plan, if the draft is accepted

1. `write_hires_ilbm()` and `read_hires_ilbm()` in the library (a new `hires_ilbm.cpp`), with the fallback builder (re-encode the decoded
   picture as Dynamic HiRes). Tests: round trip of every frame the tests make (plain, 3-bitplane, sprites, interlaced), and a separate parser written from this
   document (as for PCHG) that rebuilds every pixel; refusing files with wrong sizes, unknown versions and invalid frames.
2. `-o` for `--mode hires-multicolor`, and `--no-fallback`; `convert()` stops refusing the mode.
3. Later: reading the files in the GUI (preview of what the player will show), and the player itself, which is not part of this.

## Decisions for the project

1. Fallback by default, or the small file? (Proposed: fallback by default, `--no-fallback` for the small one.)
2. Keep the IDs unregistered, or register `HM??` with the AmigaOS team before anything is published?
3. Sprites in version 1? (Proposed: yes; the chunks are optional, and a writer that does not use sprites leaves them out.)
4. One thing to weigh before building a player: after the optimiser the 3-bitplane lines add +0.002 to +0.006 SSIM and the sprites +0.002 to +0.003 to Dynamic HiRes (see
   `hires-multicolor.md`), and Dynamic HiRes can be stored today. The format is cheap compared with the player and the Copper budget model, and the player is what shows
   whether the extra colours are worth it on a real Amiga.
