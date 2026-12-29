#include "theme.h"

#include <QApplication>
#include <QPalette>
#include <QStyleFactory>

namespace ff::theme {

QColor categoryColor(const std::string& category) {
    if (category == "Crear") return {0x5b, 0xa8, 0xff};
    if (category == "Modificar") return {0x9d, 0x8c, 0xff};
    if (category == "Destruir") return accent;
    if (category == "Simular") return {0x3f, 0xc6, 0xc0};
    if (category == "Aspecto") return {0xf2, 0x6d, 0x9b};
    if (category == "Composición") return {0xb5, 0xd6, 0x5c};
    if (category == "Cine") return {0xf2, 0x6d, 0x6d};
    if (category == "Extensiones") return {0xe8, 0xc5, 0x47};
    if (category == "Archivos") return good;
    return {0x8f, 0x96, 0xa3};
}

void apply(QApplication& app) {
    app.setStyle(QStyleFactory::create("Fusion"));
    QPalette p;
    p.setColor(QPalette::Window, panel);
    p.setColor(QPalette::Base, canvas);
    p.setColor(QPalette::AlternateBase, raised);
    p.setColor(QPalette::Button, raised);
    p.setColor(QPalette::ToolTipBase, raised);
    for (auto role : {QPalette::WindowText, QPalette::Text, QPalette::ButtonText, QPalette::ToolTipText}) {
        p.setColor(role, text);
        p.setColor(QPalette::Disabled, role, QColor(0x68, 0x6c, 0x75));
    }
    p.setColor(QPalette::PlaceholderText, muted);
    p.setColor(QPalette::Highlight, accent);
    p.setColor(QPalette::HighlightedText, canvas);
    p.setColor(QPalette::Link, accent);
    p.setColor(QPalette::Light, raised);  // si no, Fusion dibuja rayas blancas
    app.setPalette(p);
    app.setStyleSheet(R"(
        QMainWindow::separator, QSplitter::handle { background: #131417; }
        QMenuBar { background: #1f2024; padding: 2px 6px; }
        QMenuBar::item { padding: 5px 10px; border-radius: 4px; }
        QMenuBar::item:selected, QMenu::item:selected { background: #3a3d45; }
        QMenu { background: #2a2c32; border: 1px solid #3a3d45; padding: 4px; }
        QMenu::item { padding: 6px 26px 6px 22px; border-radius: 4px; }
        QMenu::item:disabled { color: #686c75; }
        QMenu::separator { height: 1px; background: #3a3d45; margin: 4px 8px; }
        QStatusBar { background: #1a1b1e; color: #9a9faa; }
        QStatusBar::item { border: none; }
        QToolTip { background: #2a2c32; color: #e4e6ea; border: 1px solid #3a3d45; padding: 5px; }
        QLineEdit, QPlainTextEdit, QSpinBox, QDoubleSpinBox, QComboBox {
            background: #17181b; border: 1px solid #3a3d45; border-radius: 4px; padding: 4px 6px; min-height: 18px; }
        QLineEdit:focus, QPlainTextEdit:focus, QSpinBox:focus, QDoubleSpinBox:focus, QComboBox:focus { border-color: #ff8a3d; }
        QPushButton { background: #2f3239; border: 1px solid #454953; border-radius: 4px; padding: 6px 12px; }
        QPushButton:hover { background: #3a3d45; }
        QPushButton:pressed { background: #26282d; }
        QCheckBox { spacing: 7px; }
        QCheckBox::indicator { width: 13px; height: 13px; background: #17181b; border: 1px solid #7a7f8a; border-radius: 3px; }
        QCheckBox::indicator:hover, QCheckBox::indicator:focus { border-color: #ff8a3d; }
        QCheckBox::indicator:checked { background: #ff8a3d; border-color: #ff8a3d; }
        QCheckBox::indicator:disabled { border-color: #454953; }
        QCheckBox::indicator:checked:disabled { background: #686c75; }
        QSlider::groove:horizontal { height: 4px; background: #3a3d45; border-radius: 2px; }
        QSlider::sub-page:horizontal { background: #ff8a3d; border-radius: 2px; }
        QSlider::handle:horizontal { background: #e4e6ea; width: 12px; margin: -4px 0; border-radius: 6px; }
        ff--NodePalette { background: #2a2c32; border: 1px solid #454953; }
        QListWidget { background: #2a2c32; border: none; outline: none; }
        QListWidget::item { padding: 5px 8px; border-radius: 4px; }
        QListWidget::item:selected { background: #454953; color: #ffffff; }
        QScrollArea { border: none; }
        QTabWidget::pane { border: none; }
        QTabBar { background: #1a1b1e; }
        QTabBar::tab { background: #1a1b1e; color: #9a9faa; padding: 7px 14px; border: none; border-bottom: 2px solid transparent; }
        QTabBar::tab:hover { color: #e4e6ea; }
        QTabBar::tab:selected { color: #e4e6ea; border-bottom-color: #ff8a3d; }
        QScrollBar:vertical { background: transparent; width: 10px; }
        QScrollBar::handle:vertical { background: #454953; border-radius: 4px; min-height: 24px; margin: 1px; }
        QScrollBar::add-line, QScrollBar::sub-line, QScrollBar::add-page, QScrollBar::sub-page { background: none; height: 0; }
    )");
}

}  // namespace ff::theme
