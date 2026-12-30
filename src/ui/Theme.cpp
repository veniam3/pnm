#include "Theme.h"

#include <QSettings>

namespace {

QColor hex(const char *s)
{
    return QColor(QString::fromLatin1(s));
}

QString plain(const QColor &col)
{
    return col.name();
}

} // namespace

Theme &Theme::instance()
{
    static Theme t;
    return t;
}

Theme::Theme()
{
    build();
}

void Theme::setDark(bool dark)
{
    if (m_dark == dark) return;
    m_dark = dark;
    build();
    QSettings s("pnm", "pnm");
    s.setValue("theme", m_dark ? "dark" : "light");
    emit changed();
}

void Theme::build()
{
    ThemeColors &t = m_colors;
    t.dark = m_dark;
    if (m_dark) {
        // "Ember & Emerald" — warm charcoal base with a fresh green accent.
        t.windowBg = hex("#131416");
        t.panelBg = hex("#191a1d");
        t.panelAlt = hex("#202226");
        t.panelHover = hex("#282b30");
        t.border = hex("#2b2e33");
        t.borderStrong = hex("#3c4047");
        t.text = hex("#e9ebee");
        t.textDim = hex("#a0a6ad");
        t.textFaint = hex("#6e747c");
        t.canvasBg = hex("#0f1012");
        t.canvasDot = hex("#292c30");
        t.nodeBg = hex("#1d1f23");
        t.nodeBorder = hex("#32363c");
        t.nodeHeader = hex("#25282d");
        t.accent = hex("#2fbf8f");
        t.accentHover = hex("#46d4a5");
        t.accentText = hex("#05170f");
        t.accentSoft = hex("#2fbf8f");
        t.kindProcessor = hex("#e6a23c");
        t.kindSource = hex("#3ecfa6");
        t.kindSink = hex("#ef7d6a");
        t.kindVirtual = hex("#cf8fe0");
        t.kindApp = hex("#f59c62");
        t.kindExternal = hex("#98a1aa");
        t.wire = hex("#6b756f");
        t.wireActive = hex("#58d6ad");
        t.danger = hex("#f0616e");
        t.success = hex("#3ddc97");
        t.warning = hex("#f0b954");
        t.meterLow = hex("#35d6a0");
        t.meterMid = hex("#f0c04c");
        t.meterHigh = hex("#f4606c");
        t.controlBg = hex("#23262b");
        t.controlHover = hex("#2e3137");
        t.shadow = QColor(0, 0, 0, 100);
    } else {
        // "Paper & Pine" — warm off-white with a deep green accent.
        t.windowBg = hex("#f0efec");
        t.panelBg = hex("#faf9f7");
        t.panelAlt = hex("#ffffff");
        t.panelHover = hex("#f1f0ec");
        t.border = hex("#e1dfda");
        t.borderStrong = hex("#c8c5be");
        t.text = hex("#22221f");
        t.textDim = hex("#63635d");
        t.textFaint = hex("#92918a");
        t.canvasBg = hex("#f5f4f1");
        t.canvasDot = hex("#dbd9d3");
        t.nodeBg = hex("#ffffff");
        t.nodeBorder = hex("#dcdad4");
        t.nodeHeader = hex("#f3f2ee");
        t.accent = hex("#0f8f69");
        t.accentHover = hex("#0c7858");
        t.accentText = hex("#ffffff");
        t.accentSoft = hex("#0f8f69");
        t.kindProcessor = hex("#b26a0c");
        t.kindSource = hex("#0d8f74");
        t.kindSink = hex("#c9503c");
        t.kindVirtual = hex("#9a58bf");
        t.kindApp = hex("#c96a30");
        t.kindExternal = hex("#7d868c");
        t.wire = hex("#a6a59e");
        t.wireActive = hex("#0f8f69");
        t.danger = hex("#d43f4d");
        t.success = hex("#16925f");
        t.warning = hex("#b87e10");
        t.meterLow = hex("#16925f");
        t.meterMid = hex("#c2901b");
        t.meterHigh = hex("#d43f4d");
        t.controlBg = hex("#efede9");
        t.controlHover = hex("#e5e2dc");
        t.shadow = QColor(30, 25, 15, 38);
    }
}

