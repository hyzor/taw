# Cuts the UI icons the game ships (game/assets/icons/*.png) out of their source images:
#   cmake -P tools/ui_icons.cmake
# Needs ImageMagick 7 (`magick`). Run by hand when a source changes; the results are committed, the build only copies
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

function(cut source output)
    execute_process(
        COMMAND ${MAGICK} ${source} ${ARGN} -background none -alpha background -colorspace RGB -filter Lanczos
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
    cut(${sheet} medal_${metal}.png -crop 226x389+${x}+150 +repage)
    cut(${sheet} disc_${metal}.png -crop 226x226+${x}+313 +repage
        "(" -size 226x226 xc:none -fill white -draw "circle 112.5,112.5 112.5,1.5" ")"
        -compose DstIn -composite -compose Over)
endforeach()

# The creator's medal is a JPEG with a checkerboard painted behind it. Its background is what is light, colourless and
# connected to the corner or to the gap in the ribbon's clasp; the rest is the medal, less the outermost pixel or so,
# where the two mix. Its ribbon is cut shorter than drawn, so the disc is as large as the other medals'.
set(creator ${icons}/sources/Minimalist_obsidian_and_emerald_0bf98b99.jpg)
set(mask ${CMAKE_CURRENT_BINARY_DIR}/creator_mask.png)
if(DEFINED ENV{TMPDIR})
    set(mask $ENV{TMPDIR}/creator_mask.png)
endif()
execute_process(
    COMMAND ${MAGICK} ${creator}
            "(" -clone 0 -colorspace Gray -threshold 60% ")"
            "(" -clone 0 -colorspace HCL -channel G -separate +channel -threshold 12% -negate ")"
            -delete 0 -compose Darken -composite -morphology Close Disk:2 -type TrueColor
            -fill red -draw "color 0,0 floodfill" -draw "color 684,380 floodfill"
            -fill white +opaque red -fill black -opaque red -colorspace Gray -morphology Erode Disk:1.5 ${mask}
    COMMAND_ERROR_IS_FATAL ANY)
set(cutout ${mask} -alpha off -compose CopyOpacity -composite -compose Over)
cut(${creator} medal_creator.png ${cutout} -crop 354x609+511+128 +repage)
cut(${creator} disc_creator.png ${cutout} -crop 354x354+511+383 +repage
    "(" -size 354x354 xc:none -fill white -draw "circle 177,177 177,3.5" ")"
    -compose DstIn -composite -compose Over)
file(REMOVE ${mask})

# The timer's stopwatch is a JPEG with a painted checkerboard and a drop shadow, both close to its dark outline: cut out by
# its shape (the ring with its hole, the crown and its stem, the side button, the case), a pixel inside where they mix.
set(timer ${icons}/sources/Minimalist_stopwatch_icon_a7cfe0d7.jpg)
cut(${timer} timer.png
    "(" -size 1376x768 xc:black -fill white -draw "circle 687.6,149.4 687.6,90.4"
        -fill black -draw "circle 687.8,149.4 687.8,106.9"
        -fill white -draw "roundrectangle 655.5,136.5 720.5,172 7,7" -draw "rectangle 666,170 711,205"
        -draw "polygon 839.4,203.4 846.6,203.4 872.4,227.6 872,232.4 860,246.6 856,246.6 826.6,222.4 826.6,218.8"
        -draw "polygon 830.4,227 817,240.6 841,261 852,245.6"
        -draw "circle 688,414.5 688,195" ")"
    -alpha off -compose CopyOpacity -composite -compose Over -crop 446x549+465+88 +repage)

# The menu's back arrow, drawn here in the menu's text colour.
execute_process(
    COMMAND ${MAGICK} -size 256x256 xc:none -fill none -stroke "#dddcd6" -strokewidth 26
            -draw "stroke-linecap round stroke-linejoin round path 'M 214,128 L 46,128 M 116,54 L 42,128 L 116,202'"
            -strip -depth 8 PNG32:${icons}/arrow_back.png
    COMMAND_ERROR_IS_FATAL ANY)

# The padlock over a locked marble, likewise drawn here.
execute_process(
    COMMAND ${MAGICK} -size 256x256 xc:none -fill none -stroke "#dddcd6" -strokewidth 24
            -draw "path 'M 82,120 L 82,84 A 46,46 0 0 1 174,84 L 174,120'"
            -fill "#dddcd6" -stroke none -draw "roundrectangle 52,114 204,230 18,18"
            -fill "#1d2126" -draw "circle 128,160 128,144" -draw "roundrectangle 120,160 136,200 6,6"
            -strip -depth 8 PNG32:${icons}/lock.png
    COMMAND_ERROR_IS_FATAL ANY)

# The split table's flags, a JPEG with a painted checkerboard and drop shadows: cut out by their outlines. Their poles are
# cut shorter than drawn, so the flags are larger at a text row's height, and both crops start at the pole, so the flags
# line up below each other.
set(flags ${icons}/sources/Checkered_and_red_checkpoint_flags_0d7ab48d.jpg)
set(checkered_outline
    "253,230.5 280,219.8 307.5,216.5 333.8,219.2 360.8,225.8 387.5,233.5"
    "414.2,241 440,245.5 467.5,247.5 495,243 520,233"
    "520,431.7 495,441.7 467.5,446.2 440,444.2 414.2,439.7 387.5,432.2"
    "360.8,424.5 333.8,417.9 307.5,415.2 280,418.5 253,429.2")
list(JOIN checkered_outline " " checkered_outline)
cut(${flags} flag_finish.png -alpha set
    "(" -size 1376x768 xc:none -fill white -draw "roundrectangle 230,205 253.5,220 3,3" -draw "rectangle 233,219 252,567"
        -draw "polygon ${checkered_outline}" ")"
    -compose DstIn -composite -compose Over -crop 294x294+228+203 +repage)
cut(${flags} flag_checkpoint.png -alpha set
    "(" -size 1376x768 xc:none -fill white -draw "roundrectangle 898,205 921.5,220 3,3" -draw "rectangle 901.5,219 920,567"
        -draw "polygon 920,229.5 1162.5,328 920,426 925.5,393 927.5,329 925.5,278" ")"
    -compose DstIn -composite -compose Over -crop 294x294+896+203 +repage)

# A taken checkpoint's flag: the same with its cloth (right of the pole) turned green, as the flags on the course do.
execute_process(
    COMMAND ${MAGICK} ${icons}/flag_checkpoint.png -region 231x256+25+0 -modulate 90,80,166.7 +region
            -strip -depth 8 PNG32:${icons}/flag_checkpoint_taken.png
    COMMAND_ERROR_IS_FATAL ANY)
