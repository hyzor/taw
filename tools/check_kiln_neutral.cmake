# Fails when a file in kiln/ names this game: Kiln is an engine for other games too (AGENTS.md, "Kiln stays agnostic").
# A ctest test (kiln-neutral, in the root CMakeLists.txt), and a `cmake -P` script so it is the same on every OS:
#
#   cmake -P tools/check_kiln_neutral.cmake
#
# Looks for Taw, marbles, courses ("of course" is fine), PLAN and paths into game/, in names and contents.
# kiln/README.md may name Taw, nothing else: it says where Kiln is developed.

cmake_minimum_required(VERSION 4.0)

cmake_path(GET CMAKE_CURRENT_LIST_DIR PARENT_PATH root)
cmake_path(APPEND root kiln OUTPUT_VARIABLE kiln)
file(GLOB_RECURSE files RELATIVE "${kiln}" "${kiln}/*")
list(FILTER files EXCLUDE REGEX "^build/")
list(LENGTH files count)
if(count LESS 100)
    message(FATAL_ERROR "check_kiln_neutral: only ${count} files found in ${kiln}")
endif()

# Matched in lower case, except PLAN: "plan" is an ordinary word.
set(game_words "marble|(^|[^a-z])(taw|courses?)([^a-z]|$)|(^|[^a-z])game/(src|shaders|levels|assets)")
set(plan_word "(^|[^A-Za-z_])PLAN([^A-Za-z_]|$)")

function(names_the_game text result)
    string(TOLOWER "${text}" lower)
    string(REPLACE "of course" "" lower "${lower}")
    if(lower MATCHES "${game_words}" OR text MATCHES "${plan_word}")
        set(${result} TRUE PARENT_SCOPE)
    else()
        set(${result} FALSE PARENT_SCOPE)
    endif()
endfunction()

set(found "")
foreach(file IN LISTS files)
    names_the_game("${file}" hit)
    if(hit)
        string(APPEND found "\n  kiln/${file}: its name")
    endif()
    if(file MATCHES "\\.(jpg|png)$")
        continue() # an image's bytes could spell anything
    endif()
    cmake_path(APPEND kiln "${file}" OUTPUT_VARIABLE path)
    file(READ "${path}" text)
    if(file STREQUAL "README.md")
        string(REGEX REPLACE "[Tt]aw" "" text "${text}")
    endif()
    names_the_game("${text}" hit)
    if(NOT hit)
        continue()
    endif()
    # Line by line only for the message. Brackets and semicolons would break CMake's list of lines; a comma rather than a
    # space, which could make "of;course" the harmless "of course".
    string(REGEX REPLACE "[][;]" "," text "${text}")
    string(REPLACE "\n" ";" lines "${text}")
    set(number 0)
    foreach(line IN LISTS lines)
        math(EXPR number "${number} + 1")
        names_the_game("${line}" hit)
        if(hit)
            string(STRIP "${line}" line)
            string(APPEND found "\n  kiln/${file}:${number}: ${line}")
        endif()
    endforeach()
endforeach()

if(found)
    message(FATAL_ERROR "check_kiln_neutral: Kiln names this game. Say what the code does instead, or move it to game/:${found}")
endif()
message(STATUS "check_kiln_neutral: ${count} files, no game words")
