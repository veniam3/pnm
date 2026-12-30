#include "MainWindow.h"
#include "Inspector.h"
#include "NodeCanvas.h"
#include "Sidebar.h"
#include "Theme.h"
#include "Widgets.h"
#include "core/ProcessorFactory.h"

#include <QApplication>
#include <QCloseEvent>
#include <QComboBox>
#include <QDialog>
#include <QDialogButtonBox>
#include <QDir>
#include <QFile>
#include <QFormLayout>
#include <QFrame>
#include <QIcon>
#include <QInputDialog>
#include <QJsonDocument>
#include <QLabel>
#include <QLineEdit>
#include <QMenu>
#include <QMessageBox>
#include <QPushButton>
#include <QShortcut>
#include <QSplitter>
#include <QStandardPaths>
#include <QToolButton>
#include <QVBoxLayout>
#include <QHBoxLayout>
#include <algorithm>
#include <cmath>
#include <functional>

MainWindow::MainWindow(GraphSession *session, QWidget *parent)
    : QMainWindow(parent), m_session(session)
{
    setWindowTitle("PNM — PipeWire Node Mixer");
    resize(1460, 900);
    setMinimumSize(1040, 660);

    buildUi();
    applyTheme();

    connect(&Theme::instance(), &Theme::changed, this, [this] {
        applyTheme();
        update();
    });

    connect(m_session, &GraphSession::undoStateChanged, this, &MainWindow::updateUndoButtons);
    connect(m_session, &GraphSession::viewChanged, this, &MainWindow::updateZoomLabel);
    connect(m_session, &GraphSession::changed, this, [this] {
        updateBottomInfo();
        if (!m_loading && !m_saveTimer.isActive()) m_saveTimer.start();
    });
    connect(m_session, &GraphSession::structureChanged, this, [this] {
        if (!m_loading && !m_saveTimer.isActive()) m_saveTimer.start();
    });

    Engine *engine = m_session->engine();
    connect(engine, &Engine::statusChanged, this, [this](bool up, const QString &msg) {
        m_statusPill->setStatus(up, up ? "PipeWire connected" : "PipeWire offline");
        updateBottomInfo();
        if (!up) showTemporaryMessage(msg.isEmpty() ? "Lost connection to PipeWire — reconnecting…" : msg);
    });
    connect(engine, &Engine::graphChanged, this, [this] { updateBottomInfo(); });

    m_saveTimer.setSingleShot(true);
    m_saveTimer.setInterval(1200);
    connect(&m_saveTimer, &QTimer::timeout, this, &MainWindow::saveSession);
    m_messageTimer.setSingleShot(true);
    m_messageTimer.setInterval(3500);
    connect(&m_messageTimer, &QTimer::timeout, this, [this] {
        if (m_bottomHint) m_bottomHint->setText("Wheel: zoom  ·  Drag empty space: pan  ·  Delete: remove  ·  Ctrl+Z: undo");
    });

    // Load last session
    const QString sessionFile = configDir() + "/session.json";
    QFile f(sessionFile);
    if (f.open(QIODevice::ReadOnly)) {
        const QJsonDocument doc = QJsonDocument::fromJson(f.readAll());
        if (doc.isObject()) {
            m_loading = true;
            m_session->applySnapshot(doc.object(), true);
            m_loading = false;
            m_session->setGraphName(doc.object().value("name").toString("Untitled"));
        }
    }
    updateUndoButtons();
    updateZoomLabel();
    updateBottomInfo();
    m_statusPill->setStatus(engine->isConnected(), engine->isConnected() ? "PipeWire connected" : "PipeWire offline");
}

MainWindow::~MainWindow() = default;

void MainWindow::demoApplyPreset(const QString &name)
{
    m_session->applyPreset(name);
    m_session->setGraphName(name);
    m_canvas->fitView();
    for (const auto &def : m_session->nodeDefs()) {
        if (def.kind == "processor" && def.type == "equalizer") {
            m_canvas->selectNode(def.key);
            break;
        }
    }
    showTemporaryMessage("Preset applied: " + name + "  (use undo to revert)");
    refreshGraphs();
}

