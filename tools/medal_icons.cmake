# Cuts the medal icons the game ships (game/assets/icons/*.png) out of their source sheet:
#   cmake -P tools/medal_icons.cmake
# Needs ImageMagick 7 (`magick`). Run by hand when the sheet changes; the results are committed, the build only copies
# them. Each icon is a 256x256 PNG, large enough for the finish card at 4K, with a clear 4 px margin. The sheet's
# transparent pixels hold noise in their colour channels: they are cleared, and all scaling is done in linear light.
#
# medal_<metal>.png is the whole medal; disc_<metal>.png the disc alone, for rows of text, where the ribbon would take
# half of the height.
cmake_minimum_required(VERSION 3.28)

find_program(MAGICK magick REQUIRED)
cmake_path(GET CMAKE_CURRENT_LIST_DIR PARENT_PATH root)
set(icons ${root}/game/assets/icons)
set(sheet ${icons}/sources/Minimalist_medal_icon_set_0ae63787.png)

function(cut output)
    execute_process(
        COMMAND ${MAGICK} ${sheet} ${ARGN} -background none -alpha background -colorspace RGB -filter Lanczos
                -resize 248x248 -gravity center -extent 256x256 -colorspace sRGB -alpha background -strip -depth 8
                PNG32:${icons}/${output}
        COMMAND_ERROR_IS_FATAL ANY)
endfunction()

# Left edge of each medal in the sheet, with 2 px to spare all round: 226 px wide, 389 px tall from y = 150; its disc
# is the lowest 226 px, 111 px in radius.
foreach(medal gold:191 silver:559 bronze:928)
    string(REPLACE ":" ";" medal ${medal})
    list(GET medal 0 metal)
    list(GET medal 1 x)
    cut(medal_${metal}.png -crop 226x389+${x}+150 +repage)
    cut(disc_${metal}.png -crop 226x226+${x}+313 +repage
        "(" -size 226x226 xc:none -fill white -draw "circle 112.5,112.5 112.5,1.5" ")"
        -compose DstIn -composite -compose Over)
endforeach()
