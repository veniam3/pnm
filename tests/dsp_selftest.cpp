// Offline sanity tests for the built-in DSP processors.
#include "core/ProcessorFactory.h"

#include <QString>
#include <algorithm>
#include <cmath>
#include <cstdio>
#include <memory>
#include <vector>

namespace {

int g_failures = 0;

void check(bool cond, const char *what)
{
    if (!cond) {
        ++g_failures;
        std::printf("  FAIL: %s\n", what);
    } else {
        std::printf("  ok:   %s\n", what);
    }
}

constexpr int kSR = 48000;
constexpr int kFrames = 1024;

struct Buffers {
    std::vector<float> l, r, bl, br;
    float *in[2];
    float *out[2];
    Buffers() : l(kFrames), r(kFrames), bl(kFrames), br(kFrames)
    {
        in[0] = l.data(); in[1] = r.data();
        out[0] = bl.data(); out[1] = br.data();
    }
    void silenceOut()
    {
        std::fill(bl.begin(), bl.end(), 0.f);
        std::fill(br.begin(), br.end(), 0.f);
    }
};

void fillSine(Buffers &b, float amp, double freq, double phase0 = 0.0)
{
    for (int i = 0; i < kFrames; ++i) {
        float v = float(amp * std::sin(2.0 * M_PI * freq * (phase0 + i) / kSR));
        b.l[i] = v;
        b.r[i] = v;
    }
}

void fillNoise(Buffers &b, float amp, unsigned seed)
{
    for (int i = 0; i < kFrames; ++i) {
        seed = seed * 1664525u + 1013904223u;
        float v = (float((seed >> 8) & 0xffff) / 32768.f - 1.f) * amp;
        b.l[i] = v;
        b.r[i] = v;
    }
}

double rms(const std::vector<float> &v)
{
    double s = 0;
    for (float x : v) s += double(x) * x;
    return std::sqrt(s / v.size());
}

double peak(const std::vector<float> &v)
{
    double p = 0;
    for (float x : v) p = std::max(p, double(std::abs(x)));
    return p;
}

bool finite(const Buffers &b)
{
    for (float x : b.bl)
        if (!std::isfinite(x)) return false;
    for (float x : b.br)
        if (!std::isfinite(x)) return false;
    return true;
}

void runBlocks(Processor &p, Buffers &b, int blocks)
{
    for (int i = 0; i < blocks; ++i) {
        b.silenceOut();
        p.process(b.in, b.out, 2, kFrames);
    }
}

void setParams(Processor &p, const QString &type, std::initializer_list<float> vals)
{
    const auto *info = ProcessorFactory::find(type);
    int i = 0;
    for (float v : vals) {
        if (info && i < info->params.size()) p.setParam(i, v);
        ++i;
    }
}

} // namespace

