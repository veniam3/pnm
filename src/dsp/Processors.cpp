#include "core/ProcessorFactory.h"
#include "dsp/Biquad.h"
#include "dsp/Fft.h"

#include <algorithm>
#include <array>
#include <cmath>
#include <cstring>
#include <vector>

using namespace dsp;

namespace {

constexpr float kMinGain = 1e-6f;

inline float softClip(float x)
{
    // gentle saturation above 1.0
    if (x > 1.f) return 1.f - 1.f / (1.f + (x - 1.f));
    if (x < -1.f) return -1.f + 1.f / (1.f - x - 1.f);
    return x;
}

// ---------------------------------------------------------------------------
// Gain
// ---------------------------------------------------------------------------
class GainProcessor : public Processor {
public:
    void prepare(double sampleRate, int maxFrames) override
    {
        m_rate = sampleRate;
        m_maxFrames = maxFrames;
        m_smooth = 1.f;
    }
    void reset() override { m_smooth = 1.f; }
    void process(float **in, float **out, int channels, int frames) override
    {
        const float target = float(dbToLin(param(0)));
        // short smoothing to avoid zipper noise
        const float coef = float(1.0 - std::exp(-1.0 / (0.008 * m_rate)));
        for (int i = 0; i < frames; ++i) {
            m_smooth += (target - m_smooth) * coef;
            for (int c = 0; c < channels; ++c)
                out[c][i] = in[c][i] * m_smooth;
        }
    }

private:
    float m_smooth = 1.f;
};

// ---------------------------------------------------------------------------
// Volume
// ---------------------------------------------------------------------------
class VolumeProcessor : public Processor {
public:
    void prepare(double sampleRate, int maxFrames) override
    {
        m_rate = sampleRate;
        m_maxFrames = maxFrames;
        m_smooth = param(0) / 100.f;
    }
    void reset() override { m_smooth = param(0) / 100.f; }
    void process(float **in, float **out, int channels, int frames) override
    {
        const float target = param(0) / 100.f;
        const float coef = float(1.0 - std::exp(-1.0 / (0.02 * m_rate)));
        for (int i = 0; i < frames; ++i) {
            m_smooth += (target - m_smooth) * coef;
            for (int c = 0; c < channels; ++c)
                out[c][i] = in[c][i] * m_smooth;
        }
    }

private:
    float m_smooth = 1.f;
};

// ---------------------------------------------------------------------------
// Bass Boost (low shelf + optional dry/wet mix)
// ---------------------------------------------------------------------------
class BassBoostProcessor : public Processor {
public:
    void prepare(double sampleRate, int maxFrames) override
    {
        m_rate = sampleRate;
        m_maxFrames = maxFrames;
        m_lastFreq = m_lastGain = -1.f;
        for (auto &s : m_state) s.reset();
    }
    void reset() override
    {
        for (auto &s : m_state) s.reset();
    }
    void process(float **in, float **out, int channels, int frames) override
    {
        const float freq = param(0);
        const float gain = param(1);
        if (freq != m_lastFreq || gain != m_lastGain) {
            m_lastFreq = freq;
            m_lastGain = gain;
            m_coeff = BiquadCoeffs::lowShelf(m_rate, freq, gain, 0.85);
        }
        for (int c = 0; c < channels && c < 8; ++c) {
            auto &st = m_state[c];
            for (int i = 0; i < frames; ++i)
                out[c][i] = st.process(in[c][i], m_coeff);
        }
    }

private:
    BiquadCoeffs m_coeff = BiquadCoeffs::identity();
    std::array<BiquadState, 8> m_state {};
    float m_lastFreq = -1.f, m_lastGain = -1.f;
};

// ---------------------------------------------------------------------------
// Graphic Equalizer (10 bands + preamp)
// ---------------------------------------------------------------------------
const double kEqBands[10] = {31, 62, 125, 250, 500, 1000, 2000, 4000, 8000, 16000};

class EqualizerProcessor : public Processor {
public:
    void prepare(double sampleRate, int maxFrames) override
    {
        m_rate = sampleRate;
        m_maxFrames = maxFrames;
        m_dirty = true;
        for (auto &ch : m_state)
            for (auto &s : ch) s.reset();
    }
    void reset() override
    {
        for (auto &ch : m_state)
            for (auto &s : ch) s.reset();
    }
    void process(float **in, float **out, int channels, int frames) override
    {
        bool changed = m_dirty;
        float gains[10];
        for (int b = 0; b < 10; ++b) {
            gains[b] = param(1 + b);
            if (gains[b] != m_lastGain[b]) changed = true;
        }
        const float preamp = param(0);
        if (changed) {
            m_dirty = false;
            for (int b = 0; b < 10; ++b) {
                m_lastGain[b] = gains[b];
                m_coeff[b] = BiquadCoeffs::peaking(m_rate, kEqBands[b], gains[b], 1.41);
            }
            m_preamp = float(dbToLin(preamp));
        }
        for (int c = 0; c < channels && c < 8; ++c) {
            for (int i = 0; i < frames; ++i) {
                float s = in[c][i];
                if (std::abs(s) > 1e-8f) {
                    // process the whole filter chain only if signal exists
                    for (int b = 0; b < 10; ++b)
                        s = m_state[c][b].process(s, m_coeff[b]);
                }
                out[c][i] = s * m_preamp;
            }
        }
    }

private:
    std::array<std::array<BiquadState, 10>, 8> m_state {};
    std::array<BiquadCoeffs, 10> m_coeff {};
    std::array<float, 10> m_lastGain {};
    bool m_dirty = true;
    float m_preamp = 1.f;
};

// ---------------------------------------------------------------------------
// Compressor (stereo linked)
// ---------------------------------------------------------------------------
class CompressorProcessor : public Processor {
public:
    void prepare(double sampleRate, int maxFrames) override
    {
        m_rate = sampleRate;
        m_maxFrames = maxFrames;
        m_env = 0.f;
        m_gain = 1.f;
    }
    void reset() override { m_env = 0.f; m_gain = 1.f; }
    void process(float **in, float **out, int channels, int frames) override
    {
        const float threshold = param(0);
        const float ratio = std::max(1.f, param(1));
        const float attackMs = std::max(0.1f, param(2));
        const float releaseMs = std::max(1.f, param(3));
        const float makeupDb = param(4);
        const float knee = std::max(0.f, param(5));
        const float makeup = float(dbToLin(makeupDb));
        const float aCoef = float(std::exp(-1.0 / (attackMs * 0.001 * m_rate)));
        const float rCoef = float(std::exp(-1.0 / (releaseMs * 0.001 * m_rate)));
        for (int i = 0; i < frames; ++i) {
            float peak = 0.f;
            for (int c = 0; c < channels; ++c)
                peak = std::max(peak, std::abs(in[c][i]));
            if (peak > m_env)
                m_env = aCoef * m_env + (1.f - aCoef) * peak;
            else
                m_env = rCoef * m_env + (1.f - rCoef) * peak;

            float xDb = 20.f * std::log10(std::max(m_env, 1e-7f));
            float over = xDb - threshold;
            float outDb = 0.f;
            if (knee > 0.f) {
                if (over <= -knee * 0.5f) outDb = 0.f;
                else if (over >= knee * 0.5f) outDb = over;
                else outDb = (over + knee * 0.5f) * (over + knee * 0.5f) / (2.f * knee);
            } else {
                outDb = std::max(0.f, over);
            }
            float reductionDb = outDb * (1.f - 1.f / ratio);
            float g = float(dbToLin(-reductionDb)) * makeup;
            // tiny smoothing of gain to reduce distortion
            m_gain += (g - m_gain) * 0.5f;
            for (int c = 0; c < channels; ++c)
                out[c][i] = softClip(in[c][i] * m_gain);
        }
    }

private:
    float m_env = 0.f, m_gain = 1.f;
};

// ---------------------------------------------------------------------------
// Limiter (brickwall style, instant attack, soft release)
// ---------------------------------------------------------------------------
class LimiterProcessor : public Processor {
public:
    void prepare(double sampleRate, int maxFrames) override
    {
        m_rate = sampleRate;
        m_maxFrames = maxFrames;
        m_env = 0.f;
    }
    void reset() override { m_env = 0.f; }
    void process(float **in, float **out, int channels, int frames) override
    {
        const float ceiling = float(dbToLin(param(0)));
        const float relMs = std::max(0.5f, param(1));
        const float rCoef = float(std::exp(-1.0 / (relMs * 0.001 * m_rate)));
        for (int i = 0; i < frames; ++i) {
            float peak = 0.f;
            for (int c = 0; c < channels; ++c)
                peak = std::max(peak, std::abs(in[c][i]));
            if (peak > m_env) m_env = peak;
            else m_env = rCoef * m_env + (1.f - rCoef) * peak;
            float gain = 1.f;
            if (m_env > ceiling)
                gain = ceiling / m_env;
            for (int c = 0; c < channels; ++c) {
                float y = in[c][i] * gain;
                // hard ceiling protection
                y = std::clamp(y, -ceiling, ceiling);
                out[c][i] = y;
            }
        }
    }

private:
    float m_env = 0.f;
};

// ---------------------------------------------------------------------------
// Noise Gate
// ---------------------------------------------------------------------------
class NoiseGateProcessor : public Processor {
public:
    void prepare(double sampleRate, int maxFrames) override
    {
        m_rate = sampleRate;
        m_maxFrames = maxFrames;
        m_env = 0.f;
        m_gain = 0.f;
    }
    void reset() override { m_env = 0.f; m_gain = 0.f; }
    void process(float **in, float **out, int channels, int frames) override
    {
        const float thresholdLin = float(dbToLin(param(0)));
        const float attackMs = std::max(0.1f, param(1));
        const float releaseMs = std::max(1.f, param(2));
        const float rangeLin = float(dbToLin(param(3)));
        const float detCoef = float(std::exp(-1.0 / (0.005 * m_rate)));
        const float aCoef = float(std::exp(-1.0 / (attackMs * 0.001 * m_rate)));
        const float rCoef = float(std::exp(-1.0 / (releaseMs * 0.001 * m_rate)));
        for (int i = 0; i < frames; ++i) {
            float peak = 0.f;
            for (int c = 0; c < channels; ++c)
                peak = std::max(peak, std::abs(in[c][i]));
            m_env = detCoef * m_env + (1.f - detCoef) * peak;
            bool open = m_env > thresholdLin;
            float target = open ? 1.f : rangeLin;
            if (target > m_gain) m_gain = aCoef * m_gain + (1.f - aCoef) * target;
            else m_gain = rCoef * m_gain + (1.f - rCoef) * target;
            for (int c = 0; c < channels; ++c)
                out[c][i] = in[c][i] * m_gain;
        }
    }

private:
    float m_env = 0.f, m_gain = 0.f;
};

// ---------------------------------------------------------------------------
// Noise Suppression — lightweight STFT spectral gate
// ---------------------------------------------------------------------------
class NoiseSuppressionProcessor : public Processor {
    static constexpr int N = 1024;
    static constexpr int Hop = 256;
    static constexpr int Bins = N / 2 + 1;

