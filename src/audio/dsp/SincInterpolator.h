#pragma once
#include <algorithm>
#include <array>
#include <cmath>
#include <cstdint>
#if defined(_M_X64) || defined(__SSE2__)
 #include <emmintrin.h>
 #define STUDIOSP_SSE2 1
#endif
namespace studiosp::audio::dsp {
// 32-tap Blackman-windowed sinc. Angle-sum identities replace the per-tap trigonometry,
// and one kernel serves both channels of a frame: this runs for every voice and sample.
class SincInterpolator {
    static constexpr int taps = 32;
    static constexpr double pi = 3.14159265358979323846;
public:
    // Everything that depends only on the playback speed. Voices compute it once per trigger.
    struct Speed {
        double cutoff = 1, step = pi, s1 = 0, c1 = -1, s4 = 0, c4 = 1, s15 = 0, c15 = -1;
        Speed() = default;
        explicit Speed(double ratio) noexcept : cutoff(1.0 / std::max(1.0, ratio)), step(pi * cutoff), s1(std::sin(step)), c1(std::cos(step)),
            s4(std::sin(4 * step)), c4(std::cos(4 * step)), s15(std::sin(15 * step)), c15(std::cos(15 * step)) {}
    };
    SincInterpolator(double position, const Speed& speed) noexcept {
        if (!std::isfinite(position)) { valid = false; return; }
        const auto centre = static_cast<int64_t>(std::floor(position));
        const double fraction = position - static_cast<double>(centre);
        const double cutoff = speed.cutoff, step = speed.step;
        first = centre - 15;
        if (fraction == 0 && cutoff == 1.0) { direct = true; return; } // The kernel is exactly one sample.
        const auto& table = tables();
        // sin(pi * cutoff * distance) for every tap, four lanes at a time.
        std::array<double, taps> sine;
        if (cutoff == 1.0) {
            const double base = std::sin(pi * fraction); // sin(-15 pi - pi f)
            for (int i = 0; i < taps; ++i) sine[i] = base * table.sign[i];
        } else {
            const double s1 = speed.s1, c1 = speed.c1, s4 = speed.s4, c4 = speed.c4;
            const double sf = std::sin(step * fraction), cf = std::cos(step * fraction);
            double s[4]{-(speed.s15 * cf + speed.c15 * sf)}, c[4]{speed.c15 * cf - speed.s15 * sf};
            for (int lane = 1; lane < 4; ++lane) { s[lane] = s[lane - 1] * c1 + c[lane - 1] * s1; c[lane] = c[lane - 1] * c1 - s[lane - 1] * s1; }
#if STUDIOSP_SSE2
            __m128d sLow = _mm_loadu_pd(s), sHigh = _mm_loadu_pd(s + 2), cLow = _mm_loadu_pd(c), cHigh = _mm_loadu_pd(c + 2);
            const __m128d turnS = _mm_set1_pd(s4), turnC = _mm_set1_pd(c4);
            for (int i = 0; i < taps; i += 4) {
                _mm_storeu_pd(&sine[i], sLow); _mm_storeu_pd(&sine[i + 2], sHigh);
                const auto nextLow = _mm_add_pd(_mm_mul_pd(sLow, turnC), _mm_mul_pd(cLow, turnS));
                const auto nextHigh = _mm_add_pd(_mm_mul_pd(sHigh, turnC), _mm_mul_pd(cHigh, turnS));
                cLow = _mm_sub_pd(_mm_mul_pd(cLow, turnC), _mm_mul_pd(sLow, turnS));
                cHigh = _mm_sub_pd(_mm_mul_pd(cHigh, turnC), _mm_mul_pd(sHigh, turnS));
                sLow = nextLow; sHigh = nextHigh;
            }
#else
            for (int i = 0; i < taps; i += 4) for (int lane = 0; lane < 4; ++lane) {
                sine[i + lane] = s[lane];
                const double next = s[lane] * c4 + c[lane] * s4; c[lane] = c[lane] * c4 - s[lane] * s4; s[lane] = next;
            }
#endif
        }
        const double angle = 2 * pi * (1.0 - fraction) / 32.0, square = angle * angle;
        // Angles up to 2 pi / 32: these series are exact to double precision.
        const double windowSin = angle * (1 - square / 6 * (1 - square / 20 * (1 - square / 42 * (1 - square / 72))));
        const double windowCos = 1 - square / 2 * (1 - square / 12 * (1 - square / 30 * (1 - square / 56 * (1 - square / 90))));
#if STUDIOSP_SSE2
        const auto wideCos = _mm_set1_pd(windowCos), wideSin = _mm_set1_pd(windowSin);
        const auto a = _mm_set1_pd(0.34), b = _mm_set1_pd(0.5), d = _mm_set1_pd(0.16), two = _mm_set1_pd(2.0 * pi);
        auto distance = _mm_set_pd(pi * (-14 - fraction), pi * (-15 - fraction));
        for (int i = 0; i < taps; i += 2) {
            const auto cosine = _mm_sub_pd(_mm_mul_pd(wideCos, _mm_loadu_pd(&table.cosine[i])), _mm_mul_pd(wideSin, _mm_loadu_pd(&table.sine[i])));
            const auto window = _mm_add_pd(a, _mm_mul_pd(cosine, _mm_sub_pd(_mm_mul_pd(d, cosine), b))); // Same polynomial as below.
            _mm_storeu_pd(&weights[i], _mm_div_pd(_mm_mul_pd(_mm_loadu_pd(&sine[i]), window), distance));
            distance = _mm_add_pd(distance, two);
        }
#else
        for (int i = 0; i < taps; ++i) {
            const double cosine = windowCos * table.cosine[i] - windowSin * table.sine[i];
            const double window = 0.42 - 0.5 * cosine + 0.08 * (2 * cosine * cosine - 1);
            weights[i] = sine[i] * window / (pi * (i - 15 - fraction) + (i == 15 && fraction == 0 ? 1.0 : 0.0));
        }
#endif
        for (int i = 15; i <= 16; ++i) { // sin(x) / x loses precision next to zero.
            const double x = step * (i - 15 - fraction);
            if (std::abs(x) > 1.0e-3) continue;
            const double cosine = windowCos * table.cosine[i] - windowSin * table.sine[i];
            weights[i] = cutoff * (1 - x * x / 6) * (0.42 - 0.5 * cosine + 0.08 * (2 * cosine * cosine - 1));
        }
    }
    float apply(const float* data, int64_t size) const noexcept {
        if (!valid || data == nullptr || size <= 0) return 0;
        if (direct) return first + 15 >= 0 && first + 15 < size ? data[first + 15] : 0.0f;
        int from = static_cast<int>(std::clamp<int64_t>(-first, 0, taps));
        const int to = static_cast<int>(std::clamp<int64_t>(size - first, 0, taps));
        double sum[4]{}, total[4]{};
#if STUDIOSP_SSE2
        auto sumLow = _mm_setzero_pd(), sumHigh = sumLow, totalLow = sumLow, totalHigh = sumLow;
        for (; from + 4 <= to; from += 4) {
            const auto low = _mm_loadu_pd(&weights[from]), high = _mm_loadu_pd(&weights[from + 2]);
            const auto values = _mm_loadu_ps(data + first + from);
            sumLow = _mm_add_pd(sumLow, _mm_mul_pd(low, _mm_cvtps_pd(values)));
            sumHigh = _mm_add_pd(sumHigh, _mm_mul_pd(high, _mm_cvtps_pd(_mm_movehl_ps(values, values))));
            totalLow = _mm_add_pd(totalLow, low); totalHigh = _mm_add_pd(totalHigh, high);
        }
        _mm_storeu_pd(sum, sumLow); _mm_storeu_pd(sum + 2, sumHigh); _mm_storeu_pd(total, totalLow); _mm_storeu_pd(total + 2, totalHigh);
#endif
        for (; from + 4 <= to; from += 4) for (int lane = 0; lane < 4; ++lane) {
            const double weight = weights[from + lane]; sum[lane] += data[first + from + lane] * weight; total[lane] += weight;
        }
        for (; from < to; ++from) { sum[0] += data[first + from] * weights[from]; total[0] += weights[from]; }
        const double weight = total[0] + total[1] + total[2] + total[3];
        return std::abs(weight) > 1.0e-9 ? static_cast<float>((sum[0] + sum[1] + sum[2] + sum[3]) / weight) : 0;
    }
    static float interpolate(const float* data, int64_t size, double position, double ratio = 1.0) noexcept {
        return SincInterpolator(position, Speed(ratio)).apply(data, size);
    }
private:
    struct Tables {
        std::array<double, taps> cosine{}, sine{}, sign{};
        Tables() { for (int i = 0; i < taps; ++i) { cosine[i] = std::cos(2 * pi * i / 32); sine[i] = std::sin(2 * pi * i / 32); sign[i] = i % 2 == 0 ? 1 : -1; } }
    };
    static const Tables& tables() noexcept { return sharedTables; }
    static inline const Tables sharedTables{}; // Built at load time, never in the audio callback.
    std::array<double, taps> weights; // Only written when it is needed.
    int64_t first = 0;
    bool valid = true, direct = false;
};
}
