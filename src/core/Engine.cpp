#include "Engine.h"
#include "ProcessorFactory.h"
#include "dsp/Fft.h"

#include <pipewire/filter.h>
#include <pipewire/keys.h>
#include <pipewire/loop.h>
#include <pipewire/pipewire.h>
#include <pipewire/thread-loop.h>
#include <spa/utils/result.h>

#include <QDebug>
#include <QJsonValue>
#include <QMetaObject>
#include <QMutex>
#include <QMutexLocker>
#include <QTimer>
#include <algorithm>
#include <array>
#include <atomic>
#include <cmath>
#include <cstring>
#include <functional>
#include <vector>

namespace {

constexpr int kMaxChannels = 8;
constexpr int kMaxFrames = 8192;
constexpr int kSpecSize = 64;
constexpr int kFftSize = 1024;

const char *kChannelNames[8] = {"FL", "FR", "FC", "LFE", "SL", "SR", "RL", "RR"};

struct DspNode {
    QString uuid;
    QString kind;
    pw_filter *filter = nullptr;
    spa_hook filterListener {};
    std::vector<void *> inPorts;
    std::vector<void *> outPorts;
    std::unique_ptr<Processor> processor;
    int channels = 2;
    std::atomic<bool> bypass {false};

    // meters
    std::atomic<float> peakIn[2] {};
    std::atomic<float> peakOut[2] {};
    std::atomic<float> rmsOut[2] {};
    std::atomic<bool> clipped {false};
    std::atomic<float> spectrum[kSpecSize] {};

    // scratch
    std::array<std::vector<float>, kMaxChannels> silence;
    std::vector<float> discardIn; // unused
    std::array<float, kFftSize> fftBuf {};
    std::array<float, kFftSize> window {};
    float specAccum = 0.f;
    int fftFill = 0;
    double lastRate = 0.0;
    std::unique_ptr<dsp::Fft<kFftSize>> fft;

