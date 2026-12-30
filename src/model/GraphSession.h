#pragma once

#include "core/Engine.h"

#include <QHash>
#include <QJsonObject>
#include <QList>
#include <QObject>
#include <QPointF>
#include <QSet>
#include <QString>
#include <QVector>

struct GraphNodeDef {
    QString key;      // "dsp:<uuid>" | "virt:<uuid>" | "ext:<pwName>"
    QString kind;     // "processor" | "sink" | "source" | "external"
    QString uuid;     // empty for external
    QString type;     // processor type
    QString title;
    QString description;
    QString pwName;   // PipeWire node.name for custom nodes / external name
    int channels = 2;
    QJsonObject params;
    bool bypass = false;
    QPointF pos;
};

struct EdgeDef {
    QString fromKey, fromPort, toKey, toPort;
    bool operator==(const EdgeDef &o) const
    {
        return fromKey == o.fromKey && fromPort == o.fromPort && toKey == o.toKey && toPort == o.toPort;
    }
};

struct PortUi {
    uint32_t id = 0;
    QString name;
    QString channel;
    QString label;
};

struct ExternalLive {
    PwNodeInfo info;
    uint32_t nodeId = 0;
    QList<PortUi> inPorts;
    QList<PortUi> outPorts;
    bool online = false;
};

struct LiveEdge {
    uint32_t linkId = 0;
    QString fromKey, fromPort, toKey, toPort;
    uint32_t fromPortId = 0, toPortId = 0;
    bool desired = false;
};

class GraphSession : public QObject {
    Q_OBJECT
public:
    explicit GraphSession(Engine *engine, QObject *parent = nullptr);

    // ---- node/edge access ----
    const QHash<QString, GraphNodeDef> &nodeDefs() const { return m_nodes; }
    const GraphNodeDef *nodeDef(const QString &key) const;
    const QList<EdgeDef> &edges() const { return m_edges; }
    const QHash<QString, ExternalLive> &externalLive() const { return m_extLive; }
    const QList<LiveEdge> &liveEdges() const { return m_liveEdges; }
    /// Live ports of a virtual device (in = playback, out = monitor). False when offline.
    bool virtualPorts(const QString &key, QList<PortUi> &inPorts, QList<PortUi> &outPorts) const;
    QList<QString> orderedKeys() const;
    Engine *engine() const { return m_engine; }

    static QString processorKey(const QString &uuid) { return "dsp:" + uuid; }
    static QString virtualKey(const QString &uuid) { return "virt:" + uuid; }
    static QString externalKey(const QString &pwName) { return "ext:" + pwName; }
    static QString kindLabel(const GraphNodeDef &def);

    // ---- graph mutations (UI actions push undo first) ----
    QString addProcessor(const QString &type, QPointF pos);
    QString addVirtual(const QString &kind, const QString &title, const QString &description,
                       int channels, QPointF pos);
    QString addExternal(const QString &pwName, QPointF pos);
    void removeNode(const QString &key);
    QString duplicateNode(const QString &key, QPointF pos);
    void setPosition(const QString &key, QPointF pos);
    void setParam(const QString &key, const QString &paramId, float value);
    void setBypass(const QString &key, bool bypass);
    void setTitle(const QString &key, const QString &title);
    void setChannels(const QString &key, int channels);
    void setVirtualInfo(const QString &key, const QString &title, const QString &description);
    void addEdge(const QString &fromKey, const QString &fromPort, const QString &toKey, const QString &toPort);
    void removeEdgeByLink(uint32_t linkId);
    void removeEdgesForPort(const QString &key, const QString &portName);
    void clearAllRouting();

    // ---- viewport ----
    double zoom() const { return m_zoom; }
    QPointF pan() const { return m_pan; }
    void setViewport(double zoom, QPointF pan) { m_zoom = zoom; m_pan = pan; emit viewChanged(); }

    // ---- undo/redo ----
    void pushUndo();
    void beginEdit();
    void commitEdit();
    void cancelEdit();
    bool canUndo() const { return !m_undo.isEmpty(); }
    bool canRedo() const { return !m_redo.isEmpty(); }
    void undo();
    void redo();

    // ---- persistence ----
    QJsonObject snapshot(bool includeViewport = true) const;
    void applySnapshot(const QJsonObject &obj, bool applyViewport = false);
    QJsonObject serializeGraph() const;
    void loadGraph(const QJsonObject &obj);
    void clearGraph();
    QString graphName() const { return m_graphName; }
    void setGraphName(const QString &n) { m_graphName = n; }

    // ---- presets ----
    void applyPreset(const QString &presetName);
    void setEngineStateFromDefs();

signals:
    void changed();               // repaint canvas
    void structureChanged();      // nodes added/removed/renamed
    void selectionInvalid();      // selected node removed
    void undoStateChanged();
    void viewChanged();

private slots:
    void onEngineGraphChanged();

private:
    void reconcile();
    bool resolvePorts(const QString &nodeKey, const QString &portName, bool output,
                      uint32_t &portId, uint32_t &nodeId,
                      const QHash<uint32_t, PwNodeInfo> &nodesById,
                      const QList<PwPortInfo> &ports) const;
    void applyCustomDefToEngine(const GraphNodeDef &def);
    void syncNodesToEngine(const QHash<QString, GraphNodeDef> &target);
    void removeEdgesReferencing(const QString &key);

    Engine *m_engine;
    QHash<QString, GraphNodeDef> m_nodes;
    QList<EdgeDef> m_edges;
    QHash<QString, ExternalLive> m_extLive;
    QHash<QString, QPair<QList<PortUi>, QList<PortUi>>> m_virtualPorts;
    QList<LiveEdge> m_liveEdges;
    QHash<QString, qint64> m_lastAttempt; // "outPort:inPort" -> ms timestamp
    QSet<QString> m_suppressedPortPairs;  // links removed by the user, do not re-adopt
    double m_zoom = 1.0;
    QPointF m_pan {0, 0};
    QString m_graphName = "Untitled";

    QVector<QJsonObject> m_undo;
    QVector<QJsonObject> m_redo;
    QJsonObject m_editSnapshot;
    bool m_editActive = false;
    bool m_reconciling = false;
};