QString MainWindow::configDir() const
{
    const QString dir = QStandardPaths::writableLocation(QStandardPaths::AppConfigLocation);
    QDir().mkpath(dir);
    return dir;
}

QString MainWindow::graphsDir() const
{
    const QString dir = configDir() + "/graphs";
    QDir().mkpath(dir);
    return dir;
}

void MainWindow::buildUi()
{
    auto *central = new QWidget(this);
    auto *root = new QVBoxLayout(central);
    root->setContentsMargins(0, 0, 0, 0);
    root->setSpacing(0);
    root->addWidget(buildTopBar());

    auto *splitter = new QSplitter(Qt::Horizontal);
    splitter->setObjectName("MainSplitter");
    splitter->setChildrenCollapsible(false);
    splitter->setHandleWidth(5);
    m_sidebar = new Sidebar(m_session, this);
    m_canvas = new NodeCanvas(m_session, this);
    m_inspector = new Inspector(m_session, this);
    splitter->addWidget(m_sidebar);
    splitter->addWidget(m_canvas);
    splitter->addWidget(m_inspector);
    splitter->setStretchFactor(0, 0);
    splitter->setStretchFactor(1, 1);
    splitter->setStretchFactor(2, 0);
    splitter->setSizes({260, 860, 340});
    root->addWidget(splitter, 1);
    root->addWidget(buildBottomBar());

    setCentralWidget(central);

    connect(m_canvas, &NodeCanvas::nodeSelected, m_inspector, &Inspector::selectNode);
    connect(m_canvas, &NodeCanvas::linkSelected, m_inspector, &Inspector::selectLink);
    connect(m_canvas, &NodeCanvas::selectionCleared, m_inspector, &Inspector::clearSelection);
    connect(m_canvas, &NodeCanvas::requestAddProcessorAt, this, &MainWindow::addProcessorAt);
    connect(m_canvas, &NodeCanvas::requestCreateVirtual, this, &MainWindow::showCreateVirtualDialog);
    connect(m_canvas, &NodeCanvas::statusMessage, this, &MainWindow::showTemporaryMessage);

    connect(m_sidebar, &Sidebar::pinExternal, this, &MainWindow::addExternalAtCenter);
    connect(m_sidebar, &Sidebar::focusNode, this, [this](const QString &key) {
        m_canvas->selectNode(key);
        if (const auto *def = m_session->nodeDef(key)) {
            // gently bring node into view if it is off-screen
            const double zoom = m_session->zoom();
            const QPointF screen = def->pos * zoom + m_session->pan();
            if (screen.x() < 0 || screen.y() < 0 || screen.x() > m_canvas->width() || screen.y() > m_canvas->height()) {
                const QPointF center = def->pos + QPointF(108, 90);
                m_session->setViewport(zoom, QPointF(m_canvas->width() / 2.0, m_canvas->height() / 2.0) - center * zoom);
            }
        }
    });
    connect(m_sidebar, &Sidebar::createVirtualRequested, this, [this] {
        showCreateVirtualDialog(m_canvas->viewCenterWorld() - QPointF(108, 80));
    });
    connect(m_sidebar, &Sidebar::presetChosen, this, [this](const QString &name) { demoApplyPreset(name); });
    connect(m_sidebar, &Sidebar::graphChosen, this, &MainWindow::loadGraphByName);
    connect(m_sidebar, &Sidebar::graphDeleteRequested, this, &MainWindow::deleteGraphByName);

    // shortcuts
    auto addShortcut = [this](const QKeySequence &seq, std::function<void()> fn) {
        auto *sc = new QShortcut(seq, this);
        sc->setContext(Qt::WindowShortcut);
        connect(sc, &QShortcut::activated, this, fn);
    };
    addShortcut(QKeySequence::Undo, [this] {
        if (qobject_cast<QLineEdit *>(QApplication::focusWidget())) return;
        m_session->undo();
    });
    addShortcut(QKeySequence::Redo, [this] { m_session->redo(); });
    addShortcut(QKeySequence("Ctrl+Y"), [this] { m_session->redo(); });
    addShortcut(QKeySequence::Save, [this] { saveGraph(false); });
    addShortcut(QKeySequence("Ctrl+0"), [this] { m_canvas->fitView(); });
    addShortcut(QKeySequence("Ctrl+="), [this] { m_canvas->zoomBy(1.15); });
    addShortcut(QKeySequence("Ctrl+-"), [this] { m_canvas->zoomBy(1.0 / 1.15); });
    addShortcut(QKeySequence("Ctrl+D"), [this] {
        if (m_canvas->selectedNode().isEmpty()) return;
        if (const auto *def = m_session->nodeDef(m_canvas->selectedNode()))
            m_canvas->selectNode(m_session->duplicateNode(def->key, def->pos + QPointF(42, 42)));
    });
}

