find_package(Catch2 3 REQUIRED)
include(Catch)

file(GLOB FF_ENGINE_TESTS CONFIGURE_DEPENDS
  test_geometry.cpp test_graph.cpp test_cooker.cpp test_nodes.cpp
  test_obj.cpp test_fracture.cpp test_document.cpp)
add_executable(ff_engine_tests ${FF_ENGINE_TESTS})
target_link_libraries(ff_engine_tests PRIVATE ff_engine TBB::tbb Catch2::Catch2WithMain)
# El nombre del archivo pasa a ser el prefijo de cada prueba: ctest -R fracture
catch_discover_tests(ff_engine_tests ADD_TAGS_AS_LABELS)
