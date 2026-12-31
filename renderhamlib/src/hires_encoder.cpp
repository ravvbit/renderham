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

}  // namespace

HiresFrame HiresEncoder::encode(const Image& image) const {
    HiresFrame frame;
    frame.width = image.width();
    frame.height = image.height();
    const int width = frame.width, height = frame.height;
    frame.lines.resize(static_cast<size_t>(height));
    frame.pixels.assign(static_cast<size_t>(width) * height, 0);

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
    frame.common_background = common;
    OKLab mean{0.f, 0.f, 0.f};
    double wsum = 0.0;
    for (size_t i = 0; i < labs.size(); ++i) {
        mean = mean + labs[i] * importance[i];
        wsum += importance[i];
    }
    if (wsum > 0.0) mean = mean * static_cast<float>(1.0 / wsum);
    const AmigaColor mean_color = quantize_oklab_to_amiga(mean, options_.weights);
    if (common) frame.background = mean_color;

    const auto& lut = amiga_lab_lut();
    const PerceptualWeights& pw = options_.weights;
    const int radius = std::max(0, options_.window_radius);
    const float sigma = std::max(0.5f, radius / 2.0f);

    std::array<OKLab, kRegisters> centers;
    centers[0] = lut[static_cast<size_t>(amiga_lut_index(mean_color))];

    const int group = std::max(1, options_.line_group);
    const bool limited = options_.max_changes_per_line > 0;
    const bool planes3 = options_.allow_planes3 && common && group == 1;
    diffuser_.begin(width, height);
    std::vector<LinePoint> points;
    points.reserve(static_cast<size_t>(width) * (2 * radius + group));
    std::array<AmigaColor, kRegisters> palette{};  // what is on screen, as the last group left it

    for (int y0 = 0; y0 < height; y0 += group) {
        const int y1 = std::min(height, y0 + group);  // this group is the lines y0 .. y1-1
        if (options_.progress && !options_.progress(static_cast<float>(y0) / height)) throw OperationCancelled();

        // 1. The group's colours, from the pixels of the lines around it.
        points.clear();
        for (int yy = std::max(0, y0 - radius); yy <= std::min(height - 1, y1 - 1 + radius); ++yy) {
            const int away = yy < y0 ? y0 - yy : (yy > y1 - 1 ? yy - (y1 - 1) : 0);
            const float row_weight = std::exp(-static_cast<float>(away * away) / (2.f * sigma * sigma));
            for (int x = 0; x < width; ++x) {
                const size_t p = static_cast<size_t>(yy) * width + x;
                points.push_back({labs[p], row_weight * importance[p]});
            }
        }
        fit_line_colors(points, centers, /*warm=*/y0 > 0, pw, first);

        std::array<AmigaColor, kRegisters> wanted{};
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

        std::array<int, kRegisters> lut_index{};
        for (int c = 0; c < kRegisters; ++c) lut_index[static_cast<size_t>(c)] = amiga_lut_index(palette[static_cast<size_t>(c)]);

        // 1b. Hires multicolor: would a 3-bitplane line with reloads serve this line clearly better?
        // (Only lines of their own, never in a group: the group case is the PCHG one.)
        bool use3 = false;
        Planes3Plan plan3;
        if (planes3) {
            const int y = y0;
            const int off = ((options_.lace ? y / 2 : y) % 2 == 0) ? 2 : 18;
            std::vector<std::vector<LinePoint>> slots(static_cast<size_t>(kPlanes3MaxSlot) + 1);
            for (int yy = std::max(0, y - radius); yy <= std::min(height - 1, y + radius); ++yy) {
                const float row_weight = std::exp(-static_cast<float>((yy - y) * (yy - y)) / (2.f * sigma * sigma));
                for (int x = 0; x < width; ++x) {
                    const size_t p = static_cast<size_t>(yy) * width + x;
                    const int slot = std::min(planes3_slot_of(x, off), kPlanes3MaxSlot);
                    slots[static_cast<size_t>(slot)].push_back({labs[p], row_weight * importance[p]});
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
                err4 += static_cast<double>(importance[p]) * m4;
                err3 += static_cast<double>(importance[p]) * m3;
            }
            use3 = err3 < static_cast<double>(options_.planes3_margin) * err4;
        }

        // 2. The group's pixels, dithered among the colours the line has.
        for (int y = y0; y < y1; ++y) {
            HiresLine& line = frame.lines[static_cast<size_t>(y)];
            diffuser_.begin_row(y);
            if (use3) {
                line.mode = HiresLineMode::Planes3;
                line.slot_offset = plan3.slot_offset;
                line.reload = plan3.reload;
                for (int v = 0; v < kPlanes3Values; ++v) line.colors[static_cast<size_t>(v)] = plan3.values[static_cast<size_t>(v)];
                for (int x = 0; x < width; ++x) {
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
                    OKLab err = biased - lut[static_cast<size_t>(amiga_lut_index(plan3.values[static_cast<size_t>(best_value)]))];
                    const float len = std::sqrt(err.L * err.L + err.a * err.a + err.b * err.b);
                    if (len > kMaxFeedback) err = err * (kMaxFeedback / len);
                    diffuser_.feedback(x, y, err);
                }
                continue;
            }
            line.mode = HiresLineMode::Planes4;
            for (int c = 0; c < kRegisters; ++c) line.colors[static_cast<size_t>(c)] = palette[static_cast<size_t>(c)];
            for (int x = 0; x < width; ++x) {
                const OKLab target = labs[static_cast<size_t>(y) * width + x];
                const OKLab biased = diffuser_.adjust_target(x, y, target);
                int best = 0;
                float best_d = std::numeric_limits<float>::max();
                for (int c = 0; c < kRegisters; ++c) {
                    const float d = weighted_distance2(biased, lut[static_cast<size_t>(lut_index[static_cast<size_t>(c)])], pw);
                    if (d < best_d) { best_d = d; best = c; }
                }
                frame.pixels[static_cast<size_t>(y) * width + x] = static_cast<uint8_t>(best);
                OKLab err = biased - lut[static_cast<size_t>(lut_index[static_cast<size_t>(best)])];
                const float len = std::sqrt(err.L * err.L + err.a * err.a + err.b * err.b);
                if (len > kMaxFeedback) err = err * (kMaxFeedback / len);
                diffuser_.feedback(x, y, err);
            }
        }
    }
    return frame;
}

}  // namespace aic
