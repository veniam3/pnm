#include "NodeCanvas.h"
#include "Theme.h"
#include "core/ProcessorFactory.h"

#include <QContextMenuEvent>
#include <QFontMetrics>
#include <QInputDialog>
#include <QKeyEvent>
#include <QLineEdit>
#include <QMenu>
#include <QMouseEvent>
#include <QNativeGestureEvent>
#include <QPainter>
#include <QPainterPath>
#include <QSet>
#include <QToolTip>
#include <QWheelEvent>
#include <cmath>

namespace {

const QStringList kChannelNames = {"FL", "FR", "FC", "LFE", "SL", "SR", "RL", "RR"};

QString externalSubtitle(const GraphNodeDef &def, const ExternalLive *live)
{
    if (!live || !live->online) return "Offline";
    const QString &mc = live->info.mediaClass;
    if (mc == "Audio/Sink") return "Audio output";
    if (mc == "Audio/Source") return "Audio input";
    if (mc == "Stream/Output/Audio")
        return live->info.appName.isEmpty() ? "Application playback" : live->info.appName + " · Playback";
    if (mc == "Stream/Input/Audio")
        return live->info.appName.isEmpty() ? "Application capture" : live->info.appName + " · Recording";
    if (mc == "Audio/Duplex") return "Duplex audio";
    return mc;
}

QString nodeSubtitle(const GraphNodeDef &def, const ExternalLive *live)
{
    if (def.kind == "processor") {
        if (const auto *i = ProcessorFactory::find(def.type)) return i->category + " · " + i->name;
        return "Processor";
    }
    if (def.kind == "sink") return "Virtual sink · " + QString::number(def.channels) + " ch";
    if (def.kind == "source") return "Virtual source · " + QString::number(def.channels) + " ch";
    return externalSubtitle(def, live);
}

} // namespace

NodeCanvas::NodeCanvas(GraphSession *session, QWidget *parent)
    : QWidget(parent), m_session(session)
{
    setFocusPolicy(Qt::StrongFocus);
    setMouseTracking(true);
    setMinimumSize(300, 200);
    setAttribute(Qt::WA_OpaquePaintEvent, true);
    m_clock.start();

    connect(m_session, &GraphSession::changed, this, QOverload<>::of(&QWidget::update));
    connect(m_session, &GraphSession::viewChanged, this, QOverload<>::of(&QWidget::update));
    connect(m_session, &GraphSession::structureChanged, this, [this] {
        if (!m_selectedNode.isEmpty() && !m_session->nodeDef(m_selectedNode))
            clearSelection();
        update();
    });
    connect(m_session, &GraphSession::selectionInvalid, this, [this] {
        if (!m_selectedNode.isEmpty() && !m_session->nodeDef(m_selectedNode))
            clearSelection();
    });

    m_timer.setInterval(33);
    connect(&m_timer, &QTimer::timeout, this, [this] {
        if (isVisible()) update();
    });
    m_timer.start();
}

QPointF NodeCanvas::worldToScreen(const QPointF &p) const
{
    return p * m_session->zoom() + m_session->pan();
}

QPointF NodeCanvas::screenToWorld(const QPointF &p) const
{
    return (p - m_session->pan()) / m_session->zoom();
}

QPointF NodeCanvas::viewCenterWorld() const
{
    return screenToWorld(QPointF(width() / 2.0, height() / 2.0));
}

// ---------------------------------------------------------------------------
// Layout
// ---------------------------------------------------------------------------
NodeCanvas::NodeLayout NodeCanvas::layoutFor(const GraphNodeDef &def) const
{
    NodeLayout l;
    const double W = 216.0, header = 46.0, rowH = 22.0, padTop = 10.0, bottomPad = 8.0;

    if (def.kind == "processor") {
        const int ch = std::clamp(def.channels, 1, 8);
        for (int c = 0; c < ch; ++c) {
            Port pin;
            pin.nodeKey = def.key;
            pin.portName = "in_" + kChannelNames[c];
            pin.label = kChannelNames[c];
            pin.output = false;
            l.inPorts.append(pin);
            Port pout;
            pout.nodeKey = def.key;
            pout.portName = "out_" + kChannelNames[c];
            pout.label = kChannelNames[c];
            pout.output = true;
            l.outPorts.append(pout);
        }
        l.footerH = 26.0;
        l.online = true;
    } else if (def.kind == "sink" || def.kind == "source") {
        QList<PortUi> ins, outs;
        const bool live = m_session->virtualPorts(def.key, ins, outs);
        for (const auto &pi : ins) {
            Port p;
            p.nodeKey = def.key;
            p.portName = "in_" + (pi.channel.isEmpty() ? pi.name : pi.channel);
            p.label = pi.label;
            p.output = false;
            p.portId = pi.id;
            l.inPorts.append(p);
        }
        for (const auto &po : outs) {
            Port p;
            p.nodeKey = def.key;
            p.portName = "out_" + (po.channel.isEmpty() ? po.name : po.channel);
            p.label = po.label;
            p.output = true;
            p.portId = po.id;
            l.outPorts.append(p);
        }
        l.online = live;
    } else {
        const auto &ext = m_session->externalLive();
        auto it = ext.constFind(def.pwName);
        if (it == ext.constEnd() || !it.value().online) {
            l.online = false;
        } else {
            for (const auto &pi : it.value().inPorts) {
                Port p;
                p.nodeKey = def.key;
                p.portName = pi.name;
                p.label = pi.label;
                p.output = false;
                p.portId = pi.id;
                l.inPorts.append(p);
            }
            for (const auto &po : it.value().outPorts) {
                Port p;
                p.nodeKey = def.key;
                p.portName = po.name;
                p.label = po.label;
                p.output = true;
                p.portId = po.id;
                l.outPorts.append(p);
            }
        }
    }
    // Inline parameter controls on processor nodes
    const double ctrlRowH = 17.0;
    double ctrlBlock = 0.0;
    if (def.kind == "processor") {
        if (const ProcessorInfo *info = ProcessorFactory::find(def.type)) {
            for (const QString &pid : info->quickParams) {
                for (const ParamDesc &pd : info->params) {
                    if (pd.id != pid) continue;
                    InlineControl c;
                    c.paramId = pd.id;
                    c.label = pd.label;
                    c.minV = pd.min;
                    c.maxV = pd.max;
                    c.defV = pd.def;
                    c.step = pd.step;
                    const QJsonValue jv = def.params.value(pd.id);
                    c.value = jv.isDouble() ? float(jv.toDouble()) : pd.def;
                    l.controls.append(c);
                    break;
                }
            }
        }
        if (!l.controls.isEmpty()) ctrlBlock = 6.0 + l.controls.size() * ctrlRowH + 2.0;
    }

    const int rows = std::max(l.inPorts.size(), l.outPorts.size());
    double h = header + padTop + std::max(1, rows) * rowH + ctrlBlock + l.footerH + bottomPad;
    if (rows == 0) h = header + 28;
    l.rect = QRectF(def.pos, QSizeF(W, h));
    l.headerH = header;
    l.rowH = rowH;

    for (int i = 0; i < l.inPorts.size(); ++i) {
        l.inPorts[i].worldPos = QPointF(l.rect.left(), l.rect.top() + header + padTop + i * rowH + rowH / 2.0);
    }
    for (int i = 0; i < l.outPorts.size(); ++i) {
        l.outPorts[i].worldPos = QPointF(l.rect.right(), l.rect.top() + header + padTop + i * rowH + rowH / 2.0);
    }
    if (!l.controls.isEmpty()) {
        const double top = l.rect.top() + header + padTop + std::max(1, rows) * rowH + 6.0;
        for (int i = 0; i < l.controls.size(); ++i)
            l.controls[i].rect = QRectF(l.rect.left() + 10.0, top + i * ctrlRowH, W - 20.0, ctrlRowH - 3.0);
    }

    // mark connected ports
    QSet<QString> conn;
    for (const auto &le : m_session->liveEdges()) {
        conn.insert(le.fromKey + "|" + le.fromPort);
        conn.insert(le.toKey + "|" + le.toPort);
    }
    for (auto &p : l.inPorts) p.connected = conn.contains(p.nodeKey + "|" + p.portName);
    for (auto &p : l.outPorts) p.connected = conn.contains(p.nodeKey + "|" + p.portName);
    return l;
}

