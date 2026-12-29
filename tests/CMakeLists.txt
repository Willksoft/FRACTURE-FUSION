find_package(Catch2 3 REQUIRED)

file(GLOB FF_ENGINE_TESTS CONFIGURE_DEPENDS
  test_geometry.cpp test_graph.cpp test_cooker.cpp test_nodes.cpp
  test_obj.cpp test_fracture.cpp test_document.cpp test_animation.cpp test_simulation.cpp test_particles.cpp test_fluids.cpp test_python.cpp
  test_expression.cpp test_modeling.cpp test_growth.cpp test_soft.cpp test_textures.cpp test_formats.cpp test_images.cpp test_characters.cpp test_roto_track.cpp test_sequences.cpp
  test_paint.cpp test_volumes.cpp test_alembic.cpp test_ai.cpp test_usd_read.cpp test_camera_track.cpp
  test_film.cpp test_human.cpp test_sound.cpp test_library.cpp test_polyhaven.cpp test_object.cpp test_image3d.cpp test_create.cpp test_foley.cpp test_screenplay.cpp test_assistant.cpp test_effects.cpp)
add_executable(ff_engine_tests ${FF_ENGINE_TESTS})
target_link_libraries(ff_engine_tests PRIVATE ff_engine TBB::tbb Catch2::Catch2WithMain)
# Los cálculos de fluidos se prueban también por dentro.
target_include_directories(ff_engine_tests PRIVATE ${PROJECT_SOURCE_DIR}/engine/src)
target_compile_definitions(ff_engine_tests PRIVATE FF_TEST_DATA="${CMAKE_CURRENT_SOURCE_DIR}/datos")
# Una prueba de CTest por archivo: ctest -R fracture. Los nombres de cada caso
# llevan tildes, que en Windows no llegan bien por la línea de comandos.
foreach(source ${FF_ENGINE_TESTS})
  get_filename_component(name ${source} NAME_WE)
  string(REPLACE "test_" "" short ${name})
  add_test(NAME ${short} COMMAND ff_engine_tests --filenames-as-tags "[#${name}]")
endforeach()

add_executable(ff_render_tests test_render.cpp test_path_tracer.cpp test_gpu_tracer.cpp test_film_renderer.cpp)
# Las piezas del render final se prueban también por dentro.
target_include_directories(ff_render_tests PRIVATE ${PROJECT_SOURCE_DIR}/render/src)
target_link_libraries(ff_render_tests PRIVATE ff_render TBB::tbb Catch2::Catch2WithMain)
# Un solo proceso: crear el dispositivo de Vulkan es lo más lento de la prueba.
add_test(NAME render COMMAND ff_render_tests)

add_test(NAME cli COMMAND ${CMAKE_COMMAND}
  -DCLI=$<TARGET_FILE:ffusion-cli> -DEXAMPLES=${PROJECT_SOURCE_DIR}/examples
  -DDATA=${CMAKE_CURRENT_SOURCE_DIR}/datos -DWORK=${CMAKE_CURRENT_BINARY_DIR}/cli -P ${CMAKE_CURRENT_SOURCE_DIR}/test_cli.cmake)

find_package(Python3 3.8 COMPONENTS Interpreter)
if(Python3_FOUND)
  add_test(NAME ffusion_py COMMAND ${Python3_EXECUTABLE} ${CMAKE_CURRENT_SOURCE_DIR}/test_ffusion.py)
  set_tests_properties(ffusion_py PROPERTIES ENVIRONMENT "FFUSION_CLI=$<TARGET_FILE:ffusion-cli>;PYTHONDONTWRITEBYTECODE=1")
endif()

if(FF_BUILD_APP)
  find_package(Qt6 6.4 REQUIRED COMPONENTS Test)
  add_executable(ff_app_tests test_app.cpp)
  set_target_properties(ff_app_tests PROPERTIES AUTOMOC ON)
  target_link_libraries(ff_app_tests PRIVATE ff_app Qt6::Test)
  add_test(NAME app COMMAND ff_app_tests)
  set_tests_properties(app PROPERTIES ENVIRONMENT QT_QPA_PLATFORM=offscreen TIMEOUT 60)
endif()
