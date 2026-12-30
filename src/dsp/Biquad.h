#pragma once

#include <algorithm>
#include <cmath>
#include <cstdint>

namespace dsp {

struct BiquadCoeffs {
    float b0 = 1.f, b1 = 0.f, b2 = 0.f, a1 = 0.f, a2 = 0.f;

    static BiquadCoeffs identity() { return {}; }

    static BiquadCoeffs peaking(double sr, double freq, double gainDb, double q)
    {
        BiquadCoeffs c;
        if (sr <= 0) return c;
        freq = std::clamp(freq, 10.0, sr * 0.49);
        double A = std::pow(10.0, gainDb / 40.0);
        double w0 = 2.0 * M_PI * freq / sr;
        double alpha = std::sin(w0) / (2.0 * q);
        double cw = std::cos(w0);
        double a0 = 1.0 + alpha / A;
        c.b0 = float((1.0 + alpha * A) / a0);
        c.b1 = float((-2.0 * cw) / a0);
        c.b2 = float((1.0 - alpha * A) / a0);
        c.a1 = float((-2.0 * cw) / a0);
        c.a2 = float((1.0 - alpha / A) / a0);
        return c;
    }

    static BiquadCoeffs lowShelf(double sr, double freq, double gainDb, double slope = 0.9)
    {
        BiquadCoeffs c;
        if (sr <= 0) return c;
        freq = std::clamp(freq, 10.0, sr * 0.49);
        double A = std::pow(10.0, gainDb / 40.0);
        double w0 = 2.0 * M_PI * freq / sr;
        double cw = std::cos(w0);
        double sw = std::sin(w0);
        double alpha = sw / 2.0 * std::sqrt((A + 1.0 / A) * (1.0 / slope - 1.0) + 2.0);
        double twoSqrtAalpha = 2.0 * std::sqrt(A) * alpha;
        double a0 = (A + 1.0) + (A - 1.0) * cw + twoSqrtAalpha;
        c.b0 = float(A * ((A + 1.0) - (A - 1.0) * cw + twoSqrtAalpha) / a0);
        c.b1 = float(2.0 * A * ((A - 1.0) - (A + 1.0) * cw) / a0);
        c.b2 = float(A * ((A + 1.0) - (A - 1.0) * cw - twoSqrtAalpha) / a0);
        c.a1 = float(-2.0 * ((A - 1.0) + (A + 1.0) * cw) / a0);
        c.a2 = float(((A + 1.0) + (A - 1.0) * cw - twoSqrtAalpha) / a0);
        return c;
    }

    static BiquadCoeffs highShelf(double sr, double freq, double gainDb, double slope = 0.9)
    {
        BiquadCoeffs c;
        if (sr <= 0) return c;
        freq = std::clamp(freq, 10.0, sr * 0.49);
        double A = std::pow(10.0, gainDb / 40.0);
        double w0 = 2.0 * M_PI * freq / sr;
        double cw = std::cos(w0);
        double sw = std::sin(w0);
        double alpha = sw / 2.0 * std::sqrt((A + 1.0 / A) * (1.0 / slope - 1.0) + 2.0);
        double twoSqrtAalpha = 2.0 * std::sqrt(A) * alpha;
        double a0 = (A + 1.0) - (A - 1.0) * cw + twoSqrtAalpha;
        c.b0 = float(A * ((A + 1.0) + (A - 1.0) * cw + twoSqrtAalpha) / a0);
        c.b1 = float(-2.0 * A * ((A - 1.0) + (A + 1.0) * cw) / a0);
        c.b2 = float(A * ((A + 1.0) + (A - 1.0) * cw - twoSqrtAalpha) / a0);
        c.a1 = float(2.0 * ((A - 1.0) - (A + 1.0) * cw) / a0);
        c.a2 = float(((A + 1.0) - (A - 1.0) * cw - twoSqrtAalpha) / a0);
        return c;
    }

    static BiquadCoeffs highPass(double sr, double freq, double q = 0.7071)
    {
        BiquadCoeffs c;
        if (sr <= 0) return c;
        freq = std::clamp(freq, 5.0, sr * 0.49);
        double w0 = 2.0 * M_PI * freq / sr;
        double cw = std::cos(w0);
        double alpha = std::sin(w0) / (2.0 * q);
        double a0 = 1.0 + alpha;
        c.b0 = float((1.0 + cw) / 2.0 / a0);
        c.b1 = float(-(1.0 + cw) / a0);
        c.b2 = float((1.0 + cw) / 2.0 / a0);
        c.a1 = float(-2.0 * cw / a0);
        c.a2 = float((1.0 - alpha) / a0);
        return c;
    }

    static BiquadCoeffs lowPass(double sr, double freq, double q = 0.7071)
    {
        BiquadCoeffs c;
        if (sr <= 0) return c;
        freq = std::clamp(freq, 5.0, sr * 0.49);
        double w0 = 2.0 * M_PI * freq / sr;
        double cw = std::cos(w0);
        double alpha = std::sin(w0) / (2.0 * q);
        double a0 = 1.0 + alpha;
        c.b0 = float((1.0 - cw) / 2.0 / a0);
        c.b1 = float((1.0 - cw) / a0);
        c.b2 = float((1.0 - cw) / 2.0 / a0);
        c.a1 = float(-2.0 * cw / a0);
        c.a2 = float((1.0 - alpha) / a0);
        return c;
    }

    /// Linear magnitude response at `freq`.
    float magnitude(double freq, double sr) const
    {
        double w = 2.0 * M_PI * freq / sr;
        double cw = std::cos(w), sw = std::sin(w);
        double cw2 = std::cos(2 * w), sw2 = std::sin(2 * w);
        double nr = b0 + b1 * cw + b2 * cw2;
        double ni = -(b1 * sw + b2 * sw2);
        double dr = 1.0 + a1 * cw + a2 * cw2;
        double di = -(a1 * sw + a2 * sw2);
        double d = dr * dr + di * di;
        if (d < 1e-20) return 1.f;
        return float(std::sqrt((nr * nr + ni * ni) / d));
    }
};

struct BiquadState {
    float z1 = 0.f, z2 = 0.f;
    inline float process(float x, const BiquadCoeffs &c)
    {
        float y = c.b0 * x + z1;
        z1 = c.b1 * x - c.a1 * y + z2;
        z2 = c.b2 * x - c.a2 * y;
        return y;
    }
    void reset() { z1 = z2 = 0.f; }
};

inline double dbToLin(double db) { return std::pow(10.0, db / 20.0); }
inline double linToDb(double lin) { return 20.0 * std::log10(std::max(lin, 1e-9)); }

} // namespace dsp
