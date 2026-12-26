# Takes the courses' pictures for the menu (game/assets/courses/<level>.png) from each level's [[view]] named "menu":
#   cmake -D TAW=build/release/taw -P tools/course_pictures.cmake
# Needs ImageMagick 7 (`magick`) and a GPU; TAW is the built game. Run by hand after changing a layout or its view; the
# results are committed, the build only copies them. Each is a 1024x576 PNG (16:9, and halved evenly for its mipmaps).
cmake_minimum_required(VERSION 3.28)

if(NOT DEFINED TAW)
    message(FATAL_ERROR "Pass the built game: -D TAW=<path>")
endif()
find_program(MAGICK magick REQUIRED)
cmake_path(ABSOLUTE_PATH TAW NORMALIZE)
cmake_path(GET CMAKE_CURRENT_LIST_DIR PARENT_PATH root)
set(pictures ${root}/game/assets/courses)
set(shots ${root}/screenshots/course-pictures) # gitignored
file(MAKE_DIRECTORY ${pictures})
foreach(level level1 level2 level3 level4 level5 tutorial)
    execute_process(COMMAND ${TAW} --screenshots --level ${root}/game/levels/${level}.toml --view menu --shots ${shots}
                    COMMAND_ERROR_IS_FATAL ANY)
    file(GLOB shot ${shots}/${level}/latest/*-menu.png)
    list(LENGTH shot count)
    if(NOT count EQUAL 1)
        message(FATAL_ERROR "${level}: ${count} pictures of its menu view")
    endif()
    execute_process(COMMAND ${MAGICK} ${shot} -colorspace RGB -filter Lanczos -resize 1024x576^ -gravity center
                            -extent 1024x576 -colorspace sRGB -strip -depth 8 PNG24:${pictures}/${level}.png
                    COMMAND_ERROR_IS_FATAL ANY)
endforeach()
