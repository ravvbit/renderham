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
| `hires-multicolor` | Trick 1 with register 0 common to all lines, to be extended with tricks 2 and 3. For now it is the same as Dynamic HiRes, a little more restricted. |

Both use the same data (`HiresFrame`) and the same encoder (`HiresEncoderOptions::common_background`
selects the mode). On the two test pictures of Amiga_OCS_tests (640x480, Floyd-Steinberg, renderHAM's
own quality figures; smaller error is better, larger SSIM is better):

| picture | mode | mean error | blurred error | SSIM |
|---|---|---|---|---|
| bergsee | hires-multicolor | 0.0310 | 0.00810 | 0.836 |
| bergsee | dynamic-hires | 0.0307 | 0.00806 | 0.841 |
| coupe | hires-multicolor | 0.0305 | 0.00942 | 0.706 |
| coupe | dynamic-hires | 0.0278 | 0.00799 | 0.740 |

## What this branch does

| Step | State |
|---|---|
| `HiresFrame` (colour table per line, pixel indices), `decode_hires`, `hires_stats` | done |
| Encoder level 1: 16 colours per line from the pixels around it, dithered with the existing ditherers | done |
| `--mode dynamic-hires` and `--mode hires-multicolor` in the command line tool, `DisplayMode::DynamicHires` and `HiresMulticolor` in the library | done |
| Save Dynamic HiRes as IFF ILBM + PCHG (`write_hires_pchg_ilbm`, `-o`) | done |
| `--strict-pchg`: palettes within PCHG's limits (at most 7 changes per line; interlaced: one palette per pair of lines) | done |
| Encoder level 2: 3-bitplane lines with reloads every 32 pixels, the better mode per line | open |
| Encoder level 3: sprites | open |
| A better optimiser (Amiga_OCS_tests uses a joint search over pixels, line palettes and sprites) | open |
| Preview in the GUI | open |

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
```

The width is 640, the default height 480 (interlaced). The output line gives the colours per line
(most, mean) and in the whole picture, next to the usual error figures.
