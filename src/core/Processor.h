#pragma once

#include <QString>
#include <QStringList>
#include <QVector>
#include <array>
#include <atomic>
#include <functional>
#include <memory>

struct ParamDesc {
    enum Type { Slider, Toggle, Choice };
    QString id;
    QString label;
    float min = 0.f;
    float max = 1.f;
    float def = 0.f;
    float step = 0.01f;
    QString unit;
    Type type = Slider;
    QStringList choices;
};

/// Real-time audio processor interface. Parameters are lock-free atomics and
/// may be changed from the UI thread at any time while processing runs on the
/// PipeWire real-time data thread.
class Processor {
public:
    static constexpr int kMaxParams = 32;

    virtual ~Processor() = default;

    /// Called before processing starts and whenever the sample rate changes.
    virtual void prepare(double sampleRate, int maxFrames) = 0;

    /// Clear all internal DSP state (used on bypass transitions/reset).
    virtual void reset() = 0;

    /// Process `frames` samples. `in` may contain nullptr entries when a
    /// channel is not connected; `out` always holds valid buffers.
    virtual void process(float **in, float **out, int channels, int frames) = 0;

    void setParam(int idx, float value)
    {
        if (idx >= 0 && idx < kMaxParams)
            m_params[idx].store(value, std::memory_order_relaxed);
    }
    float param(int idx) const
    {
        if (idx >= 0 && idx < kMaxParams)
            return m_params[idx].load(std::memory_order_relaxed);
        return 0.f;
    }

protected:
    std::array<std::atomic<float>, kMaxParams> m_params {};
    double m_rate = 48000.0;
    int m_maxFrames = 0;
};

struct ProcessorInfo {
    QString type;
    QString name;
    QString category;
    QString description;
    QVector<ParamDesc> params;
    QStringList quickParams; // parameters shown as inline controls on the node card
    std::function<std::unique_ptr<Processor>()> create;
};