    DspNode()
    {
        for (int c = 0; c < kMaxChannels; ++c)
            silence[c].assign(kMaxFrames, 0.f);
        for (int i = 0; i < kFftSize; ++i)
            window[i] = 0.5f - 0.5f * std::cos(2.f * float(M_PI) * i / (kFftSize - 1));
        fft = std::make_unique<dsp::Fft<kFftSize>>();
    }

};

void filterProcess(void *userdata, spa_io_position *position)
{
    auto *n = static_cast<DspNode *>(userdata);
    if (!n || !position) return;
    uint32_t frames = position->clock.duration;
    if (frames == 0) return;
    if (frames > kMaxFrames) frames = kMaxFrames;
    double rate = position->clock.rate.denom;
    if (rate <= 0) rate = 48000.0;

    const int ch = n->channels;
    float *ins[kMaxChannels] {};
    float *outs[kMaxChannels] {};
    static thread_local std::array<std::vector<float>, kMaxChannels> dummyOut;

    for (int c = 0; c < ch; ++c) {
        float *in = static_cast<float *>(pw_filter_get_dsp_buffer(n->inPorts[c], frames));
        float *out = static_cast<float *>(pw_filter_get_dsp_buffer(n->outPorts[c], frames));
        ins[c] = in ? in : n->silence[c].data();
        if (out) {
            outs[c] = out;
        } else {
            if (int(dummyOut[c].size()) < kMaxFrames)
                dummyOut[c].resize(kMaxFrames);
            outs[c] = dummyOut[c].data();
        }
    }

    if (n->processor && n->lastRate != rate) {
        n->processor->prepare(rate, kMaxFrames);
        n->processor->reset();
        n->lastRate = rate;
    }

    if (n->bypass.load(std::memory_order_relaxed) || !n->processor) {
        for (int c = 0; c < ch; ++c)
            std::memcpy(outs[c], ins[c], sizeof(float) * frames);
    } else {
        n->processor->process(ins, outs, ch, frames);
    }
    // Meters (stereo display) & clip detection
    for (int c = 0; c < std::min(ch, 2); ++c) {
        float bpIn = 0.f, bpOut = 0.f, rms = 0.f;
        const float *oi = ins[c];
        const float *oo = outs[c];
        for (uint32_t i = 0; i < frames; ++i) {
            float a = std::abs(oi[i]);
            float b = std::abs(oo[i]);
            if (a > bpIn) bpIn = a;
            if (b > bpOut) bpOut = b;
            rms += oo[i] * oo[i];
        }
        rms = std::sqrt(rms / float(frames));
        float oldIn = n->peakIn[c].load(std::memory_order_relaxed);
        float oldOut = n->peakOut[c].load(std::memory_order_relaxed);
        float oldRms = n->rmsOut[c].load(std::memory_order_relaxed);
        n->peakIn[c].store(std::max(bpIn, oldIn * 0.90f), std::memory_order_relaxed);
        n->peakOut[c].store(std::max(bpOut, oldOut * 0.90f), std::memory_order_relaxed);
        n->rmsOut[c].store(std::max(rms, oldRms * 0.90f), std::memory_order_relaxed);
        if (bpOut > 1.001f)
            n->clipped.store(true, std::memory_order_relaxed);
    }

    // Spectrum: accumulate mono mix into a 1024-sample window, then FFT
    {
        int fill = n->fftFill;
        for (uint32_t i = 0; i < frames && fill < kFftSize; ++i) {
            float m = 0.f;
            for (int c = 0; c < ch; ++c)
                m += outs[c][i];
            if (ch > 0) m /= float(ch);
            n->fftBuf[fill++] = m;
        }
        n->fftFill = fill;
        if (fill >= kFftSize) {
            float re[kFftSize];
            float im[kFftSize];
            for (int i = 0; i < kFftSize; ++i) {
                re[i] = n->fftBuf[i] * n->window[i];
                im[i] = 0.f;
            }
            n->fft->forward(re, im);
            for (int b = 0; b < kSpecSize; ++b) {
                double f0 = 20.0 * std::pow(1000.0, double(b) / kSpecSize);
                double f1 = 20.0 * std::pow(1000.0, double(b + 1) / kSpecSize);
                int k0 = std::clamp(int(f0 * kFftSize / rate), 1, kFftSize / 2 - 1);
                int k1 = std::clamp(int(f1 * kFftSize / rate), k0 + 1, kFftSize / 2);
                float mag = 0.f;
                for (int k = k0; k < k1; ++k)
                    mag = std::max(mag, std::sqrt(re[k] * re[k] + im[k] * im[k]));
                float db = 20.f * std::log10(std::max(mag / (kFftSize / 4.f), 1e-5f));
                float v = std::clamp((db + 72.f) / 72.f, 0.f, 1.f);
                n->spectrum[b].store(v, std::memory_order_relaxed);
            }
            n->fftFill = 0;
        }
    }
}

void filterStateChanged(void *, pw_filter_state, pw_filter_state, const char *) {}

const pw_filter_events kFilterEvents = {
    .version = PW_VERSION_FILTER_EVENTS,
    .destroy = nullptr,
    .state_changed = filterStateChanged,
    .io_changed = nullptr,
    .param_changed = nullptr,
    .add_buffer = nullptr,
    .remove_buffer = nullptr,
    .process = filterProcess,
    .drained = nullptr,
    .command = nullptr,
};

QString prop(const spa_dict *props, const char *key)
{
    if (!props) return {};
    const char *v = spa_dict_lookup(props, key);
    return v ? QString::fromUtf8(v) : QString();
}

} // namespace

struct CustomDef {
    QString uuid;
    QString kind; // "processor" | "sink" | "source"
    QString type;
    QString title;
    QString description;
    QString pwName;
    int channels = 2;
    QJsonObject params;
    bool bypass = false;
};

struct Engine::Impl {
    Engine *engine = nullptr;
    pw_thread_loop *loop = nullptr;
    pw_context *context = nullptr;
    pw_core *core = nullptr;
    pw_registry *registry = nullptr;
    spa_hook registryListener {};
    spa_hook coreListener {};
    bool pwInitialized = false;
    std::atomic<bool> connected {false};
    std::atomic<bool> changeQueued {false};
    bool reconnectScheduled = false;
    std::function<void()> reconnectHandler;

