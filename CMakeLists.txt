cmake_minimum_required(VERSION 3.24)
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
  install(DIRECTORY examples DESTINATION .)
  set(CMAKE_INSTALL_SYSTEM_RUNTIME_DESTINATION .)
  include(InstallRequiredSystemLibraries)
else()
  install(TARGETS ${FF_PROGRAMS} RUNTIME)
  install(DIRECTORY examples DESTINATION ${CMAKE_INSTALL_DATADIR}/fracture-fusion)
endif()
