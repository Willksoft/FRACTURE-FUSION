add_executable(ffusion-cli main.cpp likeness.cpp mcp.cpp studio.cpp)
target_link_libraries(ffusion-cli PRIVATE ff_render)