QWidget *MainWindow::buildTopBar()
{
    auto *bar = new QWidget(this);
    bar->setObjectName("TopBar");
    bar->setFixedHeight(56);
    auto *l = new QHBoxLayout(bar);
    l->setContentsMargins(14, 8, 14, 8);
    l->setSpacing(4);

    auto *logo = new QLabel("◈");
    logo->setStyleSheet(QString("color: %1; font-size: 19px; background: transparent; margin-right: 2px;")
                            .arg(Theme::instance().c().accent.name()));
    auto *appTitle = new QLabel("PNM");
    appTitle->setObjectName("AppTitle");
    appTitle->setToolTip("PipeWire Node Mixer");
    l->addWidget(logo);
    l->addWidget(appTitle);
    l->addSpacing(10);

    auto makeSep = [&] {
        auto *sep = new QFrame();
        sep->setFrameShape(QFrame::VLine);
        sep->setStyleSheet(QString("color: %1; background: %1; max-width: 1px; margin: 6px 6px;")
                               .arg(Theme::instance().c().border.name()));
        sep->setFixedWidth(1);
        l->addWidget(sep);
    };
    makeSep();

    // Add node
    m_addNodeBtn = new QToolButton();
    m_addNodeBtn->setObjectName("GhostButton");
    m_addNodeBtn->setText("+  Add node");
    if (const QIcon ic = QIcon::fromTheme("list-add"); !ic.isNull()) {
        m_addNodeBtn->setIcon(ic);
        m_addNodeBtn->setToolButtonStyle(Qt::ToolButtonTextBesideIcon);
    }
    m_addNodeBtn->setPopupMode(QToolButton::InstantPopup);
    auto *addNodeMenu = new QMenu(m_addNodeBtn);
    m_addNodeBtn->setMenu(addNodeMenu);
    connect(addNodeMenu, &QMenu::aboutToShow, this, [this, addNodeMenu] {
        addNodeMenu->clear();
        QHash<QString, QMenu *> cats;
        const QStringList order = {"Dynamics", "Tone", "Level", "Time & Space"};
        for (const auto &cat : order)
            cats.insert(cat, addNodeMenu->addMenu(cat));
        for (const auto &info : ProcessorFactory::infos()) {
            QMenu *m = cats.value(info.category);
            if (!m) m = addNodeMenu->addMenu(info.category);
            auto *act = m->addAction(info.name);
            const QString type = info.type;
            connect(act, &QAction::triggered, this, [this, type] { addProcessorAtCenter(type); });
        }
    });
    l->addWidget(m_addNodeBtn);

    // Add device
    m_addDeviceBtn = new QToolButton();
    m_addDeviceBtn->setObjectName("GhostButton");
    m_addDeviceBtn->setText("+  Add device");
    if (const QIcon ic = QIcon::fromTheme("audio-x-generic"); !ic.isNull()) {
        m_addDeviceBtn->setIcon(ic);
        m_addDeviceBtn->setToolButtonStyle(Qt::ToolButtonTextBesideIcon);
    }
    m_addDeviceBtn->setPopupMode(QToolButton::InstantPopup);
    auto *addDeviceMenu = new QMenu(m_addDeviceBtn);
    m_addDeviceBtn->setMenu(addDeviceMenu);
    connect(addDeviceMenu, &QMenu::aboutToShow, this, [this, addDeviceMenu] {
        addDeviceMenu->clear();
        QList<PwNodeInfo> all = m_session->engine()->nodes();
        std::sort(all.begin(), all.end(), [](const PwNodeInfo &a, const PwNodeInfo &b) {
            return a.mediaClass + a.description < b.mediaClass + b.description;
        });
        int added = 0;
        for (const auto &n : all) {
            if (n.name.startsWith("pnm_dsp_") || n.name.startsWith("pnm_sink_") || n.name.startsWith("pnm_source_"))
                continue;
            const bool audio = n.mediaClass.startsWith("Audio/") ||
                               (n.mediaClass.startsWith("Stream/") && n.mediaClass.contains("Audio"));
            if (!audio) continue;
            QString label = !n.description.isEmpty() ? n.description
                                                     : (!n.nick.isEmpty() ? n.nick : n.name);
            if (!n.appName.isEmpty() && n.appName != label) label = n.appName + " — " + label;
            auto *act = addDeviceMenu->addAction(label);
            const QString name = n.name;
            connect(act, &QAction::triggered, this, [this, name] { addExternalAtCenter(name); });
            ++added;
        }
        if (added == 0) {
            auto *none = addDeviceMenu->addAction("No PipeWire audio nodes available");
            none->setEnabled(false);
        }
    });
    l->addWidget(m_addDeviceBtn);

    auto *virtBtn = new QPushButton("Virtual device");
    virtBtn->setObjectName("PrimaryButton");
    if (const QIcon ic = QIcon::fromTheme("audio-input-microphone"); !ic.isNull())
        virtBtn->setIcon(ic);
    connect(virtBtn, &QPushButton::clicked, this, [this] {
        showCreateVirtualDialog(m_canvas->viewCenterWorld() - QPointF(108, 80));
    });
    l->addWidget(virtBtn);

    auto *saveBtn = new QPushButton("Save graph");
    saveBtn->setObjectName("GhostButton");
    if (const QIcon ic = QIcon::fromTheme("document-save"); !ic.isNull())
        saveBtn->setIcon(ic);
    connect(saveBtn, &QPushButton::clicked, this, [this] { saveGraph(false); });
    l->addWidget(saveBtn);

    makeSep();

    m_undoBtn = new QToolButton();
    m_undoBtn->setObjectName("IconButton");
    m_undoBtn->setText("↶");
    m_undoBtn->setToolTip("Undo (Ctrl+Z)");
    if (const QIcon ic = QIcon::fromTheme("edit-undo"); !ic.isNull()) {
        m_undoBtn->setIcon(ic);
        m_undoBtn->setText(QString());
    }
    connect(m_undoBtn, &QToolButton::clicked, this, [this] { m_session->undo(); });
    l->addWidget(m_undoBtn);

    m_redoBtn = new QToolButton();
    m_redoBtn->setObjectName("IconButton");
    m_redoBtn->setText("↷");
    m_redoBtn->setToolTip("Redo (Ctrl+Shift+Z)");
    if (const QIcon ic = QIcon::fromTheme("edit-redo"); !ic.isNull()) {
        m_redoBtn->setIcon(ic);
        m_redoBtn->setText(QString());
    }
    connect(m_redoBtn, &QToolButton::clicked, this, [this] { m_session->redo(); });
    l->addWidget(m_redoBtn);

    l->addStretch(1);

    m_statusPill = new StatusPill();
    l->addWidget(m_statusPill);
    l->addSpacing(8);
    makeSep();

    auto *zoomOut = new QToolButton();
    zoomOut->setObjectName("IconButton");
    zoomOut->setText("−");
    zoomOut->setToolTip("Zoom out");
    if (const QIcon ic = QIcon::fromTheme("zoom-out"); !ic.isNull()) {
        zoomOut->setIcon(ic);
        zoomOut->setText(QString());
    }
    connect(zoomOut, &QToolButton::clicked, this, [this] { m_canvas->zoomBy(1.0 / 1.15); });
    l->addWidget(zoomOut);

    m_zoomLabel = new QLabel("100%");
    m_zoomLabel->setObjectName("Dim");
    m_zoomLabel->setAlignment(Qt::AlignCenter);
    m_zoomLabel->setFixedWidth(44);
    l->addWidget(m_zoomLabel);

    auto *zoomIn = new QToolButton();
    zoomIn->setObjectName("IconButton");
    zoomIn->setText("+");
    zoomIn->setToolTip("Zoom in");
    if (const QIcon ic = QIcon::fromTheme("zoom-in"); !ic.isNull()) {
        zoomIn->setIcon(ic);
        zoomIn->setText(QString());
    }
    connect(zoomIn, &QToolButton::clicked, this, [this] { m_canvas->zoomBy(1.15); });
    l->addWidget(zoomIn);

    auto *fitBtn = new QToolButton();
    fitBtn->setObjectName("GhostButton");
    fitBtn->setText("Fit");
    fitBtn->setToolTip("Fit graph to view (Ctrl+0)");
    if (const QIcon ic = QIcon::fromTheme("zoom-fit-best"); !ic.isNull()) {
        fitBtn->setIcon(ic);
        fitBtn->setToolButtonStyle(Qt::ToolButtonIconOnly);
    }
    connect(fitBtn, &QToolButton::clicked, this, [this] { m_canvas->fitView(); });
    l->addWidget(fitBtn);

    makeSep();

    m_themeBtn = new QToolButton();
    m_themeBtn->setObjectName("IconButton");
    m_themeBtn->setToolTip("Toggle light / dark theme");
    connect(m_themeBtn, &QToolButton::clicked, this, [this] {
        Theme::instance().setDark(!Theme::instance().dark());
    });
    l->addWidget(m_themeBtn);

    return bar;
}

