#include "main_window.h"
#include "theme.h"

#include "ff/files.h"
#include "ff/render/render_nodes.h"
#include "ff/script.h"

#include <QApplication>
#include <QLocale>

int main(int argc, char** argv) {
    QApplication app(argc, argv);
    QApplication::setApplicationName("FRACTURE-FUSION");
    QLocale::setDefault(QLocale(QLocale::Spanish));
    ff::theme::apply(app);
    ff::registerRenderNodes();
    std::vector<std::string> problems = ff::loadExtensions(ff::fromUtf8(ff::extensionFolder().toStdString()));
    if (const QString extra = qEnvironmentVariable("FF_EXTENSIONS"); !extra.isEmpty())
        for (auto& p : ff::loadExtensions(ff::fromUtf8(extra.toStdString()))) problems.push_back(std::move(p));
    ff::MainWindow window;
    window.showStudio(app.arguments().size() < 2);
    window.show();
    window.showExtensionProblems(problems);
    if (app.arguments().size() > 1) window.openFile(ff::fromUtf8(app.arguments().at(1).toStdString()));
    return QApplication::exec();
}
