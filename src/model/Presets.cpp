#include "Presets.h"

#include <QJsonObject>

namespace {

QJsonObject params(std::initializer_list<QPair<QString, double>> list)
{
    QJsonObject o;
    for (const auto &p : list)
        o.insert(p.first, p.second);
    return o;
}

PresetNode proc(const QString &type, const QString &title, int channels = 2,
                QJsonObject p = {})
{
    PresetNode n;
    n.kind = "processor";
    n.type = type;
    n.title = title;
    n.channels = channels;
    n.params = p;
    return n;
}

PresetNode virt(const QString &kind, const QString &title, int channels = 2)
{
    PresetNode n;
    n.kind = kind;
    n.title = title;
    n.channels = channels;
    return n;
}

PresetNode ext(const QString &role, const QString &title, int channels = 2)
{
    PresetNode n;
    n.kind = "external";
    n.role = role;
    n.title = title;
    n.channels = channels;
    return n;
}

void chain(PresetDef &d, int from, int to, int channels = 2)
{
    const QStringList chans = {"FL", "FR"};
    for (int c = 0; c < channels && c < 2; ++c) {
        PresetEdge e;
        e.from = from;
        e.fromChannel = chans[c];
        e.to = to;
        e.toChannel = chans[c];
        d.edges.append(e);
    }
}

QVector<PresetDef> build()
{
    QVector<PresetDef> v;

    // 1. Clean microphone
    {
        PresetDef d;
        d.name = "Clean microphone";
        d.description = "Noise suppression, gate, gentle EQ and compression for a clean vocal signal";
        d.nodes = {
            ext("input", "Microphone"),
            proc("equalizer", "Voice EQ", 2, params({{"preamp", 0}, {"band_31", -6}, {"band_62", -4},
                                                     {"band_125", -2}, {"band_250", 0}, {"band_500", 0},
                                                     {"band_1", 1}, {"band_2", 2}, {"band_4", 2},
                                                     {"band_8", 1}, {"band_16", 0}})),
            proc("noiseSuppression", "Noise Suppression", 2, params({{"strength", 55}})),
            proc("noiseGate", "Noise Gate", 2, params({{"threshold", -50}, {"attack", 5}, {"release", 180}, {"range", -40}})),
            proc("compressor", "Compressor", 2, params({{"threshold", -20}, {"ratio", 3}, {"attack", 12},
                                                        {"release", 180}, {"makeup", 3}, {"knee", 6}})),
            proc("limiter", "Limiter", 2, params({{"ceiling", -1}, {"release", 50}})),
            virt("source", "Clean Microphone"),
        };
        chain(d, 0, 1);
        chain(d, 1, 2);
        chain(d, 2, 3);
        chain(d, 3, 4);
        chain(d, 4, 5);
        chain(d, 5, 6);
        v.append(d);
    }

    // 2. Broadcast microphone
    {
        PresetDef d;
        d.name = "Broadcast microphone";
        d.description = "Gate, presence EQ, compression, warmth and limiting for broadcast voice";
        d.nodes = {
            ext("input", "Microphone"),
            proc("noiseGate", "Noise Gate", 2, params({{"threshold", -48}, {"attack", 3}, {"release", 120}, {"range", -50}})),
            proc("equalizer", "Broadcast EQ", 2, params({{"preamp", 0}, {"band_31", -8}, {"band_62", -5},
                                                         {"band_125", -1}, {"band_250", 1}, {"band_500", 1},
                                                         {"band_1", 2}, {"band_2", 3}, {"band_4", 4},
                                                         {"band_8", 3}, {"band_16", 1}})),
            proc("compressor", "Compressor", 2, params({{"threshold", -24}, {"ratio", 4}, {"attack", 8},
                                                        {"release", 140}, {"makeup", 5}, {"knee", 6}})),
            proc("bassBoost", "Warmth", 2, params({{"freq", 120}, {"gain", 3}})),
            proc("limiter", "Limiter", 2, params({{"ceiling", -1}, {"release", 40}})),
            virt("source", "Broadcast Microphone"),
        };
        chain(d, 0, 1);
        chain(d, 1, 2);
        chain(d, 2, 3);
        chain(d, 3, 4);
        chain(d, 4, 5);
        chain(d, 5, 6);
        v.append(d);
    }

    // 3. Bass-enhanced headphones
    {
        PresetDef d;
        d.name = "Bass-enhanced headphones";
        d.description = "Virtual sink with low-end boost routed to your speakers or headphones";
        d.nodes = {
            virt("sink", "Bass Enhanced Output"),
            proc("equalizer", "Bass EQ", 2, params({{"preamp", -2}, {"band_31", 3}, {"band_62", 4},
                                                    {"band_125", 4}, {"band_250", 2}, {"band_500", 0},
                                                    {"band_1", 0}, {"band_2", 0}, {"band_4", 0},
                                                    {"band_8", 1}, {"band_16", 1}})),
            proc("bassBoost", "Bass Boost", 2, params({{"freq", 90}, {"gain", 6}})),
            proc("limiter", "Limiter", 2, params({{"ceiling", -0.5}, {"release", 60}})),
            ext("output", "Headphones / Speakers"),
        };
        chain(d, 0, 1);
        chain(d, 1, 2);
        chain(d, 2, 3);
        chain(d, 3, 4);
        v.append(d);
    }

    // 4. Desktop audio processing
    {
        PresetDef d;
        d.name = "Desktop audio processing";
        d.description = "Virtual sink for application audio with EQ and bus compression";
        d.nodes = {
            virt("sink", "Processed Desktop"),
            proc("equalizer", "Tone EQ", 2, params({{"preamp", 0}, {"band_31", 1}, {"band_62", 1},
                                                    {"band_125", 0}, {"band_250", 0}, {"band_500", 0},
                                                    {"band_1", 0}, {"band_2", 1}, {"band_4", 1},
                                                    {"band_8", 1}, {"band_16", 0}})),
            proc("compressor", "Bus Compressor", 2, params({{"threshold", -14}, {"ratio", 2.5},
                                                            {"attack", 20}, {"release", 250},
                                                            {"makeup", 2}, {"knee", 8}})),
            proc("limiter", "Limiter", 2, params({{"ceiling", -1}, {"release", 80}})),
            ext("output", "Headphones / Speakers"),
        };
        chain(d, 0, 1);
        chain(d, 1, 2);
        chain(d, 2, 3);
        chain(d, 3, 4);
        v.append(d);
    }

    // 5. Application to virtual microphone
    {
        PresetDef d;
        d.name = "App audio to virtual microphone";
        d.description = "Routes an application's playback through EQ and compression into a virtual microphone";
        d.nodes = {
            ext("app", "Application audio"),
            proc("equalizer", "Tone EQ", 2, params({{"preamp", 0}})),
            proc("compressor", "Compressor", 2, params({{"threshold", -16}, {"ratio", 3},
                                                        {"attack", 10}, {"release", 200},
                                                        {"makeup", 2}, {"knee", 6}})),
            virt("source", "Virtual Microphone"),
        };
        chain(d, 0, 1);
        chain(d, 1, 2);
        chain(d, 2, 3);
        v.append(d);
    }

    return v;
}

} // namespace

QVector<PresetDef> builtinPresets()
{
    static const QVector<PresetDef> s = build();
    return s;
}

const PresetDef *findPreset(const QString &name)
{
    static QVector<PresetDef> s = build();
    for (const auto &p : s)
        if (p.name == name) return &p;
    return nullptr;
}
