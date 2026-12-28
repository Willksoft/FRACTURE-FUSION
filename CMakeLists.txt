cmake_minimum_required(VERSION 3.25)
project(FractureFusion VERSION 0.1.0 LANGUAGES CXX)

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
  install(DIRECTORY examples extensions python DESTINATION . PATTERN __pycache__ EXCLUDE)
  set(CMAKE_INSTALL_SYSTEM_RUNTIME_DESTINATION .)
  include(InstallRequiredSystemLibraries)
else()
  install(TARGETS ${FF_PROGRAMS} RUNTIME)
  install(DIRECTORY examples extensions python DESTINATION ${CMAKE_INSTALL_DATADIR}/fracture-fusion
    PATTERN __pycache__ EXCLUDE)
endif()
