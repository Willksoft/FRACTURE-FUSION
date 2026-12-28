find_package(Qt6 6.4 REQUIRED COMPONENTS Widgets)
set(CMAKE_AUTOMOC ON)

file(GLOB FF_APP_SOURCES CONFIGURE_DEPENDS *.cpp *.h)
list(REMOVE_ITEM FF_APP_SOURCES ${CMAKE_CURRENT_SOURCE_DIR}/main.cpp)
# Biblioteca aparte para que las pruebas usen las mismas ventanas que el programa.
add_library(ff_app STATIC ${FF_APP_SOURCES})
target_include_directories(ff_app PUBLIC .)
target_link_libraries(ff_app PUBLIC ff_render Qt6::Widgets)
target_compile_definitions(ff_app PUBLIC QT_NO_KEYWORDS)

add_executable(fracture-fusion main.cpp)
target_link_libraries(fracture-fusion PRIVATE ff_app)
set_target_properties(fracture-fusion PROPERTIES WIN32_EXECUTABLE ON)
file(GLOB FF_EXAMPLES CONFIGURE_DEPENDS ${PROJECT_SOURCE_DIR}/examples/*.ffp ${PROJECT_SOURCE_DIR}/examples/texturas/*.png)
qt_add_resources(ff_app ff_examples PREFIX /ejemplos BASE ${PROJECT_SOURCE_DIR}/examples FILES ${FF_EXAMPLES})
