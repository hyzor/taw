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

# A taken checkpoint's flag: the red one (made elsewhere, see the icons' README) with its cloth turned green, as the flags on
# the course do. The cloth is what is far redder than the wood and brass around it.
# Its outline is the red one's: the recolouring leaves specks around it.
execute_process(
    COMMAND ${MAGICK} ${icons}/flag_checkpoint.png
            "(" -clone 0 -modulate 90,80,166.7 ")"
            "(" -clone 0 -alpha off -fx "r > 2.6 * max(g, b)" -blur 0x0.6 ")"
            -compose Over -composite ${icons}/flag_checkpoint.png -compose CopyAlpha -composite -background none -alpha background
            -strip -depth 8 PNG32:${icons}/flag_checkpoint_taken.png
    COMMAND_ERROR_IS_FATAL ANY)

# The Courses entry's track (made with the menu's other icons, see the README) with one of the game's own glass marbles on
# its end, over the plain ball it was made with.
execute_process(
    COMMAND ${MAGICK} ${icons}/sources/courses_track.png "(" ${icons}/marble_2.png -filter Lanczos -resize 104x104 ")"
            -geometry +148+148 -compose Over -composite -strip -depth 8 PNG32:${icons}/menu_courses.png
    COMMAND_ERROR_IS_FATAL ANY)
