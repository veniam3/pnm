#include "GraphSession.h"
#include "Presets.h"
#include "core/ProcessorFactory.h"

#include <QDateTime>
#include <QDebug>
#include <QJsonArray>
#include <QJsonDocument>
#include <QSet>
#include <QUuid>
#include <algorithm>

namespace {

QString newUuid()
{
    return QUuid::createUuid().toString(QUuid::WithoutBraces);
}

QString portChannelLabel(const QString &portName, const QString &channel)
{
    if (!channel.isEmpty())
        return channel;
    // "playback_FL" -> "FL", "output_FR" -> "FR"
    if (portName.contains('_')) {
        QString suffix = portName.section('_', -1);
        if (suffix.size() <= 3) return suffix;
    }
    return portName;
}

bool isCustomKind(const QString &kind)
{
    return kind == "processor" || kind == "sink" || kind == "source";
}

} // namespace

GraphSession::GraphSession(Engine *engine, QObject *parent)
    : QObject(parent), m_engine(engine)
{
    connect(m_engine, &Engine::graphChanged, this, &GraphSession::onEngineGraphChanged);
}

const GraphNodeDef *GraphSession::nodeDef(const QString &key) const
{
    auto it = m_nodes.constFind(key);
    return it == m_nodes.constEnd() ? nullptr : &it.value();
}

bool GraphSession::virtualPorts(const QString &key, QList<PortUi> &inPorts, QList<PortUi> &outPorts) const
{
    auto it = m_virtualPorts.constFind(key);
    if (it == m_virtualPorts.constEnd()) return false;
    inPorts = it.value().first;
    outPorts = it.value().second;
    return true;
}

QList<QString> GraphSession::orderedKeys() const
{
    QList<QString> keys = m_nodes.keys();
    std::sort(keys.begin(), keys.end());
    return keys;
}

QString GraphSession::kindLabel(const GraphNodeDef &def)
{
    if (def.kind == "processor") {
        if (const auto *info = ProcessorFactory::find(def.type))
            return info->name;
        return "Processor";
    }
    if (def.kind == "sink") return "Virtual Speakers";
    if (def.kind == "source") return "Virtual Microphone";
    if (def.kind == "external") {
        if (def.pwName.startsWith("alsa_input")) return "Audio Input";
        if (def.pwName.startsWith("alsa_output")) return "Audio Output";
        return "PipeWire Node";
    }
    return "Node";
}

// ---------------------------------------------------------------------------
// Mutations
// ---------------------------------------------------------------------------
QString GraphSession::addProcessor(const QString &type, QPointF pos)
{
    const ProcessorInfo *info = ProcessorFactory::find(type);
    if (!info) return {};
    pushUndo();
    GraphNodeDef def;
    def.uuid = newUuid();
    def.key = processorKey(def.uuid);
    def.kind = "processor";
    def.type = type;
    def.title = info->name;
    def.pwName = Engine::customPwName("processor", def.uuid);
    def.channels = 2;
    def.pos = pos;
    for (const auto &p : info->params)
        def.params.insert(p.id, p.def);
    m_nodes.insert(def.key, def);
    m_engine->addCustom(def.uuid, def.kind, def.type, def.title, def.channels, def.params, def.bypass);
    emit structureChanged();
    emit changed();
    return def.key;
}

QString GraphSession::addVirtual(const QString &kind, const QString &title,
                                 const QString &description, int channels, QPointF pos)
{
    pushUndo();
    GraphNodeDef def;
    def.uuid = newUuid();
    def.key = virtualKey(def.uuid);
    def.kind = kind;
    def.title = title;
    def.description = description;
    def.pwName = Engine::customPwName(kind, def.uuid);
    def.channels = std::clamp(channels, 1, 8);
    def.pos = pos;
    m_nodes.insert(def.key, def);
    m_engine->addCustom(def.uuid, def.kind, QString(), def.title, def.channels, def.params, def.bypass);
    emit structureChanged();
    emit changed();
    return def.key;
}

QString GraphSession::addExternal(const QString &pwName, QPointF pos)
{
    const QString key = externalKey(pwName);
    if (m_nodes.contains(key)) return key;
    pushUndo();
    GraphNodeDef def;
    def.key = key;
    def.kind = "external";
    def.pwName = pwName;
    def.title = pwName;
    for (const auto &n : m_engine->nodes()) {
        if (n.uuid.isEmpty() && n.name == pwName) {
            def.title = !n.description.isEmpty() ? n.description : (!n.nick.isEmpty() ? n.nick : n.name);
            break;
        }
    }
    def.pos = pos;
    m_nodes.insert(key, def);
    emit structureChanged();
    emit changed();
    return key;
}

