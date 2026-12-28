# Motor: geometría, nodos, caché y proyectos. No depende de Qt ni de Vulkan.
file(GLOB_RECURSE FF_ENGINE_SOURCES CONFIGURE_DEPENDS src/*.cpp src/*.h include/ff/*.h)
# El programa lleva dentro el código Python que atiende a los nodos.
set_property(DIRECTORY APPEND PROPERTY CMAKE_CONFIGURE_DEPENDS python/worker.py)
file(READ python/worker.py FF_WORKER_SOURCE)
configure_file(src/script/worker_source.cpp.in worker_source.cpp @ONLY)
add_library(ff_engine STATIC ${FF_ENGINE_SOURCES} ${CMAKE_CURRENT_BINARY_DIR}/worker_source.cpp)
target_include_directories(ff_engine PUBLIC include PRIVATE src)
find_path(FF_STB_INCLUDE_DIR stb_image.h PATH_SUFFIXES stb REQUIRED)
target_include_directories(ff_engine SYSTEM PRIVATE ${FF_STB_INCLUDE_DIR})
target_link_libraries(ff_engine
  PUBLIC Eigen3::Eigen ff_options
  PRIVATE TBB::tbb nlohmann_json::nlohmann_json Jolt manifold::manifold)