QList<NodeCanvas::Port> NodeCanvas::allPorts(const NodeLayout &l) const
{
    QList<Port> ports = l.inPorts;
    ports.append(l.outPorts);
    return ports;
}

bool NodeCanvas::hitNode(const QPointF &screen, QString &key, const NodeLayout **layout) const
{
    const auto keys = m_session->orderedKeys();
    for (int i = keys.size() - 1; i >= 0; --i) {
        const auto *def = m_session->nodeDef(keys[i]);
        if (!def) continue;
        const NodeLayout l = layoutFor(*def);
        const QRectF sr(worldToScreen(l.rect.topLeft()), worldToScreen(l.rect.bottomRight()));
        if (sr.contains(screen)) {
            key = keys[i];
            if (layout) *layout = nullptr;
            return true;
        }
    }
    return false;
}

std::optional<NodeCanvas::Port> NodeCanvas::hitPort(const QPointF &screen,
                                                    const QHash<QString, NodeLayout> &layouts) const
{
    const double maxDist = 15.0;
    for (auto it = layouts.constBegin(); it != layouts.constEnd(); ++it) {
        for (const Port &p : allPorts(it.value())) {
            const QPointF sp = worldToScreen(p.worldPos);
            const QPointF d = sp - screen;
            if (d.x() * d.x() + d.y() * d.y() <= maxDist * maxDist)
                return p;
        }
    }
    return std::nullopt;
}

QPainterPath NodeCanvas::cablePath(const QPointF &a, const QPointF &b, bool startIsOutput) const
{
    const double dx = std::max(45.0, std::abs(b.x() - a.x()) * 0.45);
    QPainterPath path;
    path.moveTo(a);
    if (startIsOutput)
        path.cubicTo(a + QPointF(dx, 0), b - QPointF(dx, 0), b);
    else
        path.cubicTo(a - QPointF(dx, 0), b + QPointF(dx, 0), b);
    return path;
}

uint32_t NodeCanvas::hitLink(const QPointF &screen) const
{
    QHash<QString, NodeLayout> layouts;
    for (const auto &def : m_session->nodeDefs())
        layouts.insert(def.key, layoutFor(def));
    for (const auto &le : m_session->liveEdges()) {
        auto fo = layouts.constFind(le.fromKey);
        auto ti = layouts.constFind(le.toKey);
        if (fo == layouts.constEnd() || ti == layouts.constEnd()) continue;
        QPointF a, b;
        bool foundA = false, foundB = false;
        for (const Port &p : fo.value().outPorts)
            if (p.portName == le.fromPort) { a = worldToScreen(p.worldPos); foundA = true; break; }
        for (const Port &p : ti.value().inPorts)
            if (p.portName == le.toPort) { b = worldToScreen(p.worldPos); foundB = true; break; }
        if (!foundA || !foundB) continue;
        const QPainterPath path = cablePath(a, b, true);
        for (int i = 0; i <= 40; ++i) {
            const QPointF pt = path.pointAtPercent(i / 40.0);
            const QPointF d = pt - screen;
            if (d.x() * d.x() + d.y() * d.y() <= 49.0)
                return le.linkId;
        }
    }
    return 0;
}

// ---------------------------------------------------------------------------
// Painting
// ---------------------------------------------------------------------------
void NodeCanvas::paintBackground(QPainter &p) const
{
    const auto &t = Theme::instance().c();
    p.fillRect(rect(), t.canvasBg);
    const double zoom = m_session->zoom();
    const QPointF pan = m_session->pan();
    double spacing = 26.0 * zoom;
    if (spacing < 12.0) spacing *= 2.0;
    if (spacing > 70.0) spacing *= 0.5;
    const double startX = std::fmod(pan.x(), spacing);
    const double startY = std::fmod(pan.y(), spacing);
    QPen pen(t.canvasDot, std::max(1.0, 1.5 * zoom));
    p.setPen(pen);
    for (double x = startX; x < width(); x += spacing)
        for (double y = startY; y < height(); y += spacing)
            p.drawPoint(QPointF(x, y));
}

