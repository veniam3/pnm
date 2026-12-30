#include "Sidebar.h"
#include "model/Presets.h"
#include "Theme.h"

#include <QDir>
#include <QFileInfo>
#include <QHBoxLayout>
#include <QLabel>
#include <QEnterEvent>
#include <QMouseEvent>
#include <QPainter>
#include <QPushButton>
#include <QScrollArea>
#include <QStandardPaths>
#include <QVBoxLayout>
#include <algorithm>
#include <functional>

namespace {

class ClickableRow : public QWidget {
public:
    ClickableRow(const QString &title, const QString &subtitle, const QString &trailing,
                 bool highlighted, const QColor &dotColor, std::function<void()> onClick, QWidget *parent = nullptr)
        : QWidget(parent), m_onClick(std::move(onClick)), m_highlighted(highlighted)
    {
        setCursor(Qt::PointingHandCursor);
        setAttribute(Qt::WA_Hover, true);
        auto *l = new QHBoxLayout(this);
        l->setContentsMargins(10, 7, 8, 7);
        l->setSpacing(8);

        auto *dot = new QLabel("●");
        dot->setStyleSheet(QString("color: %1; font-size: 9px; background: transparent;").arg(dotColor.name()));
        dot->setFixedWidth(12);
        l->addWidget(dot, 0, Qt::AlignTop);

        auto *textCol = new QVBoxLayout();
        textCol->setSpacing(1);
        textCol->setContentsMargins(0, 0, 0, 0);
        auto *t = new QLabel(title);
        t->setStyleSheet("font-weight: 600; background: transparent;");
        t->setWordWrap(false);
        t->setSizePolicy(QSizePolicy::Ignored, QSizePolicy::Preferred);
        auto *s = new QLabel(subtitle);
        s->setObjectName("Faint");
        s->setWordWrap(false);
        s->setSizePolicy(QSizePolicy::Ignored, QSizePolicy::Preferred);
        if (!subtitle.isEmpty()) textCol->addWidget(t);
        if (subtitle.isEmpty()) {
            textCol->addWidget(t);
        } else {
            textCol->addWidget(s);
        }
        l->addLayout(textCol, 1);

        if (!trailing.isEmpty()) {
            auto *tr = new QLabel(trailing);
            tr->setObjectName("Faint");
            if (highlighted)
                tr->setStyleSheet(QString("color: %1; font-size: 11px; background: transparent;").arg(Theme::instance().c().accent.name()));
            l->addWidget(tr, 0, Qt::AlignVCenter);
        }
        m_titleLabel = t;
        m_subLabel = s;
        m_fullTitle = title;
        m_fullSubtitle = subtitle;
    }

protected:
    void resizeEvent(QResizeEvent *e) override
    {
        QWidget::resizeEvent(e);
        const int avail = std::max(40, width() - 58);
        m_titleLabel->setText(m_titleLabel->fontMetrics().elidedText(m_fullTitle, Qt::ElideRight, avail));
        if (!m_fullSubtitle.isEmpty())
            m_subLabel->setText(m_subLabel->fontMetrics().elidedText(m_fullSubtitle, Qt::ElideRight, avail));
    }
    void paintEvent(QPaintEvent *) override
    {
        QPainter p(this);
        p.setRenderHint(QPainter::Antialiasing);
        const auto &t = Theme::instance().c();
        if (m_hover) {
            p.setPen(Qt::NoPen);
            p.setBrush(t.controlBg);
            p.drawRoundedRect(rect().adjusted(2, 1, -2, -1), 8, 8);
        } else if (m_highlighted) {
            p.setPen(Qt::NoPen);
            QColor c = t.accent;
            c.setAlpha(t.dark ? 22 : 18);
            p.setBrush(c);
            p.drawRoundedRect(rect().adjusted(2, 1, -2, -1), 8, 8);
        }
    }
    void enterEvent(QEnterEvent *) override { m_hover = true; update(); }
    void leaveEvent(QEvent *) override { m_hover = false; update(); }
    void mouseReleaseEvent(QMouseEvent *e) override
    {
        if (e->button() == Qt::LeftButton && rect().contains(e->position().toPoint())) {
            if (m_onClick) m_onClick();
        }
    }

private:
    std::function<void()> m_onClick;
    bool m_highlighted = false;
    bool m_hover = false;
    QLabel *m_titleLabel = nullptr;
    QLabel *m_subLabel = nullptr;
    QString m_fullTitle;
    QString m_fullSubtitle;
};

QString graphsDir()
{
    return QStandardPaths::writableLocation(QStandardPaths::AppConfigLocation) + "/graphs";
}

QString mediaSubtitle(const PwNodeInfo &n)
{
    if (n.mediaClass == "Audio/Sink") return "Audio output";
    if (n.mediaClass == "Audio/Source") return "Audio input";
    if (n.mediaClass == "Stream/Output/Audio") return "Playback";
    if (n.mediaClass == "Stream/Input/Audio") return "Recording";
    if (n.mediaClass == "Audio/Duplex") return "Duplex";
    return n.mediaClass;
}

} // namespace

