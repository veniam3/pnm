#include "Inspector.h"
#include "Theme.h"
#include "Widgets.h"
#include "core/ProcessorFactory.h"

#include <QCheckBox>
#include <QComboBox>
#include <QDoubleSpinBox>
#include <QEvent>
#include <QHBoxLayout>
#include <QLabel>
#include <QLineEdit>
#include <QMouseEvent>
#include <QPushButton>
#include <QScrollArea>
#include <QSlider>
#include <QVBoxLayout>
#include <cmath>

namespace {

QString formatValue(const ParamDesc &d, float v)
{
    if (d.unit == "dB") return QString::number(v, 'f', 1) + " dB";
    if (d.unit == "%") return QString::number(v, 'f', 0) + " %";
    if (d.unit == "ms") return QString::number(v, 'f', d.step >= 1 ? 0 : 1) + " ms";
    if (d.unit == "Hz") return QString::number(v, 'f', 0) + " Hz";
    if (d.unit == ":1") return QString::number(v, 'f', 1) + ":1";
    if (d.id == "balance") {
        if (v > 0.5f) return "R " + QString::number(int(v));
        if (v < -0.5f) return "L " + QString::number(int(-v));
        return "Center";
    }
    return QString::number(v, 'f', 2);
}

class ParamControl : public QWidget {
public:
    ParamControl(const ParamDesc &desc, float value,
                 std::function<void(float)> onChange,
                 std::function<void()> onBegin,
                 std::function<void()> onEnd,
                 QWidget *parent = nullptr)
        : QWidget(parent), m_desc(desc), m_onChange(std::move(onChange)),
          m_onBegin(std::move(onBegin)), m_onEnd(std::move(onEnd))
    {
        auto *v = new QVBoxLayout(this);
        v->setContentsMargins(0, 2, 0, 2);
        v->setSpacing(3);
        auto *top = new QHBoxLayout();
        top->setContentsMargins(0, 0, 0, 0);
        auto *name = new QLabel(desc.label);
        name->setStyleSheet("font-size: 12px; font-weight: 500; background: transparent;");
        m_value = new QLabel(formatValue(desc, value));
        m_value->setObjectName("ValueLabel");
        top->addWidget(name);
        top->addStretch();
        top->addWidget(m_value);
        v->addLayout(top);

        m_slider = new QSlider(Qt::Horizontal);
        m_slider->setRange(0, 1000);
        m_slider->setSingleStep(5);
        m_slider->setPageStep(50);
        m_slider->setValue(posFor(value));
        m_slider->installEventFilter(this);
        v->addWidget(m_slider);

        connect(m_slider, &QSlider::sliderPressed, this, [this] {
            if (m_onBegin) m_onBegin();
        });
        connect(m_slider, &QSlider::sliderReleased, this, [this] {
            if (m_onEnd) m_onEnd();
        });
        connect(m_slider, &QSlider::valueChanged, this, [this](int pos) {
            const float val = valueFor(pos);
            m_value->setText(formatValue(m_desc, val));
            if (m_onChange) m_onChange(val);
        });
    }

protected:
    bool eventFilter(QObject *obj, QEvent *ev) override
    {
        if (obj == m_slider && ev->type() == QEvent::MouseButtonDblClick) {
            if (m_onBegin) m_onBegin();
            m_slider->setValue(posFor(m_desc.def));
            if (m_onChange) m_onChange(m_desc.def);
            if (m_onEnd) m_onEnd();
            return true;
        }
        return QWidget::eventFilter(obj, ev);
    }

private:
    int posFor(float v) const
    {
        if (m_desc.max <= m_desc.min) return 0;
        return int(std::lround(std::clamp((v - m_desc.min) / (m_desc.max - m_desc.min), 0.f, 1.f) * 1000.f));
    }
    float valueFor(int pos) const
    {
        float v = m_desc.min + (m_desc.max - m_desc.min) * (pos / 1000.f);
        if (m_desc.step >= 1.f) v = std::round(v / m_desc.step) * m_desc.step;
        else if (m_desc.step > 0.f) v = std::round(v / m_desc.step) * m_desc.step;
        return std::clamp(v, m_desc.min, m_desc.max);
    }