void NodeCanvas::paintNode(QPainter &p, const GraphNodeDef &def, const NodeLayout &l, bool selected,
                           const QHash<QString, MeterData> &meters) const
{
    const auto &t = Theme::instance().c();
    const double zoom = m_session->zoom();
    const QRectF sr(worldToScreen(l.rect.topLeft()), worldToScreen(l.rect.bottomRight()));
    const double radius = 11.0 * zoom;
    const auto *ext = def.kind == "external" ? &m_session->externalLive() : nullptr;
    const ExternalLive *live = nullptr;
    if (ext) {
        auto it = ext->constFind(def.pwName);
        if (it != ext->constEnd()) live = &it.value();
    }
    const QString mc = live ? live->info.mediaClass : QString();
    const QColor kindCol = Theme::instance().kindColor(def.kind, mc);

    // shadow
    p.setPen(Qt::NoPen);
    p.setBrush(t.shadow);
    p.drawRoundedRect(sr.translated(0, 4.0 * zoom), radius, radius);

    // body
    p.setBrush(t.nodeBg);
    if (!l.online) {
        QPen pen(t.borderStrong, 1.2 * zoom, Qt::DashLine);
        p.setPen(pen);
    } else if (selected) {
        p.setPen(QPen(t.accent, 2.0 * zoom));
    } else {
        p.setPen(QPen(t.nodeBorder, 1.0 * zoom));
    }
    p.drawRoundedRect(sr, radius, radius);

    p.save();
    QPainterPath clip;
    clip.addRoundedRect(sr, radius, radius);
    p.setClipPath(clip);

    // header tint
    const double headerH = l.headerH * zoom;
    QColor tint = kindCol;
    tint.setAlpha(Theme::instance().dark() ? 34 : 24);
    p.fillRect(QRectF(sr.left(), sr.top(), sr.width(), headerH), tint);
    // accent bar
    p.fillRect(QRectF(sr.left(), sr.top(), 3.0 * zoom, headerH), kindCol);
    // header separator
    p.setPen(QPen(t.border, 1.0 * zoom));
    p.drawLine(QPointF(sr.left(), sr.top() + headerH), QPointF(sr.right(), sr.top() + headerH));
    p.restore();

    // header content
    QFont f = font();
    f.setPixelSize(std::max(8, int(13.0 * zoom)));
    f.setWeight(QFont::DemiBold);
    p.setFont(f);
    QFontMetrics fm(f);
    const double pad = 12.0 * zoom;

    // kind dot
    p.setPen(Qt::NoPen);
    p.setBrush(l.online ? kindCol : t.textFaint);
    p.drawEllipse(QPointF(sr.left() + pad + 4.0 * zoom, sr.top() + 16.0 * zoom), 4.0 * zoom, 4.0 * zoom);

    const double titleX = sr.left() + pad + 15.0 * zoom;
    const double titleW = sr.width() - (titleX - sr.left()) - 10.0 * zoom;
    const bool showBadge = (def.kind == "processor" && def.bypass);
    p.setPen(l.online ? t.text : t.textDim);
    p.drawText(QRectF(titleX, sr.top() + 5.0 * zoom, titleW - (showBadge ? 46.0 * zoom : 0), 18.0 * zoom),
               Qt::AlignVCenter | Qt::AlignLeft, fm.elidedText(def.title, Qt::ElideRight, int(titleW)));

    // subtitle
    QFont sf = font();
    sf.setPixelSize(std::max(7, int(9.5 * zoom)));
    sf.setWeight(QFont::Normal);
    p.setFont(sf);
    p.setPen(t.textDim);
    p.drawText(QRectF(titleX, sr.top() + 23.0 * zoom, titleW, 14.0 * zoom),
               Qt::AlignVCenter | Qt::AlignLeft,
               QFontMetrics(sf).elidedText(nodeSubtitle(def, live), Qt::ElideRight, int(titleW)));

    if (showBadge) {
        QFont bf = sf;
        bf.setPixelSize(std::max(7, int(8.5 * zoom)));
        bf.setWeight(QFont::DemiBold);
        p.setFont(bf);
        const QString bt = "BYPASS";
        const int bw = QFontMetrics(bf).horizontalAdvance(bt) + int(8 * zoom);
        QRectF br(sr.right() - bw - 7 * zoom, sr.top() + 7 * zoom, bw, 14 * zoom);
        p.setPen(Qt::NoPen);
        QColor badgeCol = t.warning;
        badgeCol.setAlpha(48);
        p.setBrush(badgeCol);
        p.drawRoundedRect(br, 4 * zoom, 4 * zoom);
        p.setPen(t.warning);
        p.drawText(br, Qt::AlignCenter, bt);
    }

    // ports
    QFont pf = font();
    pf.setPixelSize(std::max(7, int(9.5 * zoom)));
    pf.setWeight(QFont::Normal);
    p.setFont(pf);
    const double r = std::max(2.5, 5.0 * zoom);
    auto drawPort = [&](const Port &port) {
        const QPointF sp = worldToScreen(port.worldPos);
        const bool hovered = m_drag == DragMode::Cable && m_hasHoverPort &&
                             m_hoverPort.nodeKey == port.nodeKey && m_hoverPort.portName == port.portName;
        if (hovered) {
            QColor ring = t.accent;
            ring.setAlpha(70);
            p.setPen(Qt::NoPen);
            p.setBrush(ring);
            p.drawEllipse(sp, r + 5.0 * zoom, r + 5.0 * zoom);
        }
        p.setPen(QPen(hovered ? t.accent : kindCol, std::max(1.0, 1.6 * zoom)));
        p.setBrush(port.connected ? kindCol : t.canvasBg);
        p.drawEllipse(sp, r, r);

        p.setPen(hovered ? t.accent : t.textDim);
        if (port.output) {
            const QRectF tr(sp.x() - 8.0 * zoom - 62.0 * zoom, sp.y() - 9.0 * zoom, 62.0 * zoom, 18.0 * zoom);
            p.drawText(tr, Qt::AlignVCenter | Qt::AlignRight, port.label);
        } else {
            const QRectF tr(sp.x() + 8.0 * zoom, sp.y() - 9.0 * zoom, 62.0 * zoom, 18.0 * zoom);
            p.drawText(tr, Qt::AlignVCenter | Qt::AlignLeft, port.label);
        }
    };
    for (const Port &port : l.inPorts) drawPort(port);
    for (const Port &port : l.outPorts) drawPort(port);

    // inline parameter controls
    if (!l.controls.isEmpty() && zoom > 0.32) {
        QFont cf = font();
        cf.setPixelSize(std::max(7, int(9.0 * zoom)));
        cf.setWeight(QFont::Normal);
        p.setFont(cf);
        QFontMetrics cfm(cf);
        for (const InlineControl &ctrl : l.controls) {
            const QRectF cr(worldToScreen(ctrl.rect.topLeft()), worldToScreen(ctrl.rect.bottomRight()));
            if (cr.height() < 4.0) continue;
            const double cy = cr.center().y();
            const double labelW = 56.0 * zoom;
            const double valueW = 38.0 * zoom;
            const double trackL = cr.left() + labelW + 4.0 * zoom;
            const double trackR = cr.right() - valueW - 2.0 * zoom;
            if (trackR - trackL < 12.0 * zoom) continue;

            p.setPen(t.textDim);
            p.drawText(QRectF(cr.left(), cr.top(), labelW, cr.height()), Qt::AlignVCenter | Qt::AlignLeft,
                       cfm.elidedText(ctrl.label, Qt::ElideRight, int(labelW)));

            const double trackH = std::max(2.0, 3.0 * zoom);
            p.setPen(Qt::NoPen);
            p.setBrush(t.controlBg);
            p.drawRoundedRect(QRectF(trackL, cy - trackH / 2.0, trackR - trackL, trackH), trackH / 2.0, trackH / 2.0);
            const float range = ctrl.maxV - ctrl.minV;
            float frac = range > 0.f ? (ctrl.value - ctrl.minV) / range : 0.f;
            frac = std::clamp(frac, 0.f, 1.f);
            const double hx = trackL + frac * (trackR - trackL);
            p.setBrush(t.accent);
            p.drawRoundedRect(QRectF(trackL, cy - trackH / 2.0, hx - trackL, trackH), trackH / 2.0, trackH / 2.0);
            const double hr = std::max(3.0, 4.6 * zoom);
            p.setBrush(t.text);
            p.setPen(QPen(t.accent, std::max(1.0, 1.5 * zoom)));
            p.drawEllipse(QPointF(hx, cy), hr, hr);

            // value text
            const bool integral = ctrl.step >= 1.f;
            const bool hasUnit = false;
            Q_UNUSED(hasUnit);
            QString valText = integral ? QString::number(qRound(ctrl.value)) : QString::number(ctrl.value, 'f', 1);
            p.setPen(t.textDim);
            p.drawText(QRectF(trackR + 4.0 * zoom, cr.top(), valueW - 4.0 * zoom, cr.height()),
                       Qt::AlignVCenter | Qt::AlignRight, valText);
        }
    }

    // footer meters for custom nodes
    if (l.footerH > 0) {
        const MeterData md = meters.value(def.uuid);
        const double footTop = sr.bottom() - (l.footerH - 4.0) * zoom;
        p.setPen(QPen(t.border, 1.0 * zoom));
        p.drawLine(QPointF(sr.left() + 10 * zoom, footTop - 4 * zoom),
                   QPointF(sr.right() - 10 * zoom, footTop - 4 * zoom));
        const double barX = sr.left() + 12.0 * zoom;
        const double barW = sr.width() - 24.0 * zoom;
        const double barH = std::max(2.0, 4.0 * zoom);
        for (int c = 0; c < 2; ++c) {
            const QRectF track(barX, footTop + c * (barH + 3.0 * zoom), barW, barH);
            p.setPen(Qt::NoPen);
            p.setBrush(t.controlBg);
            p.drawRoundedRect(track, barH / 2, barH / 2);
            const float peak = md.valid ? md.peakOut[c] : 0.f;
            float db = 20.f * std::log10(std::max(peak, 1e-6f));
            float pos = std::clamp((db + 60.f) / 60.f, 0.f, 1.f);
            if (md.valid && pos > 0.002f) {
                QRectF fill(track.left(), track.top(), track.width() * pos, track.height());
                QColor col = pos > 0.88f ? t.meterHigh : (pos > 0.68f ? t.meterMid : t.meterLow);
                if (def.bypass || !l.online) col.setAlpha(110);
                p.setBrush(col);
                p.drawRoundedRect(fill, barH / 2, barH / 2);
            }
        }
        if (md.valid && md.clip) {
            p.setPen(Qt::NoPen);
            p.setBrush(t.meterHigh);
            p.drawEllipse(QPointF(sr.right() - 15.0 * zoom, footTop + 3.0 * zoom), 3.0 * zoom, 3.0 * zoom);
        }
    }

    if (!l.online) {
        QFont of = font();
        of.setPixelSize(std::max(7, int(9.0 * zoom)));
        p.setFont(of);
        p.setPen(t.textFaint);
        p.drawText(QRectF(sr.left(), sr.top() + headerH, sr.width(), sr.bottom() - sr.top() - headerH),
                   Qt::AlignCenter, "Device offline");
    }
}