    mutable QMutex mutex;
    QHash<uint32_t, PwNodeInfo> nodes;
    QHash<uint32_t, PwPortInfo> ports;
    QHash<uint32_t, PwLinkInfo> links;
    QHash<QString, CustomDef> defs;
    QHash<QString, DspNode *> live;
    QHash<QString, pw_proxy *> virtualProxies;

    void notifyChanged();
    DspNode *createNode(const CustomDef &def);
    pw_proxy *createVirtualNode(const CustomDef &def);
    void destroyVirtualNode(const QString &uuid);
    void destroyNode(const QString &uuid);
    void applyParams(DspNode *n, const CustomDef &def);
    void recreate(const CustomDef &def);
    void teardownCore();
};

void Engine::Impl::notifyChanged()
{
    if (changeQueued.exchange(true)) return;
    QMetaObject::invokeMethod(engine, [this] {
        changeQueued.store(false);
        emit engine->graphChanged();
    }, Qt::QueuedConnection);
}

void Engine::Impl::applyParams(DspNode *n, const CustomDef &def)
{
    if (!n->processor) return;
    const ProcessorInfo *info = ProcessorFactory::find(def.type);
    if (!info) return;
    for (int i = 0; i < info->params.size() && i < Processor::kMaxParams; ++i) {
        const auto &d = info->params[i];
        QJsonValue v = def.params.value(d.id);
        n->processor->setParam(i, v.isDouble() ? float(v.toDouble()) : d.def);
    }
    n->bypass.store(def.bypass, std::memory_order_relaxed);
}

static QString channelPositionList(int channels)
{
    switch (channels) {
    case 1: return "MONO";
    case 2: return "FL,FR";
    case 4: return "FL,FR,RL,RR";
    case 6: return "FL,FR,FC,LFE,RL,RR";
    case 8: return "FL,FR,FC,LFE,SL,SR,RL,RR";
    default: return "FL,FR";
    }
}

// Virtual devices are created as daemon-side null audio sinks via the native
// `adapter` factory (same mechanism WirePlumber/PulseAudio uses). This makes
// them real, clocked PipeWire devices that any application can select.
pw_proxy *Engine::Impl::createVirtualNode(const CustomDef &def)
{
    if (!core) return nullptr;
    const bool isSink = (def.kind == "sink");
    pw_properties *props = pw_properties_new(nullptr, nullptr);
    pw_properties_set(props, PW_KEY_APP_NAME, "PipeWire Mixer");
    pw_properties_set(props, PW_KEY_MEDIA_CLASS, isSink ? "Audio/Sink/Virtual" : "Audio/Source/Virtual");
    pw_properties_set(props, PW_KEY_NODE_NAME, def.pwName.toUtf8().constData());
    pw_properties_set(props, PW_KEY_NODE_DESCRIPTION, def.title.toUtf8().constData());
    pw_properties_set(props, PW_KEY_NODE_NICK, def.title.toUtf8().constData());
    pw_properties_set(props, PW_KEY_NODE_VIRTUAL, "true");
    pw_properties_set(props, "factory.name", "support.null-audio-sink");
    pw_properties_set(props, "audio.position", channelPositionList(def.channels).toUtf8().constData());
    pw_properties_set(props, "monitor.channel-volumes", "false");
    pw_properties_set(props, "monitor.passthrough", "true");
    pw_properties_set(props, "priority.session", "0");
    pw_properties_set(props, "pnm.uuid", def.uuid.toUtf8().constData());
    pw_properties_set(props, "pnm.kind", def.kind.toUtf8().constData());
    auto *proxy = static_cast<pw_proxy *>(pw_core_create_object(
        core, "adapter", PW_TYPE_INTERFACE_Node, PW_VERSION_NODE, &props->dict, 0));
    pw_properties_free(props);
    if (!proxy)
        qWarning() << "Failed to create virtual device" << def.pwName;
    return proxy;
}

void Engine::Impl::destroyVirtualNode(const QString &uuid)
{
    auto it = virtualProxies.find(uuid);
    if (it == virtualProxies.end()) return;
    if (it.value()) {
        pw_proxy_destroy(reinterpret_cast<pw_proxy *>(it.value()));
    }
    virtualProxies.erase(it);
}