void GraphSession::removeEdgesReferencing(const QString &key)
{
    QList<EdgeDef> keep;
    for (const auto &e : m_edges)
        if (e.fromKey != key && e.toKey != key) keep.append(e);
    m_edges = keep;
}

void GraphSession::removeNode(const QString &key)
{
    if (!m_nodes.contains(key)) return;
    pushUndo();
    const GraphNodeDef def = m_nodes.value(key);
    // destroy live links touching this node
    for (const auto &le : m_liveEdges) {
        if (le.fromKey == key || le.toKey == key) {
            m_suppressedPortPairs.insert(QString("%1:%2").arg(le.fromPortId).arg(le.toPortId));
            m_engine->destroyLink(le.linkId);
        }
    }
    removeEdgesReferencing(key);
    if (isCustomKind(def.kind))
        m_engine->removeCustom(def.uuid);
    m_nodes.remove(key);
    emit selectionInvalid();
    emit structureChanged();
    emit changed();
}

QString GraphSession::duplicateNode(const QString &key, QPointF pos)
{
    const GraphNodeDef *srcPtr = nodeDef(key);
    if (!srcPtr || srcPtr->kind == "external") return {};
    const GraphNodeDef src = *srcPtr;
    pushUndo();
    GraphNodeDef def = src;
    def.uuid = newUuid();
    if (def.kind == "processor")
        def.key = processorKey(def.uuid);
    else
        def.key = virtualKey(def.uuid);
    def.pwName = Engine::customPwName(def.kind, def.uuid);
    def.title = src.title + " copy";
    def.pos = pos;
    m_nodes.insert(def.key, def);
    if (def.kind == "processor")
        m_engine->addCustom(def.uuid, def.kind, def.type, def.title, def.channels, def.params, def.bypass);
    else
        m_engine->addCustom(def.uuid, def.kind, QString(), def.title, def.channels, def.params, def.bypass);
    emit structureChanged();
    emit changed();
    return def.key;
}

void GraphSession::setPosition(const QString &key, QPointF pos)
{
    auto it = m_nodes.find(key);
    if (it == m_nodes.end()) return;
    it->pos = pos;
    emit changed();
}

void GraphSession::setParam(const QString &key, const QString &paramId, float value)
{
    auto it = m_nodes.find(key);
    if (it == m_nodes.end()) return;
    it->params.insert(paramId, double(value));
    m_engine->updateCustomParams(it->uuid, it->params);
    emit changed();
}

void GraphSession::setBypass(const QString &key, bool bypass)
{
    auto it = m_nodes.find(key);
    if (it == m_nodes.end()) return;
    it->bypass = bypass;
    m_engine->setBypass(it->uuid, bypass);
    emit changed();
}

void GraphSession::setTitle(const QString &key, const QString &title)
{
    auto it = m_nodes.find(key);
    if (it == m_nodes.end()) return;
    it->title = title;
    if (isCustomKind(it->kind)) m_engine->updateCustomTitle(it->uuid, title);
    emit structureChanged();
    emit changed();
}

void GraphSession::setChannels(const QString &key, int channels)
{
    auto it = m_nodes.find(key);
    if (it == m_nodes.end()) return;
    channels = std::clamp(channels, 1, 8);
    if (it->channels == channels) return;
    it->channels = channels;
    const QStringList chanNames = {"FL", "FR", "FC", "LFE", "SL", "SR", "RL", "RR"};
    QStringList allowed;
    for (int c = 0; c < channels && c < chanNames.size(); ++c) allowed << chanNames[c];
    // drop edges on removed channels
    QList<EdgeDef> keep;
    for (const auto &e : m_edges) {
        auto portAllowed = [&](const QString &port) {
            if (e.fromKey == key && port.startsWith("out_"))
                return allowed.contains(port.mid(4));
            if (e.toKey == key && port.startsWith("in_"))
                return allowed.contains(port.mid(3));
            return true;
        };
        if (portAllowed(e.fromPort) && portAllowed(e.toPort)) keep.append(e);
    }
    if (keep.size() != m_edges.size())
        m_edges = keep;
    m_engine->updateCustomChannels(it->uuid, channels);
    emit changed();
}