void NodeCanvas::paintEvent(QPaintEvent *)
{
    QPainter p(this);
    p.setRenderHint(QPainter::Antialiasing, true);
    paintBackground(p);

    const auto &t = Theme::instance().c();
    const auto keys = m_session->orderedKeys();
    QHash<QString, NodeLayout> layouts;
    QHash<QString, MeterData> meters;
    for (const QString &key : keys) {
        const auto *def = m_session->nodeDef(key);
        if (!def) continue;
        layouts.insert(key, layoutFor(*def));
        if (def->kind != "external") {
            MeterData md = m_session->engine()->meter(def->uuid);
            meters.insert(def->uuid, md);
        }
    }

    auto nodeActivity = [&](const QString &key) -> float {
        const auto *def = m_session->nodeDef(key);
        if (!def || def->kind == "external") return 0.f;
        const MeterData md = meters.value(def->uuid);
        if (!md.valid) return 0.f;
        return std::max(md.peakOut[0], md.peakOut[1]);
    };

    // ---- cables ----
    const double phaseBase = double(m_clock.elapsed() % 3000) / 3000.0;
    for (const auto &le : m_session->liveEdges()) {
        auto fo = layouts.constFind(le.fromKey);
        auto ti = layouts.constFind(le.toKey);
        if (fo == layouts.constEnd() || ti == layouts.constEnd()) continue;
        QPointF a, b;
        bool okA = false, okB = false;
        for (const Port &pt : fo.value().outPorts)
            if (pt.portName == le.fromPort) { a = worldToScreen(pt.worldPos); okA = true; break; }
        for (const Port &pt : ti.value().inPorts)
            if (pt.portName == le.toPort) { b = worldToScreen(pt.worldPos); okB = true; break; }
        if (!okA || !okB) continue;
        const QPainterPath path = cablePath(a, b, true);
        const float act = std::max(nodeActivity(le.fromKey), nodeActivity(le.toKey));
        const bool sel = le.linkId == m_selectedLink;
        const bool active = act > 0.02f;
        if (active) {
            QColor glow = t.wireActive;
            glow.setAlpha(45);
            p.setBrush(Qt::NoBrush);
            p.setPen(QPen(glow, 6.0, Qt::SolidLine, Qt::RoundCap));
            p.drawPath(path);
        }
        p.setBrush(Qt::NoBrush);
        p.setPen(QPen(sel ? t.accent : (active ? t.wireActive : t.wire), sel ? 3.2 : (active ? 2.4 : 1.8),
                      Qt::SolidLine, Qt::RoundCap));
        p.drawPath(path);
        if (active) {
            const double phase = std::fmod(phaseBase + (le.linkId % 7) * 0.13, 1.0);
            const QPointF dot = path.pointAtPercent(phase);
            QColor dc = t.wireActive;
            dc.setAlpha(220);
            p.setPen(Qt::NoPen);
            p.setBrush(dc);
            p.drawEllipse(dot, 3.2, 3.2);
        }
    }

    // ---- temp cable ----
    if (m_drag == DragMode::Cable) {
        const QPointF a = worldToScreen(m_cableStartWorld);
        QPointF b = m_cableEndScreen;
        if (m_hasHoverPort) {
            for (const auto &l : layouts) {
                for (const Port &pt : allPorts(l)) {
                    if (pt.nodeKey == m_hoverPort.nodeKey && pt.portName == m_hoverPort.portName)
                        b = worldToScreen(pt.worldPos);
                }
            }
        }
        const QPainterPath path = cablePath(a, b, m_cableFromOutput);
        QColor col = t.accent;
        col.setAlpha(210);
        p.setBrush(Qt::NoBrush);
        p.setPen(QPen(col, 2.4, Qt::SolidLine, Qt::RoundCap));
        p.drawPath(path);
        p.setPen(Qt::NoPen);
        p.setBrush(col);
        p.drawEllipse(b, 4, 4);
    }

    // ---- nodes ----
    for (const QString &key : keys) {
        const auto *def = m_session->nodeDef(key);
        if (!def) continue;
        paintNode(p, *def, layouts.value(key), key == m_selectedNode, meters);
    }

    // ---- empty-state hint ----
    if (keys.isEmpty()) {
        p.setPen(t.textDim);
        QFont f = font();
        f.setPixelSize(15);
        f.setWeight(QFont::DemiBold);
        p.setFont(f);
        p.drawText(rect().adjusted(0, -30, 0, -30), Qt::AlignCenter, "Your audio graph is empty");
        QFont f2 = font();
        f2.setPixelSize(12);
        p.setFont(f2);
        p.setPen(t.textFaint);
        p.drawText(rect().adjusted(0, 30, 0, 30), Qt::AlignCenter,
                   "Add devices, applications and effects from the sidebar, or use \"Add node\" above.");
    }
}