DspNode *Engine::Impl::createNode(const CustomDef &def)
{
    if (!core) return nullptr;
    const bool isVirtual = false;
    pw_properties *props = pw_properties_new(nullptr, nullptr);
    pw_properties_set(props, PW_KEY_APP_NAME, "PipeWire Mixer");
    pw_properties_set(props, PW_KEY_NODE_NAME, def.pwName.toUtf8().constData());
    pw_properties_set(props, PW_KEY_NODE_NICK, def.title.toUtf8().constData());
    pw_properties_set(props, PW_KEY_NODE_DESCRIPTION, def.title.toUtf8().constData());
    pw_properties_set(props, PW_KEY_MEDIA_TYPE, "Audio");
    pw_properties_set(props, PW_KEY_MEDIA_CATEGORY, "Duplex");
    pw_properties_set(props, PW_KEY_MEDIA_ROLE, "DSP");
    pw_properties_set(props, "pnm.uuid", def.uuid.toUtf8().constData());
    pw_properties_set(props, "pnm.kind", def.kind.toUtf8().constData());
    if (def.kind == "sink") {
        pw_properties_set(props, PW_KEY_MEDIA_CLASS, "Audio/Sink/Virtual");
        pw_properties_set(props, PW_KEY_NODE_VIRTUAL, "true");
    } else if (def.kind == "source") {
        pw_properties_set(props, PW_KEY_MEDIA_CLASS, "Audio/Source/Virtual");
        pw_properties_set(props, PW_KEY_NODE_VIRTUAL, "true");
    } else {
        pw_properties_set(props, PW_KEY_NODE_VIRTUAL, "true");
    }

    auto node = std::make_unique<DspNode>();
    node->uuid = def.uuid;
    node->kind = def.kind;
    node->channels = std::clamp(def.channels, 1, kMaxChannels);

    pw_filter *filter = pw_filter_new(core, def.pwName.toUtf8().constData(), props);
    if (!filter) {
        qWarning() << "pw_filter_new failed for" << def.pwName;
        return nullptr;
    }
    node->filter = filter;
    pw_filter_add_listener(filter, &node->filterListener, &kFilterEvents, node.get());
    if (def.kind == "processor") {
        node->processor = ProcessorFactory::create(def.type);
        applyParams(node.get(), def);
    }

    for (int c = 0; c < node->channels; ++c) {
        const QByteArray chan = kChannelNames[c];
        const QByteArray inName = QByteArray("in_") + chan;
        const QByteArray outName = QByteArray("out_") + chan;

        pw_properties *pin = pw_properties_new(
            PW_KEY_FORMAT_DSP, "32 bit float mono audio",
            PW_KEY_PORT_NAME, inName.constData(),
            PW_KEY_AUDIO_CHANNEL, chan.constData(),
            nullptr);
        void *inPort = pw_filter_add_port(filter, PW_DIRECTION_INPUT,
                                          PW_FILTER_PORT_FLAG_MAP_BUFFERS, 0, pin, nullptr, 0);
        if (!inPort) {
            pw_filter_destroy(filter);
            return nullptr;
        }
        node->inPorts.push_back(inPort);

        pw_properties *pout = pw_properties_new(
            PW_KEY_FORMAT_DSP, "32 bit float mono audio",
            PW_KEY_PORT_NAME, outName.constData(),
            PW_KEY_AUDIO_CHANNEL, chan.constData(),
            nullptr);
        void *outPort = pw_filter_add_port(filter, PW_DIRECTION_OUTPUT,
                                           PW_FILTER_PORT_FLAG_MAP_BUFFERS, 0, pout, nullptr, 0);
        if (!outPort) {
            pw_filter_destroy(filter);
            return nullptr;
        }
        node->outPorts.push_back(outPort);
    }

    int flags = PW_FILTER_FLAG_RT_PROCESS;
    if (isVirtual && qgetenv("PWM_NO_DRIVER") != "1") flags |= PW_FILTER_FLAG_DRIVER;
    int res = pw_filter_connect(filter, pw_filter_flags(flags), nullptr, 0);
    if (res < 0) {
        qWarning() << "Failed to connect filter" << def.pwName << spa_strerror(res);
        pw_filter_destroy(filter);
        return nullptr;
    }

    DspNode *raw = node.release();
    live.insert(def.uuid, raw);
    return raw;
}

