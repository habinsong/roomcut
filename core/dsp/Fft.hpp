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
    void forward(float* re, float* im) { run<N, 1>(re, im, workRe_, workIm_, re, im); }

private:
    template <std::size_t Left, std::size_t S>
    void run(float* xr, float* xi, float* yr, float* yi, float* re, float* im) {
        if constexpr (Left == 1) {
            if (xr != re) {
                std::copy_n(xr, N, re);
                std::copy_n(xi, N, im);
            }
        } else if constexpr (Left == 2) {
            pass2(xr, xi, yr, yi);
            run<1, N>(yr, yi, xr, xi, re, im);
        } else {
            if constexpr (S == 1) first(xr, xi, yr, yi);
            else pass4<S>(xr, xi, yr, yi);
            run<Left / 4, S * 4>(yr, yi, xr, xi, re, im);
        }
    }

    // S = 1: one butterfly per twiddle, so it runs along p.
    void first(const float* __restrict xr, const float* __restrict xi, float* __restrict yr, float* __restrict yi) const {
        constexpr std::size_t Q = N / 4;
        for (std::size_t p = 0; p < Q; ++p)
            butterfly(xr[p], xi[p], xr[p + Q], xi[p + Q], xr[p + 2 * Q], xi[p + 2 * Q], xr[p + 3 * Q], xi[p + 3 * Q],
                      cos_[0][p], sin_[0][p], cos_[1][p], sin_[1][p], cos_[2][p], sin_[2][p],
                      yr[4 * p], yi[4 * p], yr[4 * p + 1], yi[4 * p + 1], yr[4 * p + 2], yi[4 * p + 2], yr[4 * p + 3], yi[4 * p + 3]);
    }

    template <std::size_t S>
    void pass4(const float* __restrict xr, const float* __restrict xi, float* __restrict yr, float* __restrict yi) const {
        constexpr std::size_t Q = N / 4;
        for (std::size_t at = 0; at < Q; at += S) {
            const float c1 = cos_[0][at], s1 = sin_[0][at], c2 = cos_[1][at], s2 = sin_[1][at];
            const float c3 = cos_[2][at], s3 = sin_[2][at];
            const float* ar = xr + at; const float* ai = xi + at;
            float* br = yr + 4 * at; float* bi = yi + 4 * at;
            for (std::size_t q = 0; q < S; ++q)
                butterfly(ar[q], ai[q], ar[q + Q], ai[q + Q], ar[q + 2 * Q], ai[q + 2 * Q], ar[q + 3 * Q], ai[q + 3 * Q],
                          c1, s1, c2, s2, c3, s3,
                          br[q], bi[q], br[q + S], bi[q + S], br[q + 2 * S], bi[q + 2 * S], br[q + 3 * S], bi[q + 3 * S]);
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

    static inline void butterfly(float ar, float ai, float br, float bi, float cr, float ci, float dr, float di,
                                 float c1, float s1, float c2, float s2, float c3, float s3,
                                 float& r0, float& i0, float& r1, float& i1, float& r2, float& i2, float& r3, float& i3) {
        const float sumR = ar + cr, sumI = ai + ci, difR = ar - cr, difI = ai - ci;
        const float oddR = br + dr, oddI = bi + di, rotR = bi - di, rotI = dr - br;   // -j (b - d)
        const float tr1 = difR + rotR, ti1 = difI + rotI;
        const float tr2 = sumR - oddR, ti2 = sumI - oddI;
        const float tr3 = difR - rotR, ti3 = difI - rotI;
        r0 = sumR + oddR;
        i0 = sumI + oddI;
        r1 = tr1 * c1 - ti1 * s1;
        i1 = tr1 * s1 + ti1 * c1;
        r2 = tr2 * c2 - ti2 * s2;
        i2 = tr2 * s2 + ti2 * c2;
        r3 = tr3 * c3 - ti3 * s3;
        i3 = tr3 * s3 + ti3 * c3;
    }

    float cos_[3][N / 4], sin_[3][N / 4];   // e^{-2 pi j (w + 1) p / N}
    float workRe_[N], workIm_[N];
};

} // namespace roomcut

#endif // ROOMCUT_FFT_HPP
