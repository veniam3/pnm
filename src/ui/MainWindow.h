#pragma once

#include "model/GraphSession.h"

#include <QMainWindow>
#include <QPointF>
#include <QTimer>

class QLabel;
class QMenu;
class QToolButton;
class QPushButton;
class NodeCanvas;
class Sidebar;
class Inspector;
class StatusPill;

class MainWindow : public QMainWindow {
    Q_OBJECT
public:
    explicit MainWindow(GraphSession *session, QWidget *parent = nullptr);
    ~MainWindow() override;
    void demoApplyPreset(const QString &name);

protected:
    void closeEvent(QCloseEvent *event) override;

private:
    void buildUi();
    QWidget *buildTopBar();
    QWidget *buildBottomBar();
    void applyTheme();
    void updateUndoButtons();
    void updateZoomLabel();
    void updateBottomInfo();
    void showTemporaryMessage(const QString &msg);

    void addProcessorAt(const QString &type, const QPointF &worldPos);
    void addProcessorAtCenter(const QString &type);
    void addExternalAtCenter(const QString &pwName);
    void showCreateVirtualDialog(const QPointF &worldPos);
    void saveGraph(bool forceDialog);
    void loadGraphByName(const QString &name);
    void deleteGraphByName(const QString &name);
    void refreshGraphs();
    void saveSession();

    QString graphsDir() const;
    QString configDir() const;

    GraphSession *m_session = nullptr;
    NodeCanvas *m_canvas = nullptr;
    Sidebar *m_sidebar = nullptr;
    Inspector *m_inspector = nullptr;
    StatusPill *m_statusPill = nullptr;
    QLabel *m_bottomStatus = nullptr;
    QLabel *m_bottomHint = nullptr;
    QLabel *m_zoomLabel = nullptr;
    QToolButton *m_undoBtn = nullptr;
    QToolButton *m_redoBtn = nullptr;
    QToolButton *m_themeBtn = nullptr;
    QToolButton *m_addNodeBtn = nullptr;
    QToolButton *m_addDeviceBtn = nullptr;

    QTimer m_saveTimer;
    QTimer m_messageTimer;
    QPointF m_cascade {0, 0};
    bool m_loading = false;
};