void Engine::Impl::destroyNode(const QString &uuid)
{
    auto it = live.find(uuid);
    if (it == live.end()) return;
    DspNode *n = it.value();
    if (n->filter)
        pw_filter_destroy(n->filter);
    delete n;
    live.erase(it);
}

void Engine::Impl::recreate(const CustomDef &def)
{
    if (def.kind == "sink" || def.kind == "source") {
        destroyVirtualNode(def.uuid);
        pw_proxy *proxy = createVirtualNode(def);
        if (proxy) virtualProxies.insert(def.uuid, proxy);
    } else {
        destroyNode(def.uuid);
        createNode(def);
    }
}

void Engine::Impl::teardownCore()
{
    for (auto &v : live) {
        if (v->filter) {
            pw_filter_destroy(v->filter);
            v->filter = nullptr;
        }
        delete v;
    }
    live.clear();
    for (auto &p : virtualProxies) {
        if (p) pw_proxy_destroy(reinterpret_cast<pw_proxy *>(p));
    }
    virtualProxies.clear();
    if (registry) {
        pw_proxy_destroy(reinterpret_cast<struct pw_proxy *>(registry));
        registry = nullptr;
    }
    if (registryListener.link.next) spa_hook_remove(&registryListener);
    if (coreListener.link.next) spa_hook_remove(&coreListener);
    registryListener = {};
    coreListener = {};
    if (core) {
        pw_core_disconnect(core);
        core = nullptr;
    }
    if (context) {
        pw_context_destroy(context);
        context = nullptr;
    }
    connected = false;
    nodes.clear();
    ports.clear();
    links.clear();
}

// ---------------------------------------------------------------------------
// Registry callbacks
// ---------------------------------------------------------------------------
namespace {

void scheduleReconnect(Engine::Impl *impl);

void registryGlobal(void *data, uint32_t id, uint32_t, const char *type, uint32_t, const spa_dict *props)
{
    auto *impl = static_cast<Engine::Impl *>(data);
    const QString t = QString::fromUtf8(type);
    QMutexLocker lock(&impl->mutex);

    if (t == "PipeWire:Interface:Node") {
        PwNodeInfo n;
        n.id = id;
        n.name = prop(props, PW_KEY_NODE_NAME);
        n.nick = prop(props, PW_KEY_NODE_NICK);
        n.description = prop(props, PW_KEY_NODE_DESCRIPTION);
        n.mediaClass = prop(props, PW_KEY_MEDIA_CLASS);
        n.appName = prop(props, PW_KEY_APP_NAME);
        n.binary = prop(props, PW_KEY_APP_PROCESS_BINARY);
        n.uuid = prop(props, "pnm.uuid");
        n.isDevice = !prop(props, PW_KEY_DEVICE_ID).isEmpty();
        const bool ours = n.name.startsWith("pnm_dsp_") || n.name.startsWith("pnm_sink_") ||
                          n.name.startsWith("pnm_source_");
        const bool audio = n.mediaClass.startsWith("Audio/") ||
                           (n.mediaClass.startsWith("Stream/") && n.mediaClass.contains("Audio"));
        if ((audio || ours) && !n.name.isEmpty())
            impl->nodes.insert(id, n);
    } else if (t == "PipeWire:Interface:Port") {
        const QString fmt = prop(props, PW_KEY_FORMAT_DSP);
        if (fmt.contains("float mono audio") || fmt.startsWith("32 bit float")) {
            PwPortInfo p;
            p.id = id;
            p.nodeId = prop(props, PW_KEY_NODE_ID).toUInt();
            p.name = prop(props, PW_KEY_PORT_NAME);
            p.alias = prop(props, PW_KEY_PORT_ALIAS);
            p.channel = prop(props, PW_KEY_AUDIO_CHANNEL);
            p.direction = prop(props, PW_KEY_PORT_DIRECTION);
            p.isAudio = true;
            if (!p.name.isEmpty() && p.nodeId != 0)
                impl->ports.insert(id, p);
        }
    } else if (t == "PipeWire:Interface:Link") {
        PwLinkInfo l;
        l.id = id;
        l.outNode = prop(props, PW_KEY_LINK_OUTPUT_NODE).toUInt();
        l.inNode = prop(props, PW_KEY_LINK_INPUT_NODE).toUInt();
        l.outPort = prop(props, PW_KEY_LINK_OUTPUT_PORT).toUInt();
        l.inPort = prop(props, PW_KEY_LINK_INPUT_PORT).toUInt();
        l.state = prop(props, "link.state");
        impl->links.insert(id, l);
    } else {
        return;
    }
    impl->notifyChanged();
}

void registryGlobalRemove(void *data, uint32_t id)
{
    auto *impl = static_cast<Engine::Impl *>(data);
    QMutexLocker lock(&impl->mutex);
    const bool removed = impl->nodes.remove(id) > 0 || impl->ports.remove(id) > 0 || impl->links.remove(id) > 0;
    if (removed) impl->notifyChanged();
}

void coreError(void *data, uint32_t, int, int res, const char *message)
{
    auto *impl = static_cast<Engine::Impl *>(data);
    qWarning() << "PipeWire core error:" << res << message;
    impl->connected = false;
    QMetaObject::invokeMethod(impl->engine, [impl, message] {
        emit impl->engine->statusChanged(false, QString::fromUtf8(message ? message : "PipeWire error"));
        scheduleReconnect(impl);
    }, Qt::QueuedConnection);
}

void onCoreDone(void *, uint32_t, int) {}

const pw_registry_events kRegistryEvents = {
    .version = PW_VERSION_REGISTRY_EVENTS,
    .global = registryGlobal,
    .global_remove = registryGlobalRemove,
};

const pw_core_events kCoreEvents = {
    .version = PW_VERSION_CORE_EVENTS,
    .info = nullptr,
    .done = onCoreDone,
    .ping = nullptr,
    .error = coreError,
    .remove_id = nullptr,
    .bound_id = nullptr,
    .add_mem = nullptr,
    .remove_mem = nullptr,
};

void scheduleReconnect(Engine::Impl *impl)
{
    if (impl->reconnectScheduled) return;
    impl->reconnectScheduled = true;
    QTimer::singleShot(1500, impl->engine, [impl] {
        impl->reconnectScheduled = false;
        if (impl->reconnectHandler) impl->reconnectHandler();
    });
}

} // namespace

