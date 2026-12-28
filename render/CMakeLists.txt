# Renderizador Vulkan. No depende de Qt: dibuja en la ventana de la aplicación
# o en una imagen, según el destino que reciba.
find_path(FF_VULKAN_INCLUDE_DIR vulkan/vulkan_core.h HINTS $ENV{VULKAN_SDK}/Include REQUIRED)
find_path(FF_STB_INCLUDE_DIR stb_image_write.h PATH_SUFFIXES stb REQUIRED)
find_program(FF_GLSLANG NAMES glslangValidator glslang
  HINTS $ENV{VULKAN_SDK}/Bin ${VCPKG_INSTALLED_DIR}/${VCPKG_TARGET_TRIPLET}/tools/glslang REQUIRED)

# Cada shader se compila a SPIR-V y se incluye en el programa como una matriz de C++.
set(FF_SHADER_HEADERS)
foreach(shader background.vert background.frag mesh.vert mesh.frag line.vert line.frag point.vert point.frag volume.vert volume.frag)
  string(REPLACE "." "_" symbol ${shader})
  set(header ${CMAKE_CURRENT_BINARY_DIR}/shaders/${symbol}.h)
  add_custom_command(OUTPUT ${header}
    COMMAND ${CMAKE_COMMAND} -E make_directory ${CMAKE_CURRENT_BINARY_DIR}/shaders
    COMMAND ${FF_GLSLANG} -V --quiet --target-env vulkan1.0 --vn ${symbol} -o ${header}
            ${CMAKE_CURRENT_SOURCE_DIR}/shaders/${shader}
    DEPENDS shaders/${shader} shaders/scene.glsl shaders/volume.glsl VERBATIM)
  list(APPEND FF_SHADER_HEADERS ${header})
endforeach()

file(GLOB FF_RENDER_SOURCES CONFIGURE_DEPENDS src/*.cpp src/*.h include/ff/render/*.h)
add_library(ff_render STATIC ${FF_RENDER_SOURCES} ${FF_SHADER_HEADERS})
target_include_directories(ff_render
  PUBLIC include
  PRIVATE ${CMAKE_CURRENT_BINARY_DIR}/shaders)
target_include_directories(ff_render SYSTEM
  PUBLIC ${FF_VULKAN_INCLUDE_DIR}
  PRIVATE ${FF_STB_INCLUDE_DIR})
target_compile_definitions(ff_render PUBLIC VK_NO_PROTOTYPES)
target_link_libraries(ff_render PUBLIC ff_engine PRIVATE TBB::tbb ${CMAKE_DL_LIBS})
if(CMAKE_CXX_COMPILER_ID MATCHES "GNU|Clang")
  # Las estructuras de Vulkan se inician con su tipo y el resto a cero.
  target_compile_options(ff_render PRIVATE -Wno-missing-field-initializers)
endif()