    ParamDesc m_desc;
    std::function<void(float)> m_onChange;
    std::function<void()> m_onBegin;
    std::function<void()> m_onEnd;
    QLabel *m_value = nullptr;
    QSlider *m_slider = nullptr;
};

QLabel *sectionTitle(const QString &text)
{
    auto *l = new QLabel(text.toUpper());
    l->setObjectName("SectionTitle");
    l->setContentsMargins(0, 12, 0, 2);
    return l;
}

} // namespace

Inspector::Inspector(GraphSession *session, QWidget *parent)
    : QWidget(parent), m_session(session)
{
    setObjectName("InspectorPanel");
    setMinimumWidth(280);
    setMaximumWidth(480);

    auto *outer = new QVBoxLayout(this);
    outer->setContentsMargins(0, 0, 0, 0);
    outer->setSpacing(0);

    auto *heading = new QWidget(this);
    auto *hl = new QHBoxLayout(heading);
    hl->setContentsMargins(16, 14, 12, 10);
    auto *title = new QLabel("Inspector");
    title->setObjectName("PanelTitle");
    hl->addWidget(title);
    hl->addStretch();
    outer->addWidget(heading);

    m_scroll = new QScrollArea(this);
    m_scroll->setObjectName("PanelScroll");
    m_scroll->setWidgetResizable(true);
    m_scroll->setHorizontalScrollBarPolicy(Qt::ScrollBarAlwaysOff);
    m_content = new QWidget();
    m_content->setObjectName("PanelScroll");
    m_layout = new QVBoxLayout(m_content);
    m_layout->setContentsMargins(14, 0, 14, 16);
    m_layout->setSpacing(8);
    m_scroll->setWidget(m_content);
    outer->addWidget(m_scroll, 1);

    m_timer.setInterval(33);
    connect(&m_timer, &QTimer::timeout, this, &Inspector::tick);
    m_timer.start();

    connect(m_session, &GraphSession::structureChanged, this, [this] {
        if (!m_nodeKey.isEmpty()) {
            if (m_session->nodeDef(m_nodeKey)) refresh();
            else { m_nodeKey.clear(); m_linkId = 0; buildEmpty(); }
        } else if (m_linkId != 0) {
            refresh();
        }
    });
    connect(m_session, &GraphSession::selectionInvalid, this, [this] {
        if (!m_nodeKey.isEmpty() && !m_session->nodeDef(m_nodeKey)) {
            m_nodeKey.clear();
            buildEmpty();
        }
    });
    connect(&Theme::instance(), &Theme::changed, this, [this] { refresh(); });

    clearLayout();
    buildEmpty();
}

void Inspector::clearLayout()
{
    while (QLayoutItem *item = m_layout->takeAt(0)) {
        if (item->widget()) item->widget()->deleteLater();
        delete item;
    }
    m_inMeter = nullptr;
    m_outMeter = nullptr;
    m_spectrum = nullptr;
    m_eq = nullptr;
    m_eqGains.clear();
    m_eqPreamp = 0.f;
}

void Inspector::selectNode(const QString &key)
{
    m_nodeKey = key;
    m_linkId = 0;
    refresh();
}

void Inspector::selectLink(uint32_t linkId)
{
    m_linkId = linkId;
    m_nodeKey.clear();
    refresh();
}

void Inspector::clearSelection()
{
    m_nodeKey.clear();
    m_linkId = 0;
    refresh();
}

void Inspector::refresh()
{
    clearLayout();
    if (!m_nodeKey.isEmpty()) {
        if (const auto *def = m_session->nodeDef(m_nodeKey)) {
            if (def->kind == "external") buildExternal(*def);
            else if (def->kind == "processor") buildProcessor(*def);
            else buildVirtual(*def);
            return;
        }
    }
    if (m_linkId != 0) {
        buildLink(m_linkId);
        return;
    }
    buildEmpty();
}

