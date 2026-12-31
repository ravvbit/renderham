# Hires modes: Dynamic HiRes and hires multicolor (experimental)

Status: **experiment on the branch `feature/hires-multicolor`**. Preview only; nothing here is
released, and the option names and data structures may still change.

## The idea

On an OCS Amiga, HiRes (640 pixels wide) normally shows 16 colours at a time. Three tricks, all
done by the copper while the picture is drawn, get far more out of it, without HAM:

1. **A colour table per line.** The copper reloads the 16 colour registers between the lines, so
   each line shows 16 of the 4096 colours. This alone is known as "Dynamic HiRes" (NewTek's
   DigiView 4.0), and all 16 registers are free in every line. Hires multicolor keeps register 0
   the same in every line, because it is also the colour of the border and the tricks below
   need it that way.
2. **Reloading in the middle of a line.** A line with only 3 bitplanes needs 8 registers. The
   copper can then reload one register every 32 pixels, 19 or 20 times per line, for up to 28
   colours in one line.
3. **Sprites.** Four attached sprites, 32 HiRes pixels wide each, add 15 colours where the rest
   of the picture needs them most. They are moved every 16 lines.

The idea and the hardware numbers (PAL, 227 colour clocks per line, which makes the safe slots
alternate between lines) are from [Amiga_OCS_tests](https://github.com/MacGyver4B/Amiga_OCS_tests)
by natas (MIT), see `THIRD_PARTY_NOTICES.md`. That project is a Python and C converter with
a boot disk; it is only verified in emulators so far, and not on an OCS Amiga with an NTSC Agnus.

## Two modes

| `--mode` | What it is |
|---|---|
| `dynamic-hires` | Trick 1 only: 640 wide, 16 colours of its own in every line, all 16 free. Known mode, and the baseline for the other one. Can be saved (IFF ILBM with a PCHG chunk, see below). |
| `hires-multicolor` | Trick 1 with register 0 common to all lines, plus trick 2: where it pays, a line is drawn with 3 bitplanes and one register reloaded every 32 pixels (up to 28 colours), plus trick 3: four attached sprites per band of 8 raster lines, where the playfield is worst (15 more colours). Preview only. |

Both use the same data (`HiresFrame`) and the same encoder (`HiresEncoderOptions::common_background`
selects the mode). On the two test pictures of Amiga_OCS_tests (640x480, Floyd-Steinberg, renderHAM's
own quality figures; smaller error is better, larger SSIM is better):

| picture | mode | 3-bitplane lines | most / mean colours per line | mean error | blurred error | SSIM |
|---|---|---|---|---|---|---|
| bergsee | dynamic-hires | – | 16 / 15.8 | 0.0307 | 0.00806 | 0.841 |
| bergsee | hires-multicolor, 16-colour lines only (step 1) | 0 | 16 / 15.7 | 0.0310 | 0.00810 | 0.836 |
| bergsee | hires-multicolor (step 2) | 206 of 480 | 28 / 19.3 | 0.0299 | 0.00698 | 0.845 |
| coupe | dynamic-hires | – | 16 / 10.7 | 0.0278 | 0.00799 | 0.740 |
| coupe | hires-multicolor, 16-colour lines only (step 1) | 0 | 16 / 10.5 | 0.0305 | 0.00942 | 0.706 |
| coupe | hires-multicolor (step 2) | 240 of 480 | 26 / 13.8 | 0.0268 | 0.00760 | 0.739 |
| bergsee | hires-multicolor with sprites (step 3) | 193 of 480 | 42 / 26.2 | 0.0288 | 0.00693 | 0.852 |
| coupe | hires-multicolor with sprites (step 3) | 213 of 480 | 39 / 17.4 | 0.0262 | 0.00778 | 0.739 |

The 3-bitplane lines help, but not as much as in Amiga_OCS_tests, whose own converter reaches a blurred error
of 0.0052 on bergsee and 0.0061 on coupe (SSIM 0.896 and 0.757) when measured the same way. The
reference optimises the pixels, the line palettes, the reloads and the sprites together; this encoder chooses
them one after the other, line by line. A joint search is the next step.

The sprites (step 3) help on bergsee and are about even on coupe: the mean error falls on both (by 3.5 % and
2 %), SSIM rises on bergsee (+0.007) and is unchanged on coupe, the blurred error is a little lower on bergsee and a
little higher on coupe. Without interlace (256 lines) they gain +0.012 SSIM on bergsee and lose 0.006 on coupe.
A band's free line costs quality too (see below). One run per picture and setting, not a statement for all pictures.

## What this branch does

| Step | State |
|---|---|
| `HiresFrame` (colour table per line, pixel indices), `decode_hires`, `hires_stats` | done |
| Encoder level 1: 16 colours per line from the pixels around it, dithered with the existing ditherers | done |
| `--mode dynamic-hires` and `--mode hires-multicolor` in the command line tool, `DisplayMode::DynamicHires` and `HiresMulticolor` in the library | done |
| Save Dynamic HiRes as IFF ILBM + PCHG (`write_hires_pchg_ilbm`, `-o`) | done |
| `--strict-pchg`: palettes within PCHG's limits (at most 7 changes per line; interlaced: one palette per pair of lines) | done |
| Encoder level 2: 3-bitplane lines with reloads every 32 pixels, the better mode per line | done, see below |
| Encoder level 3: sprites, `--no-sprites` to leave them out | done, see below |
| A better optimiser (Amiga_OCS_tests uses a joint search over pixels, line palettes and sprites) | open |
| Preview in the GUI | open |

## Level 2: reloading in the middle of a line

A line of 3 bitplanes names only 8 registers, so the other 8 are free for the copper. The copper
reloads **one register every 32 pixels** (one slot). What the model in `hires_frame.hpp` knows
(from Amiga_OCS_tests, PAL):

* A line holds 7 starting colours (registers 1..7) plus register 0, and each slot b = 1..19 (20 on some
  lines) may load a new colour into one of the registers 1..7. Up to 28 different colours per line.
  Register 0 is never reloaded (it is the common background).
* The slots start at pixel 32b-2 on some lines and 32b-18 on the others, because a PAL line is 227 colour
  clocks long, not a multiple of the slot width. Which it is follows the raster line: they alternate from
  line to line; in an interlaced picture every second *raster* line, which is every pair of image lines. The
  encoder knows this (`slot_offset` 2 or 18), also for `--lace`.
* On the AGA chipset a new colour is shown one pixel late. So the first pixel of a slot never uses the
  register that is reloaded at that slot (the same rule as in the reference's `sicher.py`). The
  encoder keeps to it, so a frame is right on both chipsets.
* Every pixel must have a colour that some register holds at that moment. `hires_frame_problems()` checks
  all of this, and the encoder's output is checked by the tests for it.

How the encoder uses it: for each line it plans both ways, 16 colours (as in level 1) and the 3-bitplane way
(7 starting colours from the first slots, then for every slot the one reload, among a few candidate colours
found with k-means over the next three slots, that lowers the error the most; a reload must save more than 2 % of
the line's error to be worth it). The line takes the mode with the lower error (`planes3_margin`, 1.0).
The reference converter uses 0.9. On the two test pictures 0.9 was worse than 1.0 on both, and 1.1 was
better on coupe (SSIM 0.749) but not on bergsee (0.844), so 1.0 stays the default; this is a single run
on two pictures, not a tuning for all.
Then it is dithered with the usual ditherers, slot by slot. Dynamic HiRes never uses it.

**Not modelled yet:** how much copper time a line needs. A 3-bitplane line spends its copper moves on the
reloads and the switch of BPLCON0, a 16-colour line on its 16 colour writes; the real programs have
a budget per line (and the reference also leaves lines free for the sprites' colours). Until the player
exists, nothing here claims that every line fits. It is the first thing to check when a display program is written.

## Level 3: sprites

What the hardware does (checked in the Amiga Hardware Reference Manual and the AmigaOS wiki, and as
Amiga_OCS_tests uses it):

* **Sprites are always low-resolution** on OCS and ECS: a sprite pixel is two HiRes pixels wide, a sprite is 16
  pixels (32 HiRes pixels) wide and can start at every second HiRes pixel. (AGA can set the sprite resolution
  separately; this model is for OCS.) With two sprites attached, a pixel has 4 bits: the value 0 is transparent and 1..15 select
  the colour registers 17..31. Four attached pairs use eight DMA channels and all share these 15 colours.
* **Interlace is no restriction.** A sprite line is one raster line, and each field can have its own sprite data
  (it has its own copper list anyway), so in an interlaced picture a sprite line is one image line, not two.
  Amiga_OCS_tests builds separate sprite lists for the two fields. Only with the same data in both fields would
  a sprite be doubled in height.
* The sprites sit in front of the playfield. Where a sprite pixel is 0 the playfield shows, so a window need
  not be opaque.

What the model (`HiresFrame::sprite_*`, `SpriteBand`) knows: a band is **8 raster lines** (so 8 image lines, or 16
when interlaced) with four windows of 32 HiRes pixels at even positions that do not overlap, and the 15 colours of
the band. The last raster line of each band shows no sprite: the sprite DMA needs it to read the control words of
the next band (Amiga_OCS_tests: "Sprite-DMA braucht je Halbbild 1 Zeile Pause"), and the copper loads the 15 colours of the next
band in it, which uses the whole free copper time of that line (it always has 15 slots, exactly enough for 15 colours).
Such a **free line** changes no register and keeps the mode of the line above it in its field (no BPLCON0 write), so it
shows the colours that line ended with; a 3-bitplane free line also reloads nothing. `hires_frame_problems()` checks all this,
and sprite pixels (inside a window, in pairs, not in a free line).

How the encoder works with it: the picture is encoded once without sprites. From that frame it takes, for each
band, the error that the playfield leaves at every pixel (distance to the nearest colour available there). The
four windows are the non-overlapping ones with the most error (a small dynamic programme), the 15 colours are fitted
by k-means to the pixel pairs, weighted by that error, then a pair becomes a sprite pixel where the sprite's error is
below `sprite_margin` (1.5) times the playfield's; the colours are fitted again to the pairs that were taken, three
times. Then the picture is encoded a second time: the pixels under sprites no longer count when the line palettes are
chosen, the sprite pixels are dithered with the 15 colours (one choice for both HiRes pixels of a pair), a free line copies
what the line above ended with, and when a line chooses between 3 and 4 bitplanes, the cost for the free line below it counts.
A margin above 1 is on purpose: the playfield no longer has to serve the pixels the sprites take over. On the two test
pictures 0.8 and 10 were worse than 1.5 to 2. The encoder needs about twice as long as without sprites (it runs twice).

**Not modelled, and worth doing:** (1) the copper time of a free line could also pay for a 3-bitplane line that reloads: the
reference fills unused mid-line slots with the colour writes too. The free line here is the cheapest safe rule, and on
coupe it costs about as much as the sprites bring. (2) The horizontal offset between sprite and playfield
(HSTART = x / 2 + 0x80 in the reference, with its display window) is unverified here and belongs to the player. (3) The copper budget of the
other lines, as above.

## What it does not do (decided)

* **No player and no disk image.** The mode needs its own display program; that is out of scope here.
* **No animation.**
* **No file format for hires multicolor yet.** `convert()` says so: reloads in the middle of a
  line and sprites cannot be stored in an IFF ILBM. (Dynamic HiRes can, see the next section.)

## Saving Dynamic HiRes: IFF ILBM with PCHG

`renderHAM --mode dynamic-hires -i photo.jpg -o picture.iff` writes a normal HiRes ILBM (4 bitplanes,
CAMG HIRES, plus LACE from 400 lines on, or with `--lace`) with a **PCHG** chunk, the line by line palette
changes of Sebastiano Vigna's specification (`PCHG.guide`, with `pchglib`). What is written:

* CMAP is the palette of line 0, PCHG the changes from line 1 onwards (`StartLine` 1), as the
  specification asks.
* Uncompressed, 12-bit form (`PCHG_COMP_NONE`, `PCHGF_12BIT`, `SmallLineChanges`: registers 0..15
  in `ChangeCount16`, `ChangeCount32` is 0). Only the registers that differ from the line above are
  listed, which is far fewer than 16 per line, because the encoder moves the colours slowly from line to
  line. The header counts (`ChangedLines`, `MinReg`, `MaxReg`, `MaxChanges`, `TotalChanges`) are filled in.
* If no line changes its palette, there is no PCHG chunk and the file is a plain ILBM.

The values of the flags are from `pchglib`'s header as other readers define them (`0x01` 12-bit,
`0x02` 32-bit, `0x04` alpha; compression 0 none, 1 Huffman); the guide itself only names them. The test
reads the file back with a separate parser written from the guide and checks every pixel.

**Outside of what PCHG allows**, two things, and the command line tool says so each time:

1. The specification says a writer should never save more than **7 changes per line**, because a
   Copper list built through the system (`MrgCop()`) cannot do more. A Dynamic HiRes picture needs more
   (on the test pictures up to 9 or 12). The Copper itself can do 16 writes in the time between two
   lines if a program drives it directly, as Amiga_OCS_tests does, so this is a limit of the system
   interface, not of the chips. Most PCHG viewers will not show such a picture correctly.
2. In an **interlaced** picture the specification only allows changes on even lines. Here every line
   keeps its own palette, so there are changes on odd lines too. A display program that sets up one Copper
   list per field can show the picture as encoded; one that follows the specification cannot.

### `--strict-pchg`

With `--strict-pchg` the encoder stays inside both limits, so that a viewer that follows the specification
can show the file: at most 7 registers change from one line to the next, and in an interlaced picture
(400 lines and more, or `--lace`) two lines in a row share a palette, so changes only happen on even lines.
The registers to change are chosen one after the other by how much each lowers the error of the line, and
the next line starts from the colours that are really on screen. The preview shows the result. The tool
then reports "within the limits of the specification" and gives no warning. Only for `dynamic-hires`.

Measured with renderHAM's own figures on the two test pictures (Floyd-Steinberg, SSIM: larger is better):

| picture | lines | palettes | most changes on a line | mean error | SSIM |
|---|---|---|---|---|---|
| bergsee | 256 | free | 9 | 0.0293 | 0.837 |
| bergsee | 256 | strict | 7 | 0.0293 | 0.834 |
| bergsee | 480, interlaced | free | 8 | 0.0307 | 0.841 |
| bergsee | 480, interlaced | strict (pairs) | 7 | 0.0309 | 0.835 |
| coupe | 256 | free | 10 | 0.0281 | 0.757 |
| coupe | 256 | strict | 7 | 0.0266 | 0.769 |
| coupe | 480, interlaced | free | 8 | 0.0278 | 0.740 |
| coupe | 480, interlaced | strict (pairs) | 7 | 0.0273 | 0.740 |

The limit costs almost nothing here, and on one picture it is even better: letting only the registers that
help change keeps the palette from wandering. (A single run per picture; not a statement for all pictures.)

## Trying it

```
renderHAM --mode dynamic-hires -i photo.jpg --fit fill --preview preview.png
renderHAM --mode dynamic-hires -i photo.jpg --fit fill -o picture.iff
renderHAM --mode dynamic-hires --strict-pchg -i photo.jpg --fit fill -o picture.iff
renderHAM --mode hires-multicolor -i photo.jpg --fit fill --preview preview.png
renderHAM --mode hires-multicolor --no-sprites -i photo.jpg --fit fill --preview preview.png
```

For `hires-multicolor` the output line also tells how many lines were drawn with 3 bitplanes and how many pixels show a sprite.

The width is 640, the default height 480 (interlaced). The output line gives the colours per line
(most, mean) and in the whole picture, next to the usual error figures.