void GraphSession::setVirtualInfo(const QString &key, const QString &title, const QString &description)
{
    auto it = m_nodes.find(key);
    if (it == m_nodes.end()) return;
    it->title = title;
    it->description = description;
    if (it->kind == "sink" || it->kind == "source")
        m_engine->updateCustomVirtual(it->uuid, title, description);
    emit structureChanged();
    emit changed();
}

void GraphSession::addEdge(const QString &fromKey, const QString &fromPort,
                           const QString &toKey, const QString &toPort)
{
    EdgeDef e {fromKey, fromPort, toKey, toPort};
    if (m_edges.contains(e)) return;
    pushUndo();
    m_edges.append(e);
    m_suppressedPortPairs.remove(QString("%1:%2").arg(fromPort).arg(toPort));
    reconcile();
    emit changed();
}

void GraphSession::removeEdgeByLink(uint32_t linkId)
{
    LiveEdge target;
    bool found = false;
    for (const auto &le : m_liveEdges) {
        if (le.linkId == linkId) { target = le; found = true; break; }
    }
    if (!found) {
        m_engine->destroyLink(linkId);
        return;
    }
    pushUndo();
    m_suppressedPortPairs.insert(QString("%1:%2").arg(target.fromPortId).arg(target.toPortId));
    QList<EdgeDef> keep;
    for (const auto &e : m_edges) {
        if (e.fromKey == target.fromKey && e.fromPort == target.fromPort &&
            e.toKey == target.toKey && e.toPort == target.toPort)
            continue;
        keep.append(e);
    }
    m_edges = keep;
    m_engine->destroyLink(linkId);
    emit changed();
}

void GraphSession::removeEdgesForPort(const QString &key, const QString &portName)
{
    QList<EdgeDef> keep;
    for (const auto &e : m_edges) {
        if ((e.fromKey == key && e.fromPort == portName) || (e.toKey == key && e.toPort == portName))
            continue;
        keep.append(e);
    }
    if (keep.size() == m_edges.size()) return;
    pushUndo();
    m_edges = keep;
    for (const auto &le : m_liveEdges) {
        if ((le.fromKey == key && le.fromPort == portName) || (le.toKey == key && le.toPort == portName)) {
            m_suppressedPortPairs.insert(QString("%1:%2").arg(le.fromPortId).arg(le.toPortId));
            m_engine->destroyLink(le.linkId);
        }
    }
    emit changed();
}

void GraphSession::clearAllRouting()
{
    pushUndo();
    QHash<QString, GraphNodeDef> snapshotNodes = m_nodes;
    QSet<QString> managed;
    for (auto it = snapshotNodes.constBegin(); it != snapshotNodes.constEnd(); ++it)
        managed.insert(it.key());
    for (const auto &le : m_liveEdges) {
        if (managed.contains(le.fromKey) && managed.contains(le.toKey)) {
            m_suppressedPortPairs.insert(QString("%1:%2").arg(le.fromPortId).arg(le.toPortId));
            m_engine->destroyLink(le.linkId);
        }
    }
    m_edges.clear();
    emit changed();
}

// ---------------------------------------------------------------------------
// Undo / redo
// ---------------------------------------------------------------------------
void GraphSession::pushUndo()
{
    m_undo.append(snapshot(false));
    m_redo.clear();
    if (m_undo.size() > 100) m_undo.removeFirst();
    emit undoStateChanged();
}

void GraphSession::beginEdit()
{
    if (m_editActive) return;
    m_editSnapshot = snapshot(false);
    m_editActive = true;
}

void GraphSession::commitEdit()
{
    if (!m_editActive) return;
    m_editActive = false;
    m_undo.append(m_editSnapshot);
    m_redo.clear();
    if (m_undo.size() > 100) m_undo.removeFirst();
    m_editSnapshot = {};
    emit undoStateChanged();
}

void GraphSession::cancelEdit()
{
    if (!m_editActive) return;
    m_editActive = false;
    m_editSnapshot = {};
}

void GraphSession::undo()
{
    if (m_undo.isEmpty()) return;
    cancelEdit();
    QJsonObject cur = snapshot(false);
    QJsonObject prev = m_undo.takeLast();
    m_redo.append(cur);
    applySnapshot(prev, false);
    emit undoStateChanged();
}

