add_executable(taw
    src/main.cpp
    src/taw_game.cpp)

target_link_libraries(taw PRIVATE kiln::kiln)
target_compile_definitions(taw PRIVATE TAW_VERSION="${PROJECT_VERSION}")

kiln_configure_target(taw)
