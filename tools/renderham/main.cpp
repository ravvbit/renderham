// SPDX-License-Identifier: MIT
// Copyright (c) 2026 rawbit (@ravvbit). AI-generated with Claude (Anthropic) under human direction; see README.md.
// renderHAM - command-line frontend for renderhamlib.
//
// Deliberately thin: every line of actual conversion logic lives in the
// library so a future GUI can call aic::ConversionPipeline directly and
// stay in sync with the CLI for free.

#include <algorithm>
#include <cerrno>
#include <cmath>
#include <cstdint>
#include <cstdio>
#include <cstdlib>
#include <cstring>
#include <iomanip>
#include <iostream>
#include <sstream>
#include <string>
#include <utility>
#include <vector>

#ifdef _WIN32
#ifndef NOMINMAX
#define NOMINMAX
#endif
#define WIN32_LEAN_AND_MEAN
#include <windows.h>
#include <shellapi.h>
#endif

#include "aic/aic.hpp"

namespace {

#ifdef _WIN32
// On Windows, main() gets the command line in the ANSI code page, which cannot hold every file
// name. This re-reads it as UTF-16 and gives the program UTF-8 instead, which is what the library
// takes for paths (and sets the console to UTF-8 so such names print correctly).
class Utf8Arguments {
public:
    Utf8Arguments(int& argc, char**& argv) {
        SetConsoleOutputCP(CP_UTF8);
        int n = 0;
        wchar_t** wide = CommandLineToArgvW(GetCommandLineW(), &n);
        if (!wide) return;
        for (int i = 0; i < n; ++i) {
            const int len = WideCharToMultiByte(CP_UTF8, 0, wide[i], -1, nullptr, 0, nullptr, nullptr);
            std::string s(len > 1 ? static_cast<size_t>(len - 1) : 0, '\0');
            if (len > 1) WideCharToMultiByte(CP_UTF8, 0, wide[i], -1, &s[0], len, nullptr, nullptr);
            strings_.push_back(std::move(s));
        }
        LocalFree(wide);
        for (std::string& s : strings_) pointers_.push_back(&s[0]);
        pointers_.push_back(nullptr);
        argc = n;
        argv = pointers_.data();
    }

private:
    std::vector<std::string> strings_;
    std::vector<char*> pointers_;
};
#endif

void print_usage(const char* prog) {
    std::cout <<
        "Usage: " << prog << " -i <input> -o <output.iff> [options]\n\n"
        "Options:\n"
        "  -i, --input <path>        Source image (PNG, JPEG, BMP, TGA, GIF, PSD, PPM, PGM)\n"
        "  -o, --output <path>       Output IFF ILBM (HAM6) file\n"
        "      --background <color>  Color that transparent areas of the source are blended\n"
        "                            over: R,G,B (0-255) or '#RRGGBB' (quote it in a shell;\n"
        "                            default 0,0,0 = black)\n"
        "      --ignore-exif         Do not rotate JPEGs according to their EXIF orientation\n"
        "                            (by default a sideways-stored phone photo is turned upright)\n"
        "      --rotate <deg>        Rotate the source clockwise by 0, 90, 180 or 270 degrees\n"
        "                            (after the EXIF turn, before --crop)\n"
        "      --flip-h              Mirror the source left <-> right (applied before --rotate)\n"
        "      --flip-v              Mirror the source top <-> bottom (applied before --rotate)\n"
        "      --crop <geometry>     Crop before scaling, ImageMagick-style WxH+X+Y.\n"
        "                            Each value may be a pixel count or a percent of\n"
        "                            the source dimension (e.g. 320x200+10+5,\n"
        "                            50%x50%+25%+25%, or 640x50%+0+10%)\n"
        "      --width <n>           Target width, 1-8192 (default 320)\n"
        "      --height <n>          Target height, 1-8192 (default 256)\n"
        "      --fit <mode>          stretch | fit | fill (default fit)\n"
        "      --pixel-aspect <f>    Display pixel aspect ratio correction, 0.1-10 (default 1.0)\n"
        "      --brightness <f>      Output-only brightness offset, -1 to 1 (default 0.0)\n"
        "      --contrast <f>        Output-only contrast factor, 0-4 (default 1.0)\n"
        "      --gamma <f>           Output-only gamma curve, 0.1-5 (default 1.0)\n"
        "      --saturation <f>      Output-only saturation factor, 0-4 (default 1.0)\n"
        "      --dither <name>       Ditherer to use (default floyd-steinberg)\n"
        "      --dither-strength <n> Dither strength in percent, 0-100 (default 100). For\n"
        "                            error diffusion this is the share of the error that is\n"
        "                            propagated to neighbors, for ordered dithering the\n"
        "                            pattern amplitude; lower values mean less noise\n"
        "      --profile <name>      Quality profile: fast, standard (the default) or best.\n"
        "                            Sets --quantizer, --palette-iterations, --lookahead and\n"
        "                            --lookahead-beam together (and in the hires modes --optimize:\n"
        "                            2, 4, 8); those options, given too, win.\n"
        "                            fast = 1 refinement pass (about a quarter less time, same\n"
        "                            error); best = 8 passes and lookahead 4 (about 5 % less\n"
        "                            error on photos, about 7 times slower)\n"
        "      --list-profiles       List the quality profiles and what they set, and exit\n"
        "      --quantizer <name>    Palette quantizer to use (default kmeans)\n"
        "      --color-focus <name>  Per-pixel palette-priority map: uniform | center |\n"
        "                            edge | center-edge | golden-ratio (default uniform)\n"
        "      --palette-iterations <n>  Iterative palette refinement passes\n"
        "                            0-64 (default 4, 0 = seed palette only)\n"
        "      --chroma-weight <f>   Chroma vs. luminance weight, 0-4, in the encoder's\n"
        "                            color distance (default 1.0 = unweighted;\n"
        "                            <1 prioritizes luminance accuracy over color)\n"
        "      --load-palette <path>  Load and lock the palette from a saved palette\n"
        "                            file instead of quantizing a new one (also disables\n"
        "                            --palette-iterations refinement). The file may be an\n"
        "                            IFF ILBM, a JASC palette (.pal) or a GIMP palette\n"
        "                            (.gpl), recognized by its content; exactly 16 colors\n"
        "      --save-palette <path>  Save the palette this conversion actually used. The\n"
        "                            format follows the extension: .pal = JASC palette,\n"
        "                            .gpl = GIMP palette, anything else (.iff) = a\n"
        "                            standalone ILBM that also opens in Amiga viewers\n"
        "      --fix-color0 <r>,<g>,<b>  Force palette index 0 to this exact 8-bit\n"
        "                            RGB value (also the border/background color\n"
        "                            outside the bitmap on real Amiga hardware)\n"
        "      --lookahead <n>       Look n pixels ahead when choosing each HAM operation\n"
        "                            (0-8, default 0 = off; 0 or 1 = greedy, the fastest; 3 is a\n"
        "                            good compromise). Starts the Modify chain before an edge\n"
        "                            instead of after it: less smearing, about 6 times slower\n"
        "                            than greedy\n"
        "      --lookahead-beam <n>  Beam width of the lookahead search, 1-32 (default 8)\n"
        "      --line-start-modify   Let a scanline start with a Modify of the border color\n"
        "                            (palette color 0), as the ILBM spec allows. Slightly\n"
        "                            better at the left edge, but decoders that start every\n"
        "                            line from black (e.g. netpbm ilbmtoppm) misrender it;\n"
        "                            no difference if color 0 is black. Default: off\n"
        "      --anchor-dither       Attach the pattern of an ordered ditherer (bayer, blue-noise,\n"
        "                            checks...) to the picture instead of the screen: with --crop,\n"
        "                            the pattern starts where the crop box sits in the source, so\n"
        "                            frames cropped at different positions of one picture (a pan,\n"
        "                            made by a script) get a dither that moves with the content\n"
        "                            and does not flicker. No effect without --crop; none on\n"
        "                            error-diffusion ditherers. Default: off\n"
        "      --no-compress         Disable ByteRun1 RLE compression of BODY\n"
        "      --lace                Force the CAMG LACE (interlace) bit on\n"
        "      --no-lace             Force the CAMG LACE bit off\n"
        "                            (default: auto - on when --height >= 400)\n"
        "      --mode <name>         ham6 (the default) | dynamic-hires (EXPERIMENTAL: 640 pixels\n"
        "                            wide, 16 colors of its own in every line; saved as an IFF\n"
        "                            ILBM with a PCHG chunk, see docs/hires-multicolor.md) |\n"
        "                            hires-multicolor (EXPERIMENTAL: more than 16 colors per line\n"
        "                            in HiRes without HAM; saved as an IFF ILBM with extension\n"
        "                            chunks that only a program written for them can show, see\n"
        "                            docs/hires-multicolor-format.md). Both hires modes: width 640,\n"
        "                            defaults 640x480; most options of the HAM6 encoder, such as\n"
        "                            the quantizer, have no effect there. Without -o, --preview is\n"
        "                            required\n"
        "      --strict-pchg         With --mode dynamic-hires: keep the palettes within what the\n"
        "                            PCHG file format allows: at most 7 palette changes per line,\n"
        "                            and in an interlaced picture one palette for each pair of\n"
        "                            lines (changes on even lines only). Costs some quality\n"
        "      --optimize <n>        Both hires modes: n rounds of an optimiser that improves the\n"
        "                            whole picture after the encoder (default 4, 0 = off; --profile\n"
        "                            fast, standard, best set 2, 4, 8). The optimiser decides how\n"
        "                            the picture is dithered: with it, --dither and\n"
        "                            --dither-strength only choose where it starts and hardly\n"
        "                            change the result; without it (0) they are the dither and\n"
        "                            --look, --blur and --detail do nothing\n"
        "      --look <name|0..2>    Both hires modes: how much the optimiser dithers, as a look of\n"
        "                            the screen: sharp (0, the default: the best error and SSIM),\n"
        "                            flat (1, about the LCD version of Amiga_OCS_tests) or crt (2,\n"
        "                            a lot of dither noise that a tube blends); a number in\n"
        "                            between works too. It sets --blur and --detail together;\n"
        "                            either one, given too, wins\n"
        "      --blur <sigma>        The blur the optimiser works for, in pixels, 0-5 (default 0.5):\n"
        "                            small = sharp, little dither noise (flat panel), 1.0 and\n"
        "                            more = more dithering (CRT)\n"
        "      --detail <w>          How much the plain error of a single pixel counts next to the\n"
        "                            blurred one, 0-100 (default 2): large = little dithering, a\n"
        "                            sharp picture; small (0.1 to 0.3) = more dithering\n"
        "      --no-sprites          With --mode hires-multicolor: leave the four sprites per band\n"
        "                            out (to see what they add)\n"
        "      --preview <path.png>  Also write a decoded PNG preview\n"
        "      --ham-map <path.png>  Also write a map of the HAM operation used per pixel\n"
        "                            (black = Select, red/green/blue = Modify R/G/B)\n"
        "      --error-map <path.png>  Also write an error map: brightness = distance from\n"
        "                            the canvas, white = 0.10 OKLab or more (fixed scale)\n"
        "      --canvas-png <path.png>  Also write the canvas the encoder saw (after\n"
        "                            crop/resize/color correction) - the reference the\n"
        "                            reported error is measured against (for QA tooling)\n"
        "      --list-dithers        List available ditherer names and exit\n"
        "      --list-quantizers     List available quantizer names and exit\n"
        "      --list-color-focus    List available color-focus map names and exit\n"
        "      --version             Print the version, license and origin, and exit\n"
        "  -h, --help                Show this help\n\n"
        "renderHAM " RENDERHAM_VERSION " - AI-generated software (Claude, Anthropic), MIT License.\n";
}

[[noreturn]] void die(const std::string& message) {
    std::cerr << "error: " << message << "\n";
    std::exit(1);
}

bool need_arg(int i, int argc, const char* flag) {
    if (i + 1 >= argc) die(std::string(flag) + " requires an argument");
    return true;
}

// Strict number parsing: the whole text must be a number inside [lo, hi].
// (atoi/atof turned "abc" into 0 and accepted any magnitude silently.)
int parse_int(const char* flag, const char* text, int lo, int hi) {
    char* end = nullptr;
    errno = 0;
    long v = std::strtol(text, &end, 10);
    if (end == text || *end != '\0' || errno == ERANGE || v < lo || v > hi) {
        die(std::string(flag) + " expects an integer between " + std::to_string(lo) + " and " + std::to_string(hi) +
            ", got '" + text + "'");
    }
    return static_cast<int>(v);
}

// 0.5 -> "0.5", 2 -> "2", 0.30000001 -> "0.3" (for the status line)
std::string format_number(float v) {
    std::ostringstream os;
    os << std::setprecision(3) << v;
    return os.str();
}

float parse_float(const char* flag, const char* text, float lo, float hi) {
    char* end = nullptr;
    errno = 0;
    float v = std::strtof(text, &end);
    if (end == text || *end != '\0' || errno == ERANGE || !std::isfinite(v) || v < lo || v > hi) {
        std::ostringstream os;
        os << flag << " expects a number between " << lo << " and " << hi << ", got '" << text << "'";
        die(os.str());
    }
    return v;
}

// "R,G,B" (each 0-255) or "#RRGGBB" / "RRGGBB" -> gamma-encoded RGB in 0..1.
aic::RGBf parse_color(const char* flag, const char* text) {
    int r = 0, g = 0, b = 0;
    char trailing = 0;
    if (std::sscanf(text, "%d,%d,%d%c", &r, &g, &b, &trailing) == 3 && r >= 0 && r <= 255 && g >= 0 && g <= 255 &&
        b >= 0 && b <= 255) {
        return aic::RGBf{r / 255.f, g / 255.f, b / 255.f};
    }
    const char* hex = (text[0] == '#') ? text + 1 : text;
    if (std::strlen(hex) == 6 && std::strspn(hex, "0123456789abcdefABCDEF") == 6) {
        unsigned v = static_cast<unsigned>(std::strtoul(hex, nullptr, 16));
        return aic::RGBf{((v >> 16) & 0xff) / 255.f, ((v >> 8) & 0xff) / 255.f, (v & 0xff) / 255.f};
    }
    die(std::string(flag) + " expects R,G,B (each 0-255) or #RRGGBB, got '" + text + "'");
}

}  // namespace