QWidget *MainWindow::buildBottomBar()
{
    auto *bar = new QWidget(this);
    bar->setObjectName("BottomBar");
    bar->setFixedHeight(28);
    auto *l = new QHBoxLayout(bar);
    l->setContentsMargins(14, 0, 14, 0);
    m_bottomStatus = new QLabel("Connecting to PipeWire…");
    m_bottomStatus->setObjectName("Faint");
    m_bottomHint = new QLabel("Wheel: zoom  ·  Drag empty space: pan  ·  Delete: remove  ·  Ctrl+Z: undo");
    m_bottomHint->setObjectName("Faint");
    l->addWidget(m_bottomStatus);
    l->addStretch(1);
    l->addWidget(m_bottomHint);
    return bar;
}

void MainWindow::applyTheme()
{
    qApp->setStyleSheet(Theme::instance().styleSheet());
    if (m_themeBtn) {
        const QIcon ic = QIcon::fromTheme(Theme::instance().dark() ? "weather-clear" : "weather-clear-night");
        if (!ic.isNull()) {
            m_themeBtn->setIcon(ic);
            m_themeBtn->setText(QString());
        } else {
            m_themeBtn->setIcon(QIcon());
            m_themeBtn->setText(Theme::instance().dark() ? "☀" : "☾");
        }
    }
    if (m_canvas) m_canvas->update();
    update();
}