// ---------------------------------------------------------------------------
// Mouse interaction
// ---------------------------------------------------------------------------
void NodeCanvas::selectNode(const QString &key)
{
    if (m_selectedNode == key && m_selectedLink == 0) return;
    m_selectedNode = key;
    m_selectedLink = 0;
    emit nodeSelected(key);
    update();
}

void NodeCanvas::clearSelection()
{
    const bool had = !m_selectedNode.isEmpty() || m_selectedLink != 0;
    m_selectedNode.clear();
    m_selectedLink = 0;
    if (had) emit selectionCleared();
    update();
}

bool NodeCanvas::wouldCreateCycle(const QString &fromKey, const QString &toKey) const
{
    if (fromKey == toKey) return true;
    QHash<QString, QStringList> adj;
    for (const auto &e : m_session->edges())
        adj[e.fromKey].append(e.toKey);
    QSet<QString> visited;
    QStringList stack = {toKey};
    while (!stack.isEmpty()) {
        QString cur = stack.takeLast();
        if (cur == fromKey) return true;
        if (visited.contains(cur)) continue;
        visited.insert(cur);
        for (const auto &n : adj.value(cur)) stack.append(n);
    }
    return false;
}

bool NodeCanvas::hitControl(const QPointF &screenPos, const QHash<QString, NodeLayout> &layouts,
                            QString &nodeKey, InlineControl &ctrl) const
{
    const QPointF world = screenToWorld(screenPos);
    const auto keys = m_session->orderedKeys();
    for (int i = keys.size() - 1; i >= 0; --i) {
        auto it = layouts.constFind(keys[i]);
        if (it == layouts.constEnd()) continue;
        for (const auto &c : it.value().controls) {
            if (c.rect.contains(world)) {
                nodeKey = keys[i];
                ctrl = c;
                return true;
            }
        }
    }
    return false;
}

