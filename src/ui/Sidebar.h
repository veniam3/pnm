#pragma once

#include "model/GraphSession.h"

#include <QTimer>
#include <QWidget>

class QScrollArea;
class QVBoxLayout;

class Sidebar : public QWidget {
    Q_OBJECT
public:
    explicit Sidebar(GraphSession *session, QWidget *parent = nullptr);
    void refresh(bool force = false);

signals:
    void pinExternal(const QString &pwName);
    void focusNode(const QString &key);
    void createVirtualRequested();
    void presetChosen(const QString &name);
    void graphChosen(const QString &name);
    void graphDeleteRequested(const QString &name);

private:
    QString signature() const;
    QWidget *makeRow(const QString &title, const QString &subtitle, const QString &trailing,
                     bool highlighted, const QString &accentColor, const QString &tooltip, std::function<void()> onClick);
    QWidget *makeActionRow(const QString &text, std::function<void()> onClick);
    void addSectionHeader(QVBoxLayout *layout, const QString &title);
    void addEmptyNote(QVBoxLayout *layout, const QString &text);

    GraphSession *m_session;
    QScrollArea *m_scroll;
    QWidget *m_content;
    QVBoxLayout *m_layout;
    QString m_lastSignature;
    QTimer m_refreshTimer;
};