// ---------------------------------------------------------------------------
// Engine
// ---------------------------------------------------------------------------
Engine::Engine(QObject *parent)
    : QObject(parent), m(std::make_unique<Impl>())
{
    m->engine = this;
}

Engine::~Engine()
{
    stop();
}

bool Engine::start()
{
    if (!m->pwInitialized) {
        pw_init(nullptr, nullptr);
        m->pwInitialized = true;
    }
    m->loop = pw_thread_loop_new("pipewire-mixer", nullptr);
    if (!m->loop) return false;
    pw_thread_loop_start(m->loop);
    m->reconnectHandler = [this] {
        pw_thread_loop_lock(m->loop);
        m->teardownCore();
        bool ok = false;
        if (!m->context) {
            m->context = pw_context_new(pw_thread_loop_get_loop(m->loop), nullptr, 0);
            if (m->context) {
                m->core = pw_context_connect(m->context, nullptr, 0);
                if (m->core) {
                    pw_core_add_listener(m->core, &m->coreListener, &kCoreEvents, m.get());
                    m->registry = pw_core_get_registry(m->core, PW_VERSION_REGISTRY, 0);
                    pw_registry_add_listener(m->registry, &m->registryListener, &kRegistryEvents, m.get());
                    pw_core_sync(m->core, PW_ID_CORE, 0);
                    m->connected = true;
                    ok = true;
                    // recreate custom nodes
                    for (auto it = m->defs.constBegin(); it != m->defs.constEnd(); ++it) {
                        const CustomDef &d = it.value();
                        if (d.kind == "sink" || d.kind == "source") {
                            pw_proxy *proxy = m->createVirtualNode(d);
                            if (proxy) m->virtualProxies.insert(d.uuid, proxy);
                        } else {
                            m->createNode(d);
                        }
                    }
                } else {
                    pw_context_destroy(m->context);
                    m->context = nullptr;
                }
            }
        }
        pw_thread_loop_unlock(m->loop);
        emit statusChanged(ok, ok ? "Connected to PipeWire" : "PipeWire unavailable");
        if (ok) {
            emit graphChanged();
        } else {
            scheduleReconnect(m.get());
        }
    };

    // Initial connection attempt
    m->reconnectHandler();
    return m->connected.load();
}

