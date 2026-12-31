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

    diffuser_.begin(width, height);
    std::vector<LinePoint> points;
    points.reserve(static_cast<size_t>(width) * (2 * radius + 1));

    for (int y = 0; y < height; ++y) {
        if (options_.progress && !options_.progress(static_cast<float>(y) / height)) throw OperationCancelled();

        // 1. The line's colours, from the pixels of the lines around it.
        points.clear();
        for (int yy = std::max(0, y - radius); yy <= std::min(height - 1, y + radius); ++yy) {
            const float row_weight = std::exp(-static_cast<float>((yy - y) * (yy - y)) / (2.f * sigma * sigma));
            for (int x = 0; x < width; ++x) {
                const size_t p = static_cast<size_t>(yy) * width + x;
                points.push_back({labs[p], row_weight * importance[p]});
            }
        }
        fit_line_colors(points, centers, /*warm=*/y > 0, pw, first);

        HiresLine& line = frame.lines[static_cast<size_t>(y)];
        line.mode = HiresLineMode::Planes4;
        std::array<int, kRegisters> lut_index{};
        if (common) {
            line.colors[0] = frame.background;
            lut_index[0] = amiga_lut_index(frame.background);
        }
        for (int c = first; c < kRegisters; ++c) {
            line.colors[static_cast<size_t>(c)] = quantize_oklab_to_amiga(centers[static_cast<size_t>(c)], pw);
            lut_index[static_cast<size_t>(c)] = amiga_lut_index(line.colors[static_cast<size_t>(c)]);
        }

        // 2. The line's pixels, dithered among its 16 colours.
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
    return frame;
}

}  // namespace aic
