# Hires modes: Dynamic HiRes and hires multicolor (experimental)

Status: **experimental.** Both modes can be previewed, saved and opened again, in the command line tool and in the
GUI, but there is no player yet; the option names, the file format of hires multicolor and the data structures may
still change. No test on an Amiga, real or emulated, is documented yet.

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
| `hires-multicolor` | Trick 1 with register 0 common to all lines, plus trick 2: where it pays, a line is drawn with 3 bitplanes and one register reloaded every 32 pixels (up to 28 colours), plus trick 3: four attached sprites per band of 8 raster lines, where the playfield is worst (15 more colours). Can be saved (IFF ILBM with extension chunks, `hires-multicolor-format.md`); only a program written for them shows it as meant. |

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

The 3-bitplane lines help, but not as much as in Amiga_OCS_tests, whose own converter reaches, in its flat-panel
version (`lcd`), a blurred error of 0.0052 on bergsee and 0.0061 on coupe (SSIM 0.896 and 0.757) when measured
the same way (its CRT version: 0.0044 and 0.0047, SSIM 0.766 and 0.705; see "The look" below). The
reference optimises the pixels, the line palettes, the reloads and the sprites together; this encoder chooses
them one after the other, line by line. The optimiser (step 4, below) closes most of that gap for the pixels
and the palettes.

The sprites (step 3) help on bergsee and are about even on coupe: the mean error falls on both (by 3.5 % and
2 %), SSIM rises on bergsee (+0.007) and is unchanged on coupe, the blurred error is a little lower on bergsee and a
little higher on coupe. Without interlace (256 lines) they gain +0.012 SSIM on bergsee and lose 0.006 on coupe.
A band's free line costs quality too (see below). One run per picture and setting, not a statement for all pictures.

## What there is

| Step | State |
|---|---|
| `HiresFrame` (colour table per line, pixel indices), `decode_hires`, `hires_stats` | done |
| Encoder level 1: 16 colours per line from the pixels around it, dithered with the existing ditherers | done |
| `--mode dynamic-hires` and `--mode hires-multicolor` in the command line tool, `DisplayMode::DynamicHires` and `HiresMulticolor` in the library | done |
| Save Dynamic HiRes as IFF ILBM + PCHG (`write_hires_pchg_ilbm`, `-o`) | done |
| `--strict-pchg`: palettes within PCHG's limits (at most 7 changes per line; interlaced: one palette per pair of lines) | done |
| Encoder level 2: 3-bitplane lines with reloads every 32 pixels, the better mode per line | done, see below |
| Encoder level 3: sprites, `--no-sprites` to leave them out | done, see below |
| A better optimiser: direct binary search on the blurred error over pixels, line palettes and sprite colours (`--optimize`, `--blur`) | done, see below. Modes, reloads and sprite windows are still chosen before it runs |
| A storage format for hires multicolor (IFF ILBM with extension chunks): `write_hires_ilbm()`, `read_hires_ilbm()` | done, see `hires-multicolor-format.md` |
| `-o` for `--mode hires-multicolor` (`convert()` writes that format) | done |
| Conversion, preview, structure map and saving in the GUI (`docs/hires-gui.md`) | done, including opening a saved Dynamic HiRes or hires multicolor file (`read_hires_file()`) |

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

## Step 4: the optimiser

After the encoder has chosen the structure of the picture (which lines have 3 bitplanes, where the reloads are,
where the sprite windows lie), `optimize_hires()` improves what is *in* that structure. It is a direct binary
search, the same idea as Amiga_OCS_tests uses: it changes one pixel at a time (or a pair, inside a sprite window)
and keeps the change if the objective falls. The objective is

    J = sum |G * e|^2  +  detail * sum |e|^2

where `e` is the difference between what the hardware would show and the original, per pixel, in OKLab
(lightness plus the square root of chroma, weighted by the importance map), `G` is a Gaussian, and `*` is a
convolution. The first term is the error after a little blur, as a CRT or the eye would add it; the second term
keeps single pixels from drifting away from the original. J is not recomputed for each trial: the convolution
`G * G * e` is kept and updated only in the neighbourhood of a changed pixel, so a trial costs a few dozen
multiplications.

Candidates for a pixel are what the hardware can show there: in a 4-bitplane line the 16 registers, in a
3-bitplane line the values the 8 registers hold at that slot (without the register reloaded at its first pixel),
in a sprite window the 15 sprite colours for both pixels of a pair, or any two playfield values (transparent).
Between the sweeps over the pixels the colours are refined: for each register of each line, and for each sprite
colour, all 4096 colours are tried with their exact change of J. A register that a free line borrows from the
line above changes with it. The structure never changes, so the frame stays one that `hires_frame_problems()`
accepts, and a picture that was encoded within PCHG's limits stays within them: with `--strict-pchg` the
palettes are not refined, only the pixels are moved. Everything is deterministic (fixed seeds).

