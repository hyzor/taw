# Takes the designed marbles' pictures for the menu (game/assets/icons/marble_<n>.png, in kNamedMarbles' order):
#   cmake -D TAW=build/release/taw -P tools/marble_pictures.cmake
# Needs ImageMagick 7 (`magick`) and a GPU; TAW is the built game. Run by hand after changing a marble's look; the
# results are committed, the build only copies them. Each is the ball alone, cut out of a close-up on the first course,
# as a 256x256 PNG like every UI icon.
cmake_minimum_required(VERSION 3.28)

if(NOT DEFINED TAW)
    message(FATAL_ERROR "Pass the built game: -D TAW=<path>")
endif()
find_program(MAGICK magick REQUIRED)
cmake_path(ABSOLUTE_PATH TAW NORMALIZE)
cmake_path(GET CMAKE_CURRENT_LIST_DIR PARENT_PATH root)
set(shots ${root}/screenshots/marble-pictures) # gitignored
set(first_seed 16777152) # kNamedMarbleFirst (game/src/marble_look.hpp)
foreach(n RANGE 1 8)
    math(EXPR seed "${first_seed} + ${n} - 1")
    # Aimed at the ball's centre, so its outline is a circle: 319 px in radius from 2 m away.
    execute_process(COMMAND ${TAW} --screenshot --level ${root}/game/levels/level1.toml --camera 0.35,1.05,1.9
                            --target 0,0.5,0 --marble 0,0,0 --at 0.5 --size 1440x1440 --marble-seed ${seed} --shots ${shots}
                    OUTPUT_QUIET COMMAND_ERROR_IS_FATAL ANY)
    execute_process(COMMAND ${MAGICK} ${shots}/level1/shot.png -alpha set
                            "(" -size 1440x1440 xc:none -fill white -draw "circle 719.5,719.5 719.5,401" ")"
                            -compose DstIn -composite -compose Over -gravity center -crop 640x640+0+0 +repage
                            -background none -alpha background -colorspace RGB -filter Lanczos -resize 248x248
                            -extent 256x256 -colorspace sRGB -alpha background -strip -depth 8
                            PNG32:${root}/game/assets/icons/marble_${n}.png
                    COMMAND_ERROR_IS_FATAL ANY)
endforeach()
