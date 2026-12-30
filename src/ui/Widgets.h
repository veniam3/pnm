#pragma once

#include <QVector>
#include <QWidget>

class LevelMeter : public QWidget {
    Q_OBJECT
public:
    explicit LevelMeter(Qt::Orientation orientation = Qt::Horizontal, QWidget *parent = nullptr);
    void setLevels(const float rms[2], const float peak[2], bool clip);
    void setVertical(bool v) { m_orientation = v ? Qt::Vertical : Qt::Horizontal; update(); }
    QSize sizeHint() const override;
    QSize minimumSizeHint() const override { return sizeHint(); }

protected:
    void paintEvent(QPaintEvent *) override;

private:
    Qt::Orientation m_orientation;
    float m_rms[2] = {0.f, 0.f};
    float m_peak[2] = {0.f, 0.f};
    bool m_clip = false;
};

class SpectrumView : public QWidget {
    Q_OBJECT
public:
    explicit SpectrumView(QWidget *parent = nullptr);
    void setBands(const float *bands, int count);
    QSize sizeHint() const override { return QSize(260, 84); }

protected:
    void paintEvent(QPaintEvent *) override;

private:
    float m_bands[64] {};
    int m_count = 64;
};

class EqCurveView : public QWidget {
    Q_OBJECT
public:
    explicit EqCurveView(QWidget *parent = nullptr);
    void setEq(float preampDb, const QVector<float> &bandGains);
    QSize sizeHint() const override { return QSize(260, 122); }

protected:
    void paintEvent(QPaintEvent *) override;

private:
    float m_preamp = 0.f;
    QVector<float> m_gains;
};

class StatusPill : public QWidget {
    Q_OBJECT
public:
    explicit StatusPill(QWidget *parent = nullptr);
    void setStatus(bool up, const QString &text);
    QSize sizeHint() const override;

protected:
    void paintEvent(QPaintEvent *) override;

private:
    bool m_up = false;
    QString m_text = "Connecting…";
};

class SectionHeader : public QWidget {
public:
    explicit SectionHeader(const QString &title, QWidget *parent = nullptr);
};