Sidebar::Sidebar(GraphSession *session, QWidget *parent)
    : QWidget(parent), m_session(session)
{
    setObjectName("SidePanel");
    setMinimumWidth(220);
    setMaximumWidth(480);

    auto *outer = new QVBoxLayout(this);
    outer->setContentsMargins(0, 0, 0, 0);
    outer->setSpacing(0);

    auto *heading = new QWidget(this);
    auto *hl = new QHBoxLayout(heading);
    hl->setContentsMargins(16, 14, 12, 10);
    auto *title = new QLabel("Library");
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
    m_layout->setContentsMargins(6, 0, 6, 16);
    m_layout->setSpacing(1);
    m_scroll->setWidget(m_content);
    outer->addWidget(m_scroll, 1);

    m_refreshTimer.setSingleShot(true);
    m_refreshTimer.setInterval(250);
    connect(&m_refreshTimer, &QTimer::timeout, this, [this] { refresh(false); });

    connect(m_session, &GraphSession::structureChanged, this, [this] { refresh(false); });
    connect(m_session->engine(), &Engine::graphChanged, this, [this] {
        if (!m_refreshTimer.isActive()) m_refreshTimer.start();
    });
    connect(&Theme::instance(), &Theme::changed, this, [this] { refresh(true); });

    refresh(true);
}

QString Sidebar::signature() const
{
    QStringList sig;
    const auto ext = m_session->externalLive();
    for (auto it = ext.constBegin(); it != ext.constEnd(); ++it)
        sig << it.key() + "|" + it.value().info.mediaClass + "|" + it.value().info.description + "|" + it.value().info.appName;
    for (auto it = m_session->nodeDefs().constBegin(); it != m_session->nodeDefs().constEnd(); ++it)
        sig << it.key() + "|" + it.value().title;
    QDir d(graphsDir());
    const auto files = d.entryList({"*.json"}, QDir::Files, QDir::Name);
    for (const auto &f : files) sig << "g:" + f;
    return sig.join('\n');
}

void Sidebar::addSectionHeader(QVBoxLayout *layout, const QString &title)
{
    auto *w = new QWidget();
    auto *l = new QHBoxLayout(w);
    l->setContentsMargins(12, 14, 8, 5);
    auto *label = new QLabel(title.toUpper());
    label->setObjectName("SectionTitle");
    l->addWidget(label);
    l->addStretch();
    layout->addWidget(w);
}

void Sidebar::addEmptyNote(QVBoxLayout *layout, const QString &text)
{
    auto *l = new QLabel(text);
    l->setObjectName("Faint");
    l->setWordWrap(true);
    l->setContentsMargins(14, 2, 12, 6);
    layout->addWidget(l);
}

QWidget *Sidebar::makeRow(const QString &title, const QString &subtitle, const QString &trailing,
                          bool highlighted, const QString &accentColor, const QString &tooltip, std::function<void()> onClick)
{
    auto *row = new ClickableRow(title, subtitle, trailing, highlighted,
                                 QColor(accentColor), std::move(onClick));
    row->setSizePolicy(QSizePolicy::Expanding, QSizePolicy::Fixed);
    if (!tooltip.isEmpty()) row->setToolTip(tooltip);
    return row;
}

QWidget *Sidebar::makeActionRow(const QString &text, std::function<void()> onClick)
{
    auto *row = new ClickableRow(text, QString(), QString(), false,
                                 Theme::instance().c().accent, std::move(onClick));
    return row;
}

