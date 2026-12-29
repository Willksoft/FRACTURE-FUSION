cmake_minimum_required(VERSION 3.25)
project(FractureFusion VERSION 0.1.0 LANGUAGES C CXX)

option(FF_BUILD_APP "Compila la aplicación con ventana (requiere Qt 6)" ON)
option(FF_BUILD_TESTS "Compila las pruebas" ON)

set(CMAKE_CXX_STANDARD 20)
set(CMAKE_CXX_STANDARD_REQUIRED ON)
set(CMAKE_CXX_EXTENSIONS OFF)
set(CMAKE_RUNTIME_OUTPUT_DIRECTORY ${CMAKE_BINARY_DIR}/bin)

if(NOT CMAKE_BUILD_TYPE AND NOT CMAKE_CONFIGURATION_TYPES)
  set(CMAKE_BUILD_TYPE Release CACHE STRING "" FORCE)
endif()

# Opciones comunes. El orden de las operaciones en coma flotante se mantiene
# estricto para que la misma semilla dé el mismo resultado en cada compilación.
add_library(ff_options INTERFACE)
if(MSVC)
  target_compile_options(ff_options INTERFACE /W4 /utf-8 /permissive- /fp:precise)
  target_compile_definitions(ff_options INTERFACE NOMINMAX _CRT_SECURE_NO_WARNINGS WIN32_LEAN_AND_MEAN _USE_MATH_DEFINES)
else()
  target_compile_options(ff_options INTERFACE -Wall -Wextra -ffp-contract=off)
endif()

find_package(Eigen3 REQUIRED NO_MODULE)  # 3.4 o posterior
find_package(TBB REQUIRED CONFIG)
find_package(nlohmann_json 3.11 REQUIRED)

# Motor de física. Se descarga su código y se compila con el resto. Sin
# instrucciones AVX, para que funcione también en procesadores antiguos.
include(FetchContent)
function(ff_add_jolt)
  foreach(option USE_AVX USE_AVX2 USE_LZCNT USE_TZCNT USE_F16C USE_FMADD OVERRIDE_CXX_FLAGS ENABLE_ALL_WARNINGS
                 INTERPROCEDURAL_OPTIMIZATION DEBUG_RENDERER_IN_DEBUG_AND_RELEASE PROFILER_IN_DEBUG_AND_RELEASE
                 ENABLE_OBJECT_STREAM GENERATE_DEBUG_SYMBOLS FLOATING_POINT_EXCEPTIONS_ENABLED
                 USE_STATIC_MSVC_RUNTIME_LIBRARY ENABLE_INSTALL)
    set(${option} OFF)
  endforeach()
  set(CROSS_PLATFORM_DETERMINISTIC ON)
  # Sin esto, Jolt define _HAS_EXCEPTIONS=0 para todo el que lo usa, y en
  # Windows las excepciones del motor dejan de coincidir con las del resto.
  set(CPP_EXCEPTIONS_ENABLED ON)
  FetchContent_Declare(jolt
    URL https://github.com/jrouwe/JoltPhysics/archive/refs/tags/v5.3.0.tar.gz
    URL_HASH SHA256=e7f9621e480646c434150e1fbe3a9410f4ec4b04ffe54791e0678326b741b918
    SOURCE_SUBDIR Build SYSTEM)
  FetchContent_MakeAvailable(jolt)
endfunction()
ff_add_jolt()

# Operaciones booleanas exactas entre mallas.
function(ff_add_manifold)
  foreach(option MANIFOLD_CROSS_SECTION MANIFOLD_STRICT MANIFOLD_TEST MANIFOLD_CBIND MANIFOLD_JSBIND MANIFOLD_PAR
                 MANIFOLD_INSTALL MANIFOLD_EXPORT MANIFOLD_PYBIND BUILD_SHARED_LIBS BUILD_TESTING)
    set(${option} OFF)
  endforeach()
  FetchContent_Declare(manifold
    URL https://github.com/elalish/manifold/archive/refs/tags/v3.2.1.tar.gz
    URL_HASH SHA256=c2fddb0f4b2289caff660b29677883f0324415a9901f8f2aed4c83851f994c13
    SYSTEM EXCLUDE_FROM_ALL)
  FetchContent_MakeAvailable(manifold)
endfunction()
ff_add_manifold()

