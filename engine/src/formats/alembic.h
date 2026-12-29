#pragma once

#include "formats/formats.h"

namespace ff::formats {

/// Animación en un archivo de Alembic (.abc), en su versión Ogawa, que es la que
/// guardan los programas desde 2013. El archivo queda abierto y de cada momento
/// solo se lee lo que hace falta. Se puede usar desde varios hilos.
class AbcFile {
public:
    /// Lanza std::runtime_error si el archivo no sirve.
    explicit AbcFile(const std::filesystem::path& path);
    ~AbcFile();

    /// Segundos en los que empieza y acaba. Iguales si nada se mueve.
    double start() const;
    double end() const;

    /// La escena en ese momento, con una pieza por objeto y, si trae cámara, su encuadre.
    Geometry at(double seconds, const std::function<void(std::string)>& warn) const;

private:
    struct Impl;
    std::unique_ptr<Impl> impl_;
};

/// Guarda una animación en Alembic, con los fotogramas en orden. Sin finish() no
/// queda ningún archivo.
class AbcWriter {
public:
    AbcWriter(std::filesystem::path path, int first, int fps);
    ~AbcWriter();
    void add(const Geometry& geometry);
    void finish();

private:
    struct Impl;
    std::unique_ptr<Impl> impl_;
};

}  // namespace ff::formats
