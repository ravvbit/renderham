// SPDX-License-Identifier: MIT
// Copyright (c) 2026 rawbit (@ravvbit). AI-generated with Claude (Anthropic) under human direction; see README.md.
#include "aic/hires_optimizer.hpp"

#include <algorithm>
#include <array>
#include <cmath>
#include <cstdint>
#include <random>

#include "aic/ham6_encoder.hpp"  // OperationCancelled
#include "aic/palette.hpp"

namespace aic {
namespace {

struct V3 {
    float a = 0.f, b = 0.f, c = 0.f;
};
inline V3 operator+(V3 u, V3 v) { return {u.a + v.a, u.b + v.b, u.c + v.c}; }
inline V3 operator-(V3 u, V3 v) { return {u.a - v.a, u.b - v.b, u.c - v.c}; }
inline V3 operator*(V3 u, float s) { return {u.a * s, u.b * s, u.c * s}; }
inline float dot(V3 u, V3 v) { return u.a * v.a + u.b * v.b + u.c * v.c; }
inline float norm2(V3 u) { return dot(u, u); }

constexpr float kEps = 1e-7f;  // a step must lower J by more than this

// The value (index into HiresLine::colors) that register r of a 3-bitplane line holds at its end.
int end_value(const HiresLine& line, int r) {
    if (r == 0) return 0;  // register 0 is never reloaded (reload[b] == 0 means "this slot does nothing")
    for (int b = kPlanes3MaxSlot; b >= 1; --b)
        if (line.reload[static_cast<size_t>(b)] == r) return kPlanes3Registers - 1 + b;
    return r;
}

class Optimizer {
public:
    Optimizer(HiresFrame& frame, const std::vector<OKLab>& targets, const std::vector<float>& importance,
              const HiresOptimizerOptions& options)
        : f_(frame), opt_(options), w_(frame.width), h_(frame.height), chroma_(std::sqrt(std::max(0.f, options.weights.chroma))) {
        const size_t n = static_cast<size_t>(w_) * h_;
        lambda_ = std::max(0.f, options.detail);
        step_ = f_.lace ? 2 : 1;
        const auto& lut = amiga_lab_lut();
        lut_vec_.resize(lut.size());
        for (size_t i = 0; i < lut.size(); ++i) lut_vec_[i] = vec(lut[i]);
        // importance: mean 1, so that `detail` means the same for every picture
        double mean = 0.0;
        for (float v : importance) mean += v;
        mean = importance.empty() ? 1.0 : mean / static_cast<double>(importance.size());
        scale_.resize(n);
        target_.resize(n);
        for (size_t i = 0; i < n; ++i) {
            scale_[i] = mean > 0.0 ? std::sqrt(std::max(0.f, importance[i]) / static_cast<float>(mean)) : 1.f;
            target_[i] = vec(targets[i]);
        }
        make_kernels();
        // line tables
        line_vec_.resize(static_cast<size_t>(h_));
        p3_.resize(static_cast<size_t>(h_));
        for (int y = 0; y < h_; ++y) refresh_line(y);
        sprite_vec_.resize(f_.sprite_bands.size());
        for (size_t k = 0; k < f_.sprite_bands.size(); ++k) refresh_sprite_band(static_cast<int>(k));
        // sprite windows: which pixels belong to a pair that may be a sprite pixel
        window_.assign(n, 0);
        for (int y = 0; y < h_; ++y) {
            if (sprite_line_role(f_, y) != SpriteLine::Covered) continue;
            const SpriteBand& band = f_.sprite_bands[static_cast<size_t>(y / f_.sprite_band_lines)];
            for (int s = 0; s < kSpriteCount; ++s) {
                const int x0 = band.x[static_cast<size_t>(s)];
                if (x0 < 0) continue;
                for (int x = x0; x < x0 + kSpriteWidth; ++x) window_[static_cast<size_t>(y) * w_ + x] = 1;
            }
        }
        // what the frame shows now, and the errors
        cur_.resize(n);
        e_.resize(n);
        c_.resize(n);
        for (int y = 0; y < h_; ++y)
            for (int x = 0; x < w_; ++x) {
                const size_t p = static_cast<size_t>(y) * w_ + x;
                cur_[p] = lut_vec_[static_cast<size_t>(amiga_lut_index(hires_pixel_color(f_, x, y)))];
                e_[p] = (cur_[p] - target_[p]) * scale_[p];
            }
        convolve();
    }