# Lector de FBX, y lector y escritor de EXR. Son archivos sueltos, sin CMake propio que haga falta.
function(ff_add_readers)
  FetchContent_Declare(ufbx
    URL https://github.com/ufbx/ufbx/archive/refs/tags/v0.21.3.tar.gz
    URL_HASH SHA256=6973c52c70114eb065f98a7e0e29a6588fb95440673eae4765a4eaf8609801b8
    SOURCE_SUBDIR sin-cmake)
  FetchContent_Declare(tinyexr
    URL https://github.com/syoyo/tinyexr/archive/refs/tags/v1.0.12.tar.gz
    URL_HASH SHA256=e3383703d6eaf175a3f36dfc23ec5c8a22e61ddc3acd05dd442cb33ce7af0d39
    SOURCE_SUBDIR sin-cmake)
  FetchContent_MakeAvailable(ufbx tinyexr)
  add_library(ufbx STATIC ${ufbx_SOURCE_DIR}/ufbx.c)
  target_include_directories(ufbx SYSTEM PUBLIC ${ufbx_SOURCE_DIR})
  add_library(tinyexr STATIC ${tinyexr_SOURCE_DIR}/tinyexr.cc ${tinyexr_SOURCE_DIR}/deps/miniz/miniz.c)
  target_include_directories(tinyexr SYSTEM PUBLIC ${tinyexr_SOURCE_DIR} ${tinyexr_SOURCE_DIR}/deps/miniz)
  if(NOT MSVC)
    target_link_libraries(ufbx PRIVATE m)
  endif()
endfunction()
ff_add_readers()

# Tarjeta de sonido y lectores de WAV, MP3 y FLAC (miniaudio, dominio público o MIT-0) y de OGG
# (stb_vorbis, dominio público o MIT). No necesita instalar nada en el sistema.
function(ff_add_audio)
  FetchContent_Declare(miniaudio
    URL https://github.com/mackron/miniaudio/archive/refs/tags/0.11.24.tar.gz
    URL_HASH SHA256=3fdeb62a9387a3164e901475c663f5ab5c8318de268fd2c64af937c6a65980bd
    SOURCE_SUBDIR sin-cmake)
  FetchContent_MakeAvailable(miniaudio)
  add_library(ff_miniaudio STATIC ${miniaudio_SOURCE_DIR}/miniaudio.c ${miniaudio_SOURCE_DIR}/extras/stb_vorbis.c)
  target_include_directories(ff_miniaudio SYSTEM PUBLIC ${miniaudio_SOURCE_DIR})
  target_compile_definitions(ff_miniaudio PUBLIC MA_NO_ENCODING MA_NO_ENGINE MA_NO_NODE_GRAPH MA_NO_RESOURCE_MANAGER MA_NO_GENERATION
    PRIVATE STB_VORBIS_NO_STDIO)
  if(WIN32)
    target_compile_definitions(ff_miniaudio PRIVATE _CRT_SECURE_NO_WARNINGS)
  else()
    find_package(Threads REQUIRED)
    target_link_libraries(ff_miniaudio PUBLIC Threads::Threads ${CMAKE_DL_LIBS} m)
  endif()
  if(MSVC)
    target_compile_options(ff_miniaudio PRIVATE /w)
  else()
    target_compile_options(ff_miniaudio PRIVATE -w)
  endif()
endfunction()
ff_add_audio()

add_subdirectory(engine)
add_subdirectory(render)
add_subdirectory(cli)
if(FF_BUILD_APP)
  add_subdirectory(app)
endif()

if(FF_BUILD_TESTS)
  enable_testing()
  add_subdirectory(tests)
endif()

# Carpeta lista para usar: cmake --install build --prefix dist
include(GNUInstallDirs)
set(FF_PROGRAMS ffusion-cli)
if(FF_BUILD_APP)
  list(APPEND FF_PROGRAMS fracture-fusion)
endif()
if(WIN32)
  install(TARGETS ${FF_PROGRAMS} RUNTIME DESTINATION .)
  install(FILES $<TARGET_RUNTIME_DLLS:ffusion-cli> DESTINATION .)
  install(DIRECTORY examples extensions python ia personas DESTINATION . PATTERN __pycache__ EXCLUDE)
  set(CMAKE_INSTALL_SYSTEM_RUNTIME_DESTINATION .)
  include(InstallRequiredSystemLibraries)
else()
  install(TARGETS ${FF_PROGRAMS} RUNTIME)
  install(DIRECTORY examples extensions python ia personas DESTINATION ${CMAKE_INSTALL_DATADIR}/fracture-fusion
    PATTERN __pycache__ EXCLUDE)
endif()
