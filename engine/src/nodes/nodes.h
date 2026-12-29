#pragma once

#include "ff/node_type.h"

namespace ff::nodes {

/// Separa los números de curva de cada copia: `rowsPerCopy` puntos seguidos son una.
/// Sin esto, el final de una se empalmaría con el principio de la siguiente.
void separateCurves(Geometry& copies, size_t rowsPerCopy);

// Cada archivo de esta carpeta registra sus nodos. Para añadir uno nuevo basta
// con escribir su función y llamarla desde builtin.cpp.
void registerPrimitives(Registry& registry);
void registerObj(Registry& registry);
void registerTransform(Registry& registry);
void registerNoise(Registry& registry);
void registerScatter(Registry& registry);
void registerFracture(Registry& registry);
void registerExplode(Registry& registry);
void registerMerge(Registry& registry);
void registerParticles(Registry& registry);
void registerGas(Registry& registry);
void registerLiquid(Registry& registry);
void registerLook(Registry& registry);
void registerUv(Registry& registry);
void registerImages(Registry& registry);
void registerRotoTrack(Registry& registry);
void registerPython(Registry& registry);
void registerRigid(Registry& registry);
void registerModeling(Registry& registry);
void registerSubdivide(Registry& registry);
void registerReduce(Registry& registry);
void registerBoolean(Registry& registry);
void registerCurves(Registry& registry);
void registerLSystem(Registry& registry);
void registerTerrain(Registry& registry);
void registerSoft(Registry& registry);
void registerCharacter(Registry& registry);
void registerBones(Registry& registry);
void registerVolumes(Registry& registry);
void registerAlembic(Registry& registry);
void registerAi(Registry& registry);
void registerPaint(Registry& registry);
void registerCameraTrack(Registry& registry);
void registerFilm(Registry& registry);
void registerSets(Registry& registry);
void registerObject(Registry& registry);
void registerOutdoors(Registry& registry);
void registerFoley(Registry& registry);
void registerImageTo3d(Registry& registry);
void registerHuman(Registry& registry);
void registerVoice(Registry& registry);
void registerLibrary(Registry& registry);
void registerExpression(Registry& registry);

/// Fecha y tamaño de los archivos de esos parámetros: si cambian, hay que volver a leerlos.
uint64_t filesKey(const CookContext& context, std::initializer_list<std::string_view> params);
/// Fecha y tamaño de un archivo, resumidos.
uint64_t stampOf(const std::filesystem::path& path);

/// Archivo de una secuencia: cambia por el fotograma el último número del nombre.
std::filesystem::path sequenceFile(const std::filesystem::path& path, int frame);
/// Resume las fechas de todos los archivos de la secuencia: al calcular la clave
/// de un nodo no se sabe qué fotograma se pedirá.
uint64_t sequenceStamp(const std::filesystem::path& path);

/// Anota los archivos que se han leído para una malla: ella misma, sus materiales y sus imágenes.
void rememberFiles(const std::filesystem::path& mesh, std::vector<std::filesystem::path> files);
/// Cambia si cambia la malla del parámetro `path` o algo de lo que se leyó con ella.
uint64_t meshKey(const CookContext& context);

/// Interruptor «Solo donde está pintado» de los nodos que entienden la máscara.
ParamSpec maskedParam();
/// Máscara de cada punto, de 0 a 1, o vacía si el interruptor está apagado.
/// Lanza CookError si se pide y la malla no la trae.
std::vector<float> maskOf(const CookContext& context, const Geometry& geometry);

/// Pieza de cada punto: las de la fractura o, si no las hay, las partes sueltas de la malla.
std::vector<int32_t> pieceOfPoint(const Geometry& geometry, int32_t& count);

namespace category {
inline constexpr const char* create = "Crear";
inline constexpr const char* modify = "Modificar";
inline constexpr const char* destroy = "Destruir";
inline constexpr const char* simulate = "Simular";
inline constexpr const char* look = "Aspecto";
inline constexpr const char* compose = "Composición";
inline constexpr const char* cinema = "Cine";
inline constexpr const char* extend = "Extensiones";
inline constexpr const char* organize = "Organizar";
inline constexpr const char* files = "Archivos";
}  // namespace category

}  // namespace ff::nodes
