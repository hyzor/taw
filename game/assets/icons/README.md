# Icons

`medal_*.png` (whole medals), `disc_*.png` (the disc alone, for rows of text) `timer.png` (the stopwatch beside the
running clock) and `flag_*.png` (beside the splits: red for a checkpoint, checkered for the finish) are what the game ships: 256x256,
copied to `<build>/icons`. They are cut from the images in `sources/` by `cmake -P tools/ui_icons.cmake`; run that
again after changing one.

The source images were made with Google's generative AI (as their embedded C2PA metadata says).