void Inspector::buildEmpty()
{
    clearLayout();
    auto *card = new QWidget();
    card->setObjectName("HintCard");
    auto *l = new QVBoxLayout(card);
    l->setContentsMargins(14, 14, 14, 14);
    l->setSpacing(8);
    auto *title = new QLabel("Nothing selected");
    title->setStyleSheet("font-weight: 600; font-size: 14px; background: transparent;");
    auto *text = new QLabel("Select a node on the canvas to edit its parameters, or select a connection to remove it.");
    text->setObjectName("Dim");
    text->setWordWrap(true);
    l->addWidget(title);
    l->addWidget(text);
    m_layout->addWidget(card);

    auto *tips = new QWidget();
    tips->setObjectName("HintCard");
    auto *tl = new QVBoxLayout(tips);
    tl->setContentsMargins(14, 14, 14, 14);
    tl->setSpacing(6);
    auto *th = new QLabel("QUICK TIPS");
    th->setObjectName("SectionTitle");
    tl->addWidget(th);
    const QStringList lines = {
        "• Drag from an output port to an input port to create a connection.",
        "• Drag on empty space to pan, scroll to zoom.",
        "• Click a cable to select it, then press Delete to disconnect.",
        "• Double-click a slider to reset it to its default value.",
        "• Everything on the canvas is a real node in the PipeWire graph.",
    };
    for (const auto &s : lines) {
        auto *lab = new QLabel(s);
        lab->setObjectName("Dim");
        lab->setWordWrap(true);
        tl->addWidget(lab);
    }
    m_layout->addWidget(tips);

    // server summary
    auto *info = new QWidget();
    info->setObjectName("HintCard");
    auto *il = new QVBoxLayout(info);
    il->setContentsMargins(14, 14, 14, 14);
    il->setSpacing(6);
    auto *ih = new QLabel("PIPEWIRE");
    ih->setObjectName("SectionTitle");
    il->addWidget(ih);
    const auto nodes = m_session->engine()->nodes();
    int extCount = 0;
    for (const auto &n : nodes)
        if (n.uuid.isEmpty()) ++extCount;
    auto *stat = new QLabel(QString("%1 audio nodes discovered · %2 managed by this mixer")
                                .arg(extCount)
                                .arg(m_session->nodeDefs().size()));
    stat->setObjectName("Dim");
    stat->setWordWrap(true);
    il->addWidget(stat);
    m_layout->addWidget(info);

    m_layout->addStretch(1);
}

QWidget *Inspector::makeMeterCard()
{
    auto *card = new QWidget();
    card->setObjectName("Card");
    auto *l = new QVBoxLayout(card);
    l->setContentsMargins(12, 10, 12, 10);
    l->setSpacing(5);

    auto makeRow = [&](const QString &name, LevelMeter **target) {
        auto *row = new QHBoxLayout();
        row->setSpacing(8);
        auto *lab = new QLabel(name);
        lab->setObjectName("Faint");
        lab->setFixedWidth(34);
        auto *meter = new LevelMeter(Qt::Horizontal);
        meter->setFixedHeight(18);
        *target = meter;
        row->addWidget(lab);
        row->addWidget(meter, 1);
        l->addLayout(row);
    };
    LevelMeter *inM = nullptr, *outM = nullptr;
    makeRow("IN", &inM);
    makeRow("OUT", &outM);
    m_inMeter = inM;
    m_outMeter = outM;

    m_spectrum = new SpectrumView();
    m_spectrum->setFixedHeight(72);
    l->addSpacing(2);
    l->addWidget(m_spectrum);
    return card;
}

QWidget *Inspector::makeButtonRow(const QVector<QPair<QString, std::function<void()>>> &buttons)
{
    auto *row = new QWidget();
    auto *l = new QHBoxLayout(row);
    l->setContentsMargins(0, 6, 0, 0);
    l->setSpacing(6);
    for (const auto &b : buttons) {
        auto *btn = new QPushButton(b.first);
        btn->setObjectName("GhostButton");
        connect(btn, &QPushButton::clicked, this, [fn = b.second] { if (fn) fn(); });
        l->addWidget(btn);
    }
    return row;
}

void Inspector::buildNode(const GraphNodeDef &)
{
    // dispatched from refresh()
}