void MainWindow::updateUndoButtons()
{
    if (m_undoBtn) m_undoBtn->setEnabled(m_session->canUndo());
    if (m_redoBtn) m_redoBtn->setEnabled(m_session->canRedo());
}

void MainWindow::updateZoomLabel()
{
    if (m_zoomLabel)
        m_zoomLabel->setText(QString::number(qRound(m_session->zoom() * 100.0)) + "%");
}

void MainWindow::updateBottomInfo()
{
    if (!m_bottomStatus) return;
    const bool up = m_session->engine()->isConnected();
    const int ext = m_session->externalLive().size();
    int proc = 0, virt = 0;
    for (const auto &d : m_session->nodeDefs()) {
        if (d.kind == "processor") ++proc;
        else if (d.kind == "sink" || d.kind == "source") ++virt;
    }
    m_bottomStatus->setText(QString("%1  ·  %2 audio nodes discovered  ·  %3 effects  ·  %4 virtual devices")
                                .arg(up ? "PipeWire connected" : "PipeWire offline")
                                .arg(ext)
                                .arg(proc)
                                .arg(virt));
}

void MainWindow::showTemporaryMessage(const QString &msg)
{
    if (!m_bottomHint) return;
    m_bottomHint->setText(msg);
    m_messageTimer.start();
}

