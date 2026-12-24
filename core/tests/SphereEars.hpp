/*
 * SphereEars.hpp — ear signals of two loudspeakers on a rigid sphere head,
 * points 1 m away (Duda & Martens, JASA 104(5), 1998).
 */
#ifndef ROOMCUT_SPHERE_EARS_HPP
#define ROOMCUT_SPHERE_EARS_HPP

#include "BinauralMeasure.hpp"

#include <cmath>
#include <complex>
#include <cstddef>
#include <vector>

namespace roomcut {
namespace sphere {

using Complex = std::complex<double>;
constexpr double kPi = 3.14159265358979323846;
constexpr double kSpeed = 343.0, kHead = 0.0875, kDistance = 1.0;

// Pressure on the sphere for a point source `r` metres from its centre, re the
// free field there, at an angle whose cosine is `x`.
inline Complex pressure(double x, double f, double r) {
    const Complex i(0.0, 1.0);
    const double mu = 2.0 * kPi * f * kHead / kSpeed, rho = r / kHead;
    const Complex zr = 1.0 / (i * mu * rho), za = 1.0 / (i * mu);
    Complex qr2 = zr, qr1 = zr * (1.0 - zr), qa2 = za, qa1 = za * (1.0 - za);
    double p2 = 1.0, p1 = x;
    Complex sum = zr / (za * (za - 1.0)) + 3.0 * x * zr * (zr - 1.0) / (za * (2.0 * za * za - 2.0 * za + 1.0));
    for (int m = 2; m < static_cast<int>(2.0 * mu) + 30; ++m) {
        const double k = 2.0 * m - 1.0;
        const Complex qr = -k * zr * qr1 + qr2, qa = -k * za * qa1 + qa2;
        const double p = (k * x * p1 - (m - 1.0) * p2) / m;
        const Complex term = (2.0 * m + 1.0) * p * qr / ((m + 1.0) * za * qa - qa1);
        if (!std::isfinite(term.real()) || !std::isfinite(term.imag())) break;
        sum += term;
        qr2 = qr1; qr1 = qr; qa2 = qa1; qa1 = qa; p2 = p1; p1 = p;
    }
    return std::conj(rho * std::exp(-i * mu) * sum / (i * mu));
}

// A source at `azimuth` degrees (right positive) to the left (-1) or right (+1)
// ear of a head standing `across` metres to the right of the axis.
inline Complex toEar(double azimuth, int ear, double f, double across = 0.0) {
    const double a = azimuth * kPi / 180.0;
    const double dx = kDistance * std::sin(a) - across, dy = kDistance * std::cos(a), r = std::hypot(dx, dy);
    return pressure(std::cos(std::atan2(dx, dy) - ear * 100.0 * kPi / 180.0), f, r)
        * std::exp(Complex(0.0, -2.0 * kPi * f * r / kSpeed)) / r;
}

// The two speaker signals at the ears, speakers at +-`half` degrees.
template <class Left, class Right>
binaural::Ears hear(const Left& left, const Right& right, double fs, double half) {
    // The four paths as 1024-tap responses, applied by overlap-add.
    constexpr std::size_t kTaps = 1024, kSize = 4096, kStep = kSize - kTaps;
    auto path = [&](double azimuth) {
        std::vector<Complex> h(kTaps);
        for (std::size_t k = 1; k < kTaps / 2; ++k) {
            const double f = fs * static_cast<double>(k) / kTaps;
            // Only the difference in arrival matters: keep 1 ms of the way here.
            h[k] = std::conj(toEar(azimuth, -1, f) * std::exp(Complex(0.0, 2.0 * kPi * f * (kDistance / kSpeed - 0.001))));
            h[kTaps - k] = std::conj(h[k]);
        }
        h[0] = std::abs(h[1]);
        binaural::fft(h);
        std::vector<Complex> padded(kSize);
        for (std::size_t n = 0; n < kTaps; ++n) padded[n] = h[n].real() / kTaps;
        binaural::fft(padded);
        return padded;
    };
    const std::vector<Complex> near = path(-half), far = path(half);
    const std::size_t n = left.size();
    binaural::Ears ears;
    ears.left.assign(n + kSize, 0.0);
    ears.right.assign(n + kSize, 0.0);
    std::vector<Complex> x(kSize), y(kSize);
    for (std::size_t from = 0; from < n; from += kStep) {
        for (std::size_t i = 0; i < kSize; ++i)
            x[i] = i < kStep && from + i < n ? Complex(left[from + i], right[from + i]) : Complex();
        binaural::fft(x);
        for (std::size_t k = 0; k < kSize; ++k) {
            const std::size_t m = (kSize - k) % kSize;
            const Complex l = 0.5 * (x[k] + std::conj(x[m])), r = Complex(0.0, -0.5) * (x[k] - std::conj(x[m]));
            const Complex atLeft = l * near[k] + r * far[k], atRight = r * near[k] + l * far[k];
            y[k] = std::conj(atLeft + Complex(0.0, 1.0) * atRight);
        }
        binaural::fft(y);
        for (std::size_t i = 0; i < kSize; ++i) {
            ears.left[from + i] += y[i].real() / kSize;
            ears.right[from + i] -= y[i].imag() / kSize;
        }
    }
    ears.left.resize(n);
    ears.right.resize(n);
    return ears;
}

// The angle beside the head at which a real source gives this interaural phase.
inline double heardAngle(Complex leftOverRight, double f) {
    const double phase = std::arg(leftOverRight);
    double best = 0.0, error = 1e9;
    for (double a = 0.0; a <= 90.0; a += 1.0) {
        const double e = std::fabs(std::remainder(std::arg(toEar(-a, -1, f) / toEar(-a, 1, f)) - phase, 2.0 * kPi));
        if (e < error) { error = e; best = a; }
    }
    return best;
}

} // namespace sphere
} // namespace roomcut

#endif // ROOMCUT_SPHERE_EARS_HPP
