# Draws or recolours the UI icons that aren't pictures of their own (game/assets/icons/README.md says how the rest are made):
#   cmake -P tools/ui_icons.cmake
# Needs ImageMagick 7 (`magick`). Run by hand when a source changes; the results are committed, the build only copies
# them. Each icon is a 256x256 PNG, large enough for the finish card at 4K, with a clear 4 px margin.
cmake_minimum_required(VERSION 3.28)

find_program(MAGICK magick REQUIRED)
cmake_path(GET CMAKE_CURRENT_LIST_DIR PARENT_PATH root)
set(icons ${root}/game/assets/icons)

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
