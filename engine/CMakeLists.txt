# Motor: geometría, nodos, caché y proyectos. No depende de Qt ni de Vulkan.
file(GLOB_RECURSE FF_ENGINE_SOURCES CONFIGURE_DEPENDS src/*.cpp src/*.h include/ff/*.h)
# El programa lleva dentro el código Python que atiende a los nodos.
set_property(DIRECTORY APPEND PROPERTY CMAKE_CONFIGURE_DEPENDS python/worker.py)
file(READ python/worker.py FF_WORKER_SOURCE)
configure_file(src/script/worker_source.cpp.in worker_source.cpp @ONLY)
# También la letra para escribir en las imágenes: así sale igual en todos los equipos.
set_property(DIRECTORY APPEND PROPERTY CMAKE_CONFIGURE_DEPENDS fonts/DejaVuSans-Bold.ttf)
file(READ fonts/DejaVuSans-Bold.ttf FF_FONT HEX)
string(REGEX REPLACE "([0-9a-f][0-9a-f])" "0x\\1," FF_FONT "${FF_FONT}")
string(REGEX REPLACE "(0x..,0x..,0x..,0x..,0x..,0x..,0x..,0x..,0x..,0x..,0x..,0x..,0x..,0x..,0x..,0x..,)" "\\1\n" FF_FONT "${FF_FONT}")
file(CONFIGURE OUTPUT font_data.cpp @ONLY CONTENT
  "namespace ff::fonts {\nextern const unsigned char kFont[];\nconst unsigned char kFont[] = {\n@FF_FONT@};\n}\n")
add_library(ff_engine STATIC ${FF_ENGINE_SOURCES} ${CMAKE_CURRENT_BINARY_DIR}/worker_source.cpp ${CMAKE_CURRENT_BINARY_DIR}/font_data.cpp)
target_include_directories(ff_engine PUBLIC include PRIVATE src)
# Los modelos de IA y las personas van junto al programa; al compilar, se usan los del proyecto.
set_source_files_properties(src/program_folder.cpp PROPERTIES COMPILE_DEFINITIONS FF_SOURCE_DATA="${PROJECT_SOURCE_DIR}")
find_path(FF_STB_INCLUDE_DIR stb_image.h PATH_SUFFIXES stb REQUIRED)
target_include_directories(ff_engine SYSTEM PRIVATE ${FF_STB_INCLUDE_DIR} terceros/onnxruntime)
target_link_libraries(ff_engine
  PUBLIC Eigen3::Eigen ff_options
  PRIVATE TBB::tbb nlohmann_json::nlohmann_json Jolt manifold::manifold ufbx tinyexr ff_miniaudio ${CMAKE_DL_LIBS})
# Para volver a medir la tabla con la que se buscan los sonidos en las grabaciones.
add_executable(ff_medir_sonidos EXCLUDE_FROM_ALL ${PROJECT_SOURCE_DIR}/tools/medir_sonidos.cpp)
target_include_directories(ff_medir_sonidos PRIVATE src)
target_link_libraries(ff_medir_sonidos PRIVATE ff_engine)
