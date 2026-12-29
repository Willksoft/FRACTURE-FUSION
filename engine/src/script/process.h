#pragma once

#include <cstddef>
#include <filesystem>
#include <memory>
#include <string>
#include <vector>

namespace ff::script {

/// Programa en marcha con el que se habla por su entrada y su salida.
class Process {
public:
    /// Devuelve nullptr si no se puede poner en marcha.
    static std::unique_ptr<Process> start(const std::filesystem::path& program, const std::vector<std::string>& arguments);
    ~Process();  ///< Lo termina si sigue en marcha.

    /// Falso si el programa ya no está.
    bool write(const void* data, size_t size);
    bool read(void* data, size_t size);
    /// Lee lo que haya, hasta `size`, esperando si hace falta. Devuelve 0 al final.
    size_t readSome(void* data, size_t size);
    /// Avisa de que no se va a escribir más.
    void closeInput();
    /// Espera a que termine y devuelve su código, o -1 si no ha terminado solo.
    int wait();
    /// Se puede llamar desde otro hilo; la lectura en curso termina.
    void kill();

private:
    Process();
    struct Impl;
    std::unique_ptr<Impl> impl_;
};

/// Todos los programas con ese nombre que hay en el PATH. No mira la carpeta
/// actual, en la que un proyecto ajeno podría traer el suyo.
std::vector<std::filesystem::path> findPrograms(const std::string& name);

}  // namespace ff::script