| option | default | |
|---|---|---|
| `--optimize <n>` | 4 | number of sweeps, 0 to 100; 0 turns the optimiser off. Two are nearly as good as eight |
| `--blur <sigma>` | 0.5 | width of the Gaussian in pixels (0 to 5); vertically half of it without interlace. Larger values dither more and look smoother on a CRT, but the picture gets grainier and loses structure on an LCD |
| `--detail <w>` | 2 | weight of the plain per-pixel error next to the blurred one (0 to 100): large = little dithering, a sharp picture, small (0.1 to 0.3) = more dithering |
| `--look <name or 0..2>` | sharp | sets `--blur` and `--detail` together, see "The look"; either of the two, given too, wins |

Without the optimiser (`--optimize 0`) `--blur`, `--detail` and `--look` do nothing. With it, the ditherer
(`--dither`, `--dither-strength`) only chooses where the search starts: the result hardly depends on it (bergsee,
640x256, Floyd-Steinberg against no dither: 4 % of the pixels differ with the optimiser, 32 % without it, and the
mean error is 0.02236 in both cases). It is the blur and the detail weight that decide how much the picture is
dithered, which is why the GUI offers them as one control.

Measured the same way as above (640x480, Floyd-Steinberg, default settings):

| picture | mode | | mean error | blurred error | SSIM |
|---|---|---|---|---|---|
| bergsee | dynamic-hires | before | 0.0307 | 0.00806 | 0.841 |
| | | optimised | 0.0229 | 0.00755 | 0.927 |
| bergsee | hires-multicolor, no sprites | before | 0.0299 | 0.00698 | 0.845 |
| | | optimised | 0.0227 | 0.00696 | 0.928 |
| bergsee | hires-multicolor | before | 0.0288 | 0.00693 | 0.852 |
| | | optimised | 0.0221 | 0.00665 | 0.930 |
| coupe | dynamic-hires | before | 0.0278 | 0.00799 | 0.740 |
| | | optimised | 0.0213 | 0.00892 | 0.877 |
| coupe | hires-multicolor, no sprites | before | 0.0268 | 0.00760 | 0.739 |
| | | optimised | 0.0206 | 0.00819 | 0.882 |
| coupe | hires-multicolor | before | 0.0262 | 0.00778 | 0.739 |
| | | optimised | 0.0202 | 0.00809 | 0.886 |

What to take from it:

* The optimiser is worth much more than the tricks. The error falls by about a quarter, and SSIM rises from
  0.84 to 0.93 on bergsee and from 0.74 to 0.88 on coupe.
* **After optimising, the gain of the 3-bitplane lines and the sprites is small**: +0.002 (bergsee) and +0.006
  (coupe) SSIM for the 3-bitplane lines, +0.002 and +0.003 for the sprites. A search over the pixels of a 16-colour line already
  finds most of what more colours would bring. Whether the tricks pay in the reference's setting is not shown by
  this table: the reference has a copper budget that this encoder does not model, and the reference's figures
  (its flat-panel version: blurred error 0.0052 and 0.0061) are not directly comparable either.
* The blurred error (the quantity that the optimiser lowers most directly) can rise on coupe while the mean error
  and SSIM improve. With a larger `--blur` (1.0, `--optimize 4` and `--detail 0.1`) the
  blurred error falls to 0.002, but SSIM drops to 0.79 (bergsee) and 0.65 (coupe): the picture is then dithered
  for the blur and looks grainy without it. The defaults were chosen by looking at zoomed crops and at SSIM.
* Time: about 3 to 5 s for 640x480 with 3-bitplane lines and sprites (2.5 s before), about 1 s for Dynamic HiRes.
* Free (not `--strict-pchg`) Dynamic HiRes pictures **change their palette more often after optimising**: on
  bergsee from 1251 to 3217 changes on the whole picture, and from at most 8 to at most 12 on one line (coupe: 912
  to 2161, at most 8 to 13), because the refined colours of neighbouring lines are no longer equal. The
  tool warns about the PCHG advice of 7 as before. If the picture is meant for a viewer that ignores more than 7 changes,
  use `--strict-pchg` (bergsee SSIM 0.925, coupe 0.883, at most 7 changes) or `--optimize 0`.

**Not done:** the structure is not part of the search (a line does not change between 3 and 4 bitplanes, a reload
slot does not move, a sprite window does not slide); that would be the joint search of the reference.

## The look

Blur and detail weight both say how much the picture is dithered, and the reference has two ready-made
versions of the same idea: **flat panel** (`lcd`: little dithering, a per-pixel error term in its cost) and **CRT**
(a lot of dither noise that a tube blends; no such term). `--look` sets the two values together. Three stations are
named, and a number from 0 to 2 runs through them (the blur linearly, the detail weight geometrically):

| look | `--look` | blur | detail | what it is |
|---|---|---|---|---|
| 0 | `sharp` | 0.5 | 2 | the default: the best mean error and SSIM, the coarsest blurred error |
| 1 | `flat` | 0.5 | 0.3 | about the flat-panel version of Amiga_OCS_tests |
| 2 | `crt` | 1.0 | 0.3 | a milder version of its CRT version (chosen by eye, see below) |

