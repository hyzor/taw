# Icons

`medal_*.png` (whole medals) and `disc_*.png` (the disc alone, for rows of text) are what the game ships: 256x256,
copied to `<build>/icons`. They are cut from the images in `sources/` by `cmake -P tools/medal_icons.cmake`; run that
again after changing one.

Both source images were made with Google's generative AI (as their embedded C2PA metadata says).
