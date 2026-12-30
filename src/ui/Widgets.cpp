#include "Widgets.h"
#include "Theme.h"
#include "dsp/Biquad.h"

#include <QFontMetrics>
#include <QHBoxLayout>
#include <QLabel>
#include <QLinearGradient>
#include <QPainter>
#include <QPainterPath>
#include <algorithm>
#include <cmath>

namespace {

float dbMeterPos(float v)
{
    float db = 20.f * std::log10(std::max(v, 1e-6f));
    return std::clamp((db + 60.f) / 60.f, 0.f, 1.f);
}

} // namespace

// ---------------------------------------------------------------------------
// LevelMeter
// ---------------------------------------------------------------------------
LevelMeter::LevelMeter(Qt::Orientation orientation, QWidget *parent)
    : QWidget(parent), m_orientation(orientation)
{
    setSizePolicy(QSizePolicy::Expanding, orientation == Qt::Horizontal ? QSizePolicy::Fixed : QSizePolicy::Expanding);
}

void LevelMeter::setLevels(const float rms[2], const float peak[2], bool clip)
{
    bool changed = m_clip != clip;
    for (int i = 0; i < 2; ++i) {
        if (std::abs(m_rms[i] - rms[i]) > 0.002f) changed = true;
        if (std::abs(m_peak[i] - peak[i]) > 0.002f) changed = true;
        m_rms[i] = rms[i];
        m_peak[i] = peak[i];
    }
    m_clip = clip;
    if (changed) update();
}

QSize LevelMeter::sizeHint() const
{
    return m_orientation == Qt::Horizontal ? QSize(240, 22) : QSize(26, 120);
}

void LevelMeter::paintEvent(QPaintEvent *)
{
    QPainter p(this);
    p.setRenderHint(QPainter::Antialiasing);
    const auto &t = Theme::instance().c();

    auto segmentColor = [&](float pos) {
        if (pos > 0.88f) return t.meterHigh;
        if (pos > 0.68f) return t.meterMid;
        return t.meterLow;
    };

    if (m_orientation == Qt::Horizontal) {
        const double barH = 6.0;
        const double gap = 4.0;
        const double top = (height() - (barH * 2 + gap)) / 2.0;
        const double rightPad = m_clip ? 12.0 : 0.0;
        for (int c = 0; c < 2; ++c) {
            QRectF track(0, top + c * (barH + gap), width() - rightPad, barH);
            p.setPen(Qt::NoPen);
            p.setBrush(t.controlBg);
            p.drawRoundedRect(track, barH / 2, barH / 2);
            const float pos = dbMeterPos(m_rms[c]);
            QRectF fill(track.left(), track.top(), track.width() * pos, track.height());
            QLinearGradient grad(track.left(), 0, track.right(), 0);
            grad.setColorAt(0.0, t.meterLow);
            grad.setColorAt(0.68, t.meterLow);
            grad.setColorAt(0.82, t.meterMid);
            grad.setColorAt(1.0, t.meterHigh);
            p.setBrush(grad);
            p.drawRoundedRect(fill, barH / 2, barH / 2);
            // peak marker
            const float pk = dbMeterPos(m_peak[c]);
            const double px = track.left() + track.width() * pk;
            p.setPen(QPen(c == 0 ? t.text : t.textDim, 2));
            p.drawLine(QPointF(px, track.top() - 1), QPointF(px, track.bottom() + 1));
        }
        if (m_clip) {
            p.setPen(Qt::NoPen);
            p.setBrush(t.meterHigh);
            p.drawEllipse(QPointF(width() - 6, height() / 2.0), 4, 4);
        }
    } else {
        const double barW = 7.0;
        const double gap = 5.0;
        const double left = (width() - (barW * 2 + gap)) / 2.0;
        const double bottomPad = 0.0;
        for (int c = 0; c < 2; ++c) {
            QRectF track(left + c * (barW + gap), 0, barW, height() - bottomPad);
            p.setPen(Qt::NoPen);
            p.setBrush(t.controlBg);
            p.drawRoundedRect(track, barW / 2, barW / 2);
            const float pos = dbMeterPos(m_rms[c]);
            const double h = track.height() * pos;
            QRectF fill(track.left(), track.bottom() - h, track.width(), h);
            QLinearGradient grad(0, track.bottom(), 0, track.top());
            grad.setColorAt(0.0, t.meterLow);
            grad.setColorAt(0.66, t.meterLow);
            grad.setColorAt(0.82, t.meterMid);
            grad.setColorAt(1.0, t.meterHigh);
            p.setBrush(grad);
            p.drawRoundedRect(fill, barW / 2, barW / 2);
            const float pk = dbMeterPos(m_peak[c]);
            const double py = track.bottom() - track.height() * pk;
            p.setPen(QPen(t.text, 1.6));
            p.drawLine(QPointF(track.left() - 1, py), QPointF(track.right() + 1, py));
        }
    }
}

