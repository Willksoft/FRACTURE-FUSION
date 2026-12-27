#include "main_window.h"
#include "theme.h"

#include "ff/files.h"

#include <QApplication>
#include <QLocale>

int main(int argc, char** argv) {
    QApplication app(argc, argv);
    QApplication::setApplicationName("FRACTURE-FUSION");
    QLocale::setDefault(QLocale(QLocale::Spanish));
    ff::theme::apply(app);
    ff::MainWindow window;
    window.show();
    if (app.arguments().size() > 1) window.openFile(ff::fromUtf8(app.arguments().at(1).toStdString()));
    return QApplication::exec();
}