void Sidebar::refresh(bool force)
{
    const QString sig = signature();
    if (!force && sig == m_lastSignature) return;
    m_lastSignature = sig;

    // clear layout
    while (QLayoutItem *item = m_layout->takeAt(0)) {
        if (item->widget()) item->widget()->deleteLater();
        delete item;
    }

    const auto &t = Theme::instance().c();
    auto pinned = [this](const QString &pwName) {
        return m_session->nodeDefs().contains(GraphSession::externalKey(pwName));
    };

    // ---------------- Audio devices ----------------
    addSectionHeader(m_layout, "Audio devices");
    {
        const auto ext = m_session->externalLive();
        QList<PwNodeInfo> devices;
        for (auto it = ext.constBegin(); it != ext.constEnd(); ++it) {
            const auto &n = it.value().info;
            if (n.mediaClass == "Audio/Sink" || n.mediaClass == "Audio/Source" || n.mediaClass == "Audio/Duplex")
                devices.append(n);
        }
        std::sort(devices.begin(), devices.end(), [](const PwNodeInfo &a, const PwNodeInfo &b) {
            const int pa = a.mediaClass == "Audio/Sink" ? 0 : 1;
            const int pb = b.mediaClass == "Audio/Sink" ? 0 : 1;
            if (pa != pb) return pa < pb;
            return a.description.toLower() < b.description.toLower();
        });
        if (devices.isEmpty()) {
            addEmptyNote(m_layout, "No audio devices found.");
        } else {
            for (const auto &n : devices) {
                const QString key = GraphSession::externalKey(n.name);
                const bool on = pinned(n.name);
                const QString title = !n.description.isEmpty() ? n.description
                                                               : (!n.nick.isEmpty() ? n.nick : n.name);
                const QColor col = Theme::instance().kindColor("external", n.mediaClass);
                auto *row = makeRow(title, mediaSubtitle(n), on ? "On canvas" : "+", on, col.name(), n.name,
                                    [this, key, n] {
                                        if (m_session->nodeDefs().contains(key))
                                            emit focusNode(key);
                                        else
                                            emit pinExternal(n.name);
                                    });
                m_layout->addWidget(row);
            }
        }
    }

    // ---------------- Applications ----------------
    addSectionHeader(m_layout, "Applications");
    {
        const auto ext = m_session->externalLive();
        QList<PwNodeInfo> apps;
        for (auto it = ext.constBegin(); it != ext.constEnd(); ++it) {
            const auto &n = it.value().info;
            if (n.mediaClass == "Stream/Output/Audio" || n.mediaClass == "Stream/Input/Audio")
                apps.append(n);
        }
        if (apps.isEmpty()) {
            addEmptyNote(m_layout, "No applications are playing or recording audio.");
        } else {
            for (const auto &n : apps) {
                const QString key = GraphSession::externalKey(n.name);
                const bool on = pinned(n.name);
                const QString title = !n.appName.isEmpty() ? n.appName
                                                           : (!n.description.isEmpty() ? n.description : n.name);
                const QString sub = mediaSubtitle(n) + (!n.description.isEmpty() && !n.appName.isEmpty()
                                                            ? " · " + n.description : QString());
                const QColor col = Theme::instance().kindColor("external", n.mediaClass);
                auto *row = makeRow(title, sub, on ? "On canvas" : "+", on, col.name(), n.name,
                                    [this, key, n] {
                                        if (m_session->nodeDefs().contains(key))
                                            emit focusNode(key);
                                        else
                                            emit pinExternal(n.name);
                                    });
                m_layout->addWidget(row);
            }
        }
    }

    // ---------------- Virtual devices ----------------
    addSectionHeader(m_layout, "Virtual devices");
    {
        bool any = false;
        for (const auto &def : m_session->nodeDefs()) {
            if (def.kind != "sink" && def.kind != "source") continue;
            any = true;
            const QString sub = def.kind == "source" ? "Virtual microphone" : "Virtual speakers";
            auto *row = makeRow(def.title, sub, "Show", false, t.kindVirtual.name(), def.description,
                                [this, key = def.key] { emit focusNode(key); });
            m_layout->addWidget(row);
        }
        if (!any)
            addEmptyNote(m_layout, "Virtual microphones and speakers you create will appear here.");
        auto *newRow = makeActionRow("+  New virtual device…", [this] { emit createVirtualRequested(); });
        m_layout->addWidget(newRow);
    }

    // ---------------- Saved graphs ----------------
    addSectionHeader(m_layout, "Saved graphs");
    {
        QDir d(graphsDir());
        const auto files = d.entryList({"*.json"}, QDir::Files, QDir::Name);
        if (files.isEmpty()) {
            addEmptyNote(m_layout, "Save your graph from the toolbar to reuse it later.");
        } else {
            for (const auto &f : files) {
                const QString name = QFileInfo(f).completeBaseName();
                const QString path = d.filePath(f);
                auto *holder = new QWidget();
                auto *hl = new QHBoxLayout(holder);
                hl->setContentsMargins(0, 0, 0, 0);
                hl->setSpacing(0);
                auto *row = makeRow(name, "Saved graph", "", m_session->graphName() == name,
                                    t.kindProcessor.name(), path, [this, name] { emit graphChosen(name); });
                hl->addWidget(row, 1);
                auto *btn = new QPushButton("×");
                btn->setObjectName("IconButton");
                btn->setFixedSize(26, 26);
                btn->setToolTip("Delete saved graph");
                connect(btn, &QPushButton::clicked, this, [this, name] { emit graphDeleteRequested(name); });
                hl->addWidget(btn, 0, Qt::AlignVCenter);
                m_layout->addWidget(holder);
            }
        }
    }

    // ---------------- Presets ----------------
    addSectionHeader(m_layout, "Presets");
    {
        for (const auto &p : builtinPresets()) {
            auto *row = makeRow(p.name, p.description, "", false, t.accent.name(), p.description,
                                [this, name = p.name] { emit presetChosen(name); });
            m_layout->addWidget(row);
        }
    }

    m_layout->addStretch(1);
}