void NodeCanvas::updateControlFromPos(const QPointF &screenPos)
{
    if (m_ctrlRect.width() <= 0.0) return;
    const QPointF world = screenToWorld(screenPos);
    float t = float((world.x() - m_ctrlRect.left()) / m_ctrlRect.width());
    t = std::clamp(t, 0.f, 1.f);
    float v = m_ctrlMin + t * (m_ctrlMax - m_ctrlMin);
    if (m_ctrlStep > 0.f) v = std::round(v / m_ctrlStep) * m_ctrlStep;
    v = std::clamp(v, m_ctrlMin, m_ctrlMax);
    m_session->setParam(m_ctrlKey, m_ctrlParam, v);
}

void NodeCanvas::mousePressEvent(QMouseEvent *event)
{
    setFocus();
    const QPointF sp = event->position();

    if (event->button() == Qt::MiddleButton) {
        m_drag = DragMode::Pan;
        m_dragStartScreen = sp;
        m_panStart = m_session->pan();
        setCursor(Qt::ClosedHandCursor);
        return;
    }
    if (event->button() != Qt::LeftButton) {
        QWidget::mousePressEvent(event);
        return;
    }

    QHash<QString, NodeLayout> layouts;
    for (const auto &def : m_session->nodeDefs())
        layouts.insert(def.key, layoutFor(def));

    // 1. port → start cable
    if (auto port = hitPort(sp, layouts)) {
        m_drag = DragMode::Cable;
        m_cableFromOutput = port->output;
        m_cableFromKey = port->nodeKey;
        m_cableFromPort = port->portName;
        m_cableStartWorld = port->worldPos;
        m_cableEndScreen = sp;
        m_hasHoverPort = false;
        update();
        return;
    }

    // 1b. inline control → drag value
    {
        QString ctrlNode;
        InlineControl ctrl;
        if (hitControl(sp, layouts, ctrlNode, ctrl)) {
            selectNode(ctrlNode);
            m_drag = DragMode::Control;
            m_ctrlKey = ctrlNode;
            m_ctrlParam = ctrl.paramId;
            m_ctrlRect = ctrl.rect;
            m_ctrlMin = ctrl.minV;
            m_ctrlMax = ctrl.maxV;
            m_ctrlStep = ctrl.step;
            m_session->beginEdit();
            updateControlFromPos(sp);
            update();
            return;
        }
    }

    // 2. node → select + drag
    QString key;
    if (hitNode(sp, key)) {
        selectNode(key);
        m_drag = DragMode::Node;
        m_dragNodeKey = key;
        m_dragStartScreen = sp;
        m_dragMoved = false;
        const auto *def = m_session->nodeDef(key);
        m_dragNodeOffset = def ? screenToWorld(sp) - def->pos : QPointF(0, 0);
        m_session->beginEdit();
        update();
        return;
    }

    // 3. link → select
    const uint32_t lid = hitLink(sp);
    if (lid != 0) {
        m_selectedNode.clear();
        m_selectedLink = lid;
        emit linkSelected(lid);
        update();
        return;
    }

    // 4. empty → pan
    clearSelection();
    m_drag = DragMode::Pan;
    m_dragStartScreen = sp;
    m_panStart = m_session->pan();
    setCursor(Qt::ClosedHandCursor);
}

void NodeCanvas::updateHover(const QPointF &screenPos)
{
    QHash<QString, NodeLayout> layouts;
    for (const auto &def : m_session->nodeDefs())
        layouts.insert(def.key, layoutFor(def));
    m_hasHoverPort = false;
    if (auto port = hitPort(screenPos, layouts)) {
        if (port->output != m_cableFromOutput && port->nodeKey != m_cableFromKey) {
            m_hoverPort = *port;
            m_hasHoverPort = true;
        }
    }
}

void NodeCanvas::mouseMoveEvent(QMouseEvent *event)
{
    const QPointF sp = event->position();
    switch (m_drag) {
    case DragMode::Pan: {
        m_session->setViewport(m_session->zoom(), m_panStart + (sp - m_dragStartScreen));
        break;
    }
    case DragMode::Node: {
        const QPointF newPos = screenToWorld(sp) - m_dragNodeOffset;
        const auto *def = m_session->nodeDef(m_dragNodeKey);
        if (def && (newPos - def->pos).manhattanLength() > 0.5)
            m_dragMoved = true;
        m_session->setPosition(m_dragNodeKey, newPos);
        break;
    }
    case DragMode::Cable: {
        m_cableEndScreen = sp;
        updateHover(sp);
        update();
        break;
    }
    case DragMode::Control: {
        updateControlFromPos(sp);
        break;
    }
    case DragMode::None:
        break;
    }
}

void NodeCanvas::mouseReleaseEvent(QMouseEvent *event)
{
    const DragMode mode = m_drag;
    m_drag = DragMode::None;
    setCursor(Qt::ArrowCursor);

    if (mode == DragMode::Cable) {
        const bool valid = m_hasHoverPort;
        const Port target = m_hoverPort;
        const bool fromOutput = m_cableFromOutput;
        const QString fromKey = m_cableFromKey;
        const QString fromPort = m_cableFromPort;
        m_hasHoverPort = false;
        if (valid) {
            const QString outKey = fromOutput ? fromKey : target.nodeKey;
            const QString outPort = fromOutput ? fromPort : target.portName;
            const QString inKey = fromOutput ? target.nodeKey : fromKey;
            const QString inPort = fromOutput ? target.portName : fromPort;
            if (wouldCreateCycle(outKey, inKey)) {
                emit statusMessage("Connection rejected: it would create a feedback loop");
            } else {
                m_session->addEdge(outKey, outPort, inKey, inPort);
            }
        }
        update();
        return;
    }
    if (mode == DragMode::Node) {
        if (m_dragMoved) m_session->commitEdit();
        else m_session->cancelEdit();
        m_dragMoved = false;
    } else if (mode == DragMode::Control) {
        m_session->commitEdit();
    }
    update();
}