Mean error / blurred error / SSIM at 640x480 (interlaced, sprites, 4 optimiser rounds), measured with the quality
figures of this library on the source pictures of Amiga_OCS_tests, against the published result pictures of its
two versions (`bilder/*-lcd.png`, `bilder/*-crt.png`):

| picture | sharp | flat | reference LCD | crt | reference CRT |
|---|---|---|---|---|---|
| bergsee | 0.0221 / 0.0066 / 0.930 | 0.0241 / 0.0051 / 0.906 | 0.0249 / 0.0052 / 0.896 | 0.0311 / 0.0024 / 0.836 | 0.0373 / 0.0044 / 0.766 |
| coupe | 0.0202 / 0.0081 / 0.886 | 0.0225 / 0.0050 / 0.828 | 0.0262 / 0.0061 / 0.757 | 0.0285 / 0.0021 / 0.705 | 0.0300 / 0.0047 / 0.705 |
| kugeln | 0.0171 / 0.0077 / 0.917 | 0.0188 / 0.0052 / 0.869 | 0.0198 / 0.0048 / 0.827 | 0.0235 / 0.0018 / 0.768 | 0.0257 / 0.0021 / 0.754 |

How far to trust it:

* The sharp and flat stations were picked by trying pairs of blur (0.3 to 1.5) and detail weight (0.1 to 4) on these
  three pictures and taking the ones whose mean error and SSIM come closest to the reference's. That is a match of figures on three
  pictures, not of pixels: the reference works in linear light with separate blur kernels for brightness and colour,
  a flicker term, hand weights for every picture and random numbers from NumPy, so this encoder cannot make its
  pictures bit for bit; it makes pictures of the same kind.
* The CRT station is the less certain one. The reference judges its CRT version with a model of a tube that this
  library does not have; the blurred error here (a Gaussian of 1.5 pixels) cannot confirm it. It was first matched on
  the mean error and SSIM alone (blur 1.0, detail 0.2), then chosen by eye: pictures of the reference's CRT version
  and of four candidates (blur 1.0 / detail 0.2, 1.0 / 0.3, 1.2 / 0.2, 1.5 / 0.1) were compared raw and with a simple
  tube blur (a Gaussian of 0.7 pixels in linear light; no mask, no bloom), on a flat panel, not on a tube. The
  candidate 1.0 / 0.3 was picked: the two with more blur show a coarser noise with horizontal streaks, and 1.0 / 0.2
  is a little grainier for a worse mean error and SSIM. With it the mean error and SSIM are better than the
  reference's on all three pictures (so the station is milder than its CRT version, not equal), and flat and CRT now
  differ in the blur only (both have detail weight 0.3). A real tube was not used.
* The blurred error is not comparable between looks: it gets smaller the more the picture is dithered for a blur
  (at `crt` it is the smallest), while the mean error and SSIM get worse. A small blurred error is not a better picture.
* Pairs between the stations are not on a measured curve; the stations do not lie on a line in the (blur, detail)
  plane. Blur and detail weight are two settings, not one (a scan of 25 pairs on two pictures leaves most of them
  unbeaten in all three figures); `--look` is a convenient way through them.

## What it does not do (decided)

* **No player and no disk image.** The mode needs its own display program; that is out of scope here.
* **No animation.**
* **The image loader cannot read IFF.** The command line tool and the GUI save both modes: Dynamic HiRes as an
  IFF ILBM with PCHG (see the next section), hires multicolor as an IFF ILBM with extension chunks
  (`write_hires_ilbm()`, described in `hires-multicolor-format.md`), because reloads in the middle of a line and
  sprites do not fit into PCHG. The library reads both back (`read_hires_ilbm()`, `read_hires_pchg_ilbm()`, and
  `read_hires_file()`, which tells them apart by the `HMCH` chunk), and the GUI shows such a file when it is
  opened; but it cannot be used as a source picture, and HAM6 files cannot be read at all.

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
renderHAM --mode hires-multicolor -i photo.jpg --fit fill -o picture.iff --preview preview.png
renderHAM --mode hires-multicolor -i photo.jpg --fit fill --preview preview.png
renderHAM --mode hires-multicolor --no-sprites -i photo.jpg --fit fill --preview preview.png
renderHAM --mode hires-multicolor --optimize 0 -i photo.jpg --fit fill --preview preview.png
renderHAM --mode hires-multicolor --optimize 8 --blur 0.7 -i photo.jpg --fit fill --preview preview.png
```

For `hires-multicolor` the output line also tells how many lines were drawn with 3 bitplanes and how many pixels show a sprite.
With `-o` the file is an IFF ILBM that any viewer opens, but it shows the colours each line starts with; only a program that
knows the extension chunks (the tool says so) shows the picture as meant.

The width is 640, the default height 480 (interlaced). The output line gives the colours per line
(most, mean) and in the whole picture, next to the usual error figures.
