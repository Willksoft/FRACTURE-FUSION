// Producto de matrices para las redes, con las instrucciones más rápidas que
// tenga el procesador.
#pragma once

namespace ff::ai {

/// Cierto si el procesador tiene AVX2 y FMA.
bool fastMultiply();

/// c = a · b, por filas: `a` tiene `rows` x `inner`, `b` tiene `inner` x `columns`
/// y `c`, `rows` x `columns`. Solo se puede llamar si fastMultiply().
void multiply(const float* a, const float* b, float* c, int rows, int inner, int columns);

}  // namespace ff::ai
