#pragma once

#include <QJsonObject>
#include <QList>
#include <QObject>
#include <QString>
#include <QStringList>
#include <cstdint>
#include <memory>

struct PwNodeInfo {
    uint32_t id = 0;
    QString name;
    QString nick;
    QString description;
    QString mediaClass;
    QString appName;
    QString binary;
    QString uuid;       // non-empty when the node belongs to this application
    bool isDevice = false;
};

struct PwPortInfo {
    uint32_t id = 0;
    uint32_t nodeId = 0;
    QString name;
    QString alias;
    QString channel;
    QString direction; // "in" / "out"
    bool isAudio = false;
};

struct PwLinkInfo {
    uint32_t id = 0;
    uint32_t outPort = 0;
    uint32_t inPort = 0;
    uint32_t outNode = 0;
    uint32_t inNode = 0;
    QString state;
};

struct MeterData {
    float peakIn[2] = {0.f, 0.f};
    float peakOut[2] = {0.f, 0.f};
    float rmsOut[2] = {0.f, 0.f};
    bool clip = false;
    float spectrum[64] = {};
    bool valid = false;
};

/// Owns the single PipeWire client connection (context, core, registry) and
/// every native PipeWire node created by this application (DSP filters and
/// virtual devices). All methods are safe to call from the UI thread.
class Engine : public QObject {
    Q_OBJECT
public:
    explicit Engine(QObject *parent = nullptr);
    ~Engine() override;

    bool start();
    void stop();
    bool isConnected() const;

    // ---- live PipeWire graph snapshots ----
    QList<PwNodeInfo> nodes() const;
    QList<PwPortInfo> ports() const;
    QList<PwLinkInfo> links() const;

    struct Impl;

    // ---- custom nodes (DSP processors + virtual devices) ----
    static QString customPwName(const QString &kind, const QString &uuid);
    static QString sanitizeName(const QString &s);
    /// Creates the filter node immediately (or when the server is available).
    void addCustom(const QString &uuid, const QString &kind, const QString &type,
                   const QString &title, int channels, const QJsonObject &params, bool bypass);
    void removeCustom(const QString &uuid);
    void updateCustomParams(const QString &uuid, const QJsonObject &params);
    void updateCustomTitle(const QString &uuid, const QString &title);
    void updateCustomChannels(const QString &uuid, int channels);
    void updateCustomVirtual(const QString &uuid, const QString &title, const QString &description);
    void setBypass(const QString &uuid, bool bypass);
    MeterData meter(const QString &uuid) const;

    // ---- links ----
    uint32_t createLink(uint32_t outPort, uint32_t inPort);
    void destroyLink(uint32_t linkId);
    void destroyLinks(uint32_t outPort, uint32_t inPort);

signals:
    void graphChanged();
    void statusChanged(bool connected, const QString &message);

private:
    std::unique_ptr<Impl> m;
};
