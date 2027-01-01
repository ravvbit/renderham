// SPDX-License-Identifier: MIT
// Copyright (c) 2026 rawbit (@ravvbit). AI-generated with Claude (Anthropic) under human direction; see README.md.
#include "aic/ham6_optimizer.hpp"

#include <algorithm>
#include <array>
#include <cmath>
#include <cstdint>
#include <limits>
#include <random>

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
constexpr int kRunCap = 32;    // most pixels a step may change

// One step under trial: the code of pixel x (and, for a repair step, of the pixel after it) and the pixels
// whose decoded colour changes because of it.
struct Trial {
    int x = 0;
    int n = 0;          // pixels x .. x+n-1 change their colour
    int code0 = -1;     // new code of pixel x
    int code1 = -1;     // new code of pixel x+1, or -1
    float dj = 0.f;     // change of J
    std::array<int, kRunCap> idx{};  // new colour (12-bit lattice index) of each
    std::array<V3, kRunCap> d{};     // and what it changes, times the pixel's scale
};

class Optimizer {
public:
    Optimizer(HAM6Frame& frame, const std::vector<OKLab>& targets, const std::vector<float>& importance,
              const HAM6OptimizerOptions& options)
        : f_(frame), opt_(options), w_(frame.width), h_(frame.height), chroma_(std::sqrt(std::max(0.f, options.weights.chroma))) {
        const size_t n = static_cast<size_t>(w_) * h_;
        lambda_ = std::max(0.f, options.detail);
        max_run_ = std::clamp(options.max_run, 1, kRunCap);
        const auto& lut = amiga_lab_lut();
        lut_vec_.resize(lut.size());
        for (size_t i = 0; i < lut.size(); ++i) lut_vec_[i] = vec(lut[i]);
        for (int i = 0; i < 16; ++i) pal_idx_[static_cast<size_t>(i)] = amiga_lut_index(f_.palette.colors[static_cast<size_t>(i)]);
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
        // what the frame shows now, and the errors
        cur_idx_.resize(n);
        cur_.resize(n);
        e_.resize(n);
        c_.resize(n);
        for (int y = 0; y < h_; ++y) {
            int held = pal_idx_[0];  // the border colour: what a line starts with
            for (int x = 0; x < w_; ++x) {
                const size_t p = static_cast<size_t>(y) * w_ + x;
                held = apply_code(f_.pixel_codes[p], held);
                cur_idx_[p] = held;
                cur_[p] = lut_vec_[static_cast<size_t>(held)];
                e_[p] = (cur_[p] - target_[p]) * scale_[p];
            }
        }
        convolve();
    }

    // J, the quantity that is minimised.
    double objective() const {
        double j = 0.0;
        for (size_t p = 0; p < e_.size(); ++p) j += static_cast<double>(dot(e_[p], c_[p])) + static_cast<double>(lambda_) * norm2(e_[p]);
        return j;
    }

    long moves() const { return moves_; }
    int palette_changes() const { return palette_changes_; }

    void run() {
        const int passes = std::max(0, opt_.passes);
        std::vector<int32_t> sites(static_cast<size_t>(w_) * h_);
        for (size_t i = 0; i < sites.size(); ++i) sites[i] = static_cast<int32_t>(i);
        for (int pass = 0; pass < passes; ++pass) {
            std::mt19937 rng(0x5eed1234u + static_cast<uint32_t>(pass) * 7919u);
            for (size_t i = sites.size(); i > 1; --i) std::swap(sites[i - 1], sites[rng() % i]);
            size_t done = 0;
            for (int32_t site : sites) {
                if (opt_.progress && (done++ & 0x3fff) == 0 &&
                    !opt_.progress((static_cast<float>(pass) + static_cast<float>(done) / static_cast<float>(sites.size())) / static_cast<float>(passes)))
                    throw OperationCancelled();
                try_pixel(site % w_, site / w_);
            }
            if (opt_.refine_palette) refine_palette();
        }
        if (opt_.progress) opt_.progress(1.f);
    }

private:
    HAM6Frame& f_;
    const HAM6OptimizerOptions& opt_;
    int w_, h_;
    float chroma_;
    float lambda_ = 0.1f;
    int max_run_ = 24;
    long moves_ = 0;
    int palette_changes_ = 0;

    std::array<int, 16> pal_idx_{};
    std::vector<V3> lut_vec_, target_, e_, c_, cur_;
    std::vector<int> cur_idx_;
    std::vector<float> scale_;

    // kernels of A = G * G (a Gaussian with sigma*sqrt(2)), scaled so that A(0, 0) = 1
    int rx_ = 0, ry_ = 0;
    std::vector<float> kx_, ky_;