    // J, the quantity that is minimised.
    double objective() const {
        double j = 0.0;
        for (size_t p = 0; p < e_.size(); ++p) j += static_cast<double>(dot(e_[p], c_[p])) + static_cast<double>(lambda_) * norm2(e_[p]);
        return j;
    }

    void run() {
        build_sites();
        const int passes = std::max(0, opt_.passes);
        for (int pass = 0; pass < passes; ++pass) {
            if (opt_.progress && !opt_.progress(static_cast<float>(pass) / passes)) throw OperationCancelled();
            sweep(static_cast<uint32_t>(pass));
            if (opt_.refine_colors) refine_colors();
        }
        if (opt_.progress) opt_.progress(1.f);
    }

private:
    HiresFrame& f_;
    const HiresOptimizerOptions& opt_;
    int w_, h_;
    float chroma_;
    float lambda_ = 0.1f;
    int step_ = 1;

    std::vector<V3> lut_vec_, target_, e_, c_, cur_;
    std::vector<float> scale_;
    std::vector<uint8_t> window_;
    std::vector<std::array<V3, 32>> line_vec_;
    std::vector<std::array<V3, 16>> sprite_vec_;
    struct P3Info {
        std::array<std::array<uint8_t, kPlanes3Registers>, kPlanes3MaxSlot + 1> held{};
    };
    std::vector<P3Info> p3_;
    std::vector<int32_t> sites_;  // pixel index; with kPair set: the pair that starts there

    static constexpr int32_t kPair = 1 << 30;

    // kernels of A = G * G (a Gaussian with sigma*sqrt(2)), scaled so that A(0, 0) = 1
    int rx_ = 0, ry_ = 0;
    std::vector<float> kx_, ky_;

    V3 vec(const OKLab& l) const { return {l.L, l.a * chroma_, l.b * chroma_}; }

    static void gaussian_a(float sigma, int& radius, std::vector<float>& k) {
        if (sigma <= 1e-3f) {
            radius = 0;
            k.assign(1, 1.f);
            return;
        }
        const float sa = sigma * 1.41421356f;
        radius = static_cast<int>(std::ceil(2.5f * sa));
        k.resize(static_cast<size_t>(2 * radius + 1));
        for (int d = -radius; d <= radius; ++d) k[static_cast<size_t>(d + radius)] = std::exp(-static_cast<float>(d * d) / (2.f * sa * sa));
    }
    void make_kernels() {
        gaussian_a(opt_.sigma_x, rx_, kx_);
        gaussian_a(opt_.sigma_y, ry_, ky_);
    }

    // c = A * e, with the picture's edge cutting the kernel off (the same rule `apply` follows)
    void convolve() {
        std::vector<V3> t(e_.size());
        for (int y = 0; y < h_; ++y)
            for (int x = 0; x < w_; ++x) {
                V3 acc;
                for (int d = std::max(-rx_, -x); d <= std::min(rx_, w_ - 1 - x); ++d)
                    acc = acc + e_[static_cast<size_t>(y) * w_ + x + d] * kx_[static_cast<size_t>(d + rx_)];
                t[static_cast<size_t>(y) * w_ + x] = acc;
            }
        for (int y = 0; y < h_; ++y)
            for (int x = 0; x < w_; ++x) {
                V3 acc;
                for (int d = std::max(-ry_, -y); d <= std::min(ry_, h_ - 1 - y); ++d)
                    acc = acc + t[static_cast<size_t>(y + d) * w_ + x] * ky_[static_cast<size_t>(d + ry_)];
                c_[static_cast<size_t>(y) * w_ + x] = acc;
            }
    }

    // pixel p changes its colour by d (already times its importance)
    void apply(int x, int y, V3 d) {
        e_[static_cast<size_t>(y) * w_ + x] = e_[static_cast<size_t>(y) * w_ + x] + d;
        for (int dy = std::max(-ry_, -y); dy <= std::min(ry_, h_ - 1 - y); ++dy) {
            const float fy = ky_[static_cast<size_t>(dy + ry_)];
            V3* row = &c_[static_cast<size_t>(y + dy) * w_];
            for (int dx = std::max(-rx_, -x); dx <= std::min(rx_, w_ - 1 - x); ++dx)
                row[x + dx] = row[x + dx] + d * (fy * kx_[static_cast<size_t>(dx + rx_)]);
        }
    }