// ---------------------------------------------------------------------------
// SpectrumView
// ---------------------------------------------------------------------------
SpectrumView::SpectrumView(QWidget *parent) : QWidget(parent)
{
    setSizePolicy(QSizePolicy::Expanding, QSizePolicy::Fixed);
    setMinimumHeight(70);
}

void SpectrumView::setBands(const float *bands, int count)
{
    count = std::min(count, 64);
    bool changed = false;
    for (int i = 0; i < count; ++i) {
        if (std::abs(m_bands[i] - bands[i]) > 0.004f) changed = true;
        m_bands[i] = bands[i];
    }
    m_count = count;
    if (changed) update();
}

void SpectrumView::paintEvent(QPaintEvent *)
{
    QPainter p(this);
    p.setRenderHint(QPainter::Antialiasing);
    const auto &t = Theme::instance().c();
    const QRectF r = rect().adjusted(0, 0, 0, 0);
    p.setPen(QPen(t.border, 1));
    p.setBrush(t.nodeBg);
    p.drawRoundedRect(r.adjusted(0.5, 0.5, -0.5, -0.5), 8, 8);

    const int n = m_count > 0 ? m_count : 64;
    const double gap = 1.5;
    const double bw = (r.width() - 12 - gap * (n - 1)) / n;
    for (int i = 0; i < n; ++i) {
        double h = std::max(2.0, (r.height() - 10) * double(m_bands[i]));
        QRectF bar(r.left() + 6 + i * (bw + gap), r.bottom() - 5 - h, std::max(1.0, bw), h);
        QLinearGradient grad(0, bar.bottom(), 0, bar.top());
        grad.setColorAt(0.0, t.accent);
        grad.setColorAt(1.0, t.accentHover.lighter(130));
        p.setPen(Qt::NoPen);
        p.setBrush(grad);
        p.drawRoundedRect(bar, 1.2, 1.2);
    }
}

// ---------------------------------------------------------------------------
// EqCurveView
// ---------------------------------------------------------------------------
EqCurveView::EqCurveView(QWidget *parent) : QWidget(parent)
{
    setSizePolicy(QSizePolicy::Expanding, QSizePolicy::Fixed);
    setMinimumHeight(110);
}

void EqCurveView::setEq(float preampDb, const QVector<float> &bandGains)
{
    m_preamp = preampDb;
    m_gains = bandGains;
    update();
}

