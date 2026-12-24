/*
 * Fft.hpp — complex FFT, fixed power-of-two size, split arrays.
 * Stockham radix-4 with a radix-2 last pass for odd powers, self-sorting.
 * Real-time safe: fixed arrays.
 */
#ifndef ROOMCUT_FFT_HPP
#define ROOMCUT_FFT_HPP

#include <algorithm>
#include <cmath>
#include <cstddef>

#include "Float4.hpp"

namespace roomcut {

template <std::size_t N>
class Fft {
    static_assert(N >= 16 && (N & (N - 1)) == 0, "power of two");

public:
    Fft() {
        const double step = -2.0 * 3.14159265358979323846 / static_cast<double>(N);
        for (std::size_t w = 0; w < 3; ++w)
            for (std::size_t p = 0; p < N / 4; ++p) {
                const double angle = step * static_cast<double>((w + 1) * p);
                cos_[w][p] = static_cast<float>(std::cos(angle));
                sin_[w][p] = static_cast<float>(std::sin(angle));
            }
    }

    // In place, e^{-j}. The inverse, unscaled, is the same call with the real
    // and imaginary arrays swapped.
    void forward(float* re, float* im) {
        first(re, im, workRe_, workIm_);
        run<N / 4, 4, false>(workRe_, workIm_, re, im, re, im);
    }
    // Only the last N / 4 results, into outRe / outIm; re and im are used up.
    void tail(float* re, float* im, float* outRe, float* outIm) {
        first(re, im, workRe_, workIm_);
        run<N / 4, 4, true>(workRe_, workIm_, re, im, outRe, outIm);
    }

private:
    template <std::size_t Left, std::size_t S, bool Tail>
    void run(float* xr, float* xi, float* yr, float* yi, float* outRe, float* outIm) {
        if constexpr (Left == 1) {
            if (xr != outRe) {
                std::copy_n(xr, N, outRe);
                std::copy_n(xi, N, outIm);
            }
        } else if constexpr (Tail && Left <= 4) {
            lastQuarter<Left>(xr, xi, outRe, outIm);
        } else if constexpr (Left == 2) {
            pass2(xr, xi, yr, yi);
            run<1, N, Tail>(yr, yi, xr, xi, outRe, outIm);
        } else {
            pass4<S>(xr, xi, yr, yi);
            run<Left / 4, S * 4, Tail>(yr, yi, xr, xi, outRe, outIm);
        }
    }

    // One butterfly per twiddle, so it runs along p.
    void first(const float* __restrict xr, const float* __restrict xi, float* __restrict yr, float* __restrict yi) const {
        for (std::size_t p = 0; p < Q; p += 4) {
            Float4 re[4], im[4];
            butterfly(xr + p, xi + p, load4(cos_[0] + p), load4(sin_[0] + p), load4(cos_[1] + p), load4(sin_[1] + p),
                      load4(cos_[2] + p), load4(sin_[2] + p), re, im);
            interleave4(yr + 4 * p, re[0], re[1], re[2], re[3]);
            interleave4(yi + 4 * p, im[0], im[1], im[2], im[3]);
        }
    }

    template <std::size_t S>
    void pass4(const float* __restrict xr, const float* __restrict xi, float* __restrict yr, float* __restrict yi) const {
        for (std::size_t at = 0; at < Q; at += S) {
            const float c1 = cos_[0][at], s1 = sin_[0][at], c2 = cos_[1][at], s2 = sin_[1][at];
            const float c3 = cos_[2][at], s3 = sin_[2][at];
            for (std::size_t q = 0; q < S; q += 4) {
                Float4 re[4], im[4];
                butterfly(xr + at + q, xi + at + q, c1, s1, c2, s2, c3, s3, re, im);
                for (std::size_t j = 0; j < 4; ++j) {
                    store4(yr + 4 * at + j * S + q, re[j]);
                    store4(yi + 4 * at + j * S + q, im[j]);
                }
            }
        }
    }

    void pass2(const float* __restrict xr, const float* __restrict xi, float* __restrict yr, float* __restrict yi) const {
        constexpr std::size_t H = N / 2;
        for (std::size_t q = 0; q < H; ++q) {
            yr[q] = xr[q] + xr[q + H];
            yi[q] = xi[q] + xi[q + H];
            yr[q + H] = xr[q] - xr[q + H];
            yi[q + H] = xi[q] - xi[q + H];
        }
    }

    // The last pass has no twiddles, and each quarter of its results stands alone.
    template <std::size_t Left>
    void lastQuarter(const float* __restrict xr, const float* __restrict xi, float* __restrict re, float* __restrict im) const {
        for (std::size_t q = 0; q < Q; ++q) {
            if constexpr (Left == 2) {
                re[q] = xr[q + Q] - xr[q + 3 * Q];
                im[q] = xi[q + Q] - xi[q + 3 * Q];
            } else {
                re[q] = (xr[q] - xr[q + 2 * Q]) - (xi[q + Q] - xi[q + 3 * Q]);
                im[q] = (xi[q] - xi[q + 2 * Q]) - (xr[q + 3 * Q] - xr[q + Q]);
            }
        }
    }

    // Four radix-4 butterflies on x[0], x[Q], x[2Q], x[3Q].
    template <class Twiddle>
    static inline void butterfly(const float* xr, const float* xi, Twiddle c1, Twiddle s1, Twiddle c2, Twiddle s2,
                                 Twiddle c3, Twiddle s3, Float4 (&re)[4], Float4 (&im)[4]) {
        const Float4 ar = load4(xr), br = load4(xr + Q), cr = load4(xr + 2 * Q), dr = load4(xr + 3 * Q);
        const Float4 ai = load4(xi), bi = load4(xi + Q), ci = load4(xi + 2 * Q), di = load4(xi + 3 * Q);
        const Float4 sumR = ar + cr, sumI = ai + ci, difR = ar - cr, difI = ai - ci;
        const Float4 oddR = br + dr, oddI = bi + di, rotR = bi - di, rotI = dr - br;   // -j (b - d)
        const Float4 tr1 = difR + rotR, ti1 = difI + rotI;
        const Float4 tr2 = sumR - oddR, ti2 = sumI - oddI;
        const Float4 tr3 = difR - rotR, ti3 = difI - rotI;
        re[0] = sumR + oddR;
        im[0] = sumI + oddI;
        re[1] = tr1 * c1 - ti1 * s1;
        im[1] = tr1 * s1 + ti1 * c1;
        re[2] = tr2 * c2 - ti2 * s2;
        im[2] = tr2 * s2 + ti2 * c2;
        re[3] = tr3 * c3 - ti3 * s3;
        im[3] = tr3 * s3 + ti3 * c3;
    }

    static constexpr std::size_t Q = N / 4;
    float cos_[3][Q], sin_[3][Q];   // e^{-2 pi j (w + 1) p / N}
    float workRe_[N], workIm_[N];
};

} // namespace roomcut

#endif // ROOMCUT_FFT_HPP
