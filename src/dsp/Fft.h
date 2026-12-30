#pragma once

#include <array>
#include <cmath>
#include <complex>
#include <cstdint>

namespace dsp {

/// Fixed-size radix-2 FFT with pre-computed twiddles. Allocation-free.
template <int N>
class Fft {
    static_assert((N & (N - 1)) == 0, "N must be a power of two");

public:
    Fft()
    {
        for (int i = 0; i < N; ++i) {
            int bits = 0;
            for (int b = 0; b < log2N; ++b)
                if (i & (1 << b)) bits |= 1 << (log2N - 1 - b);
            m_rev[i] = bits;
        }
        for (int i = 0; i < N / 2; ++i) {
            double angle = -2.0 * M_PI * i / N;
            m_cos[i] = float(std::cos(angle));
            m_sin[i] = float(std::sin(angle));
        }
    }

    void forward(float *re, float *im) const
    {
        for (int i = 0; i < N; ++i) {
            int j = m_rev[i];
            if (j > i) {
                std::swap(re[i], re[j]);
                std::swap(im[i], im[j]);
            }
        }
        for (int len = 2; len <= N; len <<= 1) {
            int half = len >> 1;
            int step = N / len;
            for (int i = 0; i < N; i += len) {
                for (int j = 0; j < half; ++j) {
                    float wr = m_cos[j * step];
                    float wi = m_sin[j * step];
                    int a = i + j, b = a + half;
                    float tr = re[b] * wr - im[b] * wi;
                    float ti = re[b] * wi + im[b] * wr;
                    re[b] = re[a] - tr;
                    im[b] = im[a] - ti;
                    re[a] += tr;
                    im[a] += ti;
                }
            }
        }
    }

    void inverse(float *re, float *im) const
    {
        // Conjugate -> forward -> conjugate / N
        for (int i = 0; i < N; ++i) im[i] = -im[i];
        forward(re, im);
        const float inv = 1.0f / N;
        for (int i = 0; i < N; ++i) {
            re[i] = re[i] * inv;
            im[i] = -im[i] * inv;
        }
    }

    static constexpr int log2N = [] {
        int l = 0;
        while ((1 << l) < N) ++l;
        return l;
    }();

private:
    std::array<int, N> m_rev {};
    std::array<float, N / 2> m_cos {};
    std::array<float, N / 2> m_sin {};
};

} // namespace dsp
