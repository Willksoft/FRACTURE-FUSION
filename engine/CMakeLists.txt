# Motor: geometría, nodos, caché y proyectos. No depende de Qt ni de Vulkan.
file(GLOB_RECURSE FF_ENGINE_SOURCES CONFIGURE_DEPENDS src/*.cpp src/*.h include/ff/*.h)
add_library(ff_engine STATIC ${FF_ENGINE_SOURCES})
target_include_directories(ff_engine PUBLIC include PRIVATE src)
target_link_libraries(ff_engine
  PUBLIC Eigen3::Eigen ff_options
  PRIVATE TBB::tbb nlohmann_json::nlohmann_json Jolt)