    struct Chan {
        std::array<float, N> inRing {};
        std::array<float, N> outRing {};
        std::array<float, N> fftRe {}, fftIm {};
        std::array<float, Bins> noiseFloor {};
        std::array<float, Bins> gainSmooth {};
        std::array<float, N> window {};
        int inPos = 0;
        int outPos = 0;
        int sinceFrame = 0;
        bool primed = false;
    };

public:
    void prepare(double sampleRate, int maxFrames) override
    {
        m_rate = sampleRate;
        m_maxFrames = maxFrames;
        for (int i = 0; i < N; ++i)
            m_window[i] = float(std::sqrt(0.5 - 0.5 * std::cos(2.0 * M_PI * i / N)));
        m_chan = {};
    }
    void reset() override { m_chan = {}; }
    void process(float **in, float **out, int channels, int frames) override
    {
        const float strength = std::clamp(param(0) / 100.f, 0.f, 1.f);
        const float threshold = 0.7f + strength * 2.5f;
        const float atten = float(dbToLin(-6.0 - strength * 50.0));
        for (int ch = 0; ch < channels; ++ch) {
            Chan &c = m_chan[ch];
            for (int i = 0; i < frames; ++i) {
                c.inRing[c.inPos] = in[ch][i];
                c.inPos = (c.inPos + 1) % N;
                c.sinceFrame++;
                if (c.sinceFrame >= Hop) {
                    c.sinceFrame = 0;
                    processFrame(c, threshold, atten);
                }
                float v = c.outRing[c.outPos];
                c.outRing[c.outPos] = 0.f;
                c.outPos = (c.outPos + 1) % N;
                out[ch][i] = v;
            }
        }
    }

private:
    void processFrame(Chan &c, float threshold, float atten)
    {
        // windowed analysis of the most recent N input samples
        for (int i = 0; i < N; ++i) {
            int idx = (c.inPos + i) % N;
            c.fftRe[i] = c.inRing[idx] * m_window[i];
            c.fftIm[i] = 0.f;
        }
        m_fft.forward(c.fftRe.data(), c.fftIm.data());

        for (int b = 0; b < Bins; ++b) {
            float mag = std::sqrt(c.fftRe[b] * c.fftRe[b] + c.fftIm[b] * c.fftIm[b]);
            // noise floor tracker: fast down, very slow up
            float &nf = c.noiseFloor[b];
            if (mag < nf) nf = 0.92f * nf + 0.08f * mag;
            else nf = 0.9995f * nf + 0.0005f * mag;

            float g = 1.f;
            if (mag > kMinGain) {
                float snr = (mag - nf * threshold) / (mag + 1e-9f);
                g = std::clamp(snr, atten, 1.f);
            } else {
                g = atten;
            }
            c.gainSmooth[b] = c.gainSmooth[b] * 0.6f + g * 0.4f;
            float gg = c.gainSmooth[b];
            c.fftRe[b] *= gg;
            c.fftIm[b] *= gg;
        }
        c.fftIm[0] = 0.f;
        c.fftIm[N / 2] = 0.f;
        for (int b = 1; b < N / 2; ++b) {
            c.fftRe[N - b] = c.fftRe[b];
            c.fftIm[N - b] = -c.fftIm[b];
        }
        m_fft.inverse(c.fftRe.data(), c.fftIm.data());

        // Overlap-add using sqrt-Hann analysis + synthesis windows (COLA for 75% overlap: sum = 2.0).
        // The frame covers output times [outPos + 1 - N, outPos]; the next sample to emit is outPos.
        int outWrite = (c.outPos + 1) % N;
        for (int i = 0; i < N; ++i) {
            int idx = (outWrite + i) % N;
            c.outRing[idx] += c.fftRe[i] * m_window[i] * 0.5f;
        }
    }

