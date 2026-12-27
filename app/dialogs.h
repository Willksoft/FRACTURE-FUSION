#pragma once

#include <QString>

class QWidget;

namespace ff {

/// Completa la extensión que falta en un nombre elegido para guardar. Si el
/// nombre resultante ya existe, pregunta, porque el cuadro de diálogo solo
/// comprobó el nombre sin extensión. Devuelve un texto vacío si se cancela.
QString withSuffix(QWidget* parent, const QString& file, const QString& suffix);

}  // namespace ff