void MainWindow::addProcessorAt(const QString &type, const QPointF &worldPos)
{
    const QString key = m_session->addProcessor(type, worldPos);
    if (!key.isEmpty()) {
        m_canvas->selectNode(key);
        showTemporaryMessage("Added processor");
    }
}

void MainWindow::addProcessorAtCenter(const QString &type)
{
    const QPointF base = m_canvas->viewCenterWorld() - QPointF(108, 80);
    m_cascade = QPointF(std::fmod(m_cascade.x() + 30.0, 160.0), std::fmod(m_cascade.y() + 24.0, 120.0));
    addProcessorAt(type, base + m_cascade);
}

void MainWindow::addExternalAtCenter(const QString &pwName)
{
    const QString key = GraphSession::externalKey(pwName);
    if (!m_session->nodeDefs().contains(key)) {
        const QPointF base = m_canvas->viewCenterWorld() - QPointF(108, 80);
        m_cascade = QPointF(std::fmod(m_cascade.x() + 30.0, 160.0), std::fmod(m_cascade.y() + 24.0, 120.0));
        m_session->addExternal(pwName, base + m_cascade);
    }
    m_canvas->selectNode(key);
}

void MainWindow::showCreateVirtualDialog(const QPointF &worldPos)
{
    QDialog dlg(this);
    dlg.setWindowTitle("Create virtual device");
    dlg.setMinimumWidth(400);
    auto *layout = new QVBoxLayout(&dlg);
    layout->setContentsMargins(20, 18, 20, 16);
    layout->setSpacing(12);

    auto *heading = new QLabel("New virtual audio device");
    heading->setStyleSheet("font-size: 16px; font-weight: 700;");
    layout->addWidget(heading);
    auto *sub = new QLabel("The device appears as a real PipeWire source or sink and can be selected in other applications.");
    sub->setObjectName("Dim");
    sub->setWordWrap(true);
    layout->addWidget(sub);

    auto *form = new QFormLayout();
    form->setSpacing(10);
    auto *typeCombo = new QComboBox();
    typeCombo->addItem("Virtual microphone (source)", "source");
    typeCombo->addItem("Virtual speakers (sink)", "sink");
    auto *nameEdit = new QLineEdit("Virtual Microphone");
    auto *descEdit = new QLineEdit("Processed microphone");
    auto *chanCombo = new QComboBox();
    for (int ch : {1, 2, 4, 6, 8}) chanCombo->addItem(QString::number(ch) + " channel" + (ch > 1 ? "s" : ""), ch);
    chanCombo->setCurrentIndex(1);
    form->addRow("Type", typeCombo);
    form->addRow("Name", nameEdit);
    form->addRow("Description", descEdit);
    form->addRow("Channels", chanCombo);
    layout->addLayout(form);

    connect(typeCombo, &QComboBox::currentIndexChanged, this, [=](int) {
        const bool src = typeCombo->currentData().toString() == "source";
        const QString cur = nameEdit->text();
        if (cur == "Virtual Microphone" || cur == "Virtual Speakers")
            nameEdit->setText(src ? "Virtual Microphone" : "Virtual Speakers");
        const QString cd = descEdit->text();
        if (cd == "Processed microphone" || cd == "Processed speaker output")
            descEdit->setText(src ? "Processed microphone" : "Processed speaker output");
    });

    auto *buttons = new QDialogButtonBox(QDialogButtonBox::Cancel | QDialogButtonBox::Ok);
    buttons->button(QDialogButtonBox::Ok)->setText("Create device");
    buttons->button(QDialogButtonBox::Ok)->setObjectName("PrimaryButton");
    connect(buttons, &QDialogButtonBox::accepted, &dlg, &QDialog::accept);
    connect(buttons, &QDialogButtonBox::rejected, &dlg, &QDialog::reject);
    layout->addWidget(buttons);

    if (dlg.exec() != QDialog::Accepted) return;
    const QString kind = typeCombo->currentData().toString();
    QString title = nameEdit->text().trimmed();
    if (title.isEmpty()) title = kind == "source" ? "Virtual Microphone" : "Virtual Speakers";
    const QString desc = descEdit->text().trimmed();
    const int ch = chanCombo->currentData().toInt();
    const QString key = m_session->addVirtual(kind, title, desc, ch, worldPos);
    if (!key.isEmpty()) {
        m_canvas->selectNode(key);
        showTemporaryMessage(QString("Created %1 — select it in other applications as a %2")
                                 .arg(title, kind == "source" ? "microphone" : "speaker output"));
    }
}

