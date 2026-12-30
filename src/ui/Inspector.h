#pragma once

#include "model/GraphSession.h"

#include <QTimer>
#include <QVector>
#include <QWidget>

class QLineEdit;
class QScrollArea;
class QVBoxLayout;
class LevelMeter;
class SpectrumView;
class EqCurveView;

class Inspector : public QWidget {
    Q_OBJECT
public:
    explicit Inspector(GraphSession *session, QWidget *parent = nullptr);

    void selectNode(const QString &key);
    void selectLink(uint32_t linkId);
    void clearSelection();
    void refresh();

private:
    void buildEmpty();
    void buildNode(const GraphNodeDef &def);
    void buildExternal(const GraphNodeDef &def);
    void buildProcessor(const GraphNodeDef &def);
    void buildVirtual(const GraphNodeDef &def);
    void buildLink(uint32_t linkId);
    void clearLayout();
    void tick();
    QWidget *makeMeterCard();
    QWidget *makeButtonRow(const QVector<QPair<QString, std::function<void()>>> &buttons);

    GraphSession *m_session;
    QString m_nodeKey;
    uint32_t m_linkId = 0;

    QScrollArea *m_scroll = nullptr;
    QWidget *m_content = nullptr;
    QVBoxLayout *m_layout = nullptr;

    LevelMeter *m_inMeter = nullptr;
    LevelMeter *m_outMeter = nullptr;
    SpectrumView *m_spectrum = nullptr;
    EqCurveView *m_eq = nullptr;
    QVector<float> m_eqGains;
    float m_eqPreamp = 0.f;

    QTimer m_timer;
};