int main()
{
    std::printf("DSP self test\n");
    Buffers b;

    // ---- Gain ----
    {
        auto p = ProcessorFactory::create("gain");
        p->prepare(kSR, kFrames);
        setParams(*p, "gain", {-12.f});
        fillSine(b, 0.5f, 1000.f);
        runBlocks(*p, b, 30);
        check(std::abs(peak(b.bl) - 0.125) < 0.01, "gain -12 dB scales by 0.25");
        setParams(*p, "gain", {6.f});
        runBlocks(*p, b, 30);
        check(std::abs(peak(b.bl) - 1.0) < 0.05, "gain +6 dB scales by 2");
    }

    // ---- Volume ----
    {
        auto p = ProcessorFactory::create("volume");
        p->prepare(kSR, kFrames);
        p->setParam(0, 50.f);
        fillSine(b, 0.4f, 1000.f);
        runBlocks(*p, b, 10);
        check(std::abs(peak(b.bl) - 0.2) < 0.01, "volume 50% scales by 0.5");
    }

    // ---- Balance ----
    {
        auto p = ProcessorFactory::create("balance");
        p->prepare(kSR, kFrames);
        p->setParam(0, -100.f);
        fillSine(b, 0.4f, 1000.f);
        b.silenceOut();
        p->process(b.in, b.out, 2, kFrames);
        check(std::abs(peak(b.bl) - 0.4) < 0.01 && peak(b.br) < 1e-4, "balance hard left");
    }

    // ---- Channel mixer (swap) ----
    {
        auto p = ProcessorFactory::create("channelMixer");
        p->prepare(kSR, kFrames);
        setParams(*p, "channelMixer", {0.f, 100.f, 100.f, 0.f});
        for (int i = 0; i < kFrames; ++i) { b.l[i] = 0.3f; b.r[i] = -0.2f; }
        b.silenceOut();
        p->process(b.in, b.out, 2, kFrames);
        check(std::abs(b.bl[0] + 0.2f) < 1e-5 && std::abs(b.br[0] - 0.3f) < 1e-5, "channel mixer swaps L/R");
    }

    // ---- Equalizer ----
    {
        auto p = ProcessorFactory::create("equalizer");
        p->prepare(kSR, kFrames);
        p->setParam(6, 6.f); // 1 kHz band
        fillSine(b, 0.2f, 1000.f);
        runBlocks(*p, b, 30);
        check(std::abs(peak(b.bl) - 0.4) < 0.05, "EQ +6 dB at 1 kHz");
        p->setParam(6, -6.f); p->setParam(0, 0.f);
        runBlocks(*p, b, 30);
        check(std::abs(peak(b.bl) - 0.2) < 0.06, "EQ flat after reset to 0 dB");
    }

    // ---- Bass boost ----
    {
        auto p = ProcessorFactory::create("bassBoost");
        p->prepare(kSR, kFrames);
        setParams(*p, "bassBoost", {100.f, 12.f});
        fillSine(b, 0.1f, 80.f);
        runBlocks(*p, b, 40);
        check(peak(b.bl) > 0.25, "bass boost raises low frequencies");
    }

    // ---- Compressor ----
    {
        auto p = ProcessorFactory::create("compressor");
        p->prepare(kSR, kFrames);
        setParams(*p, "compressor", {-30.f, 8.f, 1.f, 50.f, 0.f, 0.f});
        fillSine(b, 0.5f, 1000.f);
        runBlocks(*p, b, 60);
        const double outPeak = peak(b.bl);
        check(outPeak < 0.35 && outPeak > 0.02, "compressor reduces loud signal");
    }

    // ---- Limiter ----
    {
        auto p = ProcessorFactory::create("limiter");
        p->prepare(kSR, kFrames);
        setParams(*p, "limiter", {-6.f, 50.f});
        fillSine(b, 1.0f, 1000.f);
        runBlocks(*p, b, 20);
        check(peak(b.bl) <= std::pow(10.0, -6.0 / 20.0) + 1e-3, "limiter respects ceiling");
    }

    // ---- Noise gate ----
    {
        auto p = ProcessorFactory::create("noiseGate");
        p->prepare(kSR, kFrames);
        setParams(*p, "noiseGate", {-30.f, 1.f, 10.f, -40.f});
        fillSine(b, 0.005f, 1000.f);
        runBlocks(*p, b, 30);
        check(peak(b.bl) < 0.004, "noise gate closes below threshold");
        setParams(*p, "noiseGate", {-30.f, 1.f, 10.f, -40.f});
        fillSine(b, 0.5f, 1000.f);
        runBlocks(*p, b, 10);
        check(peak(b.bl) > 0.4, "noise gate opens above threshold");
    }

    // ---- Noise suppression ----
    {
        auto p = ProcessorFactory::create("noiseSuppression");
        p->prepare(kSR, kFrames);
        p->setParam(0, 60.f);
        fillNoise(b, 0.02f, 42);
        runBlocks(*p, b, 8);
        fillSine(b, 0.4f, 1000.f);
        runBlocks(*p, b, 20);
        check(finite(b), "noise suppression produces finite output");
        check(rms(b.bl) > 0.1, "noise suppression passes speech-level signal");
    }

    // ---- Reverb ----
    {
        auto p = ProcessorFactory::create("reverb");
        p->prepare(kSR, kFrames);
        setParams(*p, "reverb", {50.f, 70.f, 30.f, 10.f});
        for (int blk = 0; blk < 4; ++blk) {
            std::fill(b.l.begin(), b.l.end(), 0.f);
            std::fill(b.r.begin(), b.r.end(), 0.f);
            if (blk == 0) { b.l[0] = 0.8f; b.r[0] = 0.8f; }
            b.silenceOut();
            p->process(b.in, b.out, 2, kFrames);
            if (blk == 3)
                check(rms(b.bl) > 1e-4, "reverb produces a decaying tail");
        }
    }

    // ---- Delay ----
    {
        auto p = ProcessorFactory::create("delay");
        p->prepare(kSR, kFrames);
        setParams(*p, "delay", {10.f, 0.f, 100.f}); // 10 ms = 480 samples
        std::fill(b.l.begin(), b.l.end(), 0.f);
        std::fill(b.r.begin(), b.r.end(), 0.f);
        b.l[0] = 1.f; b.r[0] = 1.f;
        b.silenceOut();
        p->process(b.in, b.out, 2, kFrames);
        check(b.bl[0] < 0.01f && std::abs(b.bl[480]) > 0.5f, "delay emits at the configured time");
        check(std::abs(b.br[480]) > 0.5f, "delay processes both channels");
    }

    // ---- extreme parameters stay finite for every processor ----
    for (const auto &info : ProcessorFactory::infos()) {
        for (int extreme = 0; extreme < 2; ++extreme) {
            auto p = ProcessorFactory::create(info.type);
            p->prepare(kSR, kFrames);
            for (int i = 0; i < info.params.size(); ++i)
                p->setParam(i, extreme == 0 ? info.params[i].min : info.params[i].max);
            fillNoise(b, 0.5f, 99);
            bool ok = true;
            for (int blk = 0; blk < 5; ++blk) {
                b.silenceOut();
                p->process(b.in, b.out, 2, kFrames);
                ok = ok && finite(b);
            }
            check(ok, qPrintable(QString("extreme params finite: %1 (%2)").arg(info.type, extreme == 0 ? "min" : "max")));
        }
    }

    std::printf("\n%s (%d failures)\n", g_failures == 0 ? "ALL PASSED" : "FAILED", g_failures);
    return g_failures == 0 ? 0 : 1;
}
