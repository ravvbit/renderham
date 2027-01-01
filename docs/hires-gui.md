# Hires modes in the GUI

Status: **both steps are built on the branch `feature/hires-multicolor`: step 1 (conversion in the GUI, items 1 to 6
and 8) and step 2 (opening a saved file, item 7).** The document began as a draft and now also records where the
built version differs from it ("As built" below). The numbers are measured.

## As built (one dithering group for all three modes)

The hires modes had two controls next to the ditherer (the optimiser rounds and the blur) that the HAM6 mode does not
have, and the ditherer and its strength did almost nothing next to the optimiser (see "The optimiser and the
ditherer" in `hires-multicolor.md`). The group now reads the same in all three modes and the controls that do
nothing in a setting are greyed out or gone.

* **Dithering: method and amount.** HAM6 is as it was: the ditherer list and the strength in percent. In the hires
  modes the list starts with a new entry **Optimised** (the default), followed by the classic ditherers. With
  *Optimised* the strength slider is replaced by the **look slider**: Sharp, Flat panel, CRT (`aic/hires_look.hpp`),
  with a label that names the nearest station (`~ Sharp` between two, `Custom` when blur or detail were set by hand).
  The slider drops onto a station it comes close to. With a classic ditherer the strength slider is back and the
  optimiser is off (`hires_optimize_passes = 0`), which is what a saved file with 0 rounds meant before.
* **Quality profile** is shown in the hires modes too and means the optimiser rounds there: Fast 2, Standard 4, Best
  quality 8. The **Optimiser: n passes** slider (now 1 to 8) keeps the fine control, like "Refinement passes" in
  HAM6, and switches the profile to Custom when it is moved to another number. Both are greyed out with a classic
  ditherer. Measured on three pictures, 2 rounds are within 0.42 % of the mean error of 8.
* **Expert settings** (a checkbox next to "Use sprites", only with *Optimised*) shows the two numbers behind the look:
  **Blur** (0.0 to 3.0 px) and **Detail** (0 to 4). The look slider sets both; moving one of them makes the look
  "Custom". The panel stays no higher than in HAM6 with them closed, and the frame resizes its scrolled area when
  they open (`SetLayoutChangedCallback()`).
* **The palette lock** has no effect in the hires modes (every line has its palette), so it no longer greys out the
  profile there.
* HAM6 and the hires modes each remember their own ditherer while the other is shown; the strength slider is the
  one control both use.
* **Settings file:** new keys `Defaults/HiresDither` (`optimised` or a ditherer), `HiresLook` (0 to 200),
  `HiresDetail` (0 to 80, in twentieths), `HiresExpert`; `HiresBlur` is unchanged. A file from before has no
  `HiresDither`: 0 rounds in `HiresOptimizePasses` then means the classic ditherer saved in `Dither`, anything else
  *Optimised*.
* **What the GUI makes is what the command line makes:** saved from the GUI, the default, the CRT look, and Atkinson
  at 60 % without the optimiser are byte-identical to `--mode hires-multicolor` (no flags), `--look crt` and
  `--optimize 0 --dither atkinson --dither-strength 60`; HAM6 with the defaults equals the command line default. That
  was compared on `test_input.png` under Xvfb.

## As built (step 2: opening a saved file)

* **No separate button.** The toolbar has no room for one, so `LoadImage()` recognises an IFF ILBM by its content
  (`FORM`, size, `ILBM`) and shows it instead of converting it. That covers the Open dialog (it has a filter "Amiga
  IFF pictures (shown, not converted)", and "All Files" works too), drag and drop, and the path on the command
  line. Such a file is not added to the Recent list: that list is for source pictures.
* The library got `read_hires_pchg_ilbm()` / `parse_hires_pchg_ilbm()` (Dynamic HiRes: BMHD, CMAP, CAMG, PCHG, BODY
  into a `HiresFrame` of 4-bitplane lines) and `read_hires_file()` / `parse_hires_file()`, which pick the right reader
  by the `HMCH` chunk. The parser of the test (`parse_ilbm`, written from the PCHG specification) was **not**
  moved, unlike the draft says: it stays in the test as an independent check, and the new reader is compared with
  it on every file, so it is not tested against itself.
* The reader takes what the writer makes: PCHG uncompressed in its 12-bit form. Huffman compression and the 32-bit
  form are refused with a message that says which, as are changes of registers 16 to 31 and of lines outside the
  picture. A HAM6 file, an Extra-HalfBrite file and a picture that is not HiRes are refused with a message; the
  GUI shows it in a dialog.
* The preview pane shows the file (title "Dynamic HiRes file" or "Multicolor file", tooltip: the path); the source
  pane and the controls are untouched. "Link zoom and pan" is disabled while a file is shown; the view choice
  works as in a conversion except that "Error map" and "Original" have no canvas and show the plain picture. The
  next conversion (or an animation preview) replaces the file.
* The status line: `File: name.iff  640x480  LACE=on` and then, for Dynamic HiRes, `palette changes: N on M lines,
  at most K on one line` (the figures the command line prints when it saves), for multicolor the colours per line,
  3-bitplane lines and sprite pixels.
* A fix on the way: a frame of an animation preview now sets the display mode to HAM6 (`ShowAnimationFrame()`).
  Before, after a hires result the HAM6 frames kept the hires title and the hires pixel shape.

## As built (step 1)

What differs from the draft that follows:

* The **mode choice sits in the toolbar** (between the file name and "Target directory..."), not in the box
  "Target resolution and mode": one more row there made the window too high for a 1000 pixel screen. Its
  entries are "HAM6", "Dynamic HiRes (exp.)" and "Hires multicolor (exp.)"; the tooltip says what "exp." means.
* The hires controls live in the **same box** as the HAM ones ("Conversion settings"); its content switches with
  the mode, there is no separate "Hires settings" box.
* The preview titles are short ("Amiga Preview (HAM6)", "Dynamic HiRes preview", "Multicolor preview"; the
  header has room for about 20 characters) and the tooltip carries the full name. The title follows the picture
  shown, not the mode choice, so a HAM6 preview stays labelled HAM6 until the next conversion.
* The **Structure map** (`aic::make_hires_map()`, in `ham_maps.hpp`) is as proposed: the picture dimmed to 60 %,
  a line tinted green when its palette differs from the one the line above left in 1 to 7 registers, red in
  more than 7, blue for a 3-bitplane line, no tint for a line that changes nothing, sprite pixels orange. The
  first line is compared with an all-black palette, like the PCHG writer does. Reload marks are not drawn.
* The save status puts a PCHG warning right after the file name (the line is cut off at the window's width); the
  rest, and the explanation, is in the tooltip. The one-time message after saving a hires multicolor file is
  shown once per session.
* "Save current settings" stores the mode and the hires settings (`Defaults/Mode`, `HiresResolutionPreset`,
  `HiresCustomHeight`, `HiresOptimizePasses`, `HiresBlur`, `HiresSprites`, `HiresStrictPchg`; later ones in the
  section above); the HAM6 keys are unchanged.
* The German texts are in `de.po`.

What was checked: the GUI was built (wxWidgets 3.2) and driven under Xvfb with `xdotool`, with screenshots, for
all three modes (switching, preview, structure map, saving, the notice, German, restart with the saved
settings). There are no automated GUI tests, the pixel shape factor is not yet seen on a real screen, and wxWidgets
3.0 was not tried (the code keeps to what the existing GUI code already uses).

## Where the GUI stood before step 1

The GUI does not know the hires modes at all, and it cannot simply be given a new choice, because much of it
rests on the HAM6 result:

* `ParameterPanel::GetOptions()` never sets `display_mode`; every resolution preset is 320 or 352 wide, and the
  library refuses anything but 640 wide in the hires modes.
* A hires `PreviewResult` has an empty `frame` (the `HAM6Frame`) and carries `hires_frame` and `decoded` instead.
  `MainFrame` reads `frame` in four places: the palette swatches (`NotifyPaletteGenerated(frame.palette)`), the
  status line (`frame.width`, `frame.height`), the "HAM map" view (`make_ham_map(frame)`) and the animation
  export (`pv.frame`, `write_ham6_ilbm`). With a hires result the status line would read `0x0`.
* The image loader reads PNG, JPEG, BMP, TGA, GIF, PSD and PPM/PGM, not IFF. A saved hires file can therefore
  not be opened at all (the command line answers `unknown image type`, so it is refused, not shown wrongly).
* Saving needs nothing new: `SaveSingle` calls `convert()`, which saves both hires modes since ba49e03. It
  converts again, so a save takes as long as a preview, and the file is the frame the preview showed (the
  encoder and the optimiser are deterministic; a test checks it).

What the hires encoder reads of the options: crop, fit mode, pixel aspect, colour correction, ditherer and its
strength, the colour focus map, the chroma weight, interlace, compression, and its own four (optimiser passes,
blur, sprites, strict PCHG). It ignores the quantizer, the quality profile, the refinement passes, the locked
palette and fixed colours, "Allow Modify at line start" and the lookahead.

## How long a preview takes

`bergsee.png`, this sandbox (2 cores), whole command line run including loading and writing the PNG:

| Mode | 640x256 | 640x480 |
|---|---|---|
| Dynamic HiRes, `--optimize 0` | 0.3 s | 0.7 s |
| Dynamic HiRes, `--optimize 4` (default) | 0.5 s | 1.0 s |
| Hires multicolor, `--optimize 0` | 2.0 s | 2.7 s |
| Hires multicolor, `--optimize 4` (default) | 2.2 s | 4.3 s |

For comparison, HAM6 with the default settings: 0.2 s at 320x256 and 0.4 s at 320x512. The GUI already runs previews on a worker thread with a progress bar,
Cancel and "the newest request wins", and the hires encoder reports progress and can be cancelled (tested), so
Auto preview can stay as it is; a slow mode makes the pause before it starts matter more, not the design.

## The elements

### 1. Mode choice

A choice (as built: in the toolbar, see above): **HAM6** | **Dynamic HiRes (experimental)** |
**Hires multicolor (experimental)**. It changes four things:

* the resolution presets (below);
* which settings box is shown (item 2);
* what the preview pane and the status line show (items 5 and 6);
* the animation box is disabled and its checkbox unchecked, with a tooltip saying why (no animation in the hires
  modes; that was decided at the start, and the animation code is built on the HAM6 frame).

Presets for the hires modes: **640 x 512 (PAL, interlaced)**, **640 x 400 (NTSC, interlaced)**, **640 x 256
(PAL)**, **640 x 200 (NTSC)**, and custom. The width is always 640, so in custom the width box is shown but
disabled and the height runs up to 512 (`kHiresMaxHeight`). The interlaced presets come first because their
pixels are about square on a real screen, which is also why the command line defaults to 640x480; the others
have pixels about twice as tall as wide (see item 5), so their labels say "tall pixels". There is no overscan
preset: the library fixes the width at 640.

What is stored as the default resolution is today an index into the preset list. The list now depends on the
mode, so the hires modes get a key of their own (`Defaults/HiresResolutionPreset`).

### 2. The settings box

In a hires mode the content of the box "HAM conversion settings" is replaced (as built: the same box, now titled
"Conversion settings"). The controls the modes have in common stay the same objects, so what the user set carries
over:

| Control | HAM6 | Dynamic HiRes | Hires multicolor |
|---|---|---|---|
| Dithering, dither strength, Color focus, Chroma <-> Luminance | yes | yes | yes |
| Quality profile, Palette quantizer, Refinement passes, Lookahead, Allow Modify at line start | yes | hidden | hidden |
| **Optimiser: n passes** (draft: slider 0..8, 0 = off; now 1..8, see "one dithering group" above) | | yes | yes |
| **Blur: s px** (draft: a slider in the row; now under Expert settings, with Detail) | | yes | yes |
| **Use sprites** (checkbox) | | | yes |
| **Strict PCHG** (checkbox; tooltip: at most 7 changes per line, in an interlaced picture one palette for two lines; costs some quality) | | yes | |

The command line takes `--optimize` up to 100; the slider stops at 8, where the figures have long flattened
out, and anything else can be asked on the command line. The panel's height changes with the mode, so
`MainFrame::UpdateParamsPanelHeight()` has to run after a switch.

### 3. The palette box

16 colour pickers, "Lock palette", "Lock colour 0" and load/save of a palette mean nothing when every line has a
palette of its own, so in the hires modes the box is hidden. One thing hangs on it: colour 0's picker also
supplies the fill colour for a crop box that reaches beyond the picture (`GetOptions` reads it regardless of
the lock). It keeps its last value (black unless changed); a visible "fill colour" control is easy to add if it
turns out to be missed.

### 4. The Output box

"ByteRun1 compression" and "Interlace flag" apply to both hires modes unchanged. Automatic means interlaced from
400 lines on, as the library does.

### 5. The preview pane

* **Title:** "Amiga Preview (HAM6)" becomes "Amiga Preview (Dynamic HiRes)" or "(Hires multicolor)".
* **"Simulate interlace (half height)"** shows an interlaced HAM6 picture at half its height, because there
  the two fields share the height of one. In HiRes the geometry is different: on a 4:3 screen a non-interlaced
  640x256 pixel is about 1.9 times as tall as wide, and an interlaced 640x512 pixel is about square. So in the
  hires modes the checkbox is **"Simulate pixel shape"**, and the factor is 1.0 for an interlaced picture and
  2.0 for a non-interlaced one (`ImageView::SetVerticalSquash` takes any positive factor). This is my reading of
  the geometry and should be checked against a real screen once there is a player.
* **The view choice** (Preview / HAM map / Error map / Original): "Error map" and "Original" work as they are
  (the hires pipeline keeps the canvas). "HAM map" has no meaning and becomes **"Structure map"**, which needs a
  new library function `make_hires_map(const HiresFrame&)`. Proposed first version: the picture dimmed, and
  - Dynamic HiRes: a line is tinted green when its palette changes by 1..7 registers (what PCHG viewers handle),
    red when by more, so the effect of Strict PCHG can be seen;
  - hires multicolor: 3-bitplane lines tinted blue, sprite pixels orange.
  Reload positions could be added later as marks. F6 still cycles through the four.
* **Status line:** `640x512  error=0.0221  blurred=0.0067  SSIM=0.930  LACE=on  colours per line: max 39, mean
  25.5  3-bitplane lines: 193  sprite pixels: 21340` (the last two for multicolor only); the size from
  `decoded`, the rest from `hires_stats`. The palette swatches are not touched.

### 6. Saving

* The dialogs and buttons stay (`Save IFF As`, `*.iff`); with animation off in these modes, they always save one
  picture.
* After a save the status line gives the figures the command line prints: for Dynamic HiRes the PCHG changes
  (total, lines, most on one line), and the two warnings when they apply (more than 7 changes per line;
  changes on odd lines of an interlaced picture) in a short form, with "Strict PCHG" named as the remedy.
* For hires multicolor the file shows the colours each line starts with in any other viewer. A **one-time
  message per session**, at the first save, says so and names `docs/hires-multicolor-format.md`; after that the
  status line says "(extension chunks)".

### 7. Opening a saved file ("View IFF")

This is what makes a Dynamic HiRes preview possible beyond the conversion itself. A button next to "Open..."
(or the Open dialog accepting `.iff` and recognising the file by its content, which is how the palette loader
works) shows the picture **as a player would**, in the preview pane:

* **Hires multicolor files** (`HMCH` present): `read_hires_ilbm()` exists; `decode_hires()` does the rest.
* **Dynamic HiRes files** (a PCHG file, as `--mode dynamic-hires -o` writes it): the library had no reader, so
  one was added, `read_hires_pchg_ilbm()`: BMHD, CMAP, CAMG, PCHG and BODY into a `HiresFrame` of
  4-bitplane lines (as built, the test's parser stays where it is; see "As built (step 2)"). A plain 16-colour
  HiRes ILBM is the same thing without PCHG.
  First version: what the writer produces (PCHG uncompressed, 12-bit changes); a PCHG file of another program
  with Huffman compression or 32-bit changes is refused with a message that says which. Reading those is more
  work and cannot be tested without such files.
* What the view does to the rest: the source pane keeps the loaded picture, so the saved file can be compared
  with the original; "Link zoom and pan" is off while a file is shown (no crop or scaling lies between the two
  pictures); "Error map" and "Original" fall back to the plain picture (no canvas); the next conversion replaces
  the shown file. The status line says `File: name.iff  640x512 ...` with the same figures as above.

HAM6 files cannot be shown this way either, since the GUI cannot read them; a reader for them is the same kind
of work and would fit into the same button, but is not part of this.

### 8. Settings that are saved

"Save current settings" writes the mode, the optimiser passes, the blur, the sprite and the strict-PCHG choice
under `Defaults/` like the other controls (the mode too, because saving the defaults is an explicit act), plus
the resolution key from item 1. Crop stays per picture, as before.

### 9. Translations

About 25 new strings (labels, tooltips, status text, the one-time message). `scripts/update_translations.sh`
regenerates the `.pot`; the German text goes into `de.po`.

## Steps, each its own commit with a delivery

1. **Conversion in the GUI (done).** Items 1 to 6 and 8: the mode choice and the presets, the hires settings box, the
   hidden HAM controls and palette box, the animation box off, mode-aware status line, preview title and pixel
   shape, saving with its message. `make_hires_map` is a separate small commit with a test (it needs
   nothing from the GUI).
2. **"View IFF" (done).** The PCHG reader, then the view (through the Open dialog, not a button).
3. Later, not now: a visible fill colour, reload marks in the structure map, a HAM6 reader.

The GUI has no automated tests; the CI builds it. To check each step I would build it here (wxWidgets 3.2 is
installed), start it under Xvfb, drive it with `xdotool` and take screenshots with `import`, and report what I
saw, including where a screenshot does not tell enough.

## Decisions (Olli, 22:33)

1. **Order:** conversion first, then "View IFF", one commit each.
2. **How to show saved Dynamic HiRes files:** a PCHG reader in the library (step 2).
3. **Structure map:** yes, `make_hires_map()`.
4. **The message on saving multicolor:** a one-time dialog per session.
5. **Remember the mode** with "Save current settings".
