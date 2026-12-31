# Hires multicolor (experimental)

Status: **experiment on the branch `feature/hires-multicolor`**. Preview only; nothing here is
released, and the option names and data structures may still change.

## The idea

On an OCS Amiga, HiRes (640 pixels wide) normally shows 16 colours at a time. Three tricks, all
done by the copper while the picture is drawn, get far more out of it, without HAM:

1. **A colour table per line.** The copper reloads the 16 colour registers between the lines, so
   each line shows 16 of the 4096 colours (known as "Dynamic HiRes"). Register 0 is the same in
   every line, because it is also the colour of the border.
2. **Reloading in the middle of a line.** A line with only 3 bitplanes needs 8 registers. The
   copper can then reload one register every 32 pixels, 19 or 20 times per line, for up to 28
   colours in one line.
3. **Sprites.** Four attached sprites, 32 HiRes pixels wide each, add 15 colours where the rest
   of the picture needs them most. They are moved every 16 lines.

The idea and the hardware numbers (PAL, 227 colour clocks per line, which makes the safe slots
alternate between lines) are from [Amiga_OCS_tests](https://github.com/MacGyver4B/Amiga_OCS_tests)
by natas (MIT), see `THIRD_PARTY_NOTICES.md`. That project is a Python and C converter with
a boot disk; it is only verified in emulators so far, and not on an OCS Amiga with an NTSC Agnus.

## What this branch does

| Step | State |
|---|---|
| `HiresFrame` (colour table per line, pixel indices), `decode_hires`, `hires_stats` | done |
| Encoder level 1: 16 colours per line from the pixels around it, dithered with the existing ditherers | done |
| `--mode hires-multicolor` in the command line tool, `DisplayMode::HiresMulticolor` in the library | done (preview only) |
| Encoder level 2: 3-bitplane lines with reloads every 32 pixels, the better mode per line | open |
| Encoder level 3: sprites | open |
| A better optimiser (Amiga_OCS_tests uses a joint search over pixels, line palettes and sprites) | open |
| Preview in the GUI | open |

## What it does not do (decided)

* **No player and no disk image.** The mode needs its own display program; that is out of scope here.
* **No animation.**
* **No file format yet.** A picture in this mode is not an IFF ILBM: reloads in the middle of a line
  and sprites cannot be stored there. What to save is still to be decided; `convert()` says so.

## Trying it

```
renderHAM --mode hires-multicolor -i photo.jpg --fit fill --preview preview.png
```

The width is 640, the default height 480 (interlaced). The output line gives the colours per line
(most, mean) and in the whole picture, next to the usual error figures.