    std::array<float, N> m_window {};
    std::array<Chan, 8> m_chan {};
    Fft<N> m_fft;
};

// ---------------------------------------------------------------------------
// Stereo Balance
// ---------------------------------------------------------------------------
class BalanceProcessor : public Processor {
public:
    void prepare(double sampleRate, int maxFrames) override
    {
        m_rate = sampleRate;
        m_maxFrames = maxFrames;
    }
    void reset() override {}
    void process(float **in, float **out, int channels, int frames) override
    {
        const float b = std::clamp(param(0) / 100.f, -1.f, 1.f);
        float gl = 1.f, gr = 1.f;
        if (b > 0.f) gl = 1.f - b;
        else gr = 1.f + b;
        for (int c = 0; c < channels; ++c) {
            float g = 1.f;
            if (channels == 2) g = (c == 0) ? gl : gr;
            for (int i = 0; i < frames; ++i)
                out[c][i] = in[c][i] * g;
        }
    }
};

// ---------------------------------------------------------------------------
// Channel Mixer (stereo matrix)
// ---------------------------------------------------------------------------
class ChannelMixerProcessor : public Processor {
public:
    void prepare(double sampleRate, int maxFrames) override
    {
        m_rate = sampleRate;
        m_maxFrames = maxFrames;
    }
    void reset() override {}
    void process(float **in, float **out, int channels, int frames) override
    {
        if (channels < 2) {
            std::memcpy(out[0], in[0], sizeof(float) * frames);
            return;
        }
        const float ll = param(0) / 100.f, lr = param(1) / 100.f;
        const float rl = param(2) / 100.f, rr = param(3) / 100.f;
        for (int i = 0; i < frames; ++i) {
            float l = in[0][i], r = in[1][i];
            out[0][i] = l * ll + r * lr;
            out[1][i] = l * rl + r * rr;
        }
        for (int c = 2; c < channels; ++c)
            std::memcpy(out[c], in[c], sizeof(float) * frames);
    }
};

// ---------------------------------------------------------------------------
// Simple Reverb (Schroeder: 4 combs + 2 allpass per channel)
// ---------------------------------------------------------------------------
class ReverbProcessor : public Processor {
    static constexpr int kCombCount = 4;
    static constexpr int kAllpassCount = 2;
    static constexpr int kMaxDelay = 16384;

