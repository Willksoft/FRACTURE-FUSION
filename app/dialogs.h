#pragma once

#include <QString>

class QWidget;

namespace ff {

/// Completa la extensión que falta en un nombre elegido para guardar. Si el
/// nombre resultante ya existe, pregunta, porque el cuadro de diálogo solo
/// comprobó el nombre sin extensión. Devuelve un texto vacío si se cancela.
QString withSuffix(QWidget* parent, const QString& file, const QString& suffix);

/// Tipos de archivo que se ofrecen al elegir una malla o una imagen.
QString importFilter();
QString volumeFilter();
QString soundFilter();
QString exportFilter();
QString imageFilter();
QString imageExportFilter();

/// Pregunta dónde exportar. El tipo elegido pone la extensión si falta. Vacío si se cancela.
QString askExportFile(QWidget* parent, const QString& title, const QString& start, bool image = false);
/// Pide un texto de varios renglones. Vacío si se cancela.
QString askText(QWidget* parent, const QString& title, const QString& question);
/// Extensión de un tipo de la lista, como «glb» en «Con texturas (*.glb)».
QString suffixOf(const QString& filter);

}  // namespace ff