void GraphSession::redo()
{
    if (m_redo.isEmpty()) return;
    cancelEdit();
    QJsonObject cur = snapshot(false);
    QJsonObject next = m_redo.takeLast();
    m_undo.append(cur);
    applySnapshot(next, false);
    emit undoStateChanged();
}

// ---------------------------------------------------------------------------
// Snapshot / persistence
// ---------------------------------------------------------------------------
QJsonObject GraphSession::snapshot(bool includeViewport) const
{
    QJsonObject root;
    QJsonArray nodes;
    for (const auto &def : m_nodes) {
        QJsonObject o;
        o["key"] = def.key;
        o["kind"] = def.kind;
        o["uuid"] = def.uuid;
        o["type"] = def.type;
        o["title"] = def.title;
        o["description"] = def.description;
        o["pwName"] = def.pwName;
        o["channels"] = def.channels;
        o["params"] = def.params;
        o["bypass"] = def.bypass;
        o["x"] = def.pos.x();
        o["y"] = def.pos.y();
        nodes.append(o);
    }
    QJsonArray edges;
    for (const auto &e : m_edges) {
        QJsonObject o;
        o["from"] = e.fromKey;
        o["fromPort"] = e.fromPort;
        o["to"] = e.toKey;
        o["toPort"] = e.toPort;
        edges.append(o);
    }
    root["nodes"] = nodes;
    root["edges"] = edges;
    root["name"] = m_graphName;
    if (includeViewport) {
        QJsonObject vp;
        vp["zoom"] = m_zoom;
        vp["x"] = m_pan.x();
        vp["y"] = m_pan.y();
        root["viewport"] = vp;
    }
    return root;
}

void GraphSession::applySnapshot(const QJsonObject &obj, bool applyViewport)
{
    QHash<QString, GraphNodeDef> target;
    for (const auto &v : obj.value("nodes").toArray()) {
        const QJsonObject o = v.toObject();
        GraphNodeDef def;
        def.key = o.value("key").toString();
        def.kind = o.value("kind").toString();
        def.uuid = o.value("uuid").toString();
        def.type = o.value("type").toString();
        def.title = o.value("title").toString();
        def.description = o.value("description").toString();
        def.pwName = o.value("pwName").toString();
        def.channels = o.value("channels").toInt(2);
        def.params = o.value("params").toObject();
        def.bypass = o.value("bypass").toBool(false);
        def.pos = QPointF(o.value("x").toDouble(), o.value("y").toDouble());
        if (!def.key.isEmpty())
            target.insert(def.key, def);
    }
    QList<EdgeDef> targetEdges;
    for (const auto &v : obj.value("edges").toArray()) {
        const QJsonObject o = v.toObject();
        EdgeDef e {o.value("from").toString(), o.value("fromPort").toString(),
                   o.value("to").toString(), o.value("toPort").toString()};
        if (!targetEdges.contains(e))
            targetEdges.append(e);
    }

    syncNodesToEngine(target);
    m_nodes = target;
    m_edges = targetEdges;

    // destroy live links that are no longer desired (only links between managed nodes)
    for (const auto &le : m_liveEdges) {
        if (!m_nodes.contains(le.fromKey) || !m_nodes.contains(le.toKey)) continue;
        bool desired = false;
        for (const auto &e : m_edges) {
            if (e.fromKey == le.fromKey && e.fromPort == le.fromPort &&
                e.toKey == le.toKey && e.toPort == le.toPort) {
                desired = true;
                break;
            }
        }
        if (!desired) {
            m_suppressedPortPairs.insert(QString("%1:%2").arg(le.fromPortId).arg(le.toPortId));
            m_engine->destroyLink(le.linkId);
        }
    }

    if (applyViewport) {
        const QJsonObject vp = obj.value("viewport").toObject();
        m_zoom = vp.value("zoom").toDouble(1.0);
        m_pan = QPointF(vp.value("x").toDouble(), vp.value("y").toDouble());
        emit viewChanged();
    }
    if (obj.contains("name")) {
        const QString n = obj.value("name").toString();
        if (!n.isEmpty()) m_graphName = n;
    }
    emit selectionInvalid();
    emit structureChanged();
    reconcile();
    emit changed();
}

QJsonObject GraphSession::serializeGraph() const
{
    return snapshot(true);
}

void GraphSession::loadGraph(const QJsonObject &obj)
{
    pushUndo();
    applySnapshot(obj, true);
}