QColor Theme::kindColor(const QString &kind, const QString &mediaClass) const
{
    const ThemeColors &t = m_colors;
    if (kind == "processor") return t.kindProcessor;
    if (kind == "sink")
        return t.kindVirtual;
    if (kind == "source")
        return t.kindVirtual;
    if (kind == "external") {
        if (mediaClass == "Audio/Source" || mediaClass == "Audio/Source/Virtual") return t.kindSource;
        if (mediaClass == "Audio/Sink" || mediaClass == "Audio/Sink/Virtual") return t.kindSink;
        if (mediaClass.startsWith("Stream/")) return t.kindApp;
    }
    return t.kindExternal;
}

QString Theme::styleSheet() const
{
    const ThemeColors &t = m_colors;
    QString qss = QString(R"(
* { outline: none; }
QMainWindow, QDialog { background: %WINDOW%; color: %TEXT%; }
QWidget { color: %TEXT%; font-size: 13px; }
#TopBar { background: %PANEL%; border-bottom: 1px solid %BORDER%; }
#BottomBar { background: %PANEL%; border-top: 1px solid %BORDER%; }
#SidePanel { background: %PANEL%; border-right: 1px solid %BORDER%; }
#InspectorPanel { background: %PANEL%; border-left: 1px solid %BORDER%; }
#PanelScroll { background: transparent; border: none; }
QLabel { background: transparent; }
QLabel#SectionTitle { color: %TEXTDIM%; font-size: 11px; font-weight: 700; }
QLabel#PanelTitle { color: %TEXT%; font-size: 15px; font-weight: 700; }
QLabel#AppTitle { color: %TEXT%; font-size: 15px; font-weight: 700; }
QLabel#Dim { color: %TEXTDIM%; }
QLabel#Faint { color: %TEXTFAINT%; font-size: 11px; }
QLabel#ValueLabel { color: %TEXTDIM%; font-size: 12px; }
QLabel#NodeTitle { font-size: 15px; font-weight: 700; }
QToolButton, QPushButton {
    background: transparent; color: %TEXT%; border: 1px solid transparent;
    border-radius: 8px; padding: 6px 11px; font-size: 13px;
}
QToolButton:hover, QPushButton:hover { background: %CONTROLHOVER%; }
QToolButton:pressed, QPushButton:pressed { background: %CONTROLBG%; }
QToolButton:disabled, QPushButton:disabled { color: %TEXTFAINT%; }
QToolButton#PrimaryButton, QPushButton#PrimaryButton {
    background: %ACCENT%; color: %ACCENTTEXT%; border: 1px solid %ACCENT%; font-weight: 600;
}
QToolButton#PrimaryButton:hover, QPushButton#PrimaryButton:hover { background: %ACCENTHOVER%; }
QToolButton#GhostButton, QPushButton#GhostButton {
    background: %CONTROLBG%; border: 1px solid %BORDER%; border-radius: 8px;
}
QToolButton#GhostButton:hover, QPushButton#GhostButton:hover { background: %CONTROLHOVER%; }
QToolButton::menu-indicator { image: none; width: 0; }
QToolButton#IconButton { padding: 5px 8px; font-size: 15px; min-width: 22px; }
QLineEdit, QSpinBox, QDoubleSpinBox, QComboBox {
    background: %CONTROLBG%; color: %TEXT%; border: 1px solid %BORDER%;
    border-radius: 7px; padding: 5px 8px; selection-background-color: %ACCENT%;
    selection-color: %ACCENTTEXT%;
}
QLineEdit:focus, QSpinBox:focus, QComboBox:focus { border: 1px solid %ACCENT%; }
QComboBox::drop-down { border: none; width: 20px; }
QComboBox QAbstractItemView {
    background: %PANELALT%; border: 1px solid %BORDER%; color: %TEXT%;
    selection-background-color: %CONTROLBG%; outline: none;
}
QSlider::groove:horizontal {
    height: 4px; background: %CONTROLBG%; border-radius: 2px;
}
QSlider::sub-page:horizontal { background: %ACCENT%; border-radius: 2px; }
QSlider::handle:horizontal {
    width: 14px; height: 14px; margin: -6px 0; border-radius: 7px;
    background: %TEXT%; border: 2px solid %ACCENT%;
}
QSlider::handle:horizontal:hover { background: %ACCENT%; }
QCheckBox { spacing: 8px; }
QCheckBox::indicator { width: 16px; height: 16px; border-radius: 5px; border: 1px solid %BORDERSTRONG%; background: %CONTROLBG%; }
QCheckBox::indicator:checked { background: %ACCENT%; border: 1px solid %ACCENT%; }
QScrollArea { border: none; background: transparent; }
QScrollBar:vertical { background: transparent; width: 10px; margin: 2px; }
QScrollBar::handle:vertical { background: %BORDERSTRONG%; border-radius: 4px; min-height: 30px; }
QScrollBar::handle:vertical:hover { background: %TEXTFAINT%; }
QScrollBar::add-line, QScrollBar::sub-line { height: 0; width: 0; }
QScrollBar:horizontal { background: transparent; height: 10px; margin: 2px; }
QScrollBar::handle:horizontal { background: %BORDERSTRONG%; border-radius: 4px; min-width: 30px; }
QScrollBar::add-line:horizontal, QScrollBar::sub-line:horizontal { height: 0; width: 0; }
QListWidget { background: transparent; border: none; }
QListWidget::item { border-radius: 8px; padding: 6px 8px; color: %TEXT%; }
QListWidget::item:hover { background: %CONTROLBG%; }
QListWidget::item:selected { background: %CONTROLBG%; color: %TEXT%; }
QMenu { background: %PANELALT%; border: 1px solid %BORDER%; border-radius: 10px; padding: 6px; color: %TEXT%; }
QMenu::item { padding: 7px 22px 7px 12px; border-radius: 6px; }
QMenu::item:selected { background: %CONTROLBG%; }
QMenu::item:disabled { color: %TEXTFAINT%; }
QMenu::separator { height: 1px; background: %BORDER%; margin: 5px 8px; }
QToolTip { background: %PANELALT%; color: %TEXT%; border: 1px solid %BORDER%; padding: 5px 8px; }
QSplitter::handle { background: transparent; }
QSplitter::handle:horizontal { width: 5px; margin: 0; }
QSplitter::handle:horizontal:hover { background: %BORDERSTRONG%; }
QSplitter::handle:horizontal:pressed { background: %ACCENT%; }
#Card { background: %PANELALT%; border: 1px solid %BORDER%; border-radius: 10px; }
#Chip { background: %CONTROLBG%; border-radius: 8px; }
#HintCard { background: %PANELALT%; border: 1px solid %BORDER%; border-radius: 10px; }
)");
    qss.replace("%WINDOW%", plain(t.windowBg));
    qss.replace("%PANELALT%", plain(t.panelAlt));
    qss.replace("%PANEL%", plain(t.panelBg));
    qss.replace("%BORDERSTRONG%", plain(t.borderStrong));
    qss.replace("%BORDER%", plain(t.border));
    qss.replace("%CONTROLHOVER%", plain(t.controlHover));
    qss.replace("%CONTROLBG%", plain(t.controlBg));
    qss.replace("%TEXTFAINT%", plain(t.textFaint));
    qss.replace("%TEXTDIM%", plain(t.textDim));
    qss.replace("%TEXT%", plain(t.text));
    qss.replace("%ACCENTTEXT%", plain(t.accentText));
    qss.replace("%ACCENTHOVER%", plain(t.accentHover));
    qss.replace("%ACCENT%", plain(t.accent));
    return qss;
}