    void refresh_line(int y) {
        const HiresLine& line = f_.lines[static_cast<size_t>(y)];
        for (int v = 0; v < 32; ++v) line_vec_[static_cast<size_t>(y)][static_cast<size_t>(v)] = lut_vec_[static_cast<size_t>(amiga_lut_index(line.colors[static_cast<size_t>(v)]))];
        if (line.mode == HiresLineMode::Planes3) {
            P3Info& info = p3_[static_cast<size_t>(y)];
            for (int r = 0; r < kPlanes3Registers; ++r) info.held[0][static_cast<size_t>(r)] = static_cast<uint8_t>(r);
            for (int b = 1; b <= kPlanes3MaxSlot; ++b) {
                info.held[static_cast<size_t>(b)] = info.held[static_cast<size_t>(b - 1)];
                const int r = line.reload[static_cast<size_t>(b)];
                if (r != 0) info.held[static_cast<size_t>(b)][static_cast<size_t>(r & 7)] = static_cast<uint8_t>(kPlanes3Registers - 1 + b);
            }
        }
    }
    void refresh_sprite_band(int k) {
        for (int v = 0; v < 16; ++v)
            sprite_vec_[static_cast<size_t>(k)][static_cast<size_t>(v)] =
                lut_vec_[static_cast<size_t>(amiga_lut_index(f_.sprite_bands[static_cast<size_t>(k)].colors[static_cast<size_t>(v)]))];
    }

    // The values (indices into the line's colours) that pixel x of line y can show; returns how many.
    int avail(int y, int x, uint8_t* out) const {
        const HiresLine& line = f_.lines[static_cast<size_t>(y)];
        if (line.mode == HiresLineMode::Planes4) {
            for (int i = 0; i < 16; ++i) out[i] = static_cast<uint8_t>(i);
            return 16;
        }
        const int slot = std::min(planes3_slot_of(x, line.slot_offset), kPlanes3MaxSlot);
        const int blocked = (slot > 0 && x == planes3_slot_start(slot, line.slot_offset)) ? line.reload[static_cast<size_t>(slot)] : 0;
        int n = 0;
        for (int r = 0; r < kPlanes3Registers; ++r) {
            if (r == blocked && blocked != 0) continue;
            out[n++] = p3_[static_cast<size_t>(y)].held[static_cast<size_t>(slot)][static_cast<size_t>(r)];
        }
        return n;
    }

    void build_sites() {
        sites_.clear();
        for (int y = 0; y < h_; ++y)
            for (int x = 0; x < w_; ++x) {
                const size_t p = static_cast<size_t>(y) * w_ + x;
                if (window_[p]) {
                    if (x % 2 == 0) sites_.push_back(static_cast<int32_t>(p) | kPair);
                } else {
                    sites_.push_back(static_cast<int32_t>(p));
                }
            }
    }

    void sweep(uint32_t pass) {
        std::mt19937 rng(0x5eed1234u + pass * 7919u);
        for (size_t i = sites_.size(); i > 1; --i) std::swap(sites_[i - 1], sites_[rng() % i]);
        for (int32_t site : sites_) {
            const int p = site & ~kPair;
            if (site & kPair) try_pair(p % w_, p / w_);
            else try_single(p % w_, p / w_);
        }
    }

    void try_single(int x, int y) {
        const size_t p = static_cast<size_t>(y) * w_ + x;
        uint8_t cand[16];
        const int n = avail(y, x, cand);
        const std::array<V3, 32>& lv = line_vec_[static_cast<size_t>(y)];
        const int cur_id = f_.pixels[p];
        const V3 base = c_[p] + e_[p] * lambda_;
        const float s = scale_[p];
        float best = -kEps;
        int best_id = cur_id;
        V3 best_d;
        for (int k = 0; k < n; ++k) {
            const int id = cand[k];
            if (id == cur_id) continue;
            const V3 d = (lv[static_cast<size_t>(id)] - cur_[p]) * s;
            const float dj = 2.f * dot(d, base) + (1.f + lambda_) * norm2(d);
            if (dj < best) { best = dj; best_id = id; best_d = d; }
        }
        if (best_id == cur_id) return;
        f_.pixels[p] = static_cast<uint8_t>(best_id);
        cur_[p] = lv[static_cast<size_t>(best_id)];
        apply(x, y, best_d);
    }