void GraphSession::clearGraph()
{
    pushUndo();
    QStringList customUuids;
    for (const auto &def : m_nodes)
        if (isCustomKind(def.kind)) customUuids << def.uuid;
    for (const auto &le : m_liveEdges) {
        if (m_nodes.contains(le.fromKey) && m_nodes.contains(le.toKey)) {
            m_suppressedPortPairs.insert(QString("%1:%2").arg(le.fromPortId).arg(le.toPortId));
            m_engine->destroyLink(le.linkId);
        }
    }
    for (const auto &u : customUuids) m_engine->removeCustom(u);
    m_nodes.clear();
    m_edges.clear();
    m_graphName = "Untitled";
    emit selectionInvalid();
    emit structureChanged();
    emit changed();
}

// ---------------------------------------------------------------------------
// Engine synchronisation
// ---------------------------------------------------------------------------
void GraphSession::applyCustomDefToEngine(const GraphNodeDef &def)
{
    m_engine->addCustom(def.uuid, def.kind, def.type, def.title, def.channels, def.params, def.bypass);
}

void GraphSession::syncNodesToEngine(const QHash<QString, GraphNodeDef> &target)
{
    QSet<QString> targetUuids;
    for (const auto &def : target)
        if (isCustomKind(def.kind)) targetUuids.insert(def.uuid);

    // remove custom nodes that disappeared
    for (auto it = m_nodes.constBegin(); it != m_nodes.constEnd(); ++it) {
        const auto &old = it.value();
        if (isCustomKind(old.kind) && !targetUuids.contains(old.uuid))
            m_engine->removeCustom(old.uuid);
    }

    for (auto it = target.constBegin(); it != target.constEnd(); ++it) {
        const auto &def = it.value();
        if (!isCustomKind(def.kind)) continue;
        const GraphNodeDef *old = nodeDef(def.key);
        if (!old || old->kind != def.kind || old->type != def.type) {
            m_engine->removeCustom(def.uuid);
            applyCustomDefToEngine(def);
            continue;
        }
        if (old->title != def.title || old->description != def.description) {
            if (def.kind == "processor")
                m_engine->updateCustomTitle(def.uuid, def.title);
            else
                m_engine->updateCustomVirtual(def.uuid, def.title, def.description);
        }
        if (old->channels != def.channels)
            m_engine->updateCustomChannels(def.uuid, def.channels);
        if (old->params != def.params)
            m_engine->updateCustomParams(def.uuid, def.params);
        if (old->bypass != def.bypass)
            m_engine->setBypass(def.uuid, def.bypass);
    }
}

void GraphSession::setEngineStateFromDefs()
{
    syncNodesToEngine(m_nodes);
    reconcile();
}

bool GraphSession::resolvePorts(const QString &nodeKey, const QString &portName, bool output,
                                uint32_t &portId, uint32_t &nodeId,
                                const QHash<uint32_t, PwNodeInfo> &nodesById,
                                const QList<PwPortInfo> &ports) const
{
    const GraphNodeDef *def = nodeDef(nodeKey);
    if (!def) return false;
    uint32_t liveNodeId = 0;
    if (isCustomKind(def->kind) || def->kind == "external") {
        // Custom nodes are identified by their deterministic PipeWire node name;
        // external nodes by their native node.name. Both are stable in practice.
        for (auto it = nodesById.constBegin(); it != nodesById.constEnd(); ++it) {
            if (it.value().name == def->pwName) {
                liveNodeId = it.key();
                break;
            }
        }
    }
    if (liveNodeId == 0) return false;
    const QString dir = output ? "out" : "in";
    if (def->kind == "sink" || def->kind == "source") {
        // Virtual devices use logical port names (in_FL / out_FL) in the graph
        // model but are backed by a native null-audio-sink with real channel
        // ports (playback_FL / monitor_FL).
        const QString chan = portName.section('_', 1);
        for (const auto &p : ports) {
            if (p.nodeId == liveNodeId && p.direction == dir && p.channel == chan && !chan.isEmpty()) {
                portId = p.id;
                nodeId = liveNodeId;
                return true;
            }
        }
        for (const auto &p : ports) {
            if (p.nodeId == liveNodeId && p.direction == dir) {
                portId = p.id;
                nodeId = liveNodeId;
                return true;
            }
        }
        return false;
    }
    for (const auto &p : ports) {
        if (p.nodeId == liveNodeId && p.name == portName && p.direction == dir) {
            portId = p.id;
            nodeId = liveNodeId;
            return true;
        }
    }
    return false;
}

