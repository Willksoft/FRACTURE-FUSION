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
  target_compile_definitions(ff_options INTERFACE NOMINMAX WIN32_LEAN_AND_MEAN _USE_MATH_DEFINES)
else()
  target_compile_options(ff_options INTERFACE -Wall -Wextra -ffp-contract=off)
endif()

find_package(Eigen3 3.4 REQUIRED NO_MODULE)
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