void Engine::stop()
{
    if (!m->loop) return;
    pw_thread_loop_lock(m->loop);
    m->teardownCore();
    pw_thread_loop_unlock(m->loop);
    pw_thread_loop_stop(m->loop);
    pw_thread_loop_destroy(m->loop);
    m->loop = nullptr;
}

bool Engine::isConnected() const
{
    return m->connected.load();
}

QList<PwNodeInfo> Engine::nodes() const
{
    QMutexLocker lock(&m->mutex);
    return m->nodes.values();
}

QList<PwPortInfo> Engine::ports() const
{
    QMutexLocker lock(&m->mutex);
    return m->ports.values();
}

QList<PwLinkInfo> Engine::links() const
{
    QMutexLocker lock(&m->mutex);
    return m->links.values();
}

QString Engine::customPwName(const QString &kind, const QString &uuid)
{
    QString clean = uuid;
    clean.remove('-');
    if (kind == "processor")
        return "pnm_dsp_" + clean;
    if (kind == "sink")
        return "pnm_sink_" + clean;
    return "pnm_source_" + clean;
}

QString Engine::sanitizeName(const QString &s)
{
    QString out = s.trimmed();
    QString res;
    for (const QChar &c : out) {
        if (c.isLetterOrNumber() || c == ' ' || c == '-' || c == '_')
            res.append(c);
        else
            res.append('_');
    }
    if (res.isEmpty()) res = "Device";
    return res;
}

void Engine::addCustom(const QString &uuid, const QString &kind, const QString &type,
                       const QString &title, int channels, const QJsonObject &params, bool bypass)
{
    {
        QMutexLocker lock(&m->mutex);
        CustomDef def;
        def.uuid = uuid;
        def.kind = kind;
        def.type = type;
        def.title = title;
        def.description = title;
        def.pwName = customPwName(kind, uuid);
        def.channels = std::clamp(channels, 1, kMaxChannels);
        def.params = params;
        def.bypass = bypass;
        m->defs.insert(uuid, def);
    }
    if (m->loop && m->connected.load()) {
        pw_thread_loop_lock(m->loop);
        QMutexLocker lock(&m->mutex);
        if (m->defs.contains(uuid)) {
            const CustomDef &def = m->defs.value(uuid);
            if (def.kind == "sink" || def.kind == "source") {
                pw_proxy *proxy = m->createVirtualNode(def);
                if (proxy) m->virtualProxies.insert(uuid, proxy);
            } else {
                m->createNode(def);
            }
        }
        pw_thread_loop_unlock(m->loop);
    }
    m->notifyChanged();
}

void Engine::removeCustom(const QString &uuid)
{
    if (m->loop) {
        pw_thread_loop_lock(m->loop);
        m->destroyVirtualNode(uuid);
        m->destroyNode(uuid);
        pw_thread_loop_unlock(m->loop);
    }
    {
        QMutexLocker lock(&m->mutex);
        m->defs.remove(uuid);
    }
    m->notifyChanged();
}

void Engine::updateCustomParams(const QString &uuid, const QJsonObject &params)
{
    QMutexLocker lock(&m->mutex);
    auto it = m->defs.find(uuid);
    if (it == m->defs.end()) return;
    it->params = params;
    auto lit = m->live.find(uuid);
    if (lit != m->live.end())
        m->applyParams(lit.value(), it.value());
}

void Engine::updateCustomTitle(const QString &uuid, const QString &title)
{
    QMutexLocker lock(&m->mutex);
    auto it = m->defs.find(uuid);
    if (it == m->defs.end()) return;
    it->title = title;
}