void GraphSession::onEngineGraphChanged()
{
    reconcile();
}

void GraphSession::reconcile()
{
    if (m_reconciling) return;
    m_reconciling = true;

    const QList<PwNodeInfo> nodes = m_engine->nodes();
    const QList<PwPortInfo> ports = m_engine->ports();
    const QList<PwLinkInfo> links = m_engine->links();

    QHash<uint32_t, PwNodeInfo> nodesById;
    for (const auto &n : nodes) nodesById.insert(n.id, n);
    QHash<uint32_t, PwPortInfo> portsById;
    for (const auto &p : ports) portsById.insert(p.id, p);

    auto isOwnPwName = [](const QString &name) {
        return name.startsWith("pnm_dsp_") || name.startsWith("pnm_sink_") || name.startsWith("pnm_source_");
    };

    // ---- external live nodes ----
    QHash<QString, ExternalLive> ext;
    for (const auto &n : nodes) {
        if (isOwnPwName(n.name)) continue; // ours, not external
        ExternalLive el;
        el.info = n;
        el.nodeId = n.id;
        el.online = true;
        ext.insert(n.name, el);
    }
    for (const auto &p : ports) {
        auto nit = nodesById.constFind(p.nodeId);
        if (nit == nodesById.constEnd() || isOwnPwName(nit.value().name)) continue;
        auto eit = ext.find(nit.value().name);
        if (eit == ext.end()) continue;
        PortUi ui;
        ui.id = p.id;
        ui.name = p.name;
        ui.channel = p.channel;
        ui.label = portChannelLabel(p.name, p.channel);
        if (p.direction == "in") eit->inPorts.append(ui);
        else if (p.direction == "out") eit->outPorts.append(ui);
    }
    m_extLive = ext;

    // ---- live ports of virtual devices ----
    m_virtualPorts.clear();
    {
        QHash<QString, QString> virtKeyByPwName;
        for (const auto &def : m_nodes)
            if (def.kind == "sink" || def.kind == "source")
                virtKeyByPwName.insert(def.pwName, def.key);
        QHash<uint32_t, QString> nodeKeyForVirt;
        for (const auto &n : nodes) {
            auto it = virtKeyByPwName.constFind(n.name);
            if (it != virtKeyByPwName.constEnd())
                nodeKeyForVirt.insert(n.id, it.value());
        }
        QHash<QString, QPair<QList<PortUi>, QList<PortUi>>> virt;
        for (auto it = nodeKeyForVirt.constBegin(); it != nodeKeyForVirt.constEnd(); ++it)
            virt.insert(it.value(), {});
        for (const auto &p : ports) {
            auto kit = nodeKeyForVirt.constFind(p.nodeId);
            if (kit == nodeKeyForVirt.constEnd()) continue;
            PortUi ui;
            ui.id = p.id;
            ui.name = p.name;
            ui.channel = p.channel;
            ui.label = portChannelLabel(p.name, p.channel);
            if (p.direction == "in") virt[kit.value()].first.append(ui);
            else if (p.direction == "out") virt[kit.value()].second.append(ui);
        }
        m_virtualPorts = virt;
    }

    // ---- live edges between managed nodes ----
    // helper: live node -> managed graph key
    QHash<uint32_t, QString> managedByNodeId;
    QHash<QString, QString> pwNameToKey;
    for (const auto &def : m_nodes)
        pwNameToKey.insert(def.pwName, def.key);
    for (const auto &n : nodes) {
        auto it = pwNameToKey.constFind(n.name);
        if (it != pwNameToKey.constEnd())
            managedByNodeId.insert(n.id, it.value());
    }

    // drop suppression markers once the corresponding link has disappeared
    QSet<QString> livePairs;
    for (const auto &l : links)
        livePairs.insert(QString("%1:%2").arg(l.outPort).arg(l.inPort));
    for (auto it = m_suppressedPortPairs.begin(); it != m_suppressedPortPairs.end();) {
        if (!livePairs.contains(*it)) it = m_suppressedPortPairs.erase(it);
        else ++it;
    }

    QList<LiveEdge> live;
    for (const auto &l : links) {
        auto po = portsById.constFind(l.outPort);
        auto pi = portsById.constFind(l.inPort);
        if (po == portsById.constEnd() || pi == portsById.constEnd()) continue;
        auto ko = managedByNodeId.constFind(l.outNode);
        auto ki = managedByNodeId.constFind(l.inNode);
        if (ko == managedByNodeId.constEnd() || ki == managedByNodeId.constEnd()) continue;
        auto logicalPort = [this](const QString &key, const PwPortInfo &p) -> QString {
            const GraphNodeDef *d = nodeDef(key);
            if (d && (d->kind == "sink" || d->kind == "source")) {
                const QString chan = !p.channel.isEmpty() ? p.channel : p.name.section('_', 1);
                return (p.direction == "in" ? "in_" : "out_") + chan;
            }
            return p.name;
        };
        LiveEdge le;
        le.linkId = l.id;
        le.fromKey = ko.value();
        le.fromPort = logicalPort(ko.value(), po.value());
        le.toKey = ki.value();
        le.toPort = logicalPort(ki.value(), pi.value());
        le.fromPortId = l.outPort;
        le.toPortId = l.inPort;
        le.desired = false;
        for (const auto &e : m_edges) {
            if (e.fromKey == le.fromKey && e.fromPort == le.fromPort &&
                e.toKey == le.toKey && e.toPort == le.toPort) {
                le.desired = true;
                break;
            }
        }
        live.append(le);
    }

    // adopt live links between managed nodes that are not represented yet
    bool added = false;
    for (const auto &le : live) {
        if (le.desired) continue;
        if (m_suppressedPortPairs.contains(QString("%1:%2").arg(le.fromPortId).arg(le.toPortId)))
            continue;
        EdgeDef e {le.fromKey, le.fromPort, le.toKey, le.toPort};
        if (!m_edges.contains(e)) {
            m_edges.append(e);
            added = true;
        }
    }

    // create missing links for desired edges (throttled)
    const qint64 now = QDateTime::currentMSecsSinceEpoch();
    for (const auto &e : m_edges) {
        if (!m_nodes.contains(e.fromKey) || !m_nodes.contains(e.toKey)) continue;
        uint32_t outPortId = 0, outNodeId = 0, inPortId = 0, inNodeId = 0;
        if (!resolvePorts(e.fromKey, e.fromPort, true, outPortId, outNodeId, nodesById, ports)) continue;
        if (!resolvePorts(e.toKey, e.toPort, false, inPortId, inNodeId, nodesById, ports)) continue;
        bool exists = false;
        for (const auto &l : links) {
            if (l.outPort == outPortId && l.inPort == inPortId) { exists = true; break; }
        }
        if (exists) continue;
        const QString pairKey = QString("%1:%2").arg(outPortId).arg(inPortId);
        if (m_lastAttempt.value(pairKey, 0) + 400 > now) continue;
        m_lastAttempt.insert(pairKey, now);
        m_engine->createLink(outPortId, inPortId);
    }

    m_liveEdges = live;
    m_reconciling = false;

    if (added || true)
        emit changed();
    if (added)
        emit structureChanged();
}