void EqCurveView::paintEvent(QPaintEvent *)
{
    QPainter p(this);
    p.setRenderHint(QPainter::Antialiasing);
    const auto &t = Theme::instance().c();
    const QRectF r = rect();
    const double radius = 8;
    p.setPen(QPen(t.border, 1));
    p.setBrush(t.nodeBg);
    p.drawRoundedRect(r.adjusted(0.5, 0.5, -0.5, -0.5), radius, radius);

    const QRectF plot = r.adjusted(8, 8, -8, -8);
    const double maxDb = 15.0;
    auto yFor = [&](double db) { return plot.center().y() - (db / maxDb) * (plot.height() / 2.0); };
    auto xFor = [&](double freq) {
        double f = std::clamp(freq, 20.0, 20000.0);
        double u = std::log10(f / 20.0) / std::log10(1000.0);
        return plot.left() + u * plot.width();
    };

    // grid
    p.setPen(QPen(t.border, 1, Qt::DotLine));
    for (double db : {-12.0, -6.0, 6.0, 12.0}) {
        p.drawLine(QPointF(plot.left(), yFor(db)), QPointF(plot.right(), yFor(db)));
    }
    for (double f : {100.0, 1000.0, 10000.0}) {
        p.drawLine(QPointF(xFor(f), plot.top()), QPointF(xFor(f), plot.bottom()));
    }
    p.setPen(QPen(t.borderStrong, 1));
    p.drawLine(QPointF(plot.left(), yFor(0)), QPointF(plot.right(), yFor(0)));

    // freq labels
    p.setPen(t.textFaint);
    QFont fnt = p.font();
    fnt.setPointSizeF(7.5);
    p.setFont(fnt);
    p.drawText(QRectF(xFor(100) - 12, plot.bottom() - 12, 30, 12), Qt::AlignLeft, "100");
    p.drawText(QRectF(xFor(1000) - 12, plot.bottom() - 12, 30, 12), Qt::AlignLeft, "1k");
    p.drawText(QRectF(xFor(10000) - 12, plot.bottom() - 12, 30, 12), Qt::AlignLeft, "10k");

    if (m_gains.size() < 10) return;
    static const double bands[10] = {31, 62, 125, 250, 500, 1000, 2000, 4000, 8000, 16000};
    const double sr = 48000.0;
    dsp::BiquadCoeffs coeffs[10];
    for (int i = 0; i < 10; ++i)
        coeffs[i] = dsp::BiquadCoeffs::peaking(sr, bands[i], m_gains[i], 1.41);

    QPainterPath path;
    const int samples = 160;
    for (int i = 0; i <= samples; ++i) {
        const double u = double(i) / samples;
        const double freq = 20.0 * std::pow(1000.0, u);
        double mag = dsp::dbToLin(m_preamp);
        for (int b = 0; b < 10; ++b)
            mag *= coeffs[b].magnitude(freq, sr);
        double db = 20.0 * std::log10(std::max(mag, 1e-6));
        db = std::clamp(db, -maxDb, maxDb);
        QPointF pt(plot.left() + u * plot.width(), yFor(db));
        if (i == 0) path.moveTo(pt);
        else path.lineTo(pt);
    }

    // Fill under curve to 0 dB line
    QPainterPath fill = path;
    fill.lineTo(plot.right(), yFor(0));
    fill.lineTo(plot.left(), yFor(0));
    fill.closeSubpath();
    QColor fillCol = t.accent;
    fillCol.setAlpha(45);
    p.setPen(Qt::NoPen);
    p.setBrush(fillCol);
    p.drawPath(fill);

    p.setPen(QPen(t.accent, 2));
    p.setBrush(Qt::NoBrush);
    p.drawPath(path);

    // band dots
    for (int i = 0; i < 10; ++i) {
        double db = std::clamp(double(m_gains[i]) + double(m_preamp), -maxDb, maxDb);
        p.setPen(QPen(t.accent, 1.5));
        p.setBrush(t.nodeBg);
        p.drawEllipse(QPointF(xFor(bands[i]), yFor(db)), 2.6, 2.6);
    }
}

// ---------------------------------------------------------------------------
// StatusPill
// ---------------------------------------------------------------------------
StatusPill::StatusPill(QWidget *parent) : QWidget(parent)
{
    setSizePolicy(QSizePolicy::Fixed, QSizePolicy::Fixed);
}

void StatusPill::setStatus(bool up, const QString &text)
{
    if (m_up == up && m_text == text) return;
    m_up = up;
    m_text = text;
    updateGeometry();
    update();
}

QSize StatusPill::sizeHint() const
{
    QFontMetrics fm(font());
    return QSize(fm.horizontalAdvance(m_text) + 36, 28);
}

void StatusPill::paintEvent(QPaintEvent *)
{
    QPainter p(this);
    p.setRenderHint(QPainter::Antialiasing);
    const auto &t = Theme::instance().c();
    const QRectF r = rect().adjusted(0.5, 0.5, -0.5, -0.5);
    p.setPen(QPen(t.border, 1));
    p.setBrush(t.controlBg);
    p.drawRoundedRect(r, 14, 14);
    QColor dotCol = m_up ? t.success : t.danger;
    p.setPen(Qt::NoPen);
    p.setBrush(dotCol);
    p.drawEllipse(QPointF(14, height() / 2.0), 4, 4);
    p.setPen(m_up ? t.text : t.danger);
    p.drawText(QRectF(24, 0, width() - 30, height()), Qt::AlignVCenter | Qt::AlignLeft, m_text);
}

// ---------------------------------------------------------------------------
// SectionHeader
// ---------------------------------------------------------------------------
SectionHeader::SectionHeader(const QString &title, QWidget *parent) : QWidget(parent)
{
    auto *l = new QHBoxLayout(this);
    l->setContentsMargins(14, 14, 12, 6);
    auto *label = new QLabel(title.toUpper());
    label->setObjectName("SectionTitle");
    l->addWidget(label);
    l->addStretch();
}