    struct Comb {
        std::vector<float> buf;
        int pos = 0;
        float lp = 0.f;
    };
    struct Allpass {
        std::vector<float> buf;
        int pos = 0;
    };

public:
    void prepare(double sampleRate, int maxFrames) override
    {
        m_rate = sampleRate;
        m_maxFrames = maxFrames;
        for (int c = 0; c < 8; ++c) {
            for (int i = 0; i < kCombCount; ++i)
                m_comb[c][i].buf.assign(kMaxDelay, 0.f), m_comb[c][i].pos = 0, m_comb[c][i].lp = 0;
            for (int i = 0; i < kAllpassCount; ++i)
                m_ap[c][i].buf.assign(2048, 0.f), m_ap[c][i].pos = 0;
            m_pre[c].assign(int(m_rate * 0.12) + 1, 0.f);
            m_prePos[c] = 0;
        }
        m_lastRoom = m_lastDamp = -1.f;
    }
    void reset() override
    {
        for (int c = 0; c < 8; ++c) {
            for (int i = 0; i < kCombCount; ++i) {
                std::fill(m_comb[c][i].buf.begin(), m_comb[c][i].buf.end(), 0.f);
                m_comb[c][i].pos = 0;
                m_comb[c][i].lp = 0.f;
            }
            for (int i = 0; i < kAllpassCount; ++i) {
                std::fill(m_ap[c][i].buf.begin(), m_ap[c][i].buf.end(), 0.f);
                m_ap[c][i].pos = 0;
            }
            std::fill(m_pre[c].begin(), m_pre[c].end(), 0.f);
            m_prePos[c] = 0;
        }
    }
    void process(float **in, float **out, int channels, int frames) override
    {
        const float mix = std::clamp(param(0) / 100.f, 0.f, 1.f);
        const float room = std::clamp(param(1) / 100.f, 0.f, 1.f);
        const float damp = std::clamp(param(2) / 100.f, 0.f, 1.f);
        const int preSamples = std::clamp(int(param(3) * 0.001 * m_rate), 0, int(m_rate * 0.12));
        const float coeffScale = float(m_rate / 44100.0);
        static const int combBase[kCombCount] = {1116, 1188, 1277, 1356};
        static const int apBase[kAllpassCount] = {556, 441};
        const float feedback = 0.70f + 0.25f * room;
        const float lpCoef = 0.05f + 0.85f * (1.f - damp);

        for (int ch = 0; ch < channels && ch < 8; ++ch) {
            const bool rightOffset = (ch % 2 == 1);
            auto &pre = m_pre[ch];
            int preLen = int(pre.size());
            for (int i = 0; i < frames; ++i) {
                float x = in[ch][i];
                float wet = 0.f;
                // predelay
                int preRead = (m_prePos[ch] + preLen - 1 - preSamples) % preLen;
                float delayed = pre[preRead];
                pre[m_prePos[ch]] = x;
                m_prePos[ch] = (m_prePos[ch] + 1) % preLen;

                for (int k = 0; k < kCombCount; ++k) {
                    Comb &cb = m_comb[ch][k];
                    int len = std::clamp(int((combBase[k] + (rightOffset ? 23 : 0)) * coeffScale), 8, kMaxDelay - 1);
                    int rp = (cb.pos + kMaxDelay - len) % kMaxDelay;
                    float y = cb.buf[rp];
                    cb.lp = cb.lp + lpCoef * (y - cb.lp);
                    cb.buf[cb.pos] = delayed + cb.lp * feedback;
                    cb.pos = (cb.pos + 1) % kMaxDelay;
                    wet += y;
                }
                wet *= 0.25f;
                for (int k = 0; k < kAllpassCount; ++k) {
                    Allpass &ap = m_ap[ch][k];
                    int len = std::clamp(int(apBase[k] * coeffScale), 4, 2047);
                    int rp = (ap.pos + 2048 - len) % 2048;
                    float bufout = ap.buf[rp];
                    float w = wet + bufout * -0.5f;
                    ap.buf[ap.pos] = w;
                    wet = bufout + w * 0.5f;
                    ap.pos = (ap.pos + 1) % 2048;
                }
                out[ch][i] = x * (1.f - mix * 0.5f) + wet * mix;
            }
        }
    }

private:
    std::array<std::array<Comb, kCombCount>, 8> m_comb {};
    std::array<std::array<Allpass, kAllpassCount>, 8> m_ap {};
    std::array<std::vector<float>, 8> m_pre {};
    std::array<int, 8> m_prePos {};
    float m_lastRoom = -1.f, m_lastDamp = -1.f;
};

// ---------------------------------------------------------------------------
// Simple Delay
// ---------------------------------------------------------------------------
class DelayProcessor : public Processor {
public:
    void prepare(double sampleRate, int maxFrames) override
    {
        m_rate = sampleRate;
        m_maxFrames = maxFrames;
        m_bufLen = int(m_rate * 2.05) + 4;
        for (auto &b : m_buf) {
            b.assign(m_bufLen, 0.f);
        }
        m_write = 0;
        m_lastTime = -1.f;
        m_read.x = 0;
    }
    void reset() override
    {
        for (auto &b : m_buf) std::fill(b.begin(), b.end(), 0.f);
        m_write = 0;
    }
    void process(float **in, float **out, int channels, int frames) override
    {
        const float timeMs = param(0);
        const float feedback = std::clamp(param(1) / 100.f, 0.f, 0.95f);
        const float mix = std::clamp(param(2) / 100.f, 0.f, 1.f);
        float delaySamples = std::clamp(timeMs * 0.001f * float(m_rate), 1.f, float(m_bufLen - 4));
        for (int i = 0; i < frames; ++i) {
            for (int c = 0; c < channels && c < 8; ++c) {
                auto &buf = m_buf[c];
                float readPos = float(m_write) - delaySamples;
                while (readPos < 0.f) readPos += float(m_bufLen);
                int i0 = int(readPos) % m_bufLen;
                int i1 = (i0 + 1) % m_bufLen;
                float frac = readPos - std::floor(readPos);
                float delayed = buf[i0] * (1.f - frac) + buf[i1] * frac;
                float x = in[c][i];
                buf[m_write] = x + delayed * feedback;
                out[c][i] = x * (1.f - mix) + delayed * mix;
            }
            m_write = (m_write + 1) % m_bufLen;
        }
    }

private:
    std::array<std::vector<float>, 8> m_buf {};
    int m_bufLen = 0;
    int m_write = 0;
    float m_lastTime = -1.f;
    struct { float x = 0; } m_read;
};

// ---------------------------------------------------------------------------
// Descriptors
// ---------------------------------------------------------------------------
ParamDesc slider(const QString &id, const QString &label, float min, float max, float def,
                 const QString &unit = {}, float step = 0.01f)
{
    ParamDesc d;
    d.id = id;
    d.label = label;
    d.min = min;
    d.max = max;
    d.def = def;
    d.unit = unit;
    d.step = step;
    d.type = ParamDesc::Slider;
    return d;
}

QVector<ProcessorInfo> buildInfos()
{
    QVector<ProcessorInfo> v;

    {
        ProcessorInfo i;
        i.type = "equalizer";
        i.name = "Equalizer";
        i.category = "Tone";
        i.description = "10-band graphic equalizer with preamp";
        i.params.append(slider("preamp", "Preamp", -12, 12, 0, "dB", 0.1f));
        const QStringList bandNames = {"31 Hz", "62 Hz", "125 Hz", "250 Hz", "500 Hz", "1 kHz", "2 kHz", "4 kHz", "8 kHz", "16 kHz"};
        for (const auto &n : bandNames)
            i.params.append(slider("band_" + n.section(' ', 0, 0), n, -12, 12, 0, "dB", 0.1f));
        i.quickParams = {"preamp", "band_31", "band_62", "band_125", "band_250", "band_500",
                         "band_1", "band_2", "band_4", "band_8", "band_16"};
        i.create = [] { return std::make_unique<EqualizerProcessor>(); };
        v.append(i);
    }
    {
        ProcessorInfo i;
        i.type = "compressor";
        i.name = "Compressor";
        i.category = "Dynamics";
        i.description = "Stereo-linked dynamics compressor";
        i.params = {
            slider("threshold", "Threshold", -60, 0, -18, "dB", 0.1f),
            slider("ratio", "Ratio", 1, 20, 4, ":1", 0.1f),
            slider("attack", "Attack", 0.1f, 100, 10, "ms", 0.1f),
            slider("release", "Release", 10, 1000, 150, "ms", 1.0f),
            slider("makeup", "Makeup gain", 0, 24, 0, "dB", 0.1f),
            slider("knee", "Knee", 0, 12, 6, "dB", 0.1f),
        };
        i.quickParams = {"threshold", "ratio", "makeup"};
        i.create = [] { return std::make_unique<CompressorProcessor>(); };
        v.append(i);
    }
    {
        ProcessorInfo i;
        i.type = "limiter";
        i.name = "Limiter";
        i.category = "Dynamics";
        i.description = "Hard ceiling limiter with release control";
        i.params = {
            slider("ceiling", "Ceiling", -24, 0, -1, "dB", 0.1f),
            slider("release", "Release", 0.5f, 500, 60, "ms", 0.5f),
        };
        i.quickParams = {"ceiling", "release"};
        i.create = [] { return std::make_unique<LimiterProcessor>(); };
        v.append(i);
    }
    {
        ProcessorInfo i;
        i.type = "noiseGate";
        i.name = "Noise Gate";
        i.category = "Dynamics";
        i.description = "Silences signal below threshold";
        i.params = {
            slider("threshold", "Threshold", -80, 0, -45, "dB", 0.1f),
            slider("attack", "Attack", 0.1f, 100, 5, "ms", 0.1f),
            slider("release", "Release", 10, 1000, 150, "ms", 1.0f),
            slider("range", "Closed level", -60, 0, -40, "dB", 0.1f),
        };
        i.quickParams = {"threshold", "range"};
        i.create = [] { return std::make_unique<NoiseGateProcessor>(); };
        v.append(i);
    }
    {
        ProcessorInfo i;
        i.type = "noiseSuppression";
        i.name = "Noise Suppression";
        i.category = "Dynamics";
        i.description = "Spectral gate for steady background noise";
        i.params = {
            slider("strength", "Strength", 0, 100, 50, "%", 1.0f),
        };
        i.quickParams = {"strength"};
        i.create = [] { return std::make_unique<NoiseSuppressionProcessor>(); };
        v.append(i);
    }
    {
        ProcessorInfo i;
        i.type = "bassBoost";
        i.name = "Bass Boost";
        i.category = "Tone";
        i.description = "Low-shelf boost";
        i.params = {
            slider("freq", "Frequency", 40, 250, 100, "Hz", 1.0f),
            slider("gain", "Boost", 0, 18, 6, "dB", 0.1f),
        };
        i.quickParams = {"freq", "gain"};
        i.create = [] { return std::make_unique<BassBoostProcessor>(); };
        v.append(i);
    }
    {
        ProcessorInfo i;
        i.type = "gain";
        i.name = "Gain";
        i.category = "Level";
        i.description = "Simple gain stage";
        i.params = { slider("gain", "Gain", -24, 24, 0, "dB", 0.1f) };
        i.quickParams = {"gain"};
        i.create = [] { return std::make_unique<GainProcessor>(); };
        v.append(i);
    }
    {
        ProcessorInfo i;
        i.type = "volume";
        i.name = "Volume";
        i.category = "Level";
        i.description = "Smoothed volume control";
        i.params = { slider("volume", "Volume", 0, 150, 100, "%", 1.0f) };
        i.quickParams = {"volume"};
        i.create = [] { return std::make_unique<VolumeProcessor>(); };
        v.append(i);
    }
    {
        ProcessorInfo i;
        i.type = "balance";
        i.name = "Stereo Balance";
        i.category = "Level";
        i.description = "Left / right balance";
        i.params = { slider("balance", "Balance", -100, 100, 0, "", 1.0f) };
        i.quickParams = {"balance"};
        i.create = [] { return std::make_unique<BalanceProcessor>(); };
        v.append(i);
    }
    {
        ProcessorInfo i;
        i.type = "channelMixer";
        i.name = "Channel Mixer";
        i.category = "Level";
        i.description = "Stereo routing matrix";
        i.params = {
            slider("ll", "Left ← Left", 0, 150, 100, "%", 1.0f),
            slider("lr", "Left ← Right", 0, 150, 0, "%", 1.0f),
            slider("rl", "Right ← Left", 0, 150, 0, "%", 1.0f),
            slider("rr", "Right ← Right", 0, 150, 100, "%", 1.0f),
        };
        i.quickParams = {"ll", "lr", "rl", "rr"};
        i.create = [] { return std::make_unique<ChannelMixerProcessor>(); };
        v.append(i);
    }
    {
        ProcessorInfo i;
        i.type = "reverb";
        i.name = "Reverb";
        i.category = "Time & Space";
        i.description = "Simple Schroeder reverb";
        i.params = {
            slider("mix", "Mix", 0, 100, 25, "%", 1.0f),
            slider("room", "Room size", 0, 100, 60, "%", 1.0f),
            slider("damp", "Damping", 0, 100, 40, "%", 1.0f),
            slider("predelay", "Pre-delay", 0, 100, 10, "ms", 1.0f),
        };
        i.quickParams = {"mix", "room", "predelay"};
        i.create = [] { return std::make_unique<ReverbProcessor>(); };
        v.append(i);
    }
    {
        ProcessorInfo i;
        i.type = "delay";
        i.name = "Delay";
        i.category = "Time & Space";
        i.description = "Feedback delay line";
        i.params = {
            slider("time", "Time", 1, 2000, 300, "ms", 1.0f),
            slider("feedback", "Feedback", 0, 95, 35, "%", 1.0f),
            slider("mix", "Mix", 0, 100, 25, "%", 1.0f),
        };
        i.quickParams = {"time", "feedback", "mix"};
        i.create = [] { return std::make_unique<DelayProcessor>(); };
        v.append(i);
    }

    return v;
}

} // namespace

const QVector<ProcessorInfo> &ProcessorFactory::infos()
{
    static const QVector<ProcessorInfo> s = buildInfos();
    return s;
}

const ProcessorInfo *ProcessorFactory::find(const QString &type)
{
    for (const auto &i : infos())
        if (i.type == type) return &i;
    return nullptr;
}

std::unique_ptr<Processor> ProcessorFactory::create(const QString &type)
{
    const ProcessorInfo *info = find(type);
    if (!info) return nullptr;
    auto p = info->create();
    for (int i = 0; i < info->params.size() && i < Processor::kMaxParams; ++i)
        p->setParam(i, info->params[i].def);
    return p;
}