void Engine::updateCustomChannels(const QString &uuid, int channels)
{
    bool needsRecreate = false;
    {
        QMutexLocker lock(&m->mutex);
        auto it = m->defs.find(uuid);
        if (it == m->defs.end()) return;
        channels = std::clamp(channels, 1, kMaxChannels);
        if (it->channels == channels) return;
        it->channels = channels;
        needsRecreate = true;
    }
    if (needsRecreate && m->loop) {
        pw_thread_loop_lock(m->loop);
        QMutexLocker lock(&m->mutex);
        if (m->defs.contains(uuid))
            m->recreate(m->defs.value(uuid));
        pw_thread_loop_unlock(m->loop);
    }
    m->notifyChanged();
}

void Engine::updateCustomVirtual(const QString &uuid, const QString &title, const QString &description)
{
    bool recreateNeeded = false;
    {
        QMutexLocker lock(&m->mutex);
        auto it = m->defs.find(uuid);
        if (it == m->defs.end()) return;
        if (it->title != title || it->description != description) {
            it->title = title;
            it->description = description;
            recreateNeeded = true;
        }
    }
    if (recreateNeeded && m->loop) {
        pw_thread_loop_lock(m->loop);
        QMutexLocker lock(&m->mutex);
        if (m->defs.contains(uuid))
            m->recreate(m->defs.value(uuid));
        pw_thread_loop_unlock(m->loop);
    }
    m->notifyChanged();
}

void Engine::setBypass(const QString &uuid, bool bypass)
{
    QMutexLocker lock(&m->mutex);
    auto it = m->defs.find(uuid);
    if (it != m->defs.end()) it->bypass = bypass;
    auto lit = m->live.find(uuid);
    if (lit != m->live.end())
        lit.value()->bypass.store(bypass, std::memory_order_relaxed);
}

MeterData Engine::meter(const QString &uuid) const
{
    MeterData d;
    QMutexLocker lock(&m->mutex);
    auto it = m->live.find(uuid);
    if (it == m->live.end() || !it.value()) return d;
    const DspNode *n = it.value();
    for (int c = 0; c < 2; ++c) {
        d.peakIn[c] = n->peakIn[c].load(std::memory_order_relaxed);
        d.peakOut[c] = n->peakOut[c].load(std::memory_order_relaxed);
        d.rmsOut[c] = n->rmsOut[c].load(std::memory_order_relaxed);
    }
    d.clip = n->clipped.load(std::memory_order_relaxed);
    for (int b = 0; b < kSpecSize; ++b)
        d.spectrum[b] = n->spectrum[b].load(std::memory_order_relaxed);
    d.valid = true;
    return d;
}

uint32_t Engine::createLink(uint32_t outPort, uint32_t inPort)
{
    if (!m->loop || !m->connected.load()) return 0;
    uint32_t result = 0;
    pw_thread_loop_lock(m->loop);
    if (m->core) {
        pw_properties *props = pw_properties_new(nullptr, nullptr);
        const QByteArray op = QByteArray::number(outPort);
        const QByteArray ip = QByteArray::number(inPort);
        pw_properties_set(props, PW_KEY_LINK_OUTPUT_PORT, op.constData());
        pw_properties_set(props, PW_KEY_LINK_INPUT_PORT, ip.constData());
        pw_core_create_object(m->core, "link-factory", PW_TYPE_INTERFACE_Link, PW_VERSION_LINK,
                              &props->dict, 0);
        pw_properties_free(props);
        result = 1;
    }
    pw_thread_loop_unlock(m->loop);
    return result;
}

void Engine::destroyLink(uint32_t linkId)
{
    if (!m->loop || !m->registry) return;
    pw_thread_loop_lock(m->loop);
    if (m->registry)
        pw_registry_destroy(m->registry, linkId);
    pw_thread_loop_unlock(m->loop);
}

void Engine::destroyLinks(uint32_t outPort, uint32_t inPort)
{
    if (!m->loop) return;
    pw_thread_loop_lock(m->loop);
    QList<uint32_t> toRemove;
    {
        QMutexLocker lock(&m->mutex);
        for (const auto &l : m->links) {
            if (l.outPort == outPort && l.inPort == inPort)
                toRemove.append(l.id);
        }
    }
    for (uint32_t id : toRemove)
        if (m->registry) pw_registry_destroy(m->registry, id);
    pw_thread_loop_unlock(m->loop);
}
