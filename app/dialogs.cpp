#include "dialogs.h"

#include <QFileDialog>
#include <QFileInfo>
#include <QMessageBox>

namespace ff {

QString withSuffix(QWidget* parent, const QString& file, const QString& suffix) {
    if (file.isEmpty() || !QFileInfo(file).suffix().isEmpty()) return file;
    const QString full = file + '.' + suffix;
    if (QFileInfo::exists(full) &&
        QMessageBox::question(parent, QObject::tr("El archivo ya existe"),
                              QObject::tr("«%1» ya existe. ¿Quieres reemplazarlo?").arg(QFileInfo(full).fileName())) !=
            QMessageBox::Yes)
        return {};
    return full;
}

QString importFilter() {
    return QObject::tr("Mallas (*.obj *.stl *.ply *.glb *.gltf);;Todos los archivos (*)");
}

QString exportFilter() {
    return QObject::tr("OBJ, para casi cualquier programa (*.obj);;GLB, con las texturas dentro (*.glb);;"
                       "STL, para impresión 3D (*.stl);;PLY, con colores (*.ply)");
}

QString imageFilter() {
    return QObject::tr("Imágenes (*.png *.jpg *.jpeg *.tga *.bmp *.hdr);;Todos los archivos (*)");
}

QString suffixOf(const QString& filter) {
    const auto from = filter.lastIndexOf("*.");
    return from < 0 ? QString("obj") : filter.mid(from + 2, filter.lastIndexOf(')') - from - 2);
}

QString askExportFile(QWidget* parent, const QString& title, const QString& start) {
    QString chosen = exportFilter().section(";;", 0, 0);
    for (const QString& f : exportFilter().split(";;"))
        if (suffixOf(f) == QFileInfo(start).suffix().toLower()) chosen = f;
    const QString file = QFileDialog::getSaveFileName(parent, title, start, exportFilter(), &chosen);
    return withSuffix(parent, file, suffixOf(chosen));
}

}  // namespace ff