    V3 vec(const OKLab& l) const { return {l.L, l.a * chroma_, l.b * chroma_}; }

    // The colour (12-bit index: red, green, blue, 4 bits each) that a code makes from the colour before it.
    int apply_code(int code, int held) const {
        const int data = code & 0xF;
        switch ((code >> 4) & 3) {
            case 0: return pal_idx_[static_cast<size_t>(data)];
            case 1: return (held & 0xFF0) | data;
            case 2: return (data << 8) | (held & 0x0FF);
            default: return (held & 0xF00) | (data << 4) | (held & 0x00F);
        }
    }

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

    // pixel (x, y) changes its colour by d (already times its importance)
    void apply(int x, int y, V3 d) {
        e_[static_cast<size_t>(y) * w_ + x] = e_[static_cast<size_t>(y) * w_ + x] + d;
        for (int dy = std::max(-ry_, -y); dy <= std::min(ry_, h_ - 1 - y); ++dy) {
            const float fy = ky_[static_cast<size_t>(dy + ry_)];
            V3* row = &c_[static_cast<size_t>(y + dy) * w_];
            for (int dx = std::max(-rx_, -x); dx <= std::min(rx_, w_ - 1 - x); ++dx)
                row[x + dx] = row[x + dx] + d * (fy * kx_[static_cast<size_t>(dx + rx_)]);
        }
    }

    // Decodes the pixels from x on with the new code(s) until the colour is the one the pixel has now, and
    // works out what that does to J. False: the code changes nothing, or the chain is too long.
    bool evaluate(int x, int y, int code0, int code1, Trial& t) const {
        const size_t row = static_cast<size_t>(y) * w_;
        const int held0 = x > 0 ? cur_idx_[row + static_cast<size_t>(x) - 1] : pal_idx_[0];
        const int first = apply_code(code0, held0);
        if (first == cur_idx_[row + static_cast<size_t>(x)]) return false;
        t.x = x;
        t.code0 = code0;
        t.code1 = code1;
        t.n = 0;
        t.idx[static_cast<size_t>(t.n++)] = first;
        int held = first;
        for (int i = x + 1; i < w_; ++i) {
            const int code = (i == x + 1 && code1 >= 0) ? code1 : f_.pixel_codes[row + static_cast<size_t>(i)];
            const int next = apply_code(code, held);
            if (next == cur_idx_[row + static_cast<size_t>(i)]) break;  // the chain meets the old one
            if (t.n >= max_run_) return false;
            t.idx[static_cast<size_t>(t.n++)] = next;
            held = next;
        }
        float dj = 0.f;
        for (int k = 0; k < t.n; ++k) {
            const size_t p = row + static_cast<size_t>(x + k);
            const V3 d = (lut_vec_[static_cast<size_t>(t.idx[static_cast<size_t>(k)])] - cur_[p]) * scale_[p];
            t.d[static_cast<size_t>(k)] = d;
            const V3 base = c_[p] + e_[p] * lambda_;
            dj += 2.f * dot(d, base) + (1.f + lambda_) * norm2(d);
        }
        const float ky0 = ky_[static_cast<size_t>(ry_)];
        for (int k = 0; k < t.n; ++k)
            for (int l = k + 1; l < t.n && l - k <= rx_; ++l)
                dj += 2.f * dot(t.d[static_cast<size_t>(k)], t.d[static_cast<size_t>(l)]) * kx_[static_cast<size_t>(l - k + rx_)] * ky0;
        t.dj = dj;
        return true;
    }

    void commit(const Trial& t, int y) {
        const size_t row = static_cast<size_t>(y) * w_;
        f_.pixel_codes[row + static_cast<size_t>(t.x)] = static_cast<uint8_t>(t.code0);
        if (t.code1 >= 0) f_.pixel_codes[row + static_cast<size_t>(t.x) + 1] = static_cast<uint8_t>(t.code1);
        for (int k = 0; k < t.n; ++k) {
            const size_t p = row + static_cast<size_t>(t.x + k);
            cur_idx_[p] = t.idx[static_cast<size_t>(k)];
            cur_[p] = lut_vec_[static_cast<size_t>(t.idx[static_cast<size_t>(k)])];
            apply(t.x + k, y, t.d[static_cast<size_t>(k)]);
        }
        ++moves_;
    }

