#pragma once

#include <QColor>
#include <QObject>
#include <QString>

struct ThemeColors {
    bool dark = true;
    QColor windowBg;
    QColor panelBg;
    QColor panelAlt;
    QColor panelHover;
    QColor border;
    QColor borderStrong;
    QColor text;
    QColor textDim;
    QColor textFaint;
    QColor canvasBg;
    QColor canvasDot;
    QColor nodeBg;
    QColor nodeBorder;
    QColor nodeHeader;
    QColor accent;
    QColor accentHover;
    QColor accentText;
    QColor accentSoft;
    QColor kindProcessor;
    QColor kindSource;
    QColor kindSink;
    QColor kindVirtual;
    QColor kindExternal;
    QColor kindApp;
    QColor wire;
    QColor wireActive;
    QColor danger;
    QColor success;
    QColor warning;
    QColor meterLow;
    QColor meterMid;
    QColor meterHigh;
    QColor controlBg;
    QColor controlHover;
    QColor shadow;
};

class Theme : public QObject {
    Q_OBJECT
public:
    static Theme &instance();

    bool dark() const { return m_dark; }
    void setDark(bool dark);
    const ThemeColors &c() const { return m_colors; }

    QColor kindColor(const QString &kind, const QString &mediaClass = {}) const;
    QString styleSheet() const;

signals:
    void changed();

private:
    Theme();
    void build();
    bool m_dark = true;
    ThemeColors m_colors;
};