void MainWindow::saveGraph(bool forceDialog)
{
    QString name = m_session->graphName();
    if (forceDialog || name.isEmpty() || name == "Untitled") {
        bool ok = false;
        name = QInputDialog::getText(this, "Save graph", "Graph name:",
                                     QLineEdit::Normal, name == "Untitled" ? "" : name, &ok).trimmed();
        if (!ok || name.isEmpty()) return;
    }
    QString safe = name;
    safe.replace('/', '_');
    safe.replace('\\', '_');
    const QString path = graphsDir() + "/" + safe + ".json";
    QFile f(path);
    if (!f.open(QIODevice::WriteOnly | QIODevice::Truncate)) {
        QMessageBox::warning(this, "Save failed", "Could not write " + path);
        return;
    }
    m_session->setGraphName(name);
    f.write(QJsonDocument(m_session->serializeGraph()).toJson(QJsonDocument::Indented));
    f.close();
    saveSession();
    refreshGraphs();
    showTemporaryMessage("Graph saved: " + name);
}

void MainWindow::refreshGraphs()
{
    if (m_sidebar) m_sidebar->refresh(true);
}

void MainWindow::loadGraphByName(const QString &name)
{
    const QString path = graphsDir() + "/" + name + ".json";
    QFile f(path);
    if (!f.open(QIODevice::ReadOnly)) return;
    const QJsonDocument doc = QJsonDocument::fromJson(f.readAll());
    if (!doc.isObject()) return;
    m_loading = true;
    m_session->loadGraph(doc.object());
    m_session->setGraphName(name);
    m_canvas->clearSelection();
    m_loading = false;
    saveSession();
    refreshGraphs();
    showTemporaryMessage("Loaded graph: " + name);
}

void MainWindow::deleteGraphByName(const QString &name)
{
    const auto ret = QMessageBox::question(this, "Delete saved graph",
                                           QString("Delete saved graph \"%1\"?").arg(name));
    if (ret != QMessageBox::Yes) return;
    QFile::remove(graphsDir() + "/" + name + ".json");
    refreshGraphs();
}

void MainWindow::saveSession()
{
    if (m_loading) return;
    QFile f(configDir() + "/session.json");
    if (!f.open(QIODevice::WriteOnly | QIODevice::Truncate)) return;
    f.write(QJsonDocument(m_session->serializeGraph()).toJson(QJsonDocument::Indented));
}

void MainWindow::closeEvent(QCloseEvent *event)
{
    saveSession();
    event->accept();
}
