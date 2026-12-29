#include "dialogs.h"

#include <QFileDialog>
#include <QInputDialog>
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
    return QObject::tr("Mallas (*.obj *.stl *.ply *.glb *.gltf *.fbx *.usd *.usda *.usdc *.usdz *.abc);;Todos los archivos (*)");
}

QString volumeFilter() { return QObject::tr("Humo VDB (*.vdb);;Todos los archivos (*)"); }

QString soundFilter() { return QObject::tr("Sonido (*.wav *.mp3 *.flac *.ogg);;Todos los archivos (*)"); }

QString exportFilter() {
    return QObject::tr("OBJ, para casi cualquier programa (*.obj);;GLB, con las texturas dentro (*.glb);;"
                       "STL, para impresión 3D (*.stl);;PLY, con colores (*.ply);;USD, para programas de cine, con la animación en un solo archivo (*.usda);;Alembic, animación ya calculada para otros programas (*.abc);;VDB, para humo y fuego (*.vdb)");
}

QString imageFilter() {
    return QObject::tr("Imágenes (*.png *.jpg *.jpeg *.tga *.bmp *.hdr *.exr);;Vídeos (*.avi *.mp4 *.mov *.m4v *.mkv *.webm);;Todos los archivos (*)");
}

QString imageExportFilter() {
    return QObject::tr("PNG, con transparencia (*.png);;JPG, más pequeño (*.jpg);;HDR, con toda la luz (*.hdr);;EXR, con luz, distancia y normales (*.exr);;AVI, un vídeo con toda la animación (*.avi);;MP4, para compartir; necesita ffmpeg (*.mp4)");
}

QString suffixOf(const QString& filter) {
    const auto from = filter.lastIndexOf("*.");
    return from < 0 ? QString("obj") : filter.mid(from + 2, filter.lastIndexOf(')') - from - 2);
}

QString askExportFile(QWidget* parent, const QString& title, const QString& start, bool image) {
    const QString filters = image ? imageExportFilter() : exportFilter();
    QString chosen = filters.section(";;", 0, 0);
    for (const QString& f : filters.split(";;"))
        if (suffixOf(f) == QFileInfo(start).suffix().toLower()) chosen = f;
    const QString file = QFileDialog::getSaveFileName(parent, title, start, filters, &chosen);
    return withSuffix(parent, file, suffixOf(chosen));
}

QString askText(QWidget* parent, const QString& title, const QString& question) {
    bool accepted = false;
    const QString text = QInputDialog::getMultiLineText(parent, title, question, {}, &accepted).trimmed();
    return accepted ? text : QString();
}

}  // namespace ff
