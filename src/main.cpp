#include "core/Engine.h"
#include "model/GraphSession.h"
#include "ui/MainWindow.h"
#include "ui/Theme.h"

#include <QApplication>
#include <QFontDatabase>
#include <QSettings>
#include <QStyleFactory>
#include <QTimer>

int main(int argc, char **argv)
{
    QApplication app(argc, argv);
    QCoreApplication::setApplicationName("pnm");
    QCoreApplication::setApplicationVersion("0.1.0");
    QGuiApplication::setApplicationDisplayName("PNM — PipeWire Node Mixer");
    QGuiApplication::setDesktopFileName("pnm");
    QApplication::setStyle(QStyleFactory::create("Fusion"));

    QFont f = QFontDatabase::systemFont(QFontDatabase::GeneralFont);
    f.setPointSizeF(10.0);
    QApplication::setFont(f);

    // Dark by default; remembers the last selected theme.
    QSettings settings("pnm", "pnm");
    if (settings.value("theme").toString() == "light")
        Theme::instance().setDark(false);

    Engine engine;
    GraphSession session(&engine);
    MainWindow window(&session);

    QObject::connect(&app, &QCoreApplication::aboutToQuit, [&engine] { engine.stop(); });

    window.show();
    engine.start();

    // Optional automation hooks used for development/testing.
    if (qgetenv("PWM_THEME") == "light")
        Theme::instance().setDark(false);
    else if (qgetenv("PWM_THEME") == "dark")
        Theme::instance().setDark(true);
    const QByteArray demoPreset = qgetenv("PWM_DEMO_PRESET");
    if (!demoPreset.isEmpty()) {
        QTimer::singleShot(700, &window, [&window, demoPreset] {
            window.demoApplyPreset(QString::fromUtf8(demoPreset));
        });
    }
    const QByteArray demoVirtual = qgetenv("PWM_DEMO_VIRTUAL");
    if (!demoVirtual.isEmpty()) {
        QTimer::singleShot(500, &session, [&session, demoVirtual] {
            const QString kind = QString::fromUtf8(demoVirtual) == "sink" ? "sink" : "source";
            session.addVirtual(kind, kind == "sink" ? "Demo Speakers" : "Demo Microphone",
                               "Virtual device", 2, QPointF(120, 140));
        });
    }
    // End-to-end audio test graph: virtual sink -> EQ -> virtual source.
    const QByteArray e2eEq = qgetenv("PWM_DEMO_E2E");
    if (!e2eEq.isEmpty()) {
        QTimer::singleShot(800, &session, [&session, e2eEq] {
            const QString sink = session.addVirtual("sink", "E2E In", "E2E input", 2, QPointF(60, 120));
            const QString src = session.addVirtual("source", "E2E Out", "E2E output", 2, QPointF(870, 120));
            if (e2eEq == "direct") {
                for (const QString &ch : {"FL", "FR"})
                    session.addEdge(sink, "out_" + ch, src, "in_" + ch);
                return;
            }
            const QString eq = session.addProcessor("equalizer", QPointF(330, 120));
            const QString gain = session.addProcessor("gain", QPointF(600, 120));
            session.setParam(eq, "band_1", e2eEq.toFloat());
            const QByteArray g = qgetenv("PWM_DEMO_E2E_GAIN");
            if (!g.isEmpty()) session.setParam(gain, "gain", g.toFloat());
            for (const QString &ch : {"FL", "FR"}) {
                session.addEdge(sink, "out_" + ch, eq, "in_" + ch);
                session.addEdge(eq, "out_" + ch, gain, "in_" + ch);
                session.addEdge(gain, "out_" + ch, src, "in_" + ch);
            }
        });
    }
    // Undo/redo integration self-test (development aid).
    if (qgetenv("PWM_DEMO_SELFTEST") == "1") {
        QTimer::singleShot(700, &session, [&session, &app] {
            const int n0 = session.nodeDefs().size();
            session.applyPreset("Clean microphone");
            const int n1 = session.nodeDefs().size();
            QTimer::singleShot(700, &session, [&session, &app, n0, n1] {
                session.undo();
                const int n2 = session.nodeDefs().size();
                session.redo();
                const int n3 = session.nodeDefs().size();
                const QString k = session.addProcessor("gain", QPointF(100, 100));
                const int n4 = session.nodeDefs().size();
                session.undo();
                const int n5 = session.nodeDefs().size();
                fprintf(stderr, "SELFTEST preset: %d->%d undo=%d redo=%d add=%d undoAdd=%d keyEmpty=%d\n",
                        n0, n1, n2, n3, n4, n5, k.isEmpty() ? 1 : 0);
                QTimer::singleShot(400, &app, &QCoreApplication::quit);
            });
        });
    }
    const QByteArray shotPath = qgetenv("PWM_SCREENSHOT");
    if (!shotPath.isEmpty()) {
        QTimer::singleShot(2600, &window, [&window, &app, shotPath] {
            window.grab().save(QString::fromUtf8(shotPath));
            app.quit();
        });
    }

    return app.exec();
}
