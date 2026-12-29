#pragma once

#include "formats/formats.h"

namespace ff::formats {

/// Lee USD: .usda, .usdc, .usd y .usdz, según lo que diga la cabecera. Los puntos
/// salen en metros y con Y arriba, o con Z arriba si `options.zUp`, para que
/// assemble() los gire una sola vez. Es la escena en su primer fotograma.
Parts readUsd(std::string_view bytes, const std::filesystem::path& path, const ImportOptions& options);

/// La misma escena, con su movimiento. Lleva también lo que al principio está escondido.
std::unique_ptr<Rig> usdRig(std::string_view bytes, const std::filesystem::path& path, const ImportOptions& options, Parts& parts);

}  // namespace ff::formats
