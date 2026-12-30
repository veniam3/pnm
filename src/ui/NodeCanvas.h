#pragma once

#include "model/GraphSession.h"

#include <QElapsedTimer>
#include <QHash>
#include <QPainterPath>
#include <QPointF>
#include <QRectF>
#include <QTimer>
#include <QWidget>
#include <optional>

class NodeCanvas : public QWidget {
    Q_OBJECT
public:
    explicit NodeCanvas(GraphSession *session, QWidget *parent = nullptr);

    QPointF viewCenterWorld() const;
    void fitView();
    void zoomBy(double factor, const QPointF &screenAnchor = QPointF(-1, -1));
    void setZoomPercent(double percent);
    double zoom() const { return m_session->zoom(); }
    void autoArrange();

    QString selectedNode() const { return m_selectedNode; }
    void selectNode(const QString &key);
    void clearSelection();

signals:
    void nodeSelected(const QString &key);
    void linkSelected(uint32_t linkId);
    void selectionCleared();
    void requestAddProcessorAt(const QString &type, const QPointF &worldPos);
    void requestCreateVirtual(const QPointF &worldPos);
    void statusMessage(const QString &msg);

protected:
    void paintEvent(QPaintEvent *) override;
    void mousePressEvent(QMouseEvent *) override;
    void mouseMoveEvent(QMouseEvent *) override;
    void mouseReleaseEvent(QMouseEvent *) override;
    void mouseDoubleClickEvent(QMouseEvent *) override;
    void wheelEvent(QWheelEvent *) override;
    void keyPressEvent(QKeyEvent *) override;
    void contextMenuEvent(QContextMenuEvent *) override;
    void leaveEvent(QEvent *) override;
    bool event(QEvent *) override;

private:
    struct Port {
        QString nodeKey;
        QString portName;
        QString label;
        bool output = false;
        uint32_t portId = 0;
        bool connected = false;
        QPointF worldPos;
        QPointF screenPos;
    };
    struct InlineControl {
        QString paramId;
        QString label;
        float minV = 0.f, maxV = 1.f, defV = 0.f, value = 0.f, step = 0.01f;
        QRectF rect; // world
    };
    struct NodeLayout {
        QRectF rect;          // world
        double headerH = 46;
        double rowH = 22;
        double footerH = 0;
        QList<Port> inPorts;
        QList<Port> outPorts;
        QList<InlineControl> controls;
        bool online = true;
    };

    NodeLayout layoutFor(const GraphNodeDef &def) const;
    QList<Port> allPorts(const NodeLayout &l) const;
    bool hitNode(const QPointF &screen, QString &key, const NodeLayout **layout = nullptr) const;
    std::optional<Port> hitPort(const QPointF &screen, const QHash<QString, NodeLayout> &layouts) const;
    uint32_t hitLink(const QPointF &screen) const;
    QPainterPath cablePath(const QPointF &a, const QPointF &b, bool startIsOutput) const;
    QPointF worldToScreen(const QPointF &p) const;
    QPointF screenToWorld(const QPointF &p) const;
    void paintNode(QPainter &p, const GraphNodeDef &def, const NodeLayout &l, bool selected,
                   const QHash<QString, MeterData> &meters) const;
    void paintBackground(QPainter &p) const;
    bool wouldCreateCycle(const QString &fromKey, const QString &toKey) const;
    void updateHover(const QPointF &screenPos);
    void updateControlFromPos(const QPointF &screenPos);
    bool hitControl(const QPointF &screenPos, const QHash<QString, NodeLayout> &layouts,
                    QString &nodeKey, InlineControl &ctrl) const;

    GraphSession *m_session;
    QTimer m_timer;
    QElapsedTimer m_clock;

    QString m_selectedNode;
    uint32_t m_selectedLink = 0;

    enum class DragMode { None, Pan, Node, Cable, Control };
    DragMode m_drag = DragMode::None;
    QPointF m_dragStartScreen;
    QPointF m_panStart;
    QString m_dragNodeKey;
    QPointF m_dragNodeOffset;
    bool m_dragMoved = false;

    // cable drag
    bool m_cableFromOutput = true;
    QString m_cableFromKey;
    QString m_cableFromPort;
    QPointF m_cableStartWorld;
    QPointF m_cableEndScreen;
    Port m_hoverPort;
    bool m_hasHoverPort = false;

    // inline control drag
    QString m_ctrlKey;
    QString m_ctrlParam;
    QRectF m_ctrlRect;
    float m_ctrlMin = 0.f, m_ctrlMax = 1.f, m_ctrlStep = 0.01f;

    // hover feedback
    QString m_hoverNodeKey;
    QPointF m_hoverScreen;
};