    // Two pixels of a sprite window: a sprite colour for both, or two colours of the playfield.
    void try_pair(int x, int y) {
        const size_t p0 = static_cast<size_t>(y) * w_ + x, p1 = p0 + 1;
        const std::array<V3, 32>& lv = line_vec_[static_cast<size_t>(y)];
        const std::array<V3, 16>& sv = sprite_vec_[static_cast<size_t>(y / f_.sprite_band_lines)];
        const V3 base0 = c_[p0] + e_[p0] * lambda_, base1 = c_[p1] + e_[p1] * lambda_;
        const float s0 = scale_[p0], s1 = scale_[p1];
        const float cross = 2.f * kx_[static_cast<size_t>(std::min(1, rx_) + rx_)] * ky_[static_cast<size_t>(ry_)] * (rx_ >= 1 ? 1.f : 0.f);
        const int cur_sprite = f_.sprite_pixels[p0];
        const int cur0 = f_.pixels[p0], cur1 = f_.pixels[p1];
        float best = -kEps;
        int best_sprite = cur_sprite, best0 = cur0, best1 = cur1;
        V3 bd0, bd1, bn0, bn1;
        auto consider = [&](int sprite, int id0, int id1, V3 n0, V3 n1) {
            const V3 d0 = (n0 - cur_[p0]) * s0, d1 = (n1 - cur_[p1]) * s1;
            const float dj = 2.f * (dot(d0, base0) + dot(d1, base1)) + (1.f + lambda_) * (norm2(d0) + norm2(d1)) + cross * dot(d0, d1);
            if (dj < best) { best = dj; best_sprite = sprite; best0 = id0; best1 = id1; bd0 = d0; bd1 = d1; bn0 = n0; bn1 = n1; }
        };
        for (int v = 1; v <= kSpriteColors; ++v)
            if (v != cur_sprite) consider(v, 0, 0, sv[static_cast<size_t>(v)], sv[static_cast<size_t>(v)]);
        uint8_t ca[16], cb[16];
        const int na = avail(y, x, ca), nb = avail(y, x + 1, cb);
        for (int i = 0; i < na; ++i)
            for (int j = 0; j < nb; ++j) {
                if (cur_sprite == 0 && ca[i] == cur0 && cb[j] == cur1) continue;
                consider(0, ca[i], cb[j], lv[ca[i]], lv[cb[j]]);
            }
        if (best >= -kEps) return;
        f_.sprite_pixels[p0] = f_.sprite_pixels[p1] = static_cast<uint8_t>(best_sprite);
        f_.pixels[p0] = static_cast<uint8_t>(best0);
        f_.pixels[p1] = static_cast<uint8_t>(best1);
        cur_[p0] = bn0;
        cur_[p1] = bn1;
        apply(x, y, bd0);
        apply(x + 1, y, bd1);
    }

    // ---- colours ----

    // The colour slot a pixel's colour belongs to: a line copies the colours of the line above it in its field
    // if it is a free line.
    int slot_key(int x, int y, int* line_out) const {
        const size_t p = static_cast<size_t>(y) * w_ + x;
        if (!f_.sprite_pixels.empty() && f_.sprite_pixels[p] != 0)
            return h_ * 32 + (y / f_.sprite_band_lines) * 16 + f_.sprite_pixels[p];
        int ys = y, v = f_.pixels[p];
        if (sprite_line_role(f_, y) == SpriteLine::Free) {
            ys = y - step_;
            if (f_.lines[static_cast<size_t>(y)].mode == HiresLineMode::Planes3) v = end_value(f_.lines[static_cast<size_t>(ys)], v);
        }
        *line_out = ys;
        return ys * 32 + v;
    }

    void set_line_color(int ys, int v, const AmigaColor& color) {
        f_.lines[static_cast<size_t>(ys)].colors[static_cast<size_t>(v)] = color;
        refresh_line(ys);
        const int yf = ys + step_;
        if (yf < h_ && sprite_line_role(f_, yf) == SpriteLine::Free) {
            HiresLine& free_line = f_.lines[static_cast<size_t>(yf)];
            if (free_line.mode == HiresLineMode::Planes4) {
                if (v < 16) free_line.colors[static_cast<size_t>(v)] = color;
            } else {
                for (int r = 0; r < kPlanes3Registers; ++r)
                    if (end_value(f_.lines[static_cast<size_t>(ys)], r) == v) free_line.colors[static_cast<size_t>(r)] = color;
            }
            refresh_line(yf);
        }
    }

