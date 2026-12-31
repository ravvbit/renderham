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

        // 2. The group's pixels, dithered among its 16 colours.
        for (int y = y0; y < y1; ++y) {
            HiresLine& line = frame.lines[static_cast<size_t>(y)];
            line.mode = HiresLineMode::Planes4;
            for (int c = 0; c < kRegisters; ++c) line.colors[static_cast<size_t>(c)] = palette[static_cast<size_t>(c)];

            diffuser_.begin_row(y);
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
