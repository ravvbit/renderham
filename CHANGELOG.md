<!--
SPDX-License-Identifier: MIT
Copyright (c) 2026-2027 rawbit (@ravvbit). AI-generated with Claude (Anthropic) under human direction; see README.md.
-->

# Changelog

All notable changes to this project are documented here. The format follows
[Keep a Changelog](https://keepachangelog.com/en/1.1.0/), and the project uses
[Semantic Versioning](https://semver.org) (see the README).

## [Unreleased]

## [0.3.0] - 2027-01-01

The first release with two **experimental HiRes modes**, Dynamic HiRes and hires multicolor, in the command line
tool, the library and the GUI. HAM6 is as it was in 0.2.0 (a test keeps its files as they were). Highlights:

- **Dynamic HiRes and hires multicolor** (`--mode`, a choice in the GUI's toolbar): 640 pixels wide, more than 16
  colors per line on an OCS Amiga without HAM; the second after the idea of
  [Amiga_OCS_tests](https://github.com/MacGyver4B/Amiga_OCS_tests) by natas (MacGyver4B), who is named in the README
  and the About dialog. Saved as IFF ILBM (with a PCHG chunk, or with extension chunks of their own). There is no
  player, no animation in these modes, and no test on an Amiga or in an emulator is documented yet.
- **An optimiser** for both modes with a **look** (`--look sharp|flat|crt`, a slider in the GUI): how much the
  picture is dithered for a flat panel or a tube.
- **GUI**: the mode choice, the look slider and *Expert settings*, a *Structure map* view, and opening a saved
  hires file; German translation.
- **The window screenshots in the README and in the AppStream data are still those of 0.2.0**; they do not show the
  new controls. New ones will follow.

Everything in detail:

### Added

- **EXPERIMENTAL**: `--mode dynamic-hires` and `--mode hires-multicolor` in the command line tool (and
  `DisplayMode::DynamicHires` and `HiresMulticolor` in the library), for HiRes (640 wide) on an OCS Amiga
  without HAM. Dynamic HiRes gives every line its own 16 of the 4096 colours. Hires multicolor keeps
  register 0 common to all lines and, where it lowers the error, draws a line with 3 bitplanes and one register
  reloaded every 32 pixels, for up to 28 colours in a line, and puts four attached sprites per band of 8 raster
  lines (15 colours, low-resolution, per field when interlaced) where the playfield is worst (`--no-sprites`
  leaves them out). Hires multicolor can be saved with `-o` as an IFF ILBM with extension chunks (see below); only a
  program written for them shows it as meant.
  Dynamic HiRes can be saved with `-o` as an IFF ILBM with a PCHG chunk (line by line palette changes), also
  interlaced; it goes beyond the 7 changes per line that the PCHG specification advises, and the tool says
  so. `--strict-pchg` keeps to the specification instead: at most 7 palette changes per line and, interlaced,
  one palette for each pair of lines. See `docs/hires-multicolor.md`.
- **EXPERIMENTAL**: an optimiser for both HiRes modes (direct binary search over the pixels, the line palettes and
  the sprite colours, on the error after a small Gaussian blur): `--optimize <n>` (sweeps, default 4, 0 = off) and
  `--blur <sigma>` (default 0.5) in the command line tool, `hires_optimize_passes` and `hires_blur_sigma` in
  `ConversionOptions`, `optimize_hires()` in the library. On the two test pictures SSIM rises from 0.84 to 0.93 and
  from 0.74 to 0.88. With `--strict-pchg` the palettes are left alone, so the PCHG limits still hold.
- **EXPERIMENTAL**: `--look <sharp|flat|crt|0..2>` and `--detail <w>` for both HiRes modes (`hires_detail` in
  `ConversionOptions`, `aic/hires_look.hpp` in the library). Blur and the weight of the plain per-pixel error
  together decide how much the optimiser dithers; `--look` sets both: `sharp` (the default, unchanged),
  `flat` (about the flat-panel version of Amiga_OCS_tests) and `crt` (blur 1.0, detail 0.3: a milder version of its
  CRT version, chosen by eye on a flat panel; see `docs/hires-multicolor.md`), with numbers in between.
  `--blur` or `--detail`, given too, win. `--profile fast|standard|best` sets `--optimize` to 2, 4, 8 in the HiRes
  modes. `docs/hires-multicolor.md` ("The look") has the figures against the reference. The status line of the HiRes
  modes names the optimiser and its two values instead of the ditherer, because with the optimiser on the ditherer
  only chooses where it starts (and without it `--blur`, `--detail` and `--look` do nothing).
- A test that keeps HAM6 as it was (`tests/test_ham6_unchanged.cpp`): the HiRes settings do nothing to a HAM6 file
  (on every platform), and with `RENDERHAM_HAM6_FINGERPRINTS=1` on Linux x86-64 the files of 14 conversions are the
  ones `main` made before the HiRes modes existed (they hold on Ubuntu and Debian; the last bit of a float result
  differs with newer toolchains, so this is not checked by default; the CI job "Build and test" on Ubuntu 24.04 sets it).
- **EXPERIMENTAL**: `write_hires_ilbm()` and `read_hires_ilbm()` in the library store a hires multicolor (or Dynamic
  HiRes) picture, with its reloads in the middle of a line and its sprites, as an IFF ILBM with extension chunks
  (`HMCH`, `HMLN`, `HMSB`, `HMSP`): the bitplanes hold the register each pixel uses, so a viewer that does not know the
  chunks shows the picture with the colours each line starts with. The reader refuses anything the hardware could
  not show. `convert()` and `renderHAM --mode hires-multicolor -o` use them; Dynamic HiRes stays an IFF ILBM with PCHG.
  See `docs/hires-multicolor-format.md`.
- **GUI, EXPERIMENTAL**: Dynamic HiRes and hires multicolor. A choice in the toolbar (HAM6 / Dynamic HiRes /
  Hires multicolor) switches the settings box (optimiser passes, blur, sprites, strict PCHG; the HAM-only controls
  and the palette box are hidden), the resolution presets (640 wide) and the preview; a hires picture can be
  previewed and saved (`Ctrl+S`; the file as the command line writes it). The view choice has a **Structure map**
  in these modes (`aic::make_hires_map()`: palette changes per line, 3-bitplane lines and sprite pixels), "Simulate
  interlace" becomes "Simulate pixel shape", the status line gives the colours per line and, after a save, the
  PCHG figures and warnings. The first hires multicolor save in a session shows a notice about the extension chunks.
  "Save current settings" remembers the mode. No animation in these modes. Opening a saved hires file in the GUI
  is described under the next item. See `docs/hires-gui.md`.
- **GUI, EXPERIMENTAL**: the dithering group reads the same in all three modes. HAM6 is as before (and a test keeps
  its files as `main` made them). In the HiRes modes the list of ditherers starts with **Optimised** (the default):
  a **look slider** (Sharp, Flat panel, CRT) takes the place of the strength, and the **Quality profile** now also
  sets the optimiser rounds (Fast 2, Standard 4, Best quality 8). A classic ditherer there brings the strength back
  and turns the optimiser off. **Expert settings** shows **Blur** and the new **Detail** (the weight of the plain
  per-pixel error, so far only in the library). The palette lock no longer greys out the profile in the HiRes modes.
  New keys in the settings file (`HiresDither`, `HiresLook`, `HiresDetail`, `HiresExpert`); a file from before keeps
  its meaning (0 rounds = the classic ditherer it saved). Saved from the GUI, a hires file is byte-identical to the
  command line's with the same settings. German translation updated. See `docs/hires-gui.md`.
- **EXPERIMENTAL**: reading saved hires files. `read_hires_pchg_ilbm()` / `parse_hires_pchg_ilbm()` read a Dynamic HiRes
  file (IFF ILBM, 4 bitplanes, HiRes, with or without PCHG; uncompressed 12-bit PCHG, which is what the writer makes;
  Huffman and 32-bit PCHG are refused with a message), and `read_hires_file()` / `parse_hires_file()` read either kind,
  telling them apart by the `HMCH` chunk. **GUI**: opening an IFF picture (Open dialog, drag and drop, command line)
  shows it in the preview pane as a player would, instead of converting it; the source picture and the settings stay.
  HAM6 files are refused with a message. Also fixed: the frames of an animation preview kept the title and pixel
  shape of a hires result shown before.
- **GUI**: **Integer scaling only** in the *Crop* box. The width of the crop box is then always a whole
  multiple of the target width and its height a whole multiple of the target height (for 100×50: widths 100,
  200, 300 … and heights 50, 100, 150 …), so every target pixel stands for the same block of source pixels.
  Width and height are still set separately; with **Lock aspect ratio** ticked as well, both get the same
  factor (the box has the target's ratio). It works with the spinners (they step by the target's width and
  height), typed values and the rubber band, and follows a change of the target resolution. The unit is
  pixels while it is on. Not saved with the settings, like the other crop controls.
- **Credits**: the README has a section "Credits" naming **natas (MacGyver4B)** and
  [Amiga_OCS_tests](https://github.com/MacGyver4B/Amiga_OCS_tests), the reference of the hires multicolor mode
  (idea, hardware figures, idea of the optimiser, published pictures as a measuring reference; no code or pictures
  are included), and the GUI's About dialog names it and links to it (German translation added).
  `THIRD_PARTY_NOTICES.md` says the same.
- **Documentation**: the README describes the HiRes modes (a section "HiRes modes (experimental)", the options in the
  command line table, a note in "Good to know"); the descriptions in the packages (AppStream, Debian, the Windows
  and macOS READMEs) and the About dialog mention them. **The window screenshots of the README and the AppStream
  metadata are still those of 0.2.0** and do not show the mode choice, the look slider or the structure map; the
  README says so. The status lines of the hires documents say "experimental" instead of naming a branch.

### Changed

- The copyright notice names the years **2026-2027** (`LICENSE`, `renderHAM --version`, the About dialog, the file
  properties of the Windows programs, the Debian package's copyright file, and the headers of the files that changed
  in 2027).

### Fixed

- `docs/hires-multicolor.md` gave the figures of the flat-panel version of Amiga_OCS_tests (blurred error 0.0052
  and 0.0061, SSIM 0.896 and 0.757) as "the reference" without saying so. Its CRT version is now named too.
- **Windows build**: the workflow and the build instructions name `mingw-w64-ucrt-x86_64-wxwidgets3.4-msw`.
  MSYS2 no longer has `wxwidgets3.3-msw` (it offers 3.4 now), so installing it failed with "target not found"
  and the Windows job was red from 29 December 2026 on. The dark mode is the same (wxWidgets 3.3 and newer).
- **GUI**: the window can no longer be made narrower than the settings below the pictures are wide
  (910 px in English, 934 px in German). Before, the right-hand column of the settings was cut off and could
  not be reached, for example after maximizing the window and restoring it, or with a window size saved by an
  earlier version. ([#22](https://github.com/ravvbit/renderham/issues/22))

## [0.2.0] - 2026-11-30

The first release with ready-made downloads for Windows, macOS and Linux, and many additions to the GUI.
Highlights:

- **Packages for download**: a ZIP file for Windows, a disk image for macOS (Intel and Apple Silicon), and for
  x86_64 Linux a Debian package, an AppImage and a Flatpak, all built and tested by the workflow.
- **Scripts to build and install** on Debian, Ubuntu, Linux Mint, Fedora, Arch Linux, openSUSE and relatives,
  and on macOS with Homebrew, with a source tarball.
- **GUI**: source and preview zoom and scroll together (**Link zoom and pan**), an **Original** view next to
  the preview, an optional **auto preview**, a list of **recent images**, **quality profiles** ("Fast",
  "Standard", "Best quality"), dark mode on Windows and macOS, and a compact layout that fits a 1080p screen.
- **Palettes** can be loaded and saved as IFF ILBM, JASC `.pal` and GIMP `.gpl` files.
- **Example photos** by the author (CC0) in `examples/`; the README shows them, and no third-party
  pictures are left in the repository.

### Added

- **Scripts to build and install on any Linux distribution**: `scripts/install_dependencies.sh`
  (compiler, CMake, gettext and wxWidgets with `apt`, `dnf`, `pacman` or `zypper`: Debian, Ubuntu,
  Linux Mint, Fedora, Rocky Linux, Arch Linux, openSUSE and relatives), `scripts/build.sh` (checks what
  is installed, finds `wx-config`, builds, optionally runs the tests), `scripts/install.sh` (into
  `/usr/local`, with `--user` into `~/.local`, with `--prefix` and `--destdir`) and
  `scripts/uninstall.sh` (removes exactly what `install.sh` recorded). The README has installation
  instructions for every variant (Debian package, AppImage, Flatpak, from source, Windows, macOS).
- **The same scripts on macOS, with Homebrew**, for a build of your own (the disk image stays the one
  to pass on): `install_dependencies.sh` installs CMake, gettext and wxWidgets with `brew`,
  `build.sh` recognizes the application `renderHAM.app` as the GUI (before, it built it and then
  warned that wxWidgets was not found), `install.sh` puts the application into `/Applications` (with
  `--user` into `~/Applications`, with `--prefix` or `--destdir` it stays below the prefix) and
  `uninstall.sh` removes it again; the scripts need no newer bash than the 3.2 that macOS has.
  Contributed by [@whaslbeck](https://github.com/whaslbeck) in #16.
- **Source tarball** `renderham-<version>.tar.gz`, made by `scripts/make_source_tarball.sh` (the same
  revision always gives the same file; `.gitattributes` leaves the CI configuration and the example
  photos out) and attached
  to the release by the workflow. The workflow builds, installs and uninstalls from it with the
  scripts, on the runner (as a normal user with sudo) and in containers of Ubuntu 22.04 and 24.04,
  Debian 12, Fedora, Rocky Linux 9, Arch Linux and openSUSE (Tumbleweed and Leap).
- **Windows and macOS packages**: `renderHAM-<version>-windows-x64.zip` (the GUI, the command-line
  tool, the DLLs they need and the German translation) and `renderHAM-<version>-macos-universal.dmg`
  (`renderHAM.app` for Intel Macs and Apple Silicon, macOS 11 or newer, plus the command-line tool).
  Built by `scripts/package_windows.sh` and `scripts/package_macos.sh`; neither is signed, and a
  `README.txt` inside explains the SmartScreen and Gatekeeper warnings and, for macOS, the Terminal
  command that removes the quarantine mark when "Open Anyway" is not enough (the README says so, too).
- **Windows and macOS builds in CI**: one workflow, `.github/workflows/build.yml`, now builds, tests and
  packages for Linux, Windows (MinGW-w64, MSYS2 UCRT64) and macOS (a universal build for Intel and
  Apple Silicon; wxWidgets 3.2.12 built from source and cached). It unpacks the finished ZIP and disk
  image, runs the command-line tool, converts to a file with a non-ASCII name and starts the GUI with
  a picture; the screenshots are kept as workflow artifacts. The tests run the Intel part of the
  macOS program on an Intel runner; the Apple Silicon part is compiled and linked but not run. A
  version tag drafts a release with the Linux, Windows and macOS packages.
- Application icon for Windows (`renderham.ico`, also in the title bar and the taskbar) and macOS
  (`renderham.icns`), made from the Linux icon by `scripts/make_app_icons.py`.
- renderHAMgui is a windowed program (no console window) on Windows, with a manifest for the modern
  controls and per-monitor DPI, and an application bundle, `renderHAM.app` (with `Info.plist`, the icon
  and the translation in `Contents/Resources`), on macOS.
- New test `unicode_paths`: file names with non-ASCII characters in every place that opens a file.
- **Linux packages**: the workflow builds, tests and packages renderHAM for x86_64 Linux as a Debian
  package, an AppImage and a Flatpak, and drafts a GitHub release with checksums when a version tag is
  pushed.
- `scripts/build_appimage.sh` (AppImage of the GUI) and `packaging/linux/flatpak/` (Flatpak manifest:
  wxWidgets 3.2.12 built from source on the GNOME 50 runtime).
- Desktop integration on Linux: menu entry, AppStream metadata and a placeholder icon in
  `packaging/linux/`, installed by `cmake --install`; the license texts are installed to
  `share/doc/renderham/`.
- **Recent images** (GUI): a "Recent" button next to "Open..." (also `Ctrl+Shift+O`) lists the last nine
  opened images, most recent first; a digit key picks one. The list is kept between sessions, files that
  no longer exist are dropped when the menu opens, and "Clear list" empties it.
- **More input formats**: GIF (first frame), Photoshop PSD (the flattened picture) and binary PPM/PGM can
  now be opened from the file dialog and are named in the desktop entry (`MimeType=`) of the Linux
  packages. The loader read them already; only the lists did not mention them. The new
  `aic::supported_image_formats()` is the one list behind the Open dialog and the desktop entry, and
  a test (`formats`) loads a sample of every listed format and checks that the desktop entry matches.
- **Quality profiles**: "Fast", "Standard" and "Best quality" bundle the palette quantizer, the number of
  refinement passes and the lookahead (`aic::quality_profiles()`, `aic::apply_quality_profile()`). The GUI
  has a "Quality profile" choice at the top of the HAM conversion settings that sets the three controls
  below it and follows them (it shows "Custom" when they match no profile); the command line has
  `--profile <name>` and `--list-profiles`, and the single options still override the profile in either
  order. The figures behind the three are in the README. A test (`profiles`) checks that "Standard" is
  the library default and that the profiles are ordered by quality on a sample picture.
- **Palette files in three formats**: palettes can be saved and loaded as an IFF ILBM picture, as a JASC
  palette (`.pal`, Paint Shop Pro) and as a GIMP palette (`.gpl`), in the GUI ("Load palette..." /
  "Save palette...") and on the command line (`--load-palette`, `--save-palette`). Saving picks the format
  from the file extension, loading from the content. Files that are not palettes of 16 colors are refused
  with the line number of the first problem. A test (`palette_formats`) round-trips all three formats,
  reads hand-written files from other programs and checks the refusals.
- **Linked source and preview** (GUI): zoom and position of the two views are coupled. What you zoom or
  scroll in one view (zoom keys and buttons, `Ctrl`+wheel, wheel, drag, scroll bars, fit) is done in the
  other so that both show the same part of the picture at the same size - also with a crop box, fit,
  fill or stretch, and non-square pixels. The new `aic::canvas_mapping()` (`aic/canvas_mapping.hpp`) is
  the map from a point of the source to its place on the HAM canvas and back, taken from the same
  geometry code the pipeline uses; a test (`canvas_mapping`) checks it against where the pipeline really
  puts a marker for every scaling mode, with crop boxes, with boxes reaching past the source and with
  non-square pixels. The link is the checkbox **Link zoom and pan** in the row of the source transforms; it is on
  by default and remembered.
- **Original view**: the result view choice has a fourth entry, **Original**, which shows the picture the
  encoder started from (cropped, scaled and color-corrected, before the 4096 colors) at the same zoom and
  position, so before and after can be flipped without the picture moving. `F6` cycles all four views,
  `F7` switches between the original and the one you were looking at.
- **Auto preview** (GUI): a toggle next to **Show HAM preview** converts again by itself when a setting
  changes - after a short pause without further changes - and once after opening a picture or rotating
  it. The newest request wins: a conversion that is still running is replaced. Off by default, not
  available for animations, remembered with the other defaults. `F5` works as before.
- **Example photos**: the folder `examples/` holds eight photos by the author, released under CC0, to
  try renderHAM with (`.gitattributes` keeps them out of the source tarball). The README shows them in
  the overview picture and in two new pictures, one comparing the dithering methods and one with the
  HAM map and the error map. `scripts/make_readme_example.py` makes these pictures with the
  command-line tool; its docstring lists the exact commands.

### Changed

- **The Windows ZIP file and the macOS disk image carry the license texts of the libraries they contain**
  (they had `LICENSE` and `THIRD_PARTY_NOTICES.md`, but not the texts that wxWidgets' license asks to pass
  on). The Windows ZIP file has a folder `licenses/` with the license files of every MSYS2 package a DLL
  comes from, and `licenses/PACKAGES.txt` (package, version, license, DLLs); `package_windows.sh` stops if
  a DLL has no package or a package no license file. The macOS application has the wxWidgets texts (and
  those of libpng, zlib, libjpeg, libtiff, expat and PCRE2, which are bundled with it), `LICENSE` and
  `THIRD_PARTY_NOTICES.md` in `Contents/Resources/Licenses/`, inside the signed bundle. The workflow
  checks both. `scripts/install_wx_licences.sh` collects the wxWidgets texts for the Linux packages and
  the macOS application.
- **The Debian package and the AppImage now run on Ubuntu 22.04 and Linux Mint 21** (they were built on
  Ubuntu 24.04 and needed its newer C library: "version `GLIBC_2.38' not found"). They are built on
  Ubuntu 22.04 now, with wxWidgets 3.2 linked statically because that release only has wxWidgets 3.0
  (`scripts/build_wx_linux.sh`; `WX_CONFIG` tells `build_deb.sh` and `build_appimage.sh` which wxWidgets
  to use). The Debian package no longer depends on a wxWidgets package and needs glibc 2.34 or newer;
  the AppImage needs glibc 2.35 or newer. The wxWidgets licence texts, and those of the libraries
  bundled with it, are part of both packages. The workflow installs both on clean Ubuntu 22.04, Ubuntu
  24.04 and Debian 12 systems and starts the GUI, and runs the tests on Ubuntu 22.04, too.
- **Dark mode**: the GUI follows the light or dark setting of the system on Windows (it was always light
  there) and on macOS (it did; the picture areas did not). wxWidgets 3.2 has no dark mode for Windows, so
  the Windows package is now built with MSYS2's wxWidgets 3.3 (3.3.4 at the time of writing), and the
  application asks for the dark mode with `wxApp::SetAppearance(Appearance::System)` (only when compiled
  with wxWidgets 3.3 or newer; with 3.2 the GUI builds as before and stays light on Windows). On every
  system, Linux with a dark GTK theme included, the two picture areas are dark gray instead of light
  gray when the theme is dark, and the symbols on the buttons (drawn in the text color of the theme)
  are drawn again when the system changes between light and dark while the program runs. The workflow
  starts the GUI with the light and the dark setting on Windows and macOS (and with a setting changed
  while it runs on Windows) and keeps the screenshots.
- GUI: "Lock current palette" now sits in the row of the "Current palette" caption instead of a row of its
  own. That makes room for the new "Quality profile" line, so the window is no taller than before and the
  whole Palette box still fits a 1080p screen.
- The "Load palette..." dialog lists all palette formats (and "All Files"); the "Save palette..." dialog
  has one filter per format and adds the extension of the selected one when the name has none. On Linux
  (GTK) the patterns accept upper-case extensions here, too; the file-filter code of the Open dialog moved
  to `FileFilters.cpp` for that.
- The Open dialog starts in the folder of the open picture (or of the most recent one), and the file
  name next to the buttons is shortened in the middle when it is too long (the tooltip shows the path).
- "All Files" in the Open dialog uses the platform's "everything" wildcard (`*`), so files without an
  extension show up there too.
- README and `THIRD_PARTY_NOTICES.md` state the origin and license of the example photos and which
  third-party libraries the AppImage and the Flatpak contain.
- The README's project layout no longer mentions the removed development log.
- **No third-party photos in the repository any more**: the cat and coffee pictures from scikit-image in
  the README's overview picture and in the GUI screenshot are replaced by the author's own photos
  (CC0). The GUI screenshots are new, all taken with the dark theme: one each from macOS, Windows and
  Linux (`docs/images/gui-macos.png`, `gui-windows.png`, `gui-linux.png`) and one zoomed in on a detail
  (`gui-zoom.png`), in which the single HAM pixels and the color fringes at edges are visible. The AppStream
  metadata links the two Linux ones (`docs/images/gui.png` is gone).
- GUI: the zoom of source and result is no longer independent while **Link zoom and pan** is on (the
  default); untick it for the old behavior. The zoom keys (`Ctrl+=` and so on) act on the result view,
  the source follows; each view's own zoom buttons work on that view and the other follows.
- GUI: `F6` now cycles four result views (preview, HAM map, error map, original).
- GUI: more compact layout, so the whole window fits a 1080p screen: the settings below the pictures take
  fewer rows (Pixels/Percent beside "Enable crop"; width, height, X and Y in two rows; "Enable animation"
  in the row of the keyframe list; the export format, the scaling mode and the interlace flag side by
  side; dithering with its strength, and quantizer with color focus, in one row each; the 16 palette
  swatches in one row; the reset button of the color correction beside its sliders; the frame around the
  preview buttons and the one around the zoom buttons are gone; smaller gaps). At 1920x1080 all settings
  are visible and the two pictures are 260 px instead of 166 px high. The dither strength is shown as a
  percentage only; its tooltip says what it scales.

### Fixed

- The GUI did not build with wxWidgets 3.0 (the version of Ubuntu 22.04 and Linux Mint 21) since the UTF-8
  file name changes: they used `wxString::utf8_string()` and a `FromUTF8` overload that exist only since
  wxWidgets 3.1. Two small helpers (`ToUtf8`, `FromUtf8`) replace them, and the workflow builds and tests
  the program with wxWidgets 3.0.5 on Ubuntu 22.04 so that this stays true.
- The settings panel was cut off at the bottom in a window of the default size: the start height counted
  the picture panes at their bare minimum, while the layout later keeps them at 260 px and takes the
  difference from the settings. The default window width now also follows what the settings need, which
  is more in German than in English.
- The Open dialog on Linux (GTK) hid files whose extension is not lower case, such as the `IMG_0001.JPG`
  of many cameras: GTK matches the filter patterns case-sensitively. The patterns now accept every
  spelling.

## [0.1.0] - 2026-11-22

First public release.

### Added

- **Encoder**: Amiga HAM6 conversion in which palette, dithering and HAM operation are one decision per
  pixel, measured in OKLab; optional beam-search lookahead.
- **Quantizers** `kmeans` (default), `median-cut`, `octree`, with iterative palette refinement,
  color-focus maps and a chroma/luminance weight.
- **Ditherers**: Floyd-Steinberg, Atkinson, Sierra-Lite, Jarvis-Judice-Ninke, Bayer, blue noise, three
  check patterns, and none; adjustable strength.
- **Input handling**: crop, fit/fill/stretch, pixel aspect, rotate and mirror, EXIF orientation,
  transparency over a background color, output-only color correction.
- **Output**: IFF ILBM (HAM6, optional ByteRun1 compression, interlace flag), standalone palette files,
  PNG previews, HAM-operation map and error map; IFF ANIM (ANIM-5) animation files.
- **Quality figures**: mean OKLab error, blurred error and SSIM.
- **Command-line tool** `renderHAM`, **GUI** `renderHAMgui` (English and German) and the **library**
  `renderhamlib`.
- **GUI animation**: keyframes with linearly interpolated crop boxes, parallel frame rendering, a preview
  player with loop and ping-pong, export as numbered IFF files or one ANIM file; ordered-dither patterns
  that move with the picture so pans do not flicker.
- Debian package build script, seven automated tests, and independent verification scripts for the
  output files.
- MIT License, third-party notices, and a statement that the software is AI-generated.

[Unreleased]: https://github.com/ravvbit/renderham/compare/v0.3.0...HEAD
[0.3.0]: https://github.com/ravvbit/renderham/compare/v0.2.0...v0.3.0
[0.2.0]: https://github.com/ravvbit/renderham/compare/v0.1.0...v0.2.0
[0.1.0]: https://github.com/ravvbit/renderham/releases/tag/v0.1.0