// ---------------------------------------------------------------------------
void Inspector::buildProcessor(const GraphNodeDef &def)
{
    const auto &t = Theme::instance().c();
    const ProcessorInfo *info = ProcessorFactory::find(def.type);

    // header
    auto *chipRow = new QHBoxLayout();
    chipRow->setSpacing(8);
    auto *dot = new QLabel("●");
    dot->setStyleSheet(QString("color: %1; background: transparent; font-size: 11px;").arg(t.kindProcessor.name()));
    auto *kind = new QLabel(info ? info->category + " · Processor" : "Processor");
    kind->setObjectName("Dim");
    chipRow->addWidget(dot);
    chipRow->addWidget(kind);
    chipRow->addStretch();
    m_layout->addLayout(chipRow);

    auto *titleEdit = new QLineEdit(def.title);
    titleEdit->setStyleSheet("font-size: 15px; font-weight: 700; padding: 6px 8px;");
    connect(titleEdit, &QLineEdit::editingFinished, this, [this, titleEdit, key = def.key, old = def.title] {
        const QString nt = titleEdit->text().trimmed();
        if (nt.isEmpty() || nt == old) { titleEdit->setText(old); return; }
        m_session->pushUndo();
        m_session->setTitle(key, nt);
    });
    m_layout->addWidget(titleEdit);

    if (info) {
        auto *desc = new QLabel(info->description);
        desc->setObjectName("Dim");
        desc->setWordWrap(true);
        m_layout->addWidget(desc);
    }

    auto *bypass = new QCheckBox("Bypass processing");
    bypass->setChecked(def.bypass);
    connect(bypass, &QCheckBox::toggled, this, [this, key = def.key](bool on) {
        m_session->pushUndo();
        m_session->setBypass(key, on);
    });
    m_layout->addWidget(bypass);

    m_layout->addWidget(makeMeterCard());

    const bool isEq = (def.type == "equalizer");
    if (isEq) {
        m_eq = new EqCurveView();
        m_eq->setFixedHeight(116);
        m_layout->addWidget(m_eq);
    }

    m_layout->addWidget(sectionTitle("Parameters"));

    auto currentValue = [&](const ParamDesc &d) -> float {
        const QJsonValue v = def.params.value(d.id);
        return v.isDouble() ? float(v.toDouble()) : d.def;
    };

    if (isEq) {
        m_eqPreamp = currentValue(info->params[0]);
        for (int i = 1; i < info->params.size(); ++i)
            m_eqGains.append(currentValue(info->params[i]));
        if (m_eq) m_eq->setEq(m_eqPreamp, m_eqGains);
    }

    for (int i = 0; info && i < info->params.size(); ++i) {
        const ParamDesc d = info->params[i];
        const float val = currentValue(d);
        auto *ctrl = new ParamControl(d, val,
            [this, key = def.key, d, isEq, i](float v) {
                if (isEq) {
                    if (i == 0) m_eqPreamp = v;
                    else if (i - 1 < m_eqGains.size()) m_eqGains[i - 1] = v;
                    if (m_eq) m_eq->setEq(m_eqPreamp, m_eqGains);
                }
                m_session->setParam(key, d.id, v);
            },
            [this] { m_session->beginEdit(); },
            [this] { m_session->commitEdit(); });
        m_layout->addWidget(ctrl);
    }

    m_layout->addStretch(1);

    QVector<QPair<QString, std::function<void()>>> buttons;
    buttons.append({"Duplicate", [this, def] {
        const QPointF p = def.pos + QPointF(42, 42);
        m_session->duplicateNode(def.key, p);
    }});
    if (info) {
        buttons.append({"Reset", [this, def, info] {
            m_session->pushUndo();
            for (const auto &p : info->params)
                m_session->setParam(def.key, p.id, p.def);
        }});
    }
    buttons.append({"Delete", [this, key = def.key] {
        m_session->removeNode(key);
        clearSelection();
    }});
    m_layout->addWidget(makeButtonRow(buttons));
}

