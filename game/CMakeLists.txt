add_executable(taw
    src/main.cpp)

target_link_libraries(taw PRIVATE kiln::kiln)
target_compile_definitions(taw PRIVATE TAW_VERSION="${PROJECT_VERSION}")

kiln_configure_target(taw)