    void refine_colors() {
        const int sprite_keys = static_cast<int>(f_.sprite_bands.size()) * 16;
        const int nkeys = h_ * 32 + sprite_keys;
        std::vector<int> start(static_cast<size_t>(nkeys) + 1, 0);
        std::vector<int32_t> key_of(e_.size());
        for (int y = 0; y < h_; ++y)
            for (int x = 0; x < w_; ++x) {
                int ys = 0;
                const int key = slot_key(x, y, &ys);
                key_of[static_cast<size_t>(y) * w_ + x] = key;
                ++start[static_cast<size_t>(key) + 1];
            }
        for (int k = 0; k < nkeys; ++k) start[static_cast<size_t>(k) + 1] += start[static_cast<size_t>(k)];
        std::vector<int32_t> member(e_.size());
        std::vector<int> fill(start.begin(), start.end() - 1);
        for (size_t p = 0; p < e_.size(); ++p) member[static_cast<size_t>(fill[static_cast<size_t>(key_of[p])]++)] = static_cast<int32_t>(p);

        for (int key = 0; key < nkeys; ++key) {
            const int a = start[static_cast<size_t>(key)], b = start[static_cast<size_t>(key) + 1];
            if (a == b) continue;
            const bool sprite = key >= h_ * 32;
            int line = 0, value = 0, band = 0;
            V3 cur_color;
            if (sprite) {
                const int s = key - h_ * 32;
                band = s / 16;
                value = s % 16;
                if (value == 0) continue;
                cur_color = sprite_vec_[static_cast<size_t>(band)][static_cast<size_t>(value)];
            } else {
                line = key / 32;
                value = key % 32;
                if (f_.common_background && value == 0) continue;
                cur_color = line_vec_[static_cast<size_t>(line)][static_cast<size_t>(value)];
            }
            // g: the slope of J in the colour, H: its curvature
            V3 g;
            double sum_s2 = 0.0, cross = 0.0;
            for (int i = a; i < b; ++i) {
                const size_t p = static_cast<size_t>(member[static_cast<size_t>(i)]);
                const float s = scale_[p];
                g = g + (c_[p] + e_[p] * lambda_) * s;
                sum_s2 += static_cast<double>(s) * s;
                const int xi = static_cast<int>(p % w_), yi = static_cast<int>(p / w_);
                for (int j = i + 1; j < b; ++j) {
                    const size_t q = static_cast<size_t>(member[static_cast<size_t>(j)]);
                    const int xj = static_cast<int>(q % w_), yj = static_cast<int>(q / w_);
                    const int dy = yj - yi, dx = xj - xi;
                    if (dy > ry_) break;
                    if (dy == 0 && dx > rx_) break;
                    if (dx > rx_ || dx < -rx_) continue;
                    cross += 2.0 * s * scale_[q] * kx_[static_cast<size_t>(std::abs(dx) + rx_)] * ky_[static_cast<size_t>(dy + ry_)];
                }
            }
            const float curvature = static_cast<float>((sum_s2 + cross) + static_cast<double>(lambda_) * sum_s2);
            if (curvature <= 0.f) continue;
            float best = -kEps;
            int best_idx = -1;
            for (int i = 0; i < 4096; ++i) {
                const V3 d = lut_vec_[static_cast<size_t>(i)] - cur_color;
                const float dj = 2.f * dot(d, g) + curvature * norm2(d);
                if (dj < best) { best = dj; best_idx = i; }
            }
            if (best_idx < 0) continue;
            const V3 target_vec = lut_vec_[static_cast<size_t>(best_idx)];
            const V3 d = target_vec - cur_color;
            for (int i = a; i < b; ++i) {
                const size_t p = static_cast<size_t>(member[static_cast<size_t>(i)]);
                apply(static_cast<int>(p % w_), static_cast<int>(p / w_), d * scale_[p]);
                cur_[p] = target_vec;
            }
            const AmigaColor color{static_cast<uint8_t>((best_idx >> 8) & 15), static_cast<uint8_t>((best_idx >> 4) & 15), static_cast<uint8_t>(best_idx & 15)};
            if (sprite) {
                f_.sprite_bands[static_cast<size_t>(band)].colors[static_cast<size_t>(value)] = color;
                refresh_sprite_band(band);
            } else {
                set_line_color(line, value, color);
            }
        }
    }
};

}  // namespace

HiresOptimizerResult optimize_hires(HiresFrame& frame, const std::vector<OKLab>& targets, const std::vector<float>& importance,
                                    const HiresOptimizerOptions& options) {
    HiresOptimizerResult result;
    if (frame.width <= 0 || frame.height <= 0) return result;
    Optimizer opt(frame, targets, importance, options);
    result.before = opt.objective();
    opt.run();
    result.after = opt.objective();
    return result;
}

}  // namespace aic
