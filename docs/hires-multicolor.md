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
| `dynamic-hires` | Trick 1 only: 640 wide, 16 colours of its own in every line, all 16 free. Known mode, and the baseline for the other one. |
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
| `--mode dynamic-hires` and `--mode hires-multicolor` in the command line tool, `DisplayMode::DynamicHires` and `HiresMulticolor` in the library | done (preview only) |
| Encoder level 2: 3-bitplane lines with reloads every 32 pixels, the better mode per line | open |
| Encoder level 3: sprites | open |
| A better optimiser (Amiga_OCS_tests uses a joint search over pixels, line palettes and sprites) | open |
| Preview in the GUI | open |

## What it does not do (decided)

* **No player and no disk image.** The mode needs its own display program; that is out of scope here.
* **No animation.**
* **No file format yet.** `convert()` says so. For hires multicolor, a picture is not an IFF ILBM:
  reloads in the middle of a line and sprites cannot be stored there. Dynamic HiRes does have
  existing formats (a colour table per line in an IFF ILBM: the CTBL chunk of DigiView, and the
  PCHG chunk); their specifications have not been read yet, so nothing is written for them.

## Trying it

```
renderHAM --mode dynamic-hires -i photo.jpg --fit fill --preview preview.png
renderHAM --mode hires-multicolor -i photo.jpg --fit fill --preview preview.png
```

The width is 640, the default height 480 (interlaced). The output line gives the colours per line
(most, mean) and in the whole picture, next to the usual error figures.
