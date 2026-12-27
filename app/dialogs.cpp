#include "dialogs.h"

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

}  // namespace ff