void Inspector::buildVirtual(const GraphNodeDef &def)
{
    const auto &t = Theme::instance().c();
    const bool isSource = def.kind == "source";

    auto *chipRow = new QHBoxLayout();
    chipRow->setSpacing(8);
    auto *dot = new QLabel("●");
    dot->setStyleSheet(QString("color: %1; background: transparent; font-size: 11px;").arg(t.kindVirtual.name()));
    auto *kind = new QLabel(isSource ? "Virtual microphone" : "Virtual speakers");
    kind->setObjectName("Dim");
    chipRow->addWidget(dot);
    chipRow->addWidget(kind);
    chipRow->addStretch();
    m_layout->addLayout(chipRow);

    auto *nameEdit = new QLineEdit(def.title);
    nameEdit->setStyleSheet("font-size: 15px; font-weight: 700; padding: 6px 8px;");
    auto *descEdit = new QLineEdit(def.description);
    descEdit->setPlaceholderText("Description");
    auto applyInfo = [this, nameEdit, descEdit, key = def.key, oldTitle = def.title, oldDesc = def.description] {
        const QString nt = nameEdit->text().trimmed();
        const QString nd = descEdit->text().trimmed();
        if (nt.isEmpty() || (nt == oldTitle && nd == oldDesc)) {
            nameEdit->setText(oldTitle);
            return;
        }
        m_session->pushUndo();
        m_session->setVirtualInfo(key, nt, nd);
    };
    connect(nameEdit, &QLineEdit::editingFinished, this, applyInfo);
    connect(descEdit, &QLineEdit::editingFinished, this, applyInfo);
    m_layout->addWidget(nameEdit);
    m_layout->addWidget(descEdit);

    auto *note = new QLabel(isSource
        ? "Exposed to PipeWire as a virtual audio source. Pick it as your microphone in Discord, OBS or any other application."
        : "Exposed to PipeWire as a virtual audio sink. Applications can play audio into it, and its output ports can be routed anywhere.");
    note->setObjectName("Dim");
    note->setWordWrap(true);
    m_layout->addWidget(note);

    // channels
    auto *chanRow = new QHBoxLayout();
    auto *chanLabel = new QLabel("Channels");
    chanLabel->setObjectName("Dim");
    auto *chanCombo = new QComboBox();
    const QList<int> opts = {1, 2, 4, 6, 8};
    for (int v : opts) chanCombo->addItem(QString::number(v) + " channel" + (v > 1 ? "s" : ""), v);
    int idx = chanCombo->findData(def.channels);
    if (idx >= 0) chanCombo->setCurrentIndex(idx);
    connect(chanCombo, &QComboBox::currentIndexChanged, this, [this, chanCombo, key = def.key](int) {
        m_session->pushUndo();
        m_session->setChannels(key, chanCombo->currentData().toInt());
    });
    chanRow->addWidget(chanLabel);
    chanRow->addStretch();
    chanRow->addWidget(chanCombo);
    m_layout->addLayout(chanRow);

    m_layout->addStretch(1);

    QVector<QPair<QString, std::function<void()>>> buttons;
    buttons.append({"Duplicate", [this, def] {
        m_session->duplicateNode(def.key, def.pos + QPointF(42, 42));
    }});
    buttons.append({"Delete", [this, key = def.key] {
        m_session->removeNode(key);
        clearSelection();
    }});
    m_layout->addWidget(makeButtonRow(buttons));
}

void Inspector::buildExternal(const GraphNodeDef &def)
{
    const auto &t = Theme::instance().c();
    const ExternalLive *live = nullptr;
    auto it = m_session->externalLive().constFind(def.pwName);
    if (it != m_session->externalLive().constEnd()) live = &it.value();
    const bool online = live && live->online;
    const QColor kindCol = Theme::instance().kindColor("external", live ? live->info.mediaClass : QString());

    auto *chipRow = new QHBoxLayout();
    chipRow->setSpacing(8);
    auto *dot = new QLabel("●");
    dot->setStyleSheet(QString("color: %1; background: transparent; font-size: 11px;").arg(kindCol.name()));
    auto *kind = new QLabel(online ? (live->info.mediaClass.isEmpty() ? "PipeWire node" : live->info.mediaClass)
                                   : "Offline");
    kind->setObjectName("Dim");
    chipRow->addWidget(dot);
    chipRow->addWidget(kind);
    chipRow->addStretch();
    m_layout->addLayout(chipRow);

    auto *titleEdit = new QLineEdit(def.title);
    titleEdit->setStyleSheet("font-size: 15px; font-weight: 700; padding: 6px 8px;");
    connect(titleEdit, &QLineEdit::editingFinished, this, [this, titleEdit, key = def.key, old = def.title] {
        const QString nt = titleEdit->text().trimmed();
        if (nt.isEmpty() || nt == old) { titleEdit->setText(old); return; }
        m_session->pushUndo();
        m_session->setTitle(key, nt);
    });
    m_layout->addWidget(titleEdit);

    auto *card = new QWidget();
    card->setObjectName("Card");
    auto *cl = new QVBoxLayout(card);
    cl->setContentsMargins(12, 10, 12, 10);
    cl->setSpacing(5);
    auto addInfo = [&](const QString &label, const QString &value) {
        if (value.isEmpty()) return;
        auto *row = new QHBoxLayout();
        auto *l = new QLabel(label);
        l->setObjectName("Faint");
        l->setFixedWidth(78);
        auto *v = new QLabel(value);
        v->setWordWrap(true);
        v->setStyleSheet("font-size: 12px; background: transparent;");
        v->setTextInteractionFlags(Qt::TextSelectableByMouse);
        row->addWidget(l, 0, Qt::AlignTop);
        row->addWidget(v, 1);
        cl->addLayout(row);
    };
    if (live) {
        addInfo("Node", live->info.name);
        addInfo("Type", live->info.mediaClass);
        addInfo("App", live->info.appName);
        addInfo("State", online ? "Connected" : "Offline");
        QStringList ins, outs;
        for (const auto &p : live->inPorts) ins << p.label;
        for (const auto &p : live->outPorts) outs << p.label;
        addInfo("Inputs", ins.join(", "));
        addInfo("Outputs", outs.join(", "));
    } else {
        addInfo("Node", def.pwName);
        addInfo("State", "Offline");
    }
    m_layout->addWidget(card);

    auto *hint = new QLabel("This is a real PipeWire node. Its ports appear on the canvas and can be routed freely. "
                            "Connections are created as native PipeWire links.");
    hint->setObjectName("Dim");
    hint->setWordWrap(true);
    m_layout->addWidget(hint);
    m_layout->addStretch(1);

    QVector<QPair<QString, std::function<void()>>> buttons;
    buttons.append({"Disconnect all", [this, key = def.key, live] {
        if (!live) return;
        for (const auto &p : live->inPorts) m_session->removeEdgesForPort(key, p.name);
        for (const auto &p : live->outPorts) m_session->removeEdgesForPort(key, p.name);
    }});
    buttons.append({"Remove from canvas", [this, key = def.key] {
        m_session->removeNode(key);
        clearSelection();
    }});
    m_layout->addWidget(makeButtonRow(buttons));
}