    // The whole frame decoded again (after a palette entry changed): the colours, the errors, J.
    double redecode() {
        for (int y = 0; y < h_; ++y) {
            int held = pal_idx_[0];
            for (int x = 0; x < w_; ++x) {
                const size_t p = static_cast<size_t>(y) * w_ + x;
                held = apply_code(f_.pixel_codes[p], held);
                cur_idx_[p] = held;
                cur_[p] = lut_vec_[static_cast<size_t>(held)];
                e_[p] = (cur_[p] - target_[p]) * scale_[p];
            }
        }
        convolve();
        return objective();
    }

    void set_palette_color(int i, const AmigaColor& c) {
        f_.palette.colors[static_cast<size_t>(i)] = c;
        pal_idx_[static_cast<size_t>(i)] = amiga_lut_index(c);
    }

    void refine_palette() {
        double j = objective();
        for (int i = 0; i < 16; ++i) {
            if (opt_.frozen_colors[static_cast<size_t>(i)]) continue;
            for (int guard = 0; guard < 8; ++guard) {
                const AmigaColor base = f_.palette.colors[static_cast<size_t>(i)];
                AmigaColor best = base;
                double best_j = j;
                for (int ch = 0; ch < 3; ++ch)
                    for (int s = -1; s <= 1; s += 2) {
                        AmigaColor c = base;
                        uint8_t& v = ch == 0 ? c.r4 : ch == 1 ? c.g4 : c.b4;
                        const int nv = static_cast<int>(v) + s;
                        if (nv < 0 || nv > 15) continue;
                        v = static_cast<uint8_t>(nv);
                        set_palette_color(i, c);
                        const double jj = redecode();
                        if (jj < best_j - 1e-9) {
                            best_j = jj;
                            best = c;
                        }
                    }
                set_palette_color(i, best);
                j = redecode();
                if (best == base) break;
                ++palette_changes_;
            }
        }
    }

    void try_pixel(int x, int y) {
        const size_t row = static_cast<size_t>(y) * w_;
        // The first pixel of a line cannot be a Modify (unless the frame says it may): 16 codes instead of 64.
        const int ncodes = (x == 0 && !opt_.line_start_modify) ? 16 : 64;
        const int cur_code = f_.pixel_codes[row + static_cast<size_t>(x)];
        const int repair_n = (x + 1 < w_) ? std::min(opt_.repair_candidates, 16) : 0;

        Trial t, best;
        best.dj = -kEps;
        bool have = false;
        // the codes that do best for their own pixel alone: the ones a repair is tried for
        std::array<std::pair<float, int>, 16> top;
        int ntop = 0;
        const size_t p = row + static_cast<size_t>(x);
        const V3 base = c_[p] + e_[p] * lambda_;

        for (int code = 0; code < ncodes; ++code) {
            if (code == cur_code) continue;
            if (!evaluate(x, y, code, -1, t)) continue;
            if (t.dj < best.dj) {
                best = t;
                have = true;
            }
            if (repair_n > 0) {
                const float est = 2.f * dot(t.d[0], base) + (1.f + lambda_) * norm2(t.d[0]);
                bool insert = true;
                if (ntop < repair_n) top[static_cast<size_t>(ntop++)] = {est, code};
                else if (est < top[static_cast<size_t>(ntop - 1)].first) top[static_cast<size_t>(ntop - 1)] = {est, code};
                else insert = false;
                // keep the list sorted, best first (ties keep the lower code first)
                if (insert)
                    for (int i = ntop - 1; i > 0 && top[static_cast<size_t>(i)].first < top[static_cast<size_t>(i - 1)].first; --i)
                        std::swap(top[static_cast<size_t>(i)], top[static_cast<size_t>(i - 1)]);
            }
        }
        if (repair_n > 0) {
            const int old1 = f_.pixel_codes[row + static_cast<size_t>(x) + 1];
            for (int i = 0; i < ntop; ++i) {
                const int code0 = top[static_cast<size_t>(i)].second;
                for (int code1 = 0; code1 < 64; ++code1) {
                    if (code1 == old1) continue;
                    if (!evaluate(x, y, code0, code1, t)) continue;
                    if (t.dj < best.dj) {
                        best = t;
                        have = true;
                    }
                }
            }
        }
        if (have) commit(best, y);
    }
};

}  // namespace

HAM6OptimizerResult optimize_ham6(HAM6Frame& frame, const std::vector<OKLab>& targets,
                                  const std::vector<float>& importance, const HAM6OptimizerOptions& options) {
    HAM6OptimizerResult result;
    if (frame.width <= 0 || frame.height <= 0) return result;
    Optimizer opt(frame, targets, importance, options);
    result.before = opt.objective();
    opt.run();
    result.after = opt.objective();
    result.moves = opt.moves();
    result.palette_changes = opt.palette_changes();
    return result;
}

}  // namespace aic