void NodeCanvas::mouseDoubleClickEvent(QMouseEvent *event)
{
    if (event->button() == Qt::LeftButton) {
        const QPointF sp = event->position();
        m_session->cancelEdit();
        m_drag = DragMode::None;
        QHash<QString, NodeLayout> layouts;
        for (const auto &def : m_session->nodeDefs())
            layouts.insert(def.key, layoutFor(def));
        // double-click an inline control → reset it to its default value
        QString ctrlNode;
        InlineControl ctrl;
        if (hitControl(sp, layouts, ctrlNode, ctrl)) {
            m_session->beginEdit();
            m_session->setParam(ctrlNode, ctrl.paramId, ctrl.defV);
            m_session->commitEdit();
            m_drag = DragMode::None;
            return;
        }
        // double-click a node header → rename
        QString key;
        if (hitNode(sp, key)) {
            const auto *def = m_session->nodeDef(key);
            if (def) {
                const NodeLayout l = layoutFor(*def);
                const QRectF sr(worldToScreen(l.rect.topLeft()), worldToScreen(l.rect.bottomRight()));
                const double headerH = l.headerH * m_session->zoom();
                if (sp.y() <= sr.top() + headerH) {
                    bool ok = false;
                    const QString nt = QInputDialog::getText(this, "Rename node", "Name:", QLineEdit::Normal,
                                                             def->title, &ok).trimmed();
                    if (ok && !nt.isEmpty() && nt != def->title) {
                        m_session->pushUndo();
                        m_session->setTitle(key, nt);
                    }
                    m_drag = DragMode::None;
                    return;
                }
            }
        }
        m_drag = DragMode::None;
        setCursor(Qt::ArrowCursor);
    }
    QWidget::mouseDoubleClickEvent(event);
}

void NodeCanvas::wheelEvent(QWheelEvent *event)
{
    const QPointF pos = event->position();
    const double zoom = m_session->zoom();
    // Ctrl + scroll always zooms (mouse wheel and touchpad alike).
    if (event->modifiers() & Qt::ControlModifier) {
        zoomBy(std::pow(1.0015, event->angleDelta().y()), pos);
        event->accept();
        return;
    }
    // High-resolution touchpad scrolling → pan the canvas.
    if (!event->pixelDelta().isNull()) {
        m_session->setViewport(zoom, m_session->pan() + event->pixelDelta());
        event->accept();
        return;
    }
    // Wayland touchpad scroll events carry a scroll phase; treat them as panning too.
    if (event->phase() != Qt::NoScrollPhase) {
        const QPointF d = event->angleDelta();
        m_session->setViewport(zoom, m_session->pan() + d);
        event->accept();
        return;
    }
    // Classic mouse wheel → zoom around the cursor.
    zoomBy(std::pow(1.0015, event->angleDelta().y()), pos);
    event->accept();
}

bool NodeCanvas::event(QEvent *e)
{
    if (e->type() == QEvent::NativeGesture) {
        auto *g = static_cast<QNativeGestureEvent *>(e);
        switch (g->gestureType()) {
        case Qt::ZoomNativeGesture:
            zoomBy(1.0 + g->value(), g->position());
            return true;
        case Qt::SmartZoomNativeGesture:
            fitView();
            return true;
        case Qt::PanNativeGesture:
            m_session->setViewport(m_session->zoom(), m_session->pan() + g->delta());
            return true;
        default:
            break;
        }
    }
    return QWidget::event(e);
}

void NodeCanvas::keyPressEvent(QKeyEvent *event)
{
    if (event->key() == Qt::Key_Delete || event->key() == Qt::Key_Backspace) {
        if (m_selectedLink != 0) {
            const uint32_t lid = m_selectedLink;
            m_selectedLink = 0;
            m_session->removeEdgeByLink(lid);
            emit selectionCleared();
        } else if (!m_selectedNode.isEmpty()) {
            const QString key = m_selectedNode;
            clearSelection();
            m_session->removeNode(key);
        }
        update();
        event->accept();
        return;
    }
    if (event->key() == Qt::Key_F) {
        fitView();
        event->accept();
        return;
    }
    if (event->key() == Qt::Key_Escape) {
        if (m_drag == DragMode::Cable) {
            m_drag = DragMode::None;
            m_hasHoverPort = false;
            update();
        } else {
            clearSelection();
        }
        event->accept();
        return;
    }
    QWidget::keyPressEvent(event);
}

void NodeCanvas::leaveEvent(QEvent *)
{
    m_hoverNodeKey.clear();
}