void Inspector::buildLink(uint32_t linkId)
{
    const LiveEdge *le = nullptr;
    for (const auto &e : m_session->liveEdges())
        if (e.linkId == linkId) { le = &e; break; }
    if (!le) {
        clearSelection();
        return;
    }
    auto titleOf = [this](const QString &key) {
        const auto *d = m_session->nodeDef(key);
        return d ? d->title : key;
    };
    auto *card = new QWidget();
    card->setObjectName("Card");
    auto *l = new QVBoxLayout(card);
    l->setContentsMargins(12, 12, 12, 12);
    l->setSpacing(6);
    auto *h = new QLabel("CONNECTION");
    h->setObjectName("SectionTitle");
    l->addWidget(h);
    auto *from = new QLabel(titleOf(le->fromKey));
    from->setStyleSheet("font-weight: 600; background: transparent;");
    auto *fp = new QLabel("output · " + le->fromPort);
    fp->setObjectName("Faint");
    auto *arrow = new QLabel("↓");
    arrow->setObjectName("Dim");
    auto *to = new QLabel(titleOf(le->toKey));
    to->setStyleSheet("font-weight: 600; background: transparent;");
    auto *tp = new QLabel("input · " + le->toPort);
    tp->setObjectName("Faint");
    l->addWidget(from);
    l->addWidget(fp);
    l->addWidget(arrow);
    l->addWidget(to);
    l->addWidget(tp);
    m_layout->addWidget(card);
    m_layout->addStretch(1);

    QVector<QPair<QString, std::function<void()>>> buttons;
    buttons.append({"Delete connection", [this, linkId] {
        m_session->removeEdgeByLink(linkId);
        clearSelection();
    }});
    m_layout->addWidget(makeButtonRow(buttons));
}

void Inspector::tick()
{
    if (!isVisible()) return;
    if (m_nodeKey.isEmpty()) return;
    const auto *def = m_session->nodeDef(m_nodeKey);
    if (!def || def->kind == "external") return;
    if (!m_outMeter && !m_spectrum && !m_inMeter) return;
    const MeterData md = m_session->engine()->meter(def->uuid);
    if (!md.valid) return;
    if (m_outMeter) m_outMeter->setLevels(md.rmsOut, md.peakOut, md.clip);
    if (m_inMeter) {
        float inRms[2] = {md.peakIn[0] * 0.7f, md.peakIn[1] * 0.7f};
        m_inMeter->setLevels(inRms, md.peakIn, false);
    }
    if (m_spectrum) m_spectrum->setBands(md.spectrum, 64);
}