// ---------------------------------------------------------------------------
// Presets
// ---------------------------------------------------------------------------
void GraphSession::applyPreset(const QString &presetName)
{
    const PresetDef *preset = findPreset(presetName);
    if (!preset) return;
    pushUndo();

    const QList<PwNodeInfo> liveNodes = m_engine->nodes();
    const QList<PwPortInfo> livePorts = m_engine->ports();

    // remove all current custom nodes and managed links
    for (const auto &le : m_liveEdges) {
        if (m_nodes.contains(le.fromKey) && m_nodes.contains(le.toKey)) {
            m_suppressedPortPairs.insert(QString("%1:%2").arg(le.fromPortId).arg(le.toPortId));
            m_engine->destroyLink(le.linkId);
        }
    }
    for (const auto &def : m_nodes)
        if (isCustomKind(def.kind)) m_engine->removeCustom(def.uuid);
    m_nodes.clear();
    m_edges.clear();

    auto isExternalAudio = [](const PwNodeInfo &n) { return n.uuid.isEmpty(); };

    auto findExternal = [&](const QString &role) -> const PwNodeInfo * {
        const PwNodeInfo *fallback = nullptr;
        for (const auto &n : liveNodes) {
            if (!isExternalAudio(n)) continue;
            if (role == "input") {
                if (n.mediaClass == "Audio/Source") {
                    const QString d = (n.description + " " + n.name).toLower();
                    if (d.contains("microphone") || d.contains("mic")) return &n;
                    if (n.name.startsWith("alsa_input") && !fallback) fallback = &n;
                    if (!fallback) fallback = &n;
                }
            } else if (role == "output") {
                if (n.mediaClass == "Audio/Sink") {
                    const QString d = (n.description + " " + n.name).toLower();
                    if (d.contains("speaker") || d.contains("headphone") || d.contains("analog"))
                        return &n;
                    if (n.name.startsWith("alsa_output") && !fallback) fallback = &n;
                    if (!fallback) fallback = &n;
                }
            } else if (role == "app") {
                if (n.mediaClass == "Stream/Output/Audio") {
                    if (!fallback) fallback = &n;
                }
            }
        }
        return fallback;
    };

    QVector<QString> keys(preset->nodes.size());
    QVector<bool> valid(preset->nodes.size(), false);
    double x = 80, y = 180;
    for (int i = 0; i < preset->nodes.size(); ++i) {
        const PresetNode &pn = preset->nodes[i];
        GraphNodeDef def;
        def.pos = QPointF(x, y);
        x += 240;
        if (pn.kind == "processor") {
            if (!ProcessorFactory::find(pn.type)) continue;
            def.uuid = newUuid();
            def.key = processorKey(def.uuid);
            def.kind = "processor";
            def.type = pn.type;
            def.title = pn.title;
            def.pwName = Engine::customPwName("processor", def.uuid);
            def.channels = pn.channels;
            def.params = pn.params;
            const ProcessorInfo *info = ProcessorFactory::find(pn.type);
            for (const auto &p : info->params)
                if (!def.params.contains(p.id)) def.params.insert(p.id, p.def);
        } else if (pn.kind == "sink" || pn.kind == "source") {
            def.uuid = newUuid();
            def.key = virtualKey(def.uuid);
            def.kind = pn.kind;
            def.title = pn.title;
            def.description = pn.kind == "source" ? "Virtual microphone output" : "Virtual speaker input";
            def.pwName = Engine::customPwName(pn.kind, def.uuid);
            def.channels = pn.channels;
        } else if (pn.kind == "external") {
            const PwNodeInfo *n = findExternal(pn.role);
            if (!n) continue;
            def.key = externalKey(n->name);
            def.kind = "external";
            def.pwName = n->name;
            def.title = pn.title;
            def.description = !n->description.isEmpty() ? n->description : n->appName;
            if (def.description.isEmpty()) def.description = n->name;
        } else {
            continue;
        }
        keys[i] = def.key;
        valid[i] = true;
        def.key = def.key;
        if (!m_nodes.contains(def.key))
            m_nodes.insert(def.key, def);
    }

    auto portsFor = [&](int idx, bool output, const QString &channel) -> QString {
        if (idx < 0 || idx >= keys.size() || !valid[idx]) return {};
        const GraphNodeDef &def = m_nodes[keys[idx]];
        if (isCustomKind(def.kind)) {
            const QStringList chanNames = {"FL", "FR", "FC", "LFE", "SL", "SR", "RL", "RR"};
            if (!chanNames.contains(channel)) return {};
            return (output ? QString("out_") : QString("in_")) + channel;
        }
        // external: find a live port with matching direction & channel
        const PwNodeInfo *node = nullptr;
        for (const auto &n : liveNodes)
            if (n.uuid.isEmpty() && n.name == def.pwName) { node = &n; break; }
        if (!node) return {};
        const QString dir = output ? "out" : "in";
        QString fallback;
        for (const auto &p : livePorts) {
            if (p.nodeId != node->id || p.direction != dir) continue;
            if (p.channel == channel) return p.name;
            if (fallback.isEmpty()) fallback = p.name;
        }
        return fallback;
    };

    for (const auto &pe : preset->edges) {
        if (pe.from < 0 || pe.to < 0 || pe.from >= keys.size() || pe.to >= keys.size()) continue;
        if (!valid[pe.from] || !valid[pe.to]) continue;
        const QString fp = portsFor(pe.from, true, pe.fromChannel);
        const QString tp = portsFor(pe.to, false, pe.toChannel);
        if (fp.isEmpty() || tp.isEmpty()) continue;
        EdgeDef e {keys[pe.from], fp, keys[pe.to], tp};
        if (!m_edges.contains(e)) m_edges.append(e);
    }

    for (const auto &def : m_nodes) {
        if (isCustomKind(def.kind))
            applyCustomDefToEngine(def);
    }
    emit selectionInvalid();
    emit structureChanged();
    reconcile();
    emit changed();
}
