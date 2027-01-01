// SPDX-License-Identifier: MIT
// Copyright (c) 2026 rawbit (@ravvbit). AI-generated with Claude (Anthropic) under human direction; see README.md.
#include "aic/hires_encoder.hpp"

#include <algorithm>
#include <array>
#include <cmath>
#include <limits>
#include <vector>

#include "aic/ham6_encoder.hpp"  // OperationCancelled

namespace aic {
namespace {

constexpr int kRegisters = 16;       // colours of a 4-bitplane line, register 0 included
constexpr int kLloydCold = 10;       // iterations for the first line
constexpr int kLloydWarm = 4;        // iterations for a line started from the one above
// An error diffuser must not carry more than this (OKLab distance) from one pixel to the next:
// where a line's 16 colours cannot reach a pixel, the miss would otherwise pile up and smear
// across the rest of the line and into the lines below.
constexpr float kMaxFeedback = 0.2f;

struct LinePoint {
    OKLab lab;
    float weight;
};

// Weighted k-means over `points`. The colours from `first` on are fitted; with first == 1,
// centers[0] is the background colour and stays as it is. `warm` = the centres already hold the
// colours of the line above.
void fit_line_colors(const std::vector<LinePoint>& points, std::array<OKLab, kRegisters>& centers, bool warm,
                     const PerceptualWeights& pw, int first) {
    const size_t n = points.size();
    if (n == 0) return;

    if (!warm) {
        if (first == 0) {
            // No fixed colour to start from: the weighted mean of the points.
            OKLab sum{0.f, 0.f, 0.f};
            double total = 0.0;
            for (const LinePoint& p : points) { sum = sum + p.lab * p.weight; total += p.weight; }
            centers[0] = total > 0.0 ? sum * static_cast<float>(1.0 / total) : points[0].lab;
        }
        // Farthest-point seeding: each new colour goes where the pixels are worst served so far.
        std::vector<float> nearest(n);
        for (size_t i = 0; i < n; ++i) nearest[i] = weighted_distance2(points[i].lab, centers[0], pw);
        for (int c = 1; c < kRegisters; ++c) {
            size_t best = 0;
            float best_value = -1.f;
            for (size_t i = 0; i < n; ++i) {
                const float v = nearest[i] * points[i].weight;
                if (v > best_value) { best_value = v; best = i; }
            }
            centers[static_cast<size_t>(c)] = points[best].lab;
            for (size_t i = 0; i < n; ++i)
                nearest[i] = std::min(nearest[i], weighted_distance2(points[i].lab, centers[static_cast<size_t>(c)], pw));
        }
    }

    std::vector<int> owner(n);
    std::vector<float> dist(n);
    for (int iter = 0; iter < (warm ? kLloydWarm : kLloydCold); ++iter) {
        for (size_t i = 0; i < n; ++i) {
            int best = 0;
            float best_d = std::numeric_limits<float>::max();
            for (int c = 0; c < kRegisters; ++c) {
                const float d = weighted_distance2(points[i].lab, centers[static_cast<size_t>(c)], pw);
                if (d < best_d) { best_d = d; best = c; }
            }
            owner[i] = best;
            dist[i] = best_d;
        }
        std::array<OKLab, kRegisters> sum{};
        std::array<float, kRegisters> weight{};
        for (size_t i = 0; i < n; ++i) {
            const size_t c = static_cast<size_t>(owner[i]);
            sum[c] = sum[c] + points[i].lab * points[i].weight;
            weight[c] += points[i].weight;
        }
        for (int c = first; c < kRegisters; ++c) {
            const size_t k = static_cast<size_t>(c);
            if (weight[k] > 0.f) {
                centers[k] = sum[k] * (1.f / weight[k]);
            } else {
                // Nobody uses this colour: put it where the pixels are worst served.
                size_t worst = 0;
                float worst_value = -1.f;
                for (size_t i = 0; i < n; ++i) {
                    const float v = dist[i] * points[i].weight;
                    if (v > worst_value) { worst_value = v; worst = i; }
                }
                centers[k] = points[worst].lab;
                dist[worst] = 0.f;
            }
        }
    }
}

// Weighted k-means for the 3-bitplane lines: centres[0..fixed-1] stay as they are, the others are
// seeded where the points are worst served and then fitted.
void kmeans(const std::vector<LinePoint>& pts, std::vector<OKLab>& centres, size_t fixed, int iterations,
            const PerceptualWeights& pw) {
    const size_t n = pts.size(), k = centres.size();
    if (n == 0 || k == 0) return;
    size_t seeded_from = std::max<size_t>(fixed, 1);
    if (fixed == 0) {
        OKLab sum{0.f, 0.f, 0.f};
        double total = 0.0;
        for (const LinePoint& p : pts) { sum = sum + p.lab * p.weight; total += p.weight; }
        centres[0] = total > 0.0 ? sum * static_cast<float>(1.0 / total) : pts[0].lab;
    }
    std::vector<float> nearest(n, std::numeric_limits<float>::max());
    for (size_t i = 0; i < n; ++i)
        for (size_t c = 0; c < seeded_from; ++c) nearest[i] = std::min(nearest[i], weighted_distance2(pts[i].lab, centres[c], pw));
    for (size_t c = seeded_from; c < k; ++c) {
        size_t best = 0;
        float best_value = -1.f;
        for (size_t i = 0; i < n; ++i) {
            const float v = nearest[i] * pts[i].weight;
            if (v > best_value) { best_value = v; best = i; }
        }
        centres[c] = pts[best].lab;
        for (size_t i = 0; i < n; ++i) nearest[i] = std::min(nearest[i], weighted_distance2(pts[i].lab, centres[c], pw));
    }
    std::vector<size_t> owner(n);
    std::vector<float> dist(n);
    for (int iter = 0; iter < iterations; ++iter) {
        std::vector<OKLab> sum(k, OKLab{0.f, 0.f, 0.f});
        std::vector<double> weight(k, 0.0);
        for (size_t i = 0; i < n; ++i) {
            size_t best = 0;
            float best_d = std::numeric_limits<float>::max();
            for (size_t c = 0; c < k; ++c) {
                const float d = weighted_distance2(pts[i].lab, centres[c], pw);
                if (d < best_d) { best_d = d; best = c; }
            }
            owner[i] = best;
            dist[i] = best_d;
            sum[best] = sum[best] + pts[i].lab * pts[i].weight;
            weight[best] += pts[i].weight;
        }
        for (size_t c = fixed; c < k; ++c) {
            if (weight[c] > 0.0) {
                centres[c] = sum[c] * static_cast<float>(1.0 / weight[c]);
            } else {
                size_t worst = 0;
                float worst_value = -1.f;
                for (size_t i = 0; i < n; ++i) {
                    const float v = dist[i] * pts[i].weight;
                    if (v > worst_value) { worst_value = v; worst = i; }
                }
                centres[c] = pts[worst].lab;
                dist[worst] = 0.f;
            }
        }
    }
}

// How much better a reload must make the points it serves before it is made (as a fraction of
// their current error): reloads that hardly help only make neighbouring lines differ.
constexpr double kMinReloadGain = 0.02;
constexpr int kCandidateColors = 4;

struct Planes3Plan {
    std::array<AmigaColor, kPlanes3Values> values{};        // value id -> colour
    std::array<uint8_t, kPlanes3MaxSlot + 1> reload{};      // slot -> register (0 = none)
    int slot_offset = 2;
    // the value id each register holds, in each slot
    std::array<std::array<uint8_t, kPlanes3Registers>, kPlanes3MaxSlot + 1> held{};
};

// Plans the colours of a 3-bitplane line: the 7 colours (plus the background in register 0) it starts
// with, and for every slot the one register worth reloading, if any. `slots[s]` are the points of
// the pixels in slot s (the rows around the line, weighted).
Planes3Plan plan_planes3(const std::vector<std::vector<LinePoint>>& slots, const AmigaColor& background,
                         int slot_offset, const PerceptualWeights& pw) {
    const auto& lut = amiga_lab_lut();
    Planes3Plan plan;
    plan.slot_offset = slot_offset;
    auto lab_of = [&](const AmigaColor& c) { return lut[static_cast<size_t>(amiga_lut_index(c))]; };

    // The start: 7 colours fitted to the first slots (the nearer, the more they count).
    std::vector<LinePoint> first;
    const float decay[3] = {1.0f, 0.5f, 0.25f};
    for (int s = 0; s < 3; ++s)
        for (const LinePoint& p : slots[static_cast<size_t>(s)]) first.push_back({p.lab, p.weight * decay[s]});
    std::vector<OKLab> centres(kPlanes3Registers);
    centres[0] = lab_of(background);
    kmeans(first, centres, 1, 8, pw);
    plan.values[0] = background;
    for (int r = 1; r < kPlanes3Registers; ++r)
        plan.values[static_cast<size_t>(r)] = quantize_oklab_to_amiga(centres[static_cast<size_t>(r)], pw);
    std::array<int, kPlanes3Registers> held;
    for (int r = 0; r < kPlanes3Registers; ++r) held[static_cast<size_t>(r)] = r;
    for (int r = 0; r < kPlanes3Registers; ++r) plan.held[0][static_cast<size_t>(r)] = static_cast<uint8_t>(r);

    const int last = planes3_last_reload_slot(slot_offset);
    std::vector<LinePoint> pts;
    std::vector<float> d1, d2;
    std::vector<int> nearest;
    for (int b = 1; b <= kPlanes3MaxSlot; ++b) {
        if (b <= last) {
            // The pixels this reload would serve: its own slot and the two after it, counting less.
            pts.clear();
            for (int k = 0; k < 3 && b + k <= kPlanes3MaxSlot; ++k)
                for (const LinePoint& p : slots[static_cast<size_t>(b + k)]) pts.push_back({p.lab, p.weight * decay[k]});
            const size_t n = pts.size();
            if (n > 0) {
                std::array<OKLab, kPlanes3Registers> reg_lab;
                for (int r = 0; r < kPlanes3Registers; ++r)
                    reg_lab[static_cast<size_t>(r)] = lab_of(plan.values[static_cast<size_t>(held[static_cast<size_t>(r)])]);
                d1.assign(n, 0.f); d2.assign(n, 0.f); nearest.assign(n, 0);
                double base = 0.0;
                for (size_t i = 0; i < n; ++i) {
                    float a = std::numeric_limits<float>::max(), c2 = a;
                    int ai = 0;
                    for (int r = 0; r < kPlanes3Registers; ++r) {
                        const float d = weighted_distance2(pts[i].lab, reg_lab[static_cast<size_t>(r)], pw);
                        if (d < a) { c2 = a; a = d; ai = r; } else if (d < c2) { c2 = d; }
                    }
                    d1[i] = a; d2[i] = c2; nearest[i] = ai;
                    base += static_cast<double>(pts[i].weight) * a;
                }
                if (base > 0.0) {
                    // Candidate colours: where the pixels that are served worst cluster.
                    std::vector<LinePoint> bad(pts);
                    for (size_t i = 0; i < n; ++i) bad[i].weight *= d1[i];
                    std::vector<OKLab> cand(kCandidateColors);
                    kmeans(bad, cand, 0, 5, pw);
                    double best_gain = 0.0;
                    int best_reg = 0;
                    AmigaColor best_color;
                    for (const OKLab& cl : cand) {
                        const AmigaColor color = quantize_oklab_to_amiga(cl, pw);
                        const OKLab cu = lab_of(color);
                        std::vector<float> du(n);
                        for (size_t i = 0; i < n; ++i) du[i] = weighted_distance2(pts[i].lab, cu, pw);
                        for (int r = 1; r < kPlanes3Registers; ++r) {
                            double gain = 0.0;
                            for (size_t i = 0; i < n; ++i) {
                                const float without = nearest[i] == r ? d2[i] : d1[i];
                                gain += static_cast<double>(pts[i].weight) * (d1[i] - std::min(without, du[i]));
                            }
                            if (gain > best_gain) { best_gain = gain; best_reg = r; best_color = color; }
                        }
                    }
                    if (best_reg > 0 && best_gain > kMinReloadGain * base) {
                        plan.reload[static_cast<size_t>(b)] = static_cast<uint8_t>(best_reg);
                        plan.values[static_cast<size_t>(kPlanes3Registers - 1 + b)] = best_color;
                        held[static_cast<size_t>(best_reg)] = kPlanes3Registers - 1 + b;
                    }
                }
            }
        }
        for (int r = 0; r < kPlanes3Registers; ++r)
            plan.held[static_cast<size_t>(b)][static_cast<size_t>(r)] = static_cast<uint8_t>(held[static_cast<size_t>(r)]);
    }
    for (int b = 1; b <= kPlanes3MaxSlot; ++b)
        if (!plan.reload[static_cast<size_t>(b)]) plan.values[static_cast<size_t>(kPlanes3Registers - 1 + b)] = background;
    return plan;
}

// Picks the registers to change: `previous` is the palette that is on screen, `target` the one the
// fit asked for. Returns `previous` with at most `budget` registers taken over from `target`,
// the ones that lower the weighted error of `points` the most, one after the other (greedy).
std::array<AmigaColor, kRegisters> limit_changes(const std::vector<LinePoint>& points,
                                                 const std::array<AmigaColor, kRegisters>& previous,
                                                 const std::array<AmigaColor, kRegisters>& target, int budget,
                                                 const PerceptualWeights& pw) {
    const auto& lut = amiga_lab_lut();
    const size_t n = points.size();
    std::array<AmigaColor, kRegisters> result = previous;
    std::vector<int> candidates;
    for (int c = 0; c < kRegisters; ++c)
        if (!(previous[static_cast<size_t>(c)] == target[static_cast<size_t>(c)])) candidates.push_back(c);
    if (candidates.empty() || budget <= 0 || n == 0) return result;
    if (static_cast<int>(candidates.size()) <= budget) return target;  // everything fits

    // distance of every point to the colour a register has now / would get
    std::vector<float> current(n * kRegisters);
    std::array<std::vector<float>, kRegisters> wanted;
    for (size_t i = 0; i < n; ++i)
        for (int c = 0; c < kRegisters; ++c)
            current[i * kRegisters + static_cast<size_t>(c)] = weighted_distance2(
                points[i].lab, lut[static_cast<size_t>(amiga_lut_index(previous[static_cast<size_t>(c)]))], pw);
    for (int c : candidates) {
        wanted[static_cast<size_t>(c)].resize(n);
        const OKLab t = lut[static_cast<size_t>(amiga_lut_index(target[static_cast<size_t>(c)]))];
        for (size_t i = 0; i < n; ++i) wanted[static_cast<size_t>(c)][i] = weighted_distance2(points[i].lab, t, pw);
    }

    std::vector<float> d1(n), d2(n);
    std::vector<int> nearest(n);
    for (int step = 0; step < budget && !candidates.empty(); ++step) {
        for (size_t i = 0; i < n; ++i) {
            float a = std::numeric_limits<float>::max(), b = a;
            int ai = 0;
            for (int c = 0; c < kRegisters; ++c) {
                const float d = current[i * kRegisters + static_cast<size_t>(c)];
                if (d < a) { b = a; a = d; ai = c; }
                else if (d < b) { b = d; }
            }
            d1[i] = a; d2[i] = b; nearest[i] = ai;
        }
        size_t best_pos = 0;
        double best_gain = 0.0;
        for (size_t k = 0; k < candidates.size(); ++k) {
            const int r = candidates[k];
            const std::vector<float>& w = wanted[static_cast<size_t>(r)];
            double gain = 0.0;
            for (size_t i = 0; i < n; ++i) {
                const float without = nearest[i] == r ? d2[i] : d1[i];
                gain += static_cast<double>(points[i].weight) * (d1[i] - std::min(without, w[i]));
            }
            if (gain > best_gain) { best_gain = gain; best_pos = k; }
        }
        if (best_gain <= 0.0) break;
        const int r = candidates[best_pos];
        result[static_cast<size_t>(r)] = target[static_cast<size_t>(r)];
        for (size_t i = 0; i < n; ++i) current[i * kRegisters + static_cast<size_t>(r)] = wanted[static_cast<size_t>(r)][i];
        candidates.erase(candidates.begin() + static_cast<long>(best_pos));
    }
    return result;
}

// Where the playfield cannot give the picture its colours, a sprite can: for every band of the
// frame `first` (encoded without sprites) this picks the four windows with the most error, the 15
// colours of the band, and which sprite pixels replace the playfield. The result is a frame with only
// the sprite part set; sprite_pixels is a mask (1 = opaque, the encoder picks the value 1..15 when it dithers).
HiresFrame plan_sprites(const HiresFrame& first, const std::vector<OKLab>& labs, const std::vector<float>& importance,
                        const HiresEncoderOptions& options, const PerceptualWeights& pw) {
    const auto& lut = amiga_lab_lut();
    const int width = first.width, height = first.height;
    HiresFrame plan;
    plan.width = width;
    plan.height = height;
    plan.lace = options.lace;
    plan.sprite_band_lines = sprite_band_lines(options.lace);
    const int band_lines = plan.sprite_band_lines, step = options.lace ? 2 : 1;
    const int bands = height / band_lines;
    plan.sprite_bands.resize(static_cast<size_t>(bands));
    plan.sprite_pixels.assign(static_cast<size_t>(width) * height, 0);
    const int positions = (width - kSpriteWidth) / 2 + 1;  // window left edges 0, 2, 4, ...
    if (positions < 3 * 16 + 1) return plan;

    // The error the playfield leaves at each pixel: the distance to the nearest colour that is
    // available there (before dithering).
    std::vector<float> miss(static_cast<size_t>(width) * height, 0.f);
    for (int y = 0; y < height; ++y) {
        const HiresLine& line = first.lines[static_cast<size_t>(y)];
        std::array<OKLab, kPlanes3Values> lab4{};
        const int count = line.mode == HiresLineMode::Planes4 ? 16 : kPlanes3Values;
        for (int c = 0; c < count; ++c) lab4[static_cast<size_t>(c)] = lut[static_cast<size_t>(amiga_lut_index(line.colors[static_cast<size_t>(c)]))];
        std::array<int, kPlanes3Registers> value{};
        for (int r = 0; r < kPlanes3Registers; ++r) value[static_cast<size_t>(r)] = r;
        int slot = 0;
        for (int x = 0; x < width; ++x) {
            const OKLab& t = labs[static_cast<size_t>(y) * width + x];
            float m = std::numeric_limits<float>::max();
            if (line.mode == HiresLineMode::Planes4) {
                for (int c = 0; c < 16; ++c) m = std::min(m, weighted_distance2(t, lab4[static_cast<size_t>(c)], pw));
            } else {
                const int sl = std::min(planes3_slot_of(x, line.slot_offset), kPlanes3MaxSlot);
                while (slot < sl) {
                    ++slot;
                    if (line.reload[static_cast<size_t>(slot)]) value[line.reload[static_cast<size_t>(slot)]] = kPlanes3Registers - 1 + slot;
                }
                for (int r = 0; r < kPlanes3Registers; ++r) m = std::min(m, weighted_distance2(t, lab4[static_cast<size_t>(value[static_cast<size_t>(r)])], pw));
            }
            miss[static_cast<size_t>(y) * width + x] = m;
        }
    }

    struct Pair {
        int y, x;
        OKLab lab0, lab1, mid;
        float imp0, imp1;
        double playfield;  // the playfield's error on both pixels, weighted
        int window;
    };
    std::vector<double> colsum(static_cast<size_t>(width));
    std::vector<double> window_sum(static_cast<size_t>(positions));
    for (int k = 0; k < bands; ++k) {
        const int y0 = k * band_lines, y_end = y0 + band_lines - step;  // the lines the windows can cover
        std::fill(colsum.begin(), colsum.end(), 0.0);
        for (int y = y0; y < y_end; ++y)
            for (int x = 0; x < width; ++x) {
                const size_t p = static_cast<size_t>(y) * width + x;
                colsum[static_cast<size_t>(x)] += static_cast<double>(importance[p]) * miss[p];
            }
        double run = 0.0;
        for (int x = 0; x < kSpriteWidth; ++x) run += colsum[static_cast<size_t>(x)];
        for (int i = 0; i < positions; ++i) {
            window_sum[static_cast<size_t>(i)] = run;
            const int x = 2 * i;
            if (x + kSpriteWidth + 2 <= width) run += colsum[static_cast<size_t>(x + kSpriteWidth)] + colsum[static_cast<size_t>(x + kSpriteWidth + 1)] - colsum[static_cast<size_t>(x)] - colsum[static_cast<size_t>(x + 1)];
        }
        // Four windows that do not overlap (their left edges at least 16 positions apart), most error.
        const double kNone = -1e300;
        std::vector<std::array<double, kSpriteCount + 1>> best(static_cast<size_t>(positions) + 1);
        std::vector<std::array<bool, kSpriteCount + 1>> take(static_cast<size_t>(positions) + 1);
        for (auto& b : best) { b.fill(kNone); b[0] = 0.0; }
        for (auto& t : take) t.fill(false);
        for (int i = 0; i < positions; ++i)
            for (int j = 0; j <= kSpriteCount; ++j) {
                double keep = best[static_cast<size_t>(i)][static_cast<size_t>(j)];
                double use = kNone;
                if (j > 0) {
                    const int before = std::max(0, i - 15);
                    const double b = best[static_cast<size_t>(before)][static_cast<size_t>(j - 1)];
                    if (b > kNone) use = b + window_sum[static_cast<size_t>(i)];
                }
                if (use > keep) { best[static_cast<size_t>(i) + 1][static_cast<size_t>(j)] = use; take[static_cast<size_t>(i) + 1][static_cast<size_t>(j)] = true; }
                else best[static_cast<size_t>(i) + 1][static_cast<size_t>(j)] = keep;
            }
        SpriteBand& band = plan.sprite_bands[static_cast<size_t>(k)];
        {
            int i = positions - 1, j = kSpriteCount, n = 0;
            while (j > 0 && i >= 0) {
                if (take[static_cast<size_t>(i) + 1][static_cast<size_t>(j)]) {
                    band.x[static_cast<size_t>(n++)] = 2 * i;
                    --j;
                    i -= 16;
                } else {
                    --i;
                }
            }
        }

        // The pixel pairs the windows could show.
        std::vector<Pair> pairs;
        for (int s = 0; s < kSpriteCount; ++s) {
            if (band.x[static_cast<size_t>(s)] < 0) continue;
            for (int y = y0; y < y_end; ++y)
                for (int x = band.x[static_cast<size_t>(s)]; x < band.x[static_cast<size_t>(s)] + kSpriteWidth; x += 2) {
                    const size_t p = static_cast<size_t>(y) * width + x;
                    Pair pr;
                    pr.y = y; pr.x = x;
                    pr.lab0 = labs[p]; pr.lab1 = labs[p + 1];
                    pr.mid = (pr.lab0 + pr.lab1) * 0.5f;
                    pr.imp0 = importance[p]; pr.imp1 = importance[p + 1];
                    pr.playfield = static_cast<double>(pr.imp0) * miss[p] + static_cast<double>(pr.imp1) * miss[p + 1];
                    pr.window = s;
                    pairs.push_back(pr);
                }
        }
        if (pairs.empty()) continue;

        // The 15 colours: first where the playfield misses most, then fitted to the pairs that use them.
        std::vector<LinePoint> pts;
        pts.reserve(pairs.size());
        for (const Pair& pr : pairs) pts.push_back({pr.mid, static_cast<float>(pr.playfield) + 1e-4f * (pr.imp0 + pr.imp1)});
        std::vector<OKLab> centres(kSpriteColors);
        kmeans(pts, centres, 0, 8, pw);
        std::vector<bool> opaque(pairs.size(), false);
        auto assign = [&]() {
            std::array<OKLab, kSpriteColors> cl;
            for (int c = 0; c < kSpriteColors; ++c) cl[static_cast<size_t>(c)] = lut[static_cast<size_t>(amiga_lut_index(quantize_oklab_to_amiga(centres[static_cast<size_t>(c)], pw)))];
            for (size_t i = 0; i < pairs.size(); ++i) {
                float d = std::numeric_limits<float>::max();
                int bc = 0;
                for (int c = 0; c < kSpriteColors; ++c) {
                    const float v = weighted_distance2(pairs[i].mid, cl[static_cast<size_t>(c)], pw);
                    if (v < d) { d = v; bc = c; }
                }
                const double sprite_err = static_cast<double>(pairs[i].imp0) * weighted_distance2(pairs[i].lab0, cl[static_cast<size_t>(bc)], pw) +
                                          static_cast<double>(pairs[i].imp1) * weighted_distance2(pairs[i].lab1, cl[static_cast<size_t>(bc)], pw);
                opaque[i] = sprite_err < static_cast<double>(options.sprite_margin) * pairs[i].playfield;
            }
        };
        for (int round = 0; round < 3; ++round) {
            assign();
            pts.clear();
            for (size_t i = 0; i < pairs.size(); ++i)
                if (opaque[i]) pts.push_back({pairs[i].mid, pairs[i].imp0 + pairs[i].imp1});
            if (pts.empty()) break;
            kmeans(pts, centres, 0, 8, pw);
        }
        assign();
        for (int c = 0; c < kSpriteColors; ++c) band.colors[static_cast<size_t>(c) + 1] = quantize_oklab_to_amiga(centres[static_cast<size_t>(c)], pw);
        std::array<int, kSpriteCount> used{};
        for (size_t i = 0; i < pairs.size(); ++i) {
            if (!opaque[i]) continue;
            const size_t p = static_cast<size_t>(pairs[i].y) * width + pairs[i].x;
            plan.sprite_pixels[p] = plan.sprite_pixels[p + 1] = 1;
            ++used[static_cast<size_t>(pairs[i].window)];
        }
        for (int s = 0; s < kSpriteCount; ++s)
            if (used[static_cast<size_t>(s)] == 0) band.x[static_cast<size_t>(s)] = -1;
    }
    return plan;
}

}  // namespace

HiresFrame HiresEncoder::encode(const Image& image) const {
    const int width = image.width(), height = image.height();

    const std::vector<float> importance =
        options_.importance ? options_.importance->compute(image)
                            : std::vector<float>(static_cast<size_t>(width) * height, 1.0f);

    std::vector<OKLab> labs(static_cast<size_t>(width) * height);
    for (int y = 0; y < height; ++y)
        for (int x = 0; x < width; ++x)
            labs[static_cast<size_t>(y) * width + x] = srgb_to_oklab(image.at(x, y));

    // With common_background, register 0 is the same in every line (it is also the colour of the
    // border): the mean colour of the picture, which is a colour that is never far away. Without
    // it, the mean only seeds register 0 of the first line.
    const bool common = options_.common_background;
    const int first = common ? 1 : 0;
    OKLab mean{0.f, 0.f, 0.f};
    double wsum = 0.0;
    for (size_t i = 0; i < labs.size(); ++i) {
        mean = mean + labs[i] * importance[i];
        wsum += importance[i];
    }
    if (wsum > 0.0) mean = mean * static_cast<float>(1.0 / wsum);
    const AmigaColor mean_color = quantize_oklab_to_amiga(mean, options_.weights);

    const auto& lut = amiga_lab_lut();
    const PerceptualWeights& pw = options_.weights;
    const int radius = std::max(0, options_.window_radius);
    const float sigma = std::max(0.5f, radius / 2.0f);
    const int group = std::max(1, options_.line_group);
    const bool limited = options_.max_changes_per_line > 0;
    const bool planes3 = options_.allow_planes3 && common && group == 1;
    const bool sprites = planes3 && options_.allow_sprites && height >= sprite_band_lines(options_.lace) &&
                         width >= kSpriteCount * kSpriteWidth;
    const int field_step = options_.lace ? 2 : 1;

    // One pass over the picture. `sp` (may be null) has the sprite windows and the mask of the pixels they
    // cover; progress runs from p0 to p1.
    auto run_pass = [&](const HiresFrame* sp, float p0, float p1) -> HiresFrame {
        HiresFrame frame;
        frame.width = width;
        frame.height = height;
        frame.lines.resize(static_cast<size_t>(height));
        frame.pixels.assign(static_cast<size_t>(width) * height, 0);
        frame.common_background = common;
        frame.lace = options_.lace;
        if (common) frame.background = mean_color;
        if (sp) {
            frame.sprite_band_lines = sp->sprite_band_lines;
            frame.sprite_bands = sp->sprite_bands;
            frame.sprite_pixels.assign(static_cast<size_t>(width) * height, 0);
        }
        // The pixels a sprite hides count for nothing in the playfield.
        auto weight_of = [&](size_t p) { return (sp && sp->sprite_pixels[p]) ? 0.f : importance[p]; };

        std::array<OKLab, kRegisters> centers;
        centers[0] = lut[static_cast<size_t>(amiga_lut_index(mean_color))];

        diffuser_.begin(width, height);
        std::vector<LinePoint> points;
        points.reserve(static_cast<size_t>(width) * (2 * radius + group));
        std::array<AmigaColor, kRegisters> palette{};  // what is on screen, as the last group left it
        bool fitted_before = false;

        for (int y0 = 0; y0 < height; y0 += group) {
            const int y1 = std::min(height, y0 + group);  // this group is the lines y0 .. y1-1
            if (options_.progress && !options_.progress(p0 + (p1 - p0) * static_cast<float>(y0) / height)) throw OperationCancelled();
            const SpriteLine role = sp ? sprite_line_role(*sp, y0) : SpriteLine::None;

            std::array<AmigaColor, kRegisters> wanted{};
            const HiresLine* above = role == SpriteLine::Free ? &frame.lines[static_cast<size_t>(y0 - field_step)] : nullptr;
            if (above && above->mode == HiresLineMode::Planes4) {
                // No copper time for a register: the colours the line above in this field has.
                for (int c = 0; c < kRegisters; ++c) palette[static_cast<size_t>(c)] = above->colors[static_cast<size_t>(c)];
            } else if (above) {
                // A 3-bitplane line above: the same, with the colours it ended with and no reloads (below).
            } else {
                // 1. The group's colours, from the pixels of the lines around it.
                points.clear();
                for (int yy = std::max(0, y0 - radius); yy <= std::min(height - 1, y1 - 1 + radius); ++yy) {
                    const int away = yy < y0 ? y0 - yy : (yy > y1 - 1 ? yy - (y1 - 1) : 0);
                    const float row_weight = std::exp(-static_cast<float>(away * away) / (2.f * sigma * sigma));
                    for (int x = 0; x < width; ++x) {
                        const size_t p = static_cast<size_t>(yy) * width + x;
                        points.push_back({labs[p], row_weight * weight_of(p)});
                    }
                }
                fit_line_colors(points, centers, /*warm=*/fitted_before, pw, first);
                fitted_before = true;

                for (int c = 0; c < kRegisters; ++c)
                    wanted[static_cast<size_t>(c)] = (c == 0 && common) ? frame.background
                                                                         : quantize_oklab_to_amiga(centers[static_cast<size_t>(c)], pw);
                if (limited && y0 > 0) {
                    palette = limit_changes(points, palette, wanted, options_.max_changes_per_line, pw);
                    // the next group starts from the colours that are really on screen
                    for (int c = 0; c < kRegisters; ++c)
                        centers[static_cast<size_t>(c)] = lut[static_cast<size_t>(amiga_lut_index(palette[static_cast<size_t>(c)]))];
                } else {
                    palette = wanted;
                }
            }

            std::array<int, kRegisters> lut_index{};
            for (int c = 0; c < kRegisters; ++c) lut_index[static_cast<size_t>(c)] = amiga_lut_index(palette[static_cast<size_t>(c)]);

            // 1b. Hires multicolor: would a 3-bitplane line with reloads serve this line clearly better?
            // (Only lines of their own, never in a group: the group case is the PCHG one.)
            bool use3 = false;
            Planes3Plan plan3;
            if (above && above->mode == HiresLineMode::Planes3) {
                use3 = true;
                plan3.slot_offset = ((options_.lace ? y0 / 2 : y0) % 2 == 0) ? 2 : 18;
                const auto end = planes3_end_colors(*above);
                for (int v = 0; v < kPlanes3Values; ++v) plan3.values[static_cast<size_t>(v)] = v < kPlanes3Registers ? end[static_cast<size_t>(v)] : frame.background;
                for (int b = 0; b <= kPlanes3MaxSlot; ++b)
                    for (int r = 0; r < kPlanes3Registers; ++r) plan3.held[static_cast<size_t>(b)][static_cast<size_t>(r)] = static_cast<uint8_t>(r);
            } else if (planes3 && !above) {
                const int y = y0;
                const int off = ((options_.lace ? y / 2 : y) % 2 == 0) ? 2 : 18;
                std::vector<std::vector<LinePoint>> slots(static_cast<size_t>(kPlanes3MaxSlot) + 1);
                for (int yy = std::max(0, y - radius); yy <= std::min(height - 1, y + radius); ++yy) {
                    const float row_weight = std::exp(-static_cast<float>((yy - y) * (yy - y)) / (2.f * sigma * sigma));
                    for (int x = 0; x < width; ++x) {
                        const size_t p = static_cast<size_t>(yy) * width + x;
                        const int slot = std::min(planes3_slot_of(x, off), kPlanes3MaxSlot);
                        slots[static_cast<size_t>(slot)].push_back({labs[p], row_weight * weight_of(p)});
                    }
                }
                plan3 = plan_planes3(slots, frame.background, off, pw);
                // The error of the line's own pixels with the nearest colour that is available at each of them.
                double err4 = 0.0, err3 = 0.0;
                for (int x = 0; x < width; ++x) {
                    const size_t p = static_cast<size_t>(y) * width + x;
                    float m4 = std::numeric_limits<float>::max(), m3 = m4;
                    for (int c = 0; c < kRegisters; ++c)
                        m4 = std::min(m4, weighted_distance2(labs[p], lut[static_cast<size_t>(lut_index[static_cast<size_t>(c)])], pw));
                    const int slot = std::min(planes3_slot_of(x, off), kPlanes3MaxSlot);
                    for (int r = 0; r < kPlanes3Registers; ++r) {
                        const AmigaColor& col = plan3.values[plan3.held[static_cast<size_t>(slot)][static_cast<size_t>(r)]];
                        m3 = std::min(m3, weighted_distance2(labs[p], lut[static_cast<size_t>(amiga_lut_index(col))], pw));
                    }
                    err4 += static_cast<double>(weight_of(p)) * m4;
                    err3 += static_cast<double>(weight_of(p)) * m3;
                }
                // The line two lines down (in this field) may be a line without sprites, which can only keep
                // what this line ends with: count what that costs in either mode.
                if (sp && y + field_step < height && sprite_line_role(*sp, y + field_step) == SpriteLine::Free) {
                    const int yf = y + field_step;
                    for (int x = 0; x < width; ++x) {
                        const size_t p = static_cast<size_t>(yf) * width + x;
                        if (weight_of(p) == 0.f) continue;
                        float m4 = std::numeric_limits<float>::max(), m3 = m4;
                        for (int c = 0; c < kRegisters; ++c)
                            m4 = std::min(m4, weighted_distance2(labs[p], lut[static_cast<size_t>(lut_index[static_cast<size_t>(c)])], pw));
                        for (int r = 0; r < kPlanes3Registers; ++r) {
                            const AmigaColor& col = plan3.values[plan3.held[static_cast<size_t>(kPlanes3MaxSlot)][static_cast<size_t>(r)]];
                            m3 = std::min(m3, weighted_distance2(labs[p], lut[static_cast<size_t>(amiga_lut_index(col))], pw));
                        }
                        err4 += static_cast<double>(weight_of(p)) * m4;
                        err3 += static_cast<double>(weight_of(p)) * m3;
                    }
                }
                use3 = err3 < static_cast<double>(options_.planes3_margin) * err4;
            }

            // 2. The group's pixels, dithered among the colours the line has.
            auto clamp_feedback = [](OKLab err) {
                const float len = std::sqrt(err.L * err.L + err.a * err.a + err.b * err.b);
                return len > kMaxFeedback ? err * (kMaxFeedback / len) : err;
            };
            // Two pixels that a sprite covers: one of its 15 colours for both (a sprite pixel is two HiRes pixels).
            auto sprite_pair = [&](int y, int x) {
                const SpriteBand& band = frame.sprite_bands[static_cast<size_t>(y / frame.sprite_band_lines)];
                const size_t p = static_cast<size_t>(y) * width + x;
                const OKLab biased0 = diffuser_.adjust_target(x, y, labs[p]);
                const OKLab mid = (biased0 + labs[p + 1]) * 0.5f;
                int best = 1;
                float best_d = std::numeric_limits<float>::max();
                for (int v = 1; v <= kSpriteColors; ++v) {
                    const float d = weighted_distance2(mid, lut[static_cast<size_t>(amiga_lut_index(band.colors[static_cast<size_t>(v)]))], pw);
                    if (d < best_d) { best_d = d; best = v; }
                }
                const OKLab chosen = lut[static_cast<size_t>(amiga_lut_index(band.colors[static_cast<size_t>(best)]))];
                frame.sprite_pixels[p] = frame.sprite_pixels[p + 1] = static_cast<uint8_t>(best);
                diffuser_.feedback(x, y, clamp_feedback(biased0 - chosen));
                const OKLab biased1 = diffuser_.adjust_target(x + 1, y, labs[p + 1]);
                diffuser_.feedback(x + 1, y, clamp_feedback(biased1 - chosen));
            };
            for (int y = y0; y < y1; ++y) {
                HiresLine& line = frame.lines[static_cast<size_t>(y)];
                diffuser_.begin_row(y);
                if (use3) {
                    line.mode = HiresLineMode::Planes3;
                    line.slot_offset = plan3.slot_offset;
                    line.reload = plan3.reload;
                    for (int v = 0; v < kPlanes3Values; ++v) line.colors[static_cast<size_t>(v)] = plan3.values[static_cast<size_t>(v)];
                    for (int x = 0; x < width; ++x) {
                        if (sp && sp->sprite_pixels[static_cast<size_t>(y) * width + x]) { sprite_pair(y, x); ++x; continue; }
                        const OKLab target = labs[static_cast<size_t>(y) * width + x];
                        const OKLab biased = diffuser_.adjust_target(x, y, target);
                        const int slot = std::min(planes3_slot_of(x, plan3.slot_offset), kPlanes3MaxSlot);
                        // The pixel at the start of a slot never uses the register that is reloaded there.
                        const int blocked = (slot > 0 && x == planes3_slot_start(slot, plan3.slot_offset))
                                                ? plan3.reload[static_cast<size_t>(slot)] : 0;
                        int best_value = 0;
                        float best_d = std::numeric_limits<float>::max();
                        for (int r = 0; r < kPlanes3Registers; ++r) {
                            if (r == blocked && blocked != 0) continue;
                            const int value = plan3.held[static_cast<size_t>(slot)][static_cast<size_t>(r)];
                            const float d = weighted_distance2(biased, lut[static_cast<size_t>(amiga_lut_index(plan3.values[static_cast<size_t>(value)]))], pw);
                            if (d < best_d) { best_d = d; best_value = value; }
                        }
                        frame.pixels[static_cast<size_t>(y) * width + x] = static_cast<uint8_t>(best_value);
                        diffuser_.feedback(x, y, clamp_feedback(biased - lut[static_cast<size_t>(amiga_lut_index(plan3.values[static_cast<size_t>(best_value)]))]));
                    }
                    continue;
                }
                line.mode = HiresLineMode::Planes4;
                for (int c = 0; c < kRegisters; ++c) line.colors[static_cast<size_t>(c)] = palette[static_cast<size_t>(c)];
                for (int x = 0; x < width; ++x) {
                    if (sp && sp->sprite_pixels[static_cast<size_t>(y) * width + x]) { sprite_pair(y, x); ++x; continue; }
                    const OKLab target = labs[static_cast<size_t>(y) * width + x];
                    const OKLab biased = diffuser_.adjust_target(x, y, target);
                    int best = 0;
                    float best_d = std::numeric_limits<float>::max();
                    for (int c = 0; c < kRegisters; ++c) {
                        const float d = weighted_distance2(biased, lut[static_cast<size_t>(lut_index[static_cast<size_t>(c)])], pw);
                        if (d < best_d) { best_d = d; best = c; }
                    }
                    frame.pixels[static_cast<size_t>(y) * width + x] = static_cast<uint8_t>(best);
                    diffuser_.feedback(x, y, clamp_feedback(biased - lut[static_cast<size_t>(lut_index[static_cast<size_t>(best)])]));
                }
            }
        }
        return frame;
    };

    const bool optimize = options_.optimize_passes > 0;
    const float encode_end = optimize ? 0.6f : 1.f;
    HiresFrame result;
    if (!sprites) {
        result = run_pass(nullptr, 0.f, encode_end);
    } else {
        const HiresFrame without = run_pass(nullptr, 0.f, encode_end * 0.45f);
        const HiresFrame plan = plan_sprites(without, labs, importance, options_, pw);
        result = run_pass(&plan, encode_end * 0.5f, encode_end);
    }
    if (optimize) {
        HiresOptimizerOptions oo;
        oo.passes = options_.optimize_passes;
        oo.sigma_x = options_.optimize_sigma;
        // Without interlace a pixel is twice as tall as it is wide.
        oo.sigma_y = options_.lace ? options_.optimize_sigma : options_.optimize_sigma * 0.5f;
        oo.detail = options_.optimize_detail;
        oo.refine_colors = !limited && group == 1;
        oo.weights = pw;
        if (options_.progress) oo.progress = [&](float t) { return options_.progress(encode_end + (1.f - encode_end) * t); };
        optimize_hires(result, labs, importance, oo);
    }
    return result;
}

}  // namespace aic
