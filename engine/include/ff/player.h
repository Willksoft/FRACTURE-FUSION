#pragma once

#include "ff/sound.h"

#include <memory>
#include <string>

namespace ff {

/// Reproduce una mezcla por los altavoces. Su reloj es el de la tarjeta de sonido, para
/// que la imagen pueda seguirlo; si no hay tarjeta, avanza igual, pero en silencio.
/// Se usa desde un solo hilo.
class Player {
public:
    enum class Output { Speakers, Nothing };  ///< Nothing sirve para las pruebas.
    explicit Player(Output output = Output::Speakers);
    ~Player();

    /// Cambia lo que suena. Se queda en pausa, en la misma posición si cabe.
    void load(Sound sound);
    void play();
    void pause();
    bool playing() const;  ///< Falso también cuando llega al final.
    void seek(double seconds);
    /// Segundo que se está oyendo ahora mismo.
    double position() const;
    double seconds() const;
    void setVolume(float volume);

    /// Por qué no se oye nada, o vacío. Se sabe después de play().
    const std::string& problem() const;

private:
    struct Impl;
    std::unique_ptr<Impl> impl_;
};

}  // namespace ff