int main(int argc, char** argv) {
#ifdef _WIN32
    Utf8Arguments utf8_arguments(argc, argv);
#endif
    std::string input_path, output_path, save_palette_path;
    aic::ConversionOptions opts;
    opts.quality_metrics = true;  // the CLI reports the perceptual figures, too (~50 ms at 320x256)
    int rotate_quarter_turns = 0;
    bool flip_h = false, flip_v = false;
    bool width_given = false, height_given = false;
    std::optional<float> look_given;
    bool blur_given = false, detail_given = false;

    // --profile first, wherever it stands on the command line, so that the options that set one of
    // its four values by hand (--quantizer, --palette-iterations, --lookahead, --lookahead-beam)
    // win over it in either order.
    for (int i = 1; i + 1 < argc; ++i) {
        if (std::string(argv[i]) != "--profile") continue;
        const aic::QualityProfileInfo* profile = aic::find_quality_profile(argv[i + 1]);
        if (!profile) {
            std::string names;
            for (const auto& p : aic::quality_profiles()) names += (names.empty() ? "" : ", ") + std::string(p.key);
            die(std::string("--profile expects one of: ") + names + "; got '" + argv[i + 1] + "'");
        }
        aic::apply_quality_profile(*profile, &opts);
    }

    for (int i = 1; i < argc; ++i) {
        std::string a = argv[i];
        if (a == "-h" || a == "--help") {
            print_usage(argv[0]);
            return 0;
        } else if (a == "--version") {
            // First line "<name> <version>" and the lines after it are what help2man expects.
            std::cout << "renderHAM " << RENDERHAM_VERSION << "\n"
                      << RENDERHAM_COPYRIGHT << ". Released under the " << RENDERHAM_LICENSE_NAME << ".\n"
                      << "AI-generated software: written by Claude (Anthropic) under human direction.\n"
                      << "See README.md for what that means.\n";
            return 0;
        } else if (a == "--list-dithers") {
            for (const auto& n : aic::Registry<aic::IErrorDiffuser>::instance().names()) std::cout << n << "\n";
            return 0;
        } else if (a == "--list-profiles") {
            for (const auto& p : aic::quality_profiles()) {
                std::cout << p.key << ": --quantizer " << p.quantizer << " --palette-iterations "
                          << p.palette_refinement_iterations << " --lookahead " << p.lookahead << " --lookahead-beam "
                          << p.lookahead_beam << " (hires modes: --optimize " << p.hires_optimize_passes << ")\n";
            }
            return 0;
        } else if (a == "--profile" && need_arg(i, argc, a.c_str())) {
            ++i;  // already applied above
        } else if (a == "--list-quantizers") {
            for (const auto& n : aic::Registry<aic::IPaletteQuantizer>::instance().names()) std::cout << n << "\n";
            return 0;
        } else if (a == "--list-color-focus") {
            for (const auto& n : aic::Registry<aic::IImportanceMap>::instance().names()) std::cout << n << "\n";
            return 0;
        } else if ((a == "-i" || a == "--input") && need_arg(i, argc, a.c_str())) {
            input_path = argv[++i];
        } else if ((a == "-o" || a == "--output") && need_arg(i, argc, a.c_str())) {
            output_path = argv[++i];
        } else if (a == "--crop" && need_arg(i, argc, a.c_str())) {
            std::string crop_err;
            auto spec = aic::parse_crop_spec(argv[++i], &crop_err);
            if (!spec) {
                std::cerr << "error: " << crop_err << "\n";
                return 1;
            }
            opts.crop = spec;
        } else if (a == "--width" && need_arg(i, argc, a.c_str())) {
            opts.target_width = parse_int("--width", argv[++i], aic::limits::kMinDimension, aic::limits::kMaxDimension);
            width_given = true;
        } else if (a == "--height" && need_arg(i, argc, a.c_str())) {
            opts.target_height = parse_int("--height", argv[++i], aic::limits::kMinDimension, aic::limits::kMaxDimension);
            height_given = true;
        } else if (a == "--pixel-aspect" && need_arg(i, argc, a.c_str())) {
            opts.pixel_aspect_ratio = parse_float("--pixel-aspect", argv[++i], aic::limits::kMinPixelAspect, aic::limits::kMaxPixelAspect);
        } else if (a == "--brightness" && need_arg(i, argc, a.c_str())) {
            opts.color_correction.brightness = parse_float("--brightness", argv[++i], aic::limits::kMinBrightness, aic::limits::kMaxBrightness);
        } else if (a == "--contrast" && need_arg(i, argc, a.c_str())) {
            opts.color_correction.contrast = parse_float("--contrast", argv[++i], aic::limits::kMinContrast, aic::limits::kMaxContrast);
        } else if (a == "--gamma" && need_arg(i, argc, a.c_str())) {
            opts.color_correction.gamma = parse_float("--gamma", argv[++i], aic::limits::kMinGamma, aic::limits::kMaxGamma);
        } else if (a == "--saturation" && need_arg(i, argc, a.c_str())) {
            opts.color_correction.saturation = parse_float("--saturation", argv[++i], aic::limits::kMinSaturation, aic::limits::kMaxSaturation);
        } else if (a == "--fit" && need_arg(i, argc, a.c_str())) {
            std::string m = argv[++i];
            if (m == "stretch") opts.fit_mode = aic::FitMode::Stretch;
            else if (m == "fit") opts.fit_mode = aic::FitMode::Fit;
            else if (m == "fill") opts.fit_mode = aic::FitMode::Fill;
            else { std::cerr << "error: unknown --fit mode '" << m << "'\n"; return 1; }
        } else if (a == "--dither" && need_arg(i, argc, a.c_str())) {
            opts.ditherer_name = argv[++i];
        } else if (a == "--dither-strength" && need_arg(i, argc, a.c_str())) {
            opts.dither_strength = parse_float("--dither-strength", argv[++i], 0.0f, 100.0f) / 100.f;
        } else if (a == "--quantizer" && need_arg(i, argc, a.c_str())) {
            opts.quantizer_name = argv[++i];
        } else if (a == "--color-focus" && need_arg(i, argc, a.c_str())) {
            opts.importance_name = argv[++i];
        } else if (a == "--palette-iterations" && need_arg(i, argc, a.c_str())) {
            opts.palette_refinement_iterations = parse_int("--palette-iterations", argv[++i], 0, aic::limits::kMaxPaletteIterations);
        } else if (a == "--chroma-weight" && need_arg(i, argc, a.c_str())) {
            opts.chroma_weight = parse_float("--chroma-weight", argv[++i], aic::limits::kMinChromaWeight, aic::limits::kMaxChromaWeight);
        } else if (a == "--load-palette" && need_arg(i, argc, a.c_str())) {
            aic::Palette loaded;
            std::string load_err;
            if (!aic::load_palette(argv[++i], &loaded, &load_err)) {
                std::cerr << "error: failed to load palette: " << load_err << "\n";
                return 1;
            }
            opts.locked_palette = loaded;
        } else if (a == "--save-palette" && need_arg(i, argc, a.c_str())) {
            save_palette_path = argv[++i];
        } else if (a == "--fix-color0" && need_arg(i, argc, a.c_str())) {
            int r, g, b;
            char trailing = 0;
            const char* text = argv[++i];
            if (std::sscanf(text, "%d,%d,%d%c", &r, &g, &b, &trailing) != 3 || r < 0 || r > 255 || g < 0 ||
                g > 255 || b < 0 || b > 255) {
                die(std::string("--fix-color0 expects R,G,B with each value 0-255 (e.g. 0,0,0), got '") + text + "'");
            }
            auto to4bit = [](int v8) {
                int v4 = static_cast<int>(std::lround(std::clamp(v8, 0, 255) / 17.0));
                return static_cast<uint8_t>(std::clamp(v4, 0, 15));
            };
            opts.fixed_colors[0] = aic::AmigaColor{to4bit(r), to4bit(g), to4bit(b)};
        } else if (a == "--background" && need_arg(i, argc, a.c_str())) {
            opts.alpha_background = parse_color("--background", argv[++i]);
        } else if (a == "--rotate" && need_arg(i, argc, a.c_str())) {
            const char* text = argv[++i];
            int deg = parse_int("--rotate", text, -360, 360);
            if (deg % 90 != 0) die(std::string("--rotate expects 0, 90, 180 or 270 degrees (clockwise), got '") + text + "'");
            rotate_quarter_turns = deg / 90;
        } else if (a == "--flip-h") {
            flip_h = true;
        } else if (a == "--flip-v") {
            flip_v = true;
        } else if (a == "--ignore-exif") {
            opts.apply_exif_orientation = false;
        } else if (a == "--no-compress") {
            opts.compress = false;
        } else if (a == "--lookahead" && need_arg(i, argc, a.c_str())) {
            opts.lookahead = parse_int("--lookahead", argv[++i], 0, aic::limits::kMaxLookahead);
        } else if (a == "--anchor-dither") {
            opts.anchor_dither_to_source = true;
        } else if (a == "--lookahead-beam" && need_arg(i, argc, a.c_str())) {
            opts.lookahead_beam = parse_int("--lookahead-beam", argv[++i], aic::limits::kMinBeam, aic::limits::kMaxBeam);
        } else if (a == "--line-start-modify") {
            opts.line_start_modify = true;
        } else if (a == "--lace") {
            opts.lace = true;
        } else if (a == "--no-lace") {
            opts.lace = false;
        } else if (a == "--strict-pchg") {
            opts.strict_pchg = true;
        } else if (a == "--no-sprites") {
            opts.hires_sprites = false;
        } else if (a == "--optimize" && need_arg(i, argc, a.c_str())) {
            opts.hires_optimize_passes = parse_int("--optimize", argv[++i], 0, 100);
        } else if (a == "--blur" && need_arg(i, argc, a.c_str())) {
            opts.hires_blur_sigma = parse_float("--blur", argv[++i], 0.0f, 5.0f);
            blur_given = true;
        } else if (a == "--ham6-optimize" && need_arg(i, argc, a.c_str())) {
            opts.ham6_optimize_passes = parse_int("--ham6-optimize", argv[++i], 0, 100);
        } else if (a == "--ham6-blur" && need_arg(i, argc, a.c_str())) {
            opts.ham6_blur_sigma = parse_float("--ham6-blur", argv[++i], 0.0f, 5.0f);
        } else if (a == "--ham6-detail" && need_arg(i, argc, a.c_str())) {
            opts.ham6_detail = parse_float("--ham6-detail", argv[++i], 0.0f, 100.0f);
        } else if (a == "--ham6-palette" && need_arg(i, argc, a.c_str())) {
            opts.ham6_refine_palette = parse_int("--ham6-palette", argv[++i], 0, 1) != 0;
        } else if (a == "--ham6-repair" && need_arg(i, argc, a.c_str())) {
            opts.ham6_repair_candidates = parse_int("--ham6-repair", argv[++i], 0, 16);
        } else if (a == "--detail" && need_arg(i, argc, a.c_str())) {
            opts.hires_detail = parse_float("--detail", argv[++i], 0.0f, 100.0f);
            detail_given = true;
        } else if (a == "--look" && need_arg(i, argc, a.c_str())) {
            const std::string v = argv[++i];
            if (const aic::HiresLookInfo* station = aic::find_hires_look(v)) {
                look_given = station->look;
            } else {
                std::string names;
                for (const auto& l : aic::hires_looks()) names += (names.empty() ? "" : ", ") + std::string(l.key);
                char* end = nullptr;
                const float number = std::strtof(v.c_str(), &end);
                if (v.empty() || end != v.c_str() + v.size() || !std::isfinite(number) || number < 0.f || number > aic::kHiresLookMax)
                    die("--look expects one of: " + names + ", or a number from 0 to " + std::to_string(static_cast<int>(aic::kHiresLookMax)) + "; got '" + v + "'");
                look_given = number;
            }
        } else if (a == "--mode" && need_arg(i, argc, a.c_str())) {
            std::string m = argv[++i];
            if (m == "ham6") opts.display_mode = aic::DisplayMode::Ham6;
            else if (m == "dynamic-hires") opts.display_mode = aic::DisplayMode::DynamicHires;
            else if (m == "hires-multicolor") opts.display_mode = aic::DisplayMode::HiresMulticolor;
            else {
                std::cerr << "error: unknown --mode '" << m << "' (ham6, dynamic-hires or hires-multicolor)\n";
                return 1;
            }
        } else if (a == "--preview" && need_arg(i, argc, a.c_str())) {
            opts.preview_png_path = argv[++i];
        } else if (a == "--ham-map" && need_arg(i, argc, a.c_str())) {
            opts.ham_map_png_path = argv[++i];
        } else if (a == "--error-map" && need_arg(i, argc, a.c_str())) {
            opts.error_map_png_path = argv[++i];
        } else if (a == "--canvas-png" && need_arg(i, argc, a.c_str())) {
            opts.canvas_png_path = argv[++i];
        } else {
            std::cerr << "error: unknown argument '" << a << "'\n";
            print_usage(argv[0]);
            return 1;
        }
    }

    if (look_given) {
        // A look sets the blur and the detail weight together; either one, given by hand, wins, wherever it stands.
        const aic::HiresLookValues look = aic::hires_look_values(*look_given);
        if (!blur_given) opts.hires_blur_sigma = look.blur_sigma;
        if (!detail_given) opts.hires_detail = look.detail;
    }

    if (aic::is_hires_mode(opts.display_mode)) {
        // Experimental. Dynamic HiRes is saved as an IFF ILBM with PCHG, hires multicolor with extension chunks.
        const bool dynamic = opts.display_mode == aic::DisplayMode::DynamicHires;
        const char* mode_name = dynamic ? "dynamic-hires" : "hires-multicolor";
        if (input_path.empty() || (output_path.empty() && opts.preview_png_path.empty())) {
            std::cerr << "error: --mode " << mode_name << " needs --input and --output or --preview\n";
            return 1;
        }
        if (!width_given) opts.target_width = aic::limits::kHiresWidth;
        if (!height_given) opts.target_height = 480;
        aic::ImageTransform t;
        if (flip_h) t = t.then(aic::ImageTransform::flip_horizontal());
        if (flip_v) t = t.then(aic::ImageTransform::flip_vertical());
        opts.source_transform = t.then(aic::ImageTransform::rotate_cw(rotate_quarter_turns));
        aic::ConversionPipeline hires_pipeline;
        aic::HiresStats stats;
        aic::QualityMetrics metrics;
        double mean_error = 0.0;
        aic::PchgInfo pchg;
        if (!output_path.empty()) {
            aic::ConversionResult cr = hires_pipeline.convert(input_path, output_path, opts);
            if (!cr.success) {
                std::cerr << "conversion failed: " << cr.error_message << "\n";
                return 1;
            }
            stats = cr.hires_stats;
            metrics = cr.metrics;
            mean_error = cr.mean_oklab_error;
            pchg = cr.pchg;
        } else {
            aic::PreviewResult pv = hires_pipeline.preview(input_path, opts);
            if (!pv.success) {
                std::cerr << "conversion failed: " << pv.error_message << "\n";
                return 1;
            }
            stats = pv.hires_stats;
            metrics = pv.metrics;
            mean_error = pv.mean_oklab_error;
        }
        std::cout << "wrote " << (output_path.empty() ? opts.preview_png_path : output_path) << " (" << mode_name
                  << ", EXPERIMENTAL, " << opts.target_width << "x" << opts.target_height
                  << (opts.hires_optimize_passes > 0
                          ? ", optimiser: " + std::to_string(opts.hires_optimize_passes) + " rounds, blur " +
                                format_number(opts.hires_blur_sigma) + ", detail " + format_number(opts.hires_detail)
                          : ", dither=" + opts.ditherer_name)
                  << ", colors per line: max " << stats.max_colors_per_line
                  << ", mean " << stats.mean_colors_per_line << ", in the picture: " << stats.colors_in_picture
                  << (opts.display_mode == aic::DisplayMode::HiresMulticolor
                          ? ", 3-bitplane lines: " + std::to_string(stats.planes3_lines) +
                                ", sprite pixels: " + std::to_string(stats.sprite_pixels)
                          : std::string())
                  << ", mean OKLab error=" << mean_error;
        if (metrics.valid) std::cout << ", blurred error=" << metrics.blurred_error << ", SSIM=" << metrics.ssim;
        std::cout << ")\n";
        if (!output_path.empty() && !dynamic) {
            std::cout << "the file holds extension chunks (HMCH, HMLN, ...): a program written for them shows the picture "
                         "as meant, any other viewer shows the colors a line starts with (docs/hires-multicolor-format.md)\n";
        }
        if (!output_path.empty() && dynamic) {
            std::cout << "PCHG: " << pchg.total_changes << " palette changes on " << pchg.changed_lines
                      << " lines, at most " << pchg.max_changes << " on one line"
                      << (opts.strict_pchg ? " (within the limits of the specification)" : "") << "\n";
            if (pchg.max_changes > aic::kPchgPolicyMaxChanges)
                std::cerr << "warning: up to " << pchg.max_changes << " palette changes per line; the PCHG specification "
                          << "advises at most " << aic::kPchgPolicyMaxChanges << " and says most viewers cannot show more. "
                          << "A program that sets the colors itself (not through the system Copper lists) is needed.\n";
            if (pchg.odd_laced_line_changes > 0)
                std::cerr << "warning: the picture is interlaced and changes its palette on " << pchg.odd_laced_line_changes
                          << " odd lines; PCHG only allows changes on even lines there. A program needs one Copper list "
                          << "per field to show it as it is meant.\n";
        }
        return 0;
    }

    if (input_path.empty() || output_path.empty()) {
        std::cerr << "error: --input and --output are required\n\n";
        print_usage(argv[0]);
        return 1;
    }

    // Mirror first, then rotate - the same order the GUI buttons compose in.
    aic::ImageTransform user_transform;
    if (flip_h) user_transform = user_transform.then(aic::ImageTransform::flip_horizontal());
    if (flip_v) user_transform = user_transform.then(aic::ImageTransform::flip_vertical());
    opts.source_transform = user_transform.then(aic::ImageTransform::rotate_cw(rotate_quarter_turns));

    aic::ConversionPipeline pipeline;
    aic::ConversionResult result = pipeline.convert(input_path, output_path, opts);

    if (!result.success) {
        std::cerr << "conversion failed: " << result.error_message << "\n";
        return 1;
    }

    if (!save_palette_path.empty()) {
        std::string save_err;
        if (!aic::save_palette(result.palette, save_palette_path, &save_err)) {
            std::cerr << "error: failed to save palette: " << save_err << "\n";
            return 1;
        }
    }

    std::cout << "wrote " << output_path
              << " (" << opts.target_width << "x" << opts.target_height
              << (opts.source_transform.is_identity() ? "" : ", transformed")
              << (opts.crop.has_value() ? ", crop=on" : "")
              << ", dither=" << opts.ditherer_name
              << (opts.line_start_modify ? ", line-start-modify=on" : "")
              << (opts.anchor_dither_to_source ? ", anchor-dither=on" : "")
              << (opts.lookahead > 1 ? ", lookahead=" + std::to_string(opts.lookahead) : std::string())
              << ", dither-strength=" << static_cast<int>(opts.dither_strength * 100.f + 0.5f) << "%"
              << ", quantizer=" << opts.quantizer_name
              << ", importance=" << opts.importance_name
              << ", palette-iterations=" << opts.palette_refinement_iterations
              << ", chroma-weight=" << opts.chroma_weight
              << ", lace=" << (result.lace ? "on" : "off")
              << ", mean OKLab error=" << result.mean_oklab_error;
    if (result.metrics.valid) {
        // Perceptual figures (aic/quality_metrics.hpp). After the mean error, which scripts parse.
        std::cout << ", blurred error=" << result.metrics.blurred_error << ", SSIM=" << result.metrics.ssim;
    }
    std::cout << ")\n";
    return 0;
}