void NodeCanvas::contextMenuEvent(QContextMenuEvent *event)
{
    const QPointF sp = event->pos();
    const QPointF world = screenToWorld(sp);
    QMenu menu(this);

    const uint32_t lid = hitLink(sp);
    QString nodeKey;
    const bool onNode = lid == 0 && hitNode(sp, nodeKey);

    if (lid != 0) {
        auto *del = menu.addAction("Delete connection");
        connect(del, &QAction::triggered, this, [this, lid] {
            m_session->removeEdgeByLink(lid);
            if (m_selectedLink == lid) {
                m_selectedLink = 0;
                emit selectionCleared();
            }
        });
        menu.exec(event->globalPos());
        return;
    }

    if (onNode) {
        const auto *def = m_session->nodeDef(nodeKey);
        if (!def) return;
        auto *title = menu.addAction(def->title);
        title->setEnabled(false);
        menu.addSeparator();
        if (def->kind == "processor") {
            auto *bypass = menu.addAction(def->bypass ? "Disable bypass" : "Bypass");
            connect(bypass, &QAction::triggered, this, [this, nodeKey, def] {
                m_session->pushUndo();
                m_session->setBypass(nodeKey, !def->bypass);
            });
        }
        if (def->kind != "external") {
            auto *dup = menu.addAction("Duplicate");
            connect(dup, &QAction::triggered, this, [this, nodeKey, def] {
                m_session->duplicateNode(nodeKey, def->pos + QPointF(40, 40));
            });
        }
        auto *disconnect = menu.addAction("Disconnect all");
        connect(disconnect, &QAction::triggered, this, [this, nodeKey] {
            const NodeLayout l = layoutFor(*m_session->nodeDef(nodeKey));
            QStringList ports;
            for (const auto &p : l.inPorts) ports << p.portName;
            for (const auto &p : l.outPorts) ports << p.portName;
            for (const auto &pn : ports)
                m_session->removeEdgesForPort(nodeKey, pn);
        });
        menu.addSeparator();
        auto *del = menu.addAction("Delete node");
        connect(del, &QAction::triggered, this, [this, nodeKey] {
            if (m_selectedNode == nodeKey) clearSelection();
            m_session->removeNode(nodeKey);
        });
        menu.exec(event->globalPos());
        return;
    }

    // empty canvas
    QMenu *addMenu = menu.addMenu("Add node");
    QHash<QString, QMenu *> cats;
    const QStringList catOrder = {"Dynamics", "Tone", "Level", "Time & Space"};
    for (const auto &cat : catOrder) cats.insert(cat, addMenu->addMenu(cat));
    for (const auto &info : ProcessorFactory::infos()) {
        QMenu *m = cats.value(info.category);
        if (!m) m = addMenu->addMenu(info.category);
        auto *act = m->addAction(info.name);
        const QString type = info.type;
        connect(act, &QAction::triggered, this, [this, type, world] {
            emit requestAddProcessorAt(type, world);
        });
    }
    menu.addSeparator();
    auto *virt = menu.addAction("Create virtual device…");
    connect(virt, &QAction::triggered, this, [this, world] { emit requestCreateVirtual(world); });
    auto *arrange = menu.addAction("Auto-arrange");
    connect(arrange, &QAction::triggered, this, [this] { autoArrange(); });
    auto *fit = menu.addAction("Fit view");
    connect(fit, &QAction::triggered, this, [this] { fitView(); });
    menu.exec(event->globalPos());
}

// ---------------------------------------------------------------------------
// View helpers
// ---------------------------------------------------------------------------
void NodeCanvas::zoomBy(double factor, const QPointF &screenAnchor)
{
    const double oldZoom = m_session->zoom();
    const double newZoom = std::clamp(oldZoom * factor, 0.25, 2.5);
    if (std::abs(newZoom - oldZoom) < 1e-6) return;
    const QPointF anchor = (screenAnchor.x() < 0) ? QPointF(width() / 2.0, height() / 2.0) : screenAnchor;
    const QPointF world = (anchor - m_session->pan()) / oldZoom;
    const QPointF newPan = anchor - world * newZoom;
    m_session->setViewport(newZoom, newPan);
}

void NodeCanvas::setZoomPercent(double percent)
{
    const double target = std::clamp(percent / 100.0, 0.25, 2.5);
    zoomBy(target / m_session->zoom());
}

void NodeCanvas::fitView()
{
    if (m_session->nodeDefs().isEmpty()) {
        m_session->setViewport(1.0, QPointF(width() / 2.0 - 200, height() / 2.0 - 120));
        return;
    }
    QRectF bbox;
    bool first = true;
    for (const auto &def : m_session->nodeDefs()) {
        const NodeLayout l = layoutFor(def);
        if (first) { bbox = l.rect; first = false; }
        else bbox = bbox.united(l.rect);
    }
    const double margin = 70.0;
    const double availW = std::max(100.0, width() - 2 * margin);
    const double availH = std::max(100.0, height() - 2 * margin);
    const double zoom = std::clamp(std::min(availW / bbox.width(), availH / bbox.height()), 0.25, 1.25);
    const QPointF center = bbox.center();
    const QPointF pan(width() / 2.0 - center.x() * zoom, height() / 2.0 - center.y() * zoom);
    m_session->setViewport(zoom, pan);
}

void NodeCanvas::autoArrange()
{
    const auto keys = m_session->orderedKeys();
    if (keys.isEmpty()) return;
    m_session->beginEdit();

    QHash<QString, QStringList> adj;
    QHash<QString, int> indeg;
    for (const auto &k : keys) indeg[k] = 0;
    for (const auto &e : m_session->edges()) {
        if (!indeg.contains(e.fromKey) || !indeg.contains(e.toKey)) continue;
        if (e.fromKey == e.toKey) continue;
        if (!adj[e.fromKey].contains(e.toKey)) {
            adj[e.fromKey].append(e.toKey);
            indeg[e.toKey]++;
        }
    }
    QHash<QString, int> layer;
    QStringList queue;
    for (const auto &k : keys) {
        if (indeg[k] == 0) { queue.append(k); layer[k] = 0; }
    }
    int maxLayer = 0;
    while (!queue.isEmpty()) {
        QString cur = queue.takeFirst();
        for (const auto &n : adj.value(cur)) {
            layer[n] = std::max(layer.value(n, 0), layer.value(cur, 0) + 1);
            maxLayer = std::max(maxLayer, layer[n]);
            if (--indeg[n] == 0) queue.append(n);
        }
    }
    for (const auto &k : keys)
        if (!layer.contains(k)) layer[k] = ++maxLayer;
        else maxLayer = std::max(maxLayer, layer[k]);

    QHash<int, QList<QString>> columns;
    for (const auto &k : keys) columns[layer[k]].append(k);
    QList<int> colKeys = columns.keys();
    std::sort(colKeys.begin(), colKeys.end());
    for (int col : colKeys) {
        // sort by old y to keep relative vertical order
        auto &list = columns[col];
        std::sort(list.begin(), list.end(), [&](const QString &a, const QString &b) {
            const auto *da = m_session->nodeDef(a);
            const auto *db = m_session->nodeDef(b);
            return da && db ? da->pos.y() < db->pos.y() : false;
        });
        double y = 90;
        for (const auto &k : list) {
            m_session->setPosition(k, QPointF(90 + col * 262.0, y));
            const auto *d = m_session->nodeDef(k);
            const NodeLayout l = layoutFor(*d);
            y += l.rect.height() + 36;
        }
    }
    m_session->commitEdit();
    fitView();
}
