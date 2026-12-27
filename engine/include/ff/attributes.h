#pragma once

#include "ff/math.h"

#include <cstdint>
#include <map>
#include <memory>
#include <span>
#include <string>
#include <string_view>
#include <variant>
#include <vector>

namespace ff {

using AttributeData = std::variant<std::vector<float>, std::vector<Vec3>, std::vector<int32_t>>;

/// Columnas de datos con nombre, todas de la misma longitud.
///
/// Copiar una tabla es barato: las columnas se comparten y solo se duplica la
/// que se edita. Así un nodo puede partir de su entrada sin modificarla.
class AttributeTable {
public:
    size_t size() const { return size_; }

    /// Cambia la longitud de todas las columnas. Los valores nuevos son cero.
    void resize(size_t count);

    bool has(std::string_view name) const { return columns_.find(name) != columns_.end(); }
    std::vector<std::string> names() const;

    /// Columna de solo lectura, o nullptr si no existe o es de otro tipo.
    template <class T>
    const std::vector<T>* find(std::string_view name) const {
        auto it = columns_.find(name);
        return it == columns_.end() ? nullptr : std::get_if<std::vector<T>>(it->second.get());
    }

    /// Columna de cualquier tipo, o nullptr si no existe.
    const AttributeData* data(std::string_view name) const {
        auto it = columns_.find(name);
        return it == columns_.end() ? nullptr : it->second.get();
    }

    /// Columna editable. Si no existe, o es de otro tipo, se crea llena de ceros.
    template <class T>
    std::vector<T>& edit(std::string_view name);

    void remove(std::string_view name);

    /// Añade las filas de otra tabla. Las columnas que falten en cualquiera de
    /// las dos se rellenan con ceros.
    void append(const AttributeTable& other);

    /// Tabla nueva con las filas indicadas. Un índice negativo da una fila a cero.
    AttributeTable gather(std::span<const int32_t> rows) const;

    size_t byteSize() const;

private:
    std::map<std::string, std::shared_ptr<AttributeData>, std::less<>> columns_;
    size_t size_ = 0;
};

extern template std::vector<float>& AttributeTable::edit<float>(std::string_view);
extern template std::vector<Vec3>& AttributeTable::edit<Vec3>(std::string_view);
extern template std::vector<int32_t>& AttributeTable::edit<int32_t>(std::string_view);

}  // namespace ff
